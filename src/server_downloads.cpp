#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "snapllm/log_line.h"
#include "snapllm/remote_address.h"

#include "nlohmann/json.hpp"

#include <cstdlib>
#include <iostream>

namespace snapllm {
namespace {

using json = nlohmann::json;
using State = ModelDownloads::State;

constexpr const char* kOff = "Downloads are turned off on this server. Download the file in a browser and move it into the models folder";

std::string dump(const json& payload) { return payload.dump(-1, ' ', false, json::error_handler_t::replace); }

const char* state_name(State state) {
    switch (state) {
        case State::Waiting: return "waiting";
        case State::Loading: return "downloading";
        case State::Checking: return "checking";
        case State::Done: return "done";
        case State::Failed: break;
    }
    return "failed";
}

json download_json(const ModelDownloads::Shown& shown) {
    return {{"id", shown.id}, {"repository", shown.repository}, {"file", shown.file}, {"path", shown.path}, {"state", state_name(shown.state)},
            {"size_bytes", shown.size}, {"received_bytes", shown.received}, {"bytes_per_second", shown.per_second},
            {"problem", shown.problem.empty() ? json() : json(shown.problem)}};
}

const char* error_type(int status) {
    switch (status) {
        case 400: return "invalid_request_error";
        case 404: return "not_found";
        case 409: return "conflict";
        case 429: return "rate_limit_error";
        default: return "server_error";
    }
}

}  // namespace

void SnapLLMServer::start_downloads(const std::filesystem::path& folder) {
    const char* wanted = std::getenv("SNAPLLM_MODEL_DOWNLOADS");
    if (wanted && (std::string(wanted) == "off" || std::string(wanted) == "0")) return;
    std::string address = hub::kAddress;
    if (const char* mirror = std::getenv("SNAPLLM_HUGGING_FACE_URL"); mirror && *mirror) {
        std::string error;
        const auto url = parse_server_url(mirror, error);
        if (!url) {                    // Going to the internet instead could be just what somebody wants to avoid
            LogLine(std::cerr) << "[Downloads] They are off, because SNAPLLM_HUGGING_FACE_URL cannot be used: " << error << std::endl;
            return;
        }
        address = url->text();
    }
    downloads_ = std::make_unique<ModelDownloads>(folder / "model_downloads.json", address);
    downloads_->start();
}

void SnapLLMServer::handle_downloads_get(const httplib::Request&, httplib::Response& res) {
    const auto folder = [this] {
        std::shared_lock<std::shared_mutex> lock(config_mutex_);
        return std::filesystem::path(config_.default_models_path);
    }();
    std::error_code error;
    const auto disk = std::filesystem::space(folder, error);
    std::string problem = !downloads_ ? kOff : !RemoteServers::https_supported() && !std::getenv("SNAPLLM_HUGGING_FACE_URL")
        ? "This build of SnapLLM cannot use https://. The downloads and the Docker images can" : "";
    // `add` creates a folder that is missing
    if (problem.empty() && std::filesystem::exists(folder)) problem = ModelDownloads::folder_problem(folder);
    json list = json::array();
    if (downloads_) for (const auto& shown : downloads_->list()) list.push_back(download_json(shown));
    send_json(res, dump({{"status", "success"}, {"available", problem.empty()}, {"problem", problem.empty() ? json() : json(problem)},
                         {"folder", folder.string()}, {"free_bytes", error ? json() : json(disk.available)}, {"downloads", std::move(list)}}));
}

void SnapLLMServer::handle_downloads_search(const httplib::Request& req, httplib::Response& res) {
    if (!downloads_) return send_error(res, kOff, "conflict", 409);
    const std::string query = req.get_param_value("query");
    if (query.empty() || query.size() > 200) return send_error(res, "'query' must have 1 to 200 characters");
    std::vector<hub::Found> found;
    if (const auto failure = downloads_->search(query, found); failure.status != 0) {
        return send_error(res, failure.message, error_type(failure.status), failure.status);
    }
    json list = json::array();
    for (const auto& model : found) {
        list.push_back({{"repository", model.id}, {"license", model.license.empty() ? json() : json(model.license)}, {"downloads", model.downloads}});
    }
    send_json(res, dump({{"status", "success"}, {"models", std::move(list)}}));
}

void SnapLLMServer::handle_downloads_files(const httplib::Request& req, httplib::Response& res) {
    if (!downloads_) return send_error(res, kOff, "conflict", 409);
    hub::Repository found;
    if (const auto failure = downloads_->look(req.get_param_value("repository"), found); failure.status != 0) {
        return send_error(res, failure.message, error_type(failure.status), failure.status);
    }
    json list = json::array();
    for (const auto& choice : found.choices) {
        list.push_back({{"file", choice.path()}, {"size_bytes", choice.size()}, {"parts", choice.files.size()}, {"projector", choice.projector}});
    }
    send_json(res, dump({{"status", "success"}, {"repository", found.id}, {"license", found.license.empty() ? json() : json(found.license)},
                         {"needs_consent", found.gated}, {"files", std::move(list)}}));
}

void SnapLLMServer::handle_download_start(const httplib::Request& req, httplib::Response& res) {
    if (!downloads_) return send_error(res, kOff, "conflict", 409);
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object");
    for (const auto& [name, value] : body.items()) {
        if (name != "repository" && name != "file") return send_error(res, "Unknown field '" + name.substr(0, 100) + "'");
        if (!value.is_string()) return send_error(res, "'" + name + "' must be a string");
    }
    if (!body.contains("repository") || !body.contains("file")) return send_error(res, "'repository' and 'file' are required");
    const auto folder = [this] {
        std::shared_lock<std::shared_mutex> lock(config_mutex_);
        return std::filesystem::path(config_.default_models_path);
    }();
    ModelDownloads::Shown added;
    if (const auto failure = downloads_->add(body["repository"].get<std::string>(), body["file"].get<std::string>(), folder, added); failure.status != 0) {
        return send_error(res, failure.message, error_type(failure.status), failure.status);
    }
    send_json(res, dump({{"status", "success"}, {"download", download_json(added)}}), 202);
}

void SnapLLMServer::handle_download_delete(const httplib::Request&, httplib::Response& res, const std::string& id) {
    ModelDownloads::Shown removed;
    if (!downloads_ || !downloads_->remove(id, removed)) return send_error(res, "There is no download with this id", "not_found", 404);
    send_json(res, dump({{"status", "success"}, {"download", download_json(removed)}}));
}

}  // namespace snapllm
