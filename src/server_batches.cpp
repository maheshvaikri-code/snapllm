/**
 * @file server_batches.cpp
 * @brief Files and batches, as in the OpenAI API
 *
 * A request of a batch goes the same way as one from the network: the rights, limits, budgets
 * and guardrails of its owner count at the moment when it is sent.
 */

#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <ctime>

namespace snapllm {
namespace {

using json = nlohmann::json;
using batches::Answer;
using batches::Batch;

constexpr const char* kEndpoints[] = {"/v1/chat/completions", "/v1/completions", "/v1/responses",
                                      "/v1/embeddings", "/v1/messages", "/v1/rerank"};
constexpr size_t kMaxNameBytes = 200;

std::string dump(const json& payload) { return payload.dump(-1, ' ', false, json::error_handler_t::replace); }

json file_json(const batches::File& file) {
    return {{"id", file.id}, {"object", "file"}, {"bytes", file.bytes}, {"created_at", file.created_at},
            {"expires_at", file.expires_at}, {"filename", file.name}, {"purpose", file.purpose}, {"status", "processed"}};
}

json batch_json(const Batch& batch) {
    const auto time = [](int64_t at) { return at > 0 ? json(at) : json(nullptr); };
    const auto ended = [&](batches::Status status) { return batch.status == status ? time(batch.ended_at) : json(nullptr); };
    json errors;
    if (!batch.problems.empty()) {
        json list = json::array();
        for (const auto& problem : batch.problems) {
            list.push_back({{"code", "invalid_request"}, {"message", problem.message}, {"param", nullptr},
                            {"line", problem.line > 0 ? json(problem.line) : json(nullptr)}});
        }
        errors = {{"object", "list"}, {"data", std::move(list)}};
    }
    return {{"id", batch.id}, {"object", "batch"}, {"endpoint", batch.endpoint}, {"errors", std::move(errors)},
            {"input_file_id", batch.input_file}, {"completion_window", batch.window}, {"status", batches::status_name(batch.status)},
            {"output_file_id", batch.has_output ? json(batch.output_file) : json(nullptr)},
            {"error_file_id", batch.has_errors ? json(batch.error_file) : json(nullptr)},
            {"created_at", batch.created_at}, {"in_progress_at", batch.problems.empty() ? time(batch.created_at) : json(nullptr)},
            {"expires_at", time(batch.expires_at)}, {"finalizing_at", time(batch.finalizing_at)},
            {"completed_at", ended(batches::Status::Completed)}, {"failed_at", ended(batches::Status::Failed)},
            {"expired_at", ended(batches::Status::Expired)}, {"cancelling_at", time(batch.cancelling_at)},
            {"cancelled_at", ended(batches::Status::Cancelled)},
            {"request_counts", {{"total", batch.total}, {"completed", batch.completed}, {"failed", batch.failed}}},
            {"metadata", batch.metadata.empty() ? json(nullptr) : json(batch.metadata)},
            {"waiting_for", batch.waits_for.empty() ? json(nullptr) : json(batch.waits_for)}};  // Not in the OpenAI API
}

/// The part of a list that was asked for with `limit` and `after`. Returns nothing if they are wrong.
template <typename Item, typename ToJson>
std::optional<json> page_of(const std::vector<Item>& items, const httplib::Request& req, size_t limit, const ToJson& to_json) {
    if (req.has_param("limit")) {
        const std::string text = req.get_param_value("limit");
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), limit);
        if (error != std::errc() || end != text.data() + text.size() || limit == 0) return std::nullopt;
    }
    limit = std::min(limit, batches::kMaxFilesOfOwner);
    auto next = items.begin();
    if (const std::string after = req.get_param_value("after"); !after.empty()) {
        next = std::find_if(items.begin(), items.end(), [&](const Item& item) { return item.id == after; });
        if (next == items.end()) return std::nullopt;
        ++next;
    }
    json data = json::array();
    for (; next != items.end() && data.size() < limit; ++next) data.push_back(to_json(*next));
    const json first = data.empty() ? json(nullptr) : data.front()["id"];
    const json last = data.empty() ? json(nullptr) : data.back()["id"];
    return json{{"object", "list"}, {"data", std::move(data)}, {"first_id", first}, {"last_id", last}, {"has_more", next != items.end()}};
}

