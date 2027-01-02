#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "snapllm/computer.h"
#include "snapllm/gpu_offload.h"
#include "snapllm/log_line.h"
#include "snapllm/remote_address.h"

#include "llama-arch.h"
#include "nlohmann/json.hpp"

#include <algorithm>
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

/// Free space for models, or nothing if the system does not say
std::optional<uint64_t> free_space(const std::filesystem::path& folder) {
    std::error_code error;
    const auto disk = std::filesystem::space(folder, error);
    if (!error) return disk.available;
    // The folder is only created by the first download
    const auto above = std::filesystem::space(folder.parent_path(), error);
    return error ? std::nullopt : std::optional<uint64_t>(above.available);
}

const char* place_name(advice::Place place) {
    switch (place) {
        case advice::Place::Gpu: return "gpu";
        case advice::Place::PartlyGpu: return "partly_gpu";
        case advice::Place::Processor: return "processor";
        case advice::Place::Nowhere: break;
    }
    return "too_large";
}

json fit_json(const advice::Fit& fit) {
    json result = {{"runs_on", place_name(fit.place)}, {"tight", fit.tight}, {"speed", nullptr}, {"tokens_per_second", nullptr}};
    if (!fit.runs()) return result;
    result["speed"] = fit.speed() == advice::Speed::Fast ? "fast" : fit.speed() == advice::Speed::Good ? "good" : "slow";
    result["tokens_per_second"] = static_cast<int>((std::max)(1.0, fit.tokens_per_second));
    return result;
}

json account_json(const hub::Account* account) {
    const auto shown = account ? account->shown() : std::nullopt;
    if (!shown) return nullptr;
    return {{"name", shown->name.empty() ? json() : json(shown->name)}, {"can_write", shown->can_write}};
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
    hub_account_ = std::make_unique<hub::Account>(folder / "hugging_face.json", address, *secrets_);
    downloads_ = std::make_unique<ModelDownloads>(folder / "model_downloads.json", address, *hub_account_);
    downloads_->start();
}

void SnapLLMServer::handle_downloads_get(const httplib::Request&, httplib::Response& res) {
    const auto folder = models_folder();
    std::error_code error;
    const auto disk = std::filesystem::space(folder, error);
    std::string problem = !downloads_ ? kOff : !RemoteServers::https_supported() && !std::getenv("SNAPLLM_HUGGING_FACE_URL")
        ? "This build of SnapLLM cannot use https://. The downloads and the Docker images can" : "";
    // `add` creates a folder that is missing
    if (problem.empty() && std::filesystem::exists(folder)) problem = ModelDownloads::folder_problem(folder);
    json list = json::array();
    if (downloads_) for (const auto& shown : downloads_->list()) list.push_back(download_json(shown));
    send_json(res, dump({{"status", "success"}, {"available", problem.empty()}, {"problem", problem.empty() ? json() : json(problem)},
                         {"folder", folder.string()}, {"free_bytes", error ? json() : json(disk.available)},
                         {"account", account_json(hub_account_.get())}, {"downloads", std::move(list)}}));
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
    const bool supported = found.architecture.empty() || llm_arch_from_string(found.architecture) != LLM_ARCH_UNKNOWN;
    const advice::Computer computer = computer_for_models();
    std::vector<advice::Offer> offers;
    for (const auto& choice : found.choices) {
        if (choice.projector) break;       // They come last
        offers.push_back({choice.path(), choice.size(), advice::judge(computer, choice.size(), advice::share_read(found.id))});
    }
    const auto best = supported ? advice::best_of(offers, free_space(models_folder())) : std::nullopt;
    json list = json::array();
    for (size_t i = 0; i < found.choices.size(); ++i) {
        const auto& choice = found.choices[i];
        list.push_back({{"file", choice.path()}, {"size_bytes", choice.size()}, {"parts", choice.files.size()}, {"projector", choice.projector},
                        {"suggested", best == i}, {"fit", i < offers.size() ? fit_json(offers[i].fit) : json()}});
    }
    send_json(res, dump({{"status", "success"}, {"repository", found.id}, {"license", found.license.empty() ? json() : json(found.license)},
                         {"needs_consent", found.gated}, {"supported", supported}, {"files", std::move(list)}}));
}

