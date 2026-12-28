#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/server.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <iterator>

namespace snapllm {
namespace {

using json = nlohmann::json;
using namespace guardrails;

constexpr size_t kMaxTestBytes = 100'000;

std::string dump(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string names(const std::string_view* all, size_t count) {
    std::string text;
    for (size_t i = 0; i < count; ++i) text += (i == 0 ? "" : i + 1 == count ? " or " : ", ") + std::string(all[i]);
    return text;
}

json settings_json(const Settings& settings) {
    json rules = json::object();
    for (size_t i = 0; i < kRuleCount; ++i) {
        rules[std::string(kRuleNames[i])] = kActionNames[static_cast<size_t>(settings.actions[i])];
    }
    return {{"applies_to", kReachNames[static_cast<size_t>(settings.applies_to)]}, {"rules", std::move(rules)},
            {"words", settings.words}};
}

/// Changes only what the request has.
bool read_settings(const json& body, Settings& settings, std::string& error) {
    if (!body.is_object()) {
        error = "Request body must be a JSON object";
        return false;
    }
    for (const auto& [field, value] : body.items()) {
        if (field == "applies_to") {
            const auto reach = value.is_string() ? parse_reach(value.get<std::string>()) : std::nullopt;
            if (!reach) {
                error = "'applies_to' must be " + names(kReachNames, std::size(kReachNames));
                return false;
            }
            settings.applies_to = *reach;
        } else if (field == "rules" && value.is_object()) {
            for (const auto& [name, chosen] : value.items()) {
                const auto rule = std::find(std::begin(kRuleNames), std::end(kRuleNames), name);
                if (rule == std::end(kRuleNames)) {
                    error = "There is no rule '" + name.substr(0, 100) + "'. The rules are " + names(kRuleNames, kRuleCount);
                    return false;
                }
                const auto action = chosen.is_string() ? parse_action(chosen.get<std::string>()) : std::nullopt;
                if (!action) {
                    error = "The rule '" + name + "' must be " + names(kActionNames, std::size(kActionNames));
                    return false;
                }
                settings.actions[static_cast<size_t>(rule - std::begin(kRuleNames))] = *action;
            }
        } else if (field == "words" && value.is_array()) {
            settings.words.clear();
            for (const auto& word : value) {
                if (!word.is_string()) {
                    error = "'words' must be a list of texts";
                    return false;
                }
                settings.words.push_back(word.get<std::string>());
            }
        } else {
            error = field == "rules" ? "'rules' must be an object" : field == "words" ? "'words' must be a list of texts"
                                     : "Unknown field '" + field.substr(0, 100) + "'";
            return false;
        }
    }
    return true;
}

}  // namespace

Place SnapLLMServer::place_of(const std::string& model, bool remote) const {
    if (!remote) return Place::Here;
    const auto entry = remote_->server_of(model);
    // Removed in this moment: treated as the place with the strictest rules
    return !entry || entry->server.cloud ? Place::Cloud : Place::Server;
}

bool SnapLLMServer::guard_local(const std::vector<std::string*>& texts, httplib::Response& res) {
    std::vector<std::string_view> views;
    for (const auto* text : texts) views.push_back(*text);
    auto guard = guardrails_->check(std::move(views));
    const auto allowed = guard.look(Place::Here);
    if (!allowed.refusal.empty()) {
        send_error(res, allowed.refusal, "invalid_request_error", allowed.status);
        return false;
    }
    for (size_t i = 0; allowed.texts && i < texts.size(); ++i) *texts[i] = (*allowed.texts)[i];
    return true;
}

bool SnapLLMServer::guard_parts(ModelChoice& choice, const std::string& text, std::vector<Match>& matches,
                                httplib::Response& res) {
    matches.clear();
    auto guard = guardrails_->check({text});
    std::string refusal;
    int status = 400;
    bool everything = true;  // The models that are left may get all of it, and pass it on
    choice.models.erase(std::remove_if(choice.models.begin(), choice.models.end(), [&](const std::string& model) {
        const auto allowed = guard.look(place_of(model, !manager_->is_loaded(model)));
        if (!allowed.refusal.empty()) {
            refusal = allowed.refusal;
            status = allowed.status;
            return true;
        }
        everything = everything && !allowed.texts && !allowed.stay_in_network;
        return false;
    }), choice.models.end());
    if (choice.models.empty()) {
        send_error(res, refusal, status < 500 ? "invalid_request_error" : "server_error", status);
        return false;
    }
    if (const auto checker = guardrails_->checker(); checker && !everything) matches = checker->find(text);
    return true;
}

void SnapLLMServer::compact_after_reply(const std::string& model, const std::vector<ChatMessageData>& messages,
                                        const ChatStats& stats, const ChatOptions& options) {
    std::vector<std::string_view> texts;
    for (const auto& message : messages) texts.push_back(message.content);
    Counts unused;  // The reply was counted
    RequestCheck guard(guardrails_->checker(), unused, std::move(texts));
    const auto allowed = guard.look(Place::Here);
    if (!allowed.refusal.empty()) return;
    if (!allowed.texts) {
        manager_->get_bridge()->compact_chat(model, messages, stats.raw_reply, options);
        return;
    }
    std::vector<ChatMessageData> masked = messages;
    for (size_t i = 0; i < masked.size(); ++i) masked[i].content = (*allowed.texts)[i];
    manager_->get_bridge()->compact_chat(model, masked, stats.raw_reply, options);
}

void SnapLLMServer::handle_guardrails_get(const httplib::Request&, httplib::Response& res) {
    json reply = settings_json(guardrails_->settings());
    json counts = json::object();
    for (size_t i = 0; i < kRuleCount; ++i) {
        const auto& found = guardrails_->counts().rules[i];
        counts[std::string(kRuleNames[i])] = {{"masked", found.masked.load()}, {"blocked", found.blocked.load()}};
    }
    reply["status"] = "success";
    reply["counts"] = std::move(counts);
    reply["problem"] = guardrails_->problem().empty() ? json(nullptr) : json(guardrails_->problem());
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_guardrails_save(const httplib::Request& req, httplib::Response& res) {
    std::lock_guard<std::mutex> lock(access_changes_);
    Settings settings = guardrails_->settings();
    std::string error;
    if (!read_settings(json::parse(req.body, nullptr, false), settings, error) ||
        !guardrails_->save(settings, error)) return send_error(res, error);
    json reply = settings_json(guardrails_->settings());
    reply["status"] = "success";
    send_json(res, dump(reply));
}

void SnapLLMServer::handle_guardrails_test(const httplib::Request& req, httplib::Response& res) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("text") || !body["text"].is_string() ||
        body["text"].get_ref<const std::string&>().size() > kMaxTestBytes) {
        return send_error(res, "'text' must be a text of at most 100 KB");
    }
    if (!guardrails_->problem().empty()) return send_error(res, guardrails_->problem());
    const std::string text = body["text"].get<std::string>();
    Counts unused;  // Tests are not counted
    RequestCheck check(guardrails_->checker(), unused, {text});
    const auto allowed = check.look(Place::Cloud);
    json found = json::object();
    for (size_t i = 0; i < kRuleCount; ++i) {
        if (check.found()[i] > 0) found[std::string(kRuleNames[i])] = check.found()[i];
    }
    send_json(res, dump({{"status", "success"}, {"found", std::move(found)}, {"blocked", !allowed.refusal.empty()},
                         {"message", allowed.refusal.empty() ? json(nullptr) : json(allowed.refusal)},
                         {"text", !allowed.refusal.empty() ? json(nullptr) : json(allowed.texts ? allowed.texts->front() : text)}}));
}

}  // namespace snapllm