const char* problem_type(int status) {
    return status == 404 ? "not_found" : status == 429 ? "rate_limit_error" : status < 500 ? "invalid_request_error" : "server_error";
}

/// Metadata as OpenAI limits it.
bool read_metadata(const json& body, std::map<std::string, std::string>& metadata) {
    if (!body.contains("metadata") || body["metadata"].is_null()) return true;
    if (!body["metadata"].is_object() || body["metadata"].size() > 16) return false;
    for (const auto& [name, value] : body["metadata"].items()) {
        if (name.size() > 64 || !value.is_string() || value.get_ref<const std::string&>().size() > 512) return false;
        metadata[name] = value.get<std::string>();
    }
    return true;
}

/// Only for showing it: a name of a file never becomes a path here.
std::string shown_name(std::string name) {
    name.erase(std::remove_if(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7F; }), name.end());
    if (name.size() > kMaxNameBytes) {
        size_t end = kMaxNameBytes;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;  // Not within a character
        name.resize(end);
    }
    return name.empty() ? "batch.jsonl" : name;
}

}  // namespace

// =============================================================================
// Answering requests
// =============================================================================

void SnapLLMServer::start_batches() {
    size_t parallel = 1;
    {
        std::shared_lock<std::shared_mutex> lock(config_mutex_);
        parallel = static_cast<size_t>(config_.batch_parallel);
    }
    batches_->start([this](const Batch& batch, const std::string& body, const std::function<bool()>& wanted) {
                        return answer_in_background(batch, body, wanted);
                    },
                    [this](const Batch& batch, const std::string& model) { return may_begin(batch, model); },
                    parallel);
}

/// Models of other servers can always get a request. Here, people come first and a place stays free for them.
bool SnapLLMServer::may_begin(const Batch&, const std::string& model) {
    Caller anybody;
    anybody.role = Role::Admin;
    const auto choice = resolve_model(model, text_models(), anybody);
    if (std::any_of(choice.models.begin(), choice.models.end(), [this](const std::string& name) { return !manager_->is_loaded(name); })) return true;
    size_t chats = 1;
    {
        std::shared_lock<std::shared_mutex> lock(config_mutex_);
        chats = static_cast<size_t>(config_.parallel_chats);
    }
    if (inference_gate_.state().waiting > batches_waiting_.load()) return false;
    return batches_here_.load() < std::max<size_t>(chats, 2) - 1;
}

std::optional<Caller> SnapLLMServer::owner_of(const Batch& batch, std::string& paused) const {
    Caller caller;
    caller.key_id = batch.owner;
    if (batch.owner == Caller::kAdminId) {
        caller.role = Role::Admin;
        return caller;
    }
    const auto person = sign_on_->person(batch.owner);
    if (person && !batch.personal_key.empty()) {
        // It stops with the key, like the other requests of the key
        const auto key = api_keys_->get(batch.personal_key);
        if (!key || key->owner != batch.owner) return std::nullopt;
        if (!key->enabled) paused = "The API key is switched off";
        else if (key->expired(api_keys_->now())) paused = "The API key has expired";
        else if (auto owner = sign_on_->find_owner(batch.owner, api_keys_->now(), paused)) caller = std::move(*owner);
        caller.personal_key = batch.personal_key;
        if (!paused.empty()) return caller;
    } else if (person) {
        const auto settings = sign_on_->settings();
        if (person->blocked) paused = "This person is blocked";
        else if (person->deactivated) paused = "The account of this person is deactivated at the login provider";
        else if (!person->confirmed) paused = "This person has to sign in again";
        else if (!settings.enabled) paused = "Single sign-on is switched off";
        caller.role = person->role;
        if (caller.role != Role::Admin) caller.limits = settings.limits;
        caller.limits.team = person->team;
    } else if (const auto key = api_keys_->get(batch.owner)) {
        if (!key->enabled) paused = "The API key is switched off";
        else if (key->expired(api_keys_->now())) paused = "The API key has expired";
        caller.role = key->limits.role;
        if (caller.role != Role::Admin) caller.limits = key->limits;
        caller.limits.team = key->limits.team;
    } else {
        return std::nullopt;
    }
    caller.limits.role = caller.role;
    caller = with_team(std::move(caller));
    if (paused.empty()) paused = caller.team_problem();
    if (paused.empty() && !role_allows(caller.role, "POST", batch.endpoint)) paused = "The role of this account does not allow it";
    return caller;
}