std::filesystem::path SnapLLMServer::models_folder() const {
    std::shared_lock<std::shared_mutex> lock(config_mutex_);
    return config_.default_models_path;
}

advice::Computer SnapLLMServer::computer_for_models() {
    advice::Computer computer = this_computer(config_.gpu_layers != 0, config_.vram_budget_mb);
    computer.correction = speed_history_.correction();
    return computer;
}

void SnapLLMServer::learn_speed(const std::string& model, double tokens_per_second) {
    const std::string path = manager_->path_of(model);
    if (path.empty() || path.find("-of-") != std::string::npos) return;    // On another server, or in several files
    const auto gate = inference_gate_.state();
    if (gate.active > 1 || gate.grouped > 1) return;                       // Others made it slower
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    const auto placement = manager_->get_bridge()->placement(model);
    if (error || !placement) return;
    const auto expected = advice::judge(this_computer(placement->uses_gpu(), 0), size, advice::share_read(path));
    const bool as_expected = expected.place == advice::Place::Gpu ? placement->gpu_layers >= placement->layers
                                                                  : expected.place == advice::Place::Processor;
    if (as_expected) speed_history_.add(tokens_per_second, expected.tokens_per_second);
}

void SnapLLMServer::handle_model_suggestions(const httplib::Request&, httplib::Response& res) {
    const advice::Computer computer = computer_for_models();
    json list = json::array();
    for (const auto& [role, model, fit] : advice::suggest(computer, free_space(models_folder()))) {
        list.push_back({{"role", role == advice::Role::Best ? "best" : role == advice::Role::Faster ? "faster" : "better"},
                        {"name", model->name}, {"text", model->text}, {"repository", model->repository}, {"file", model->file},
                        {"size_bytes", model->size}, {"license", "apache-2.0"},
                        {"url", hub::kAddress + hub::file_path(model->repository, "main", model->file) + "?download=true"}, {"fit", fit_json(fit)}});
    }
    json gpu;
    if (!computer.gpu.empty()) {
        gpu = {{"name", computer.gpu}, {"shares_memory", computer.gpu_shares_memory},
               {"memory_bytes", computer.gpu_memory > 0 ? json(computer.gpu_memory) : json()}};
    }
    send_json(res, dump({{"status", "success"}, {"suggestions", std::move(list)},
                         {"computer", {{"memory_bytes", computer.memory > 0 ? json(computer.memory) : json()}, {"gpu", std::move(gpu)}}}}));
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
    const auto folder = models_folder();
    ModelDownloads::Shown added;
    if (const auto failure = downloads_->add(body["repository"].get<std::string>(), body["file"].get<std::string>(), folder, added); failure.status != 0) {
        return send_error(res, failure.message, error_type(failure.status), failure.status);
    }
    send_json(res, dump({{"status", "success"}, {"download", download_json(added)}}), 202);
}

void SnapLLMServer::handle_hub_token_save(const httplib::Request& req, httplib::Response& res) {
    if (!downloads_) return send_error(res, kOff, "conflict", 409);
    const json body = json::parse(req.body, nullptr, false);
    // The message never repeats what was sent, since it may be a token in the wrong place
    if (!body.is_object() || body.size() != 1 || !body.contains("token") || !body["token"].is_string()) {
        return send_error(res, "The request needs 'token' as a string, and nothing else");
    }
    if (const auto failure = downloads_->save_token(body["token"].get<std::string>()); failure.status != 0) {
        return send_error(res, failure.message, error_type(failure.status), failure.status);
    }
    send_json(res, dump({{"status", "success"}, {"account", account_json(hub_account_.get())}}));
}

void SnapLLMServer::handle_hub_token_delete(const httplib::Request&, httplib::Response& res) {
    if (!downloads_) return send_error(res, kOff, "conflict", 409);
    if (const std::string problem = hub_account_->remove(); !problem.empty()) return send_error(res, problem, "server_error", 500);
    send_json(res, dump({{"status", "success"}, {"account", nullptr}}));
}

void SnapLLMServer::handle_download_delete(const httplib::Request&, httplib::Response& res, const std::string& id) {
    ModelDownloads::Shown removed;
    if (!downloads_ || !downloads_->remove(id, removed)) return send_error(res, "There is no download with this id", "not_found", 404);
    send_json(res, dump({{"status", "success"}, {"download", download_json(removed)}}));
}

}  // namespace snapllm