Answer SnapLLMServer::answer_in_background(const Batch& batch, const std::string& body, const std::function<bool()>& wanted) {
    const auto later = [](Answer::Kind kind, const std::string& reason, int64_t seconds) {
        Answer answer;
        answer.kind = kind;
        answer.reason = reason;
        answer.wait = std::chrono::seconds(std::clamp<int64_t>(seconds, 1, 300));
        return answer;
    };
    std::string paused;
    const auto caller = owner_of(batch, paused);
    if (!caller) return later(Answer::Kind::OwnerGone, {}, 1);
    if (!paused.empty()) return later(Answer::Kind::Wait, paused, 15);

    const json content = json::parse(body, nullptr, false);
    const std::string model = content.is_object() && content.contains("model") && content["model"].is_string()
                                  ? content["model"].get<std::string>() : std::string();
    // A model that somebody loads later can still answer
    const auto missing = [&] {
        auto models = text_models();
        if (const std::string seeing = vision_model(); !seeing.empty()) models.push_back(seeing);
        if (models.empty()) return true;
        for (auto& name : speech_models()) models.push_back(std::move(name));
        return resolve_model(model, models, *caller).problem == ModelChoice::Problem::NotLoaded;
    };
    const std::string no_model = model.empty() ? "No model is loaded" : "The model '" + model.substr(0, 200) + "' is not loaded";
    if (missing()) return later(Answer::Kind::ModelMissing, no_model, 5);
    if (caller->role != Role::Admin) {
        if (const auto refusal = usage_->admit(*caller)) return later(Answer::Kind::Wait, refusal->message, refusal->retry_after);
    }

    httplib::Request req;
    req.method = "POST";
    req.path = batch.endpoint;
    req.body = body;
    req.remote_addr = "batch";
    req.start_time_ = std::chrono::steady_clock::now();
    req.set_header("Content-Type", "application/json");
    if (batch.local_only) req.set_header(RemoteServers::kLocalOnlyHeader, "1");
    // Whoever sees that nobody waits any more ends early, and what is there looks like a complete answer
    std::atomic<bool> cut{false};
    req.is_connection_closed = [&] {
        if (!wanted()) cut = true;
        return cut.load();
    };
    struct Here {
        std::atomic<size_t>& count;
        explicit Here(std::atomic<size_t>& here) : count(here) { ++count; }
        ~Here() { --count; }
    };
    std::optional<Here> here;
    if (const auto choice = resolve_model(model, text_models(), *caller);
        std::none_of(choice.models.begin(), choice.models.end(), [this](const std::string& name) { return !manager_->is_loaded(name); })) {
        here.emplace(batches_here_);
    }
    httplib::Response res;
    handle_for(*caller, req, res);

    const bool good = res.status >= 200 && res.status < 300;
    if (cut || (!good && !wanted())) return later(Answer::Kind::Stopped, {}, 1);
    if (!good) {
        const json reply = json::parse(res.body, nullptr, false);
        std::string message = "The model is busy";
        if (reply.is_object() && reply.contains("error") && reply["error"].is_object() && reply["error"].contains("message") &&
            reply["error"]["message"].is_string()) {
            message = reply["error"]["message"].get<std::string>().substr(0, 500);
        }
        if (res.status == 422 && missing()) return later(Answer::Kind::ModelMissing, no_model, 5);
        if (res.status == 429 || res.status == 503 || res.status == 529) {  // 529 is that of Anthropic
            const std::string wait = res.get_header_value("Retry-After");
            int64_t seconds = 5;
            std::from_chars(wait.data(), wait.data() + wait.size(), seconds);
            return later(Answer::Kind::ModelMissing, message, seconds);
        }
        if (res.status == 502 || res.status == 504) {
            Answer answer = later(Answer::Kind::Again, message, 10);
            answer.status = res.status;  // For the last attempt
            answer.body = std::move(res.body);
            answer.request_id = res.get_header_value("X-Request-Id");
            return answer;
        }
    }
    Answer answer;
    answer.status = res.status;
    answer.body = std::move(res.body);
    answer.request_id = res.get_header_value("X-Request-Id");
    return answer;
}

// =============================================================================
// Files
// =============================================================================

bool SnapLLMServer::batches_ready(httplib::Response& res) {
    const std::string reason = batches_->not_ready();
    if (reason.empty()) return true;
    res.set_header("Retry-After", "2");
    send_error(res, reason, "server_error", 503);
    return false;
}

void SnapLLMServer::handle_file_add(const httplib::Request& req, httplib::Response& res) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    if (!req.form.has_file("file")) {
        return send_error(res, "Send the file as multipart/form-data, with the fields 'file' and 'purpose'");
    }
    if (req.form.get_field("purpose") != "batch") return send_error(res, "'purpose' must be 'batch'");
    const auto file = req.form.get_file("file");
    if (file.content.empty()) return send_error(res, "The file is empty");
    batches::Problem problem;
    const auto added = batches_->add_file(caller.key_id, shown_name(file.filename), file.content, problem);
    if (!added) return send_error(res, problem.message, problem_type(problem.status), problem.status);
    send_json(res, dump(file_json(*added)));
}

void SnapLLMServer::handle_files_list(const httplib::Request& req, httplib::Response& res) {
    if (!batches_ready(res)) return;
    auto files = batches_->files(identify(req).key_id);
    if (const std::string purpose = req.get_param_value("purpose"); !purpose.empty()) {
        files.erase(std::remove_if(files.begin(), files.end(), [&](const auto& file) { return file.purpose != purpose; }), files.end());
    }
    const auto page = page_of(files, req, batches::kMaxFilesOfOwner, file_json);
    if (!page) return send_error(res, "'limit' must be a number above 0, and 'after' the id of a file");
    send_json(res, dump(*page));
}

void SnapLLMServer::handle_file_get(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    const auto file = batches_->file(identify(req).key_id, id);
    if (!file) return send_error(res, "File not found", "not_found", 404);
    send_json(res, dump(file_json(*file)));
}

void SnapLLMServer::handle_file_content(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    const auto content = batches_->content(identify(req).key_id, id);
    if (!content) return send_error(res, "File not found", "not_found", 404);
    res.set_header("Cache-Control", "no-store");
    res.set_header("Content-Disposition", "attachment; filename=\"" + id + ".jsonl\"");
    res.set_content(*content, "application/octet-stream");  // A browser must never show it as a page
}

void SnapLLMServer::handle_file_delete(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    if (!batches_->remove_file(identify(req).key_id, id)) return send_error(res, "File not found", "not_found", 404);
    send_json(res, dump({{"id", id}, {"object", "file"}, {"deleted", true}}));
}

// =============================================================================
// Batches
// =============================================================================

void SnapLLMServer::handle_batch_create(const httplib::Request& req, httplib::Response& res) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return send_error(res, "Request body must be a JSON object with text as UTF-8");
    const auto text_of = [&](const char* field) {
        return body.contains(field) && body[field].is_string() ? body[field].get<std::string>() : std::string();
    };
    Batch batch;
    batch.owner = caller.key_id;
    batch.input_file = text_of("input_file_id");
    batch.endpoint = text_of("endpoint");
    batch.window = text_of("completion_window");
    batch.local_only = req.has_header(RemoteServers::kLocalOnlyHeader);
    batch.personal_key = caller.personal_key;
    if (batch.input_file.empty()) return send_error(res, "'input_file_id' must be the id of an uploaded file");
    if (std::find(std::begin(kEndpoints), std::end(kEndpoints), batch.endpoint) == std::end(kEndpoints)) {
        std::string known;
        for (const char* endpoint : kEndpoints) (known += known.empty() ? "" : ", ") += endpoint;
        return send_error(res, "'endpoint' must be one of " + known);
    }
    if (batch.window != "24h" && batch.window != "7d") return send_error(res, "'completion_window' must be '24h' or '7d'");
    batch.expires_at = std::time(nullptr) + (batch.window == "7d" ? 7 : 1) * 24 * 3600;
    if (!read_metadata(body, batch.metadata)) {
        return send_error(res, "'metadata' can have at most 16 texts, with names up to 64 and values up to 512 bytes");
    }
    if (const auto wrong = caller.team_problem(); !wrong.empty()) return send_error(res, wrong, "permission_error", 403);
    batches::Problem problem;
    const auto created = batches_->create(std::move(batch), problem);
    if (!created) return send_error(res, problem.message, problem_type(problem.status), problem.status);
    send_json(res, dump(batch_json(*created)));
}

void SnapLLMServer::handle_batches_list(const httplib::Request& req, httplib::Response& res) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    const bool all = req.get_param_value("all") == "true";
    if (all && caller.role != Role::Admin) return send_error(res, "Only admins can see the batches of others", "permission_error", 403);
    const auto page = page_of(batches_->list(all ? std::string() : caller.key_id), req, 20, [&](const Batch& batch) {
        json item = batch_json(batch);
        if (all) {
            item["owner"] = {{"id", batch.owner}, {"name", caller_name(batch.owner)}, {"is_me", batch.owner == caller.key_id}};
        }
        return item;
    });
    if (!page) return send_error(res, "'limit' must be a number above 0, and 'after' the id of a batch");
    send_json(res, dump(*page));
}

void SnapLLMServer::handle_batch_get(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    const auto batch = batches_->find(id);
    if (!batch || (batch->owner != caller.key_id && caller.role != Role::Admin)) return send_error(res, "Batch not found", "not_found", 404);
    send_json(res, dump(batch_json(*batch)));
}

void SnapLLMServer::handle_batch_delete(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    const auto batch = batches_->find(id);
    if (!batch || batch->owner != caller.key_id) return send_error(res, "Batch not found", "not_found", 404);
    if (!batches_->remove(caller.key_id, id)) return send_error(res, "Cancel the batch first", "invalid_request_error", 409);
    send_json(res, dump({{"id", id}, {"object", "batch"}, {"deleted", true}}));
}

void SnapLLMServer::handle_batch_cancel(const httplib::Request& req, httplib::Response& res, const std::string& id) {
    if (!batches_ready(res)) return;
    const Caller caller = identify(req);
    const auto batch = batches_->find(id);
    if (!batch || (batch->owner != caller.key_id && caller.role != Role::Admin)) return send_error(res, "Batch not found", "not_found", 404);
    if (!batches_->cancel(id)) return send_error(res, "This batch has already ended", "invalid_request_error", 409);
    send_json(res, dump(batch_json(batches_->find(id).value_or(*batch))));
}

}  // namespace snapllm
