#include "snapllm/tool_servers.h"

#include "snapllm/log_line.h"
#include "snapllm/remote_address.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"
#include "snapllm/sign_on_rules.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <utility>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxReplyBytes = 4 * 1024 * 1024;
constexpr auto kLongestCall = std::chrono::seconds(60);
constexpr auto kLongestAnswer = std::chrono::seconds(15);      ///< When asked for its tools, or greeted
constexpr auto kLongestRefresh = std::chrono::seconds(20);     ///< For all pages of the list
/// How old the list of tools may be when one of them is used.
constexpr auto kListAge = std::chrono::minutes(5);
constexpr auto kSessionAge = std::chrono::minutes(30);
constexpr size_t kMaxSessions = 500;
constexpr int kMaxPages = 20;

std::string fingerprint(const mcp::Tool& tool) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string text;
    for (const char byte : sign_on::sha256(mcp::tool_json(tool).dump(-1, ' ', false, json::error_handler_t::replace)).substr(0, 16)) {
        text += kDigits[static_cast<unsigned char>(byte) >> 4];
        text += kDigits[static_cast<unsigned char>(byte) & 15];
    }
    return text;
}

/// A short text of the other server, for people.
std::string shortened(std::string text) {
    std::replace_if(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }, ' ');
    if (text.size() <= 300) return text;
    size_t end = 300;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end) + "...";
}

bool refuses_version(const std::optional<json>& reply) {
    if (!reply || !reply->contains("error") || !(*reply)["error"].is_object()) return false;
    const json& error = (*reply)["error"];
    return error.value("code", json()) == json(-32022) && error.contains("data") && error["data"].is_object() &&
           error["data"].contains("supported") && error["data"]["supported"].is_array();
}

std::vector<ToolServers::Shown> compared(const ToolServer& server, const std::vector<mcp::OfferedTool>& offered, bool known) {
    using State = ToolServers::Shown::State;
    std::vector<ToolServers::Shown> tools;
    std::set<std::string> seen;
    for (const auto& one_offered : offered) {
        const mcp::Tool& tool = one_offered.tool;
        const std::string& problem = one_offered.problem;
        ToolServers::Shown shown{tool, {}, State::New, problem, one_offered.fingerprint};
        const auto allowed = std::find_if(server.allowed.begin(), server.allowed.end(), [&](const mcp::Tool& one) { return one.name == tool.name; });
        if (!problem.empty()) {
            shown.state = State::Unusable;
        } else if (allowed != server.allowed.end()) {
            shown.state = *allowed == tool ? State::Allowed : State::Changed;
            if (shown.state == State::Changed) shown.allowed = *allowed;
        }
        seen.insert(tool.name);
        tools.push_back(std::move(shown));
    }
    for (const auto& tool : server.allowed) {
        if (seen.count(tool.name) == 0) tools.push_back({tool, {}, known ? State::Missing : State::Allowed, {}, fingerprint(tool)});
    }
    return tools;
}

}  // namespace

// =============================================================================
// Settings
// =============================================================================

ToolServers::ToolServers(std::filesystem::path path, encryption::SecretBox& secrets) : path_(std::move(path)), secrets_(secrets) {
    std::error_code error;
    if (!std::filesystem::exists(path_, error) && !error) return;
    try {
        std::ifstream input(path_, std::ios::binary);
        for (auto& server : tool_servers_file::read({std::istreambuf_iterator<char>(input), {}}, secrets_)) {
            if (!server.unreadable_key.empty()) {
                LogLine(std::cerr) << "[Tools] The API key of '" << server.name << "' could not be decrypted" << std::endl;
            }
            Slot slot;
            slot.server = std::move(server);
            slot.revision = next_revision_++;
            slots_.push_back(std::move(slot));
        }
    } catch (const std::exception&) {
        slots_.clear();
        problem_ = saved_file::problem(path_, tool_servers_file::kVersion);
        LogLine(std::cerr) << "[Tools] " << path_ << " could not be read, so no tools are used. " << problem_ << std::endl;
    }
}

ToolServers::Slot* ToolServers::find_slot(uint64_t revision) {
    const auto found = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& slot) { return slot.revision == revision; });
    return found == slots_.end() ? nullptr : &*found;
}

bool ToolServers::write(std::vector<Slot> slots, std::string& error) {
    if (!problem_.empty()) {
        error = problem_;
        return false;
    }
    std::vector<ToolServer> servers;
    for (const auto& slot : slots) servers.push_back(slot.server);
    const auto content = tool_servers_file::write(servers, secrets_, error);
    if (!content) return false;
    if (!security::write_private_file(path_, *content)) {
        error = "The tool servers could not be saved";
        return false;
    }
    slots_ = std::move(slots);
    return true;
}

bool ToolServers::save(ToolServer server, const std::optional<std::string>& api_key, const std::string& previous_name,
                       std::string& error) {
    const auto url = parse_server_url(server.url, error);
    if (!url) return false;
#ifndef SNAPLLM_HAS_HTTPS
    if (url->https) {
        error = "This build of SnapLLM cannot use https:// addresses. It has to be built with -DSNAPLLM_HTTPS=ON, "
                "like the downloads and the Docker images.";
        return false;
    }
#endif
    // Unlike for models, the path is used exactly as entered
    server.url = url->origin() + (server.url.find('/', server.url.find("://") + 3) == std::string::npos
                                      ? "/" : server.url.substr(server.url.find('/', server.url.find("://") + 3)));
    server.api_key = api_key.value_or("");
    error = tool_servers_file::check(server);
    if (!error.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    auto slots = slots_;
    const auto find = [&](const std::string& name) {
        return std::find_if(slots.begin(), slots.end(), [&](const Slot& slot) { return slot.server.name == name; });
    };
    const std::string& old_name = previous_name.empty() ? server.name : previous_name;
    auto target = find(old_name);
    if (target == slots.end() && !previous_name.empty()) {
        error = "There is no tool server called '" + previous_name + "'";
        return false;
    }
    if (server.name != old_name && find(server.name) != slots.end()) {
        error = "Another tool server already has this name";
        return false;
    }
    if (target == slots.end()) {
        if (slots.size() >= tool_servers_file::kMaxServers) {
            error = "There can be at most " + std::to_string(tool_servers_file::kMaxServers) + " tool servers";
            return false;
        }
        target = slots.insert(slots.end(), Slot{});
    } else {
        const bool moved = target->server.url != server.url;
        if (!api_key && target->server.has_api_key()) {
            if (moved) {
                error = "Enter the API key again, because the address has changed";
                return false;
            }
            server.api_key = target->server.api_key;
            server.unreadable_key = target->server.unreadable_key;
        }
        if (!moved) server.allowed = target->server.allowed;  // Another address can have other tools with the same names
    }
    Slot changed;
    changed.server = std::move(server);
    changed.revision = next_revision_++;
    *target = std::move(changed);
    return write(std::move(slots), error);
}

bool ToolServers::remove(const std::string& name, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    auto slots = slots_;
    const auto found = std::find_if(slots.begin(), slots.end(), [&](const Slot& slot) { return slot.server.name == name; });
    if (found == slots.end()) return false;
    slots.erase(found);
    return write(std::move(slots), error);
}

bool ToolServers::choose(const std::string& name, const std::map<std::string, std::string>& allow,
                         const std::vector<std::string>& forbid, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    auto slots = slots_;
    const auto slot = std::find_if(slots.begin(), slots.end(), [&](const Slot& one) { return one.server.name == name; });
    if (slot == slots.end()) return false;
    auto& allowed = slot->server.allowed;
    const auto drop = [&](const std::string& tool) {
        allowed.erase(std::remove_if(allowed.begin(), allowed.end(), [&](const mcp::Tool& one) { return one.name == tool; }), allowed.end());
    };
    for (const auto& tool : forbid) drop(tool);
    for (const auto& choice : allow) {
        const std::string& tool = choice.first;
        const auto offered = std::find_if(slot->offered.begin(), slot->offered.end(),
                                          [&](const mcp::OfferedTool& one) { return one.tool.name == tool && one.problem.empty(); });
        if (offered == slot->offered.end()) {
            error = "The server has no tool '" + shortened(tool) + "' that can be used";
            return false;
        }
        if (offered->fingerprint != choice.second) {
            error = "The tool '" + tool + "' has changed since you looked at it. Look at it again";
            return false;
        }
        drop(tool);
        allowed.push_back(offered->tool);
    }
    error = tool_servers_file::check(slot->server);
    if (!error.empty()) return false;
    return write(std::move(slots), error);
}

std::vector<ToolServers::Entry> ToolServers::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Entry> entries;
    for (const auto& slot : slots_) {
        entries.push_back({slot.server, slot.state, slot.error, compared(slot.server, slot.offered, slot.checked != Clock::time_point{})});
    }
    return entries;
}

ToolServer ToolServers::connection(const Slot& slot) {
    ToolServer server;
    server.name = slot.server.name;
    server.url = slot.server.url;
    server.api_key = slot.server.api_key;
    server.unreadable_key = slot.server.unreadable_key;
    server.enabled = slot.server.enabled;
    server.internet = slot.server.internet;
    return server;
}

bool ToolServers::in_use(const Slot& slot, const mcp::Tool& allowed) {
    if (slot.checked == Clock::time_point{}) return true;  // Checked before the first call
    const auto offered = std::find_if(slot.offered.begin(), slot.offered.end(), [&](const mcp::OfferedTool& one) { return one.tool.name == allowed.name; });
    return offered != slot.offered.end() && offered->problem.empty() && offered->tool == allowed;
}

ToolServers::Usable ToolServers::usable_tool(const Slot& slot, const mcp::Tool& allowed) {
    return {mcp::shown_name(slot.server.name, allowed.name), slot.server.name, slot.server.url, slot.server.internet, allowed};
}

std::vector<ToolServers::Usable> ToolServers::usable() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Usable> tools;
    for (const auto& slot : slots_) {
        if (!slot.server.enabled) continue;
        for (const auto& tool : slot.server.allowed) if (in_use(slot, tool)) tools.push_back(usable_tool(slot, tool));
    }
    return tools;
}

std::optional<ToolServers::Usable> ToolServers::find(const std::string& shown_name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& slot : slots_) {
        if (!slot.server.enabled || shown_name.rfind(slot.server.name + "__", 0) != 0) continue;
        for (const auto& tool : slot.server.allowed) {
            if (mcp::shown_name(slot.server.name, tool.name) == shown_name && in_use(slot, tool)) return usable_tool(slot, tool);
        }
    }
    return std::nullopt;
}

// =============================================================================
// Talking to the servers
// =============================================================================

OutgoingPosts::Reply ToolServers::post(const ToolServer& server, const json& message, const std::string& version,
                                       const std::string& session, Clock::time_point end, std::optional<json>& reply) {
    auto headers = mcp::headers(message, version, session);
    if (!server.api_key.empty()) headers.emplace_back("Authorization", "Bearer " + server.api_key);
    const bool question = message.contains("id");
    mcp::ReplyReader reader(question ? message["id"].get<int>() : 0);
    OutgoingPosts::Options options;
    options.keep_bytes = question ? kMaxReplyBytes : 0;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now());
    if (left.count() <= 0) {
        reply.reset();
        OutgoingPosts::Reply late;
        late.problem = "The server did not answer in time";
        return late;
    }
    const bool is_call = message.value("method", "") == "tools/call";
    options.longest = is_call ? left : std::min<std::chrono::milliseconds>(left, kLongestAnswer);
    options.internet = server.internet;
    options.enough = [&](const std::string& body) { return reader.read(body); };
    auto answer = posts_.post(server.url, headers, message.dump(-1, ' ', false, json::error_handler_t::replace), options);
    if (question && answer.status != 0) reader.read(answer.body, true);
    reply = reader.reply();
    return answer;
}

bool ToolServers::prepare(const ToolServer& server, uint64_t revision, const std::string& owner, std::string& version,
                          std::string& session, Clock::time_point end, Answer& answer) {
    const auto refused = [&](const OutgoingPosts::Reply& reply) {
        if (reply.status == 0) answer.error = reply.problem;
        else if (reply.status == 401 || reply.status == 403) answer.error = server.has_api_key() ? "The server refused the API key" : "The server needs an API key";
        else return false;
        return true;
    };
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const Slot* slot = find_slot(revision);
        if (!slot) {
            answer.error = "The tool server was just changed. Try again";
            return false;
        }
        version = slot->version;
        const auto known = slot->sessions.find(owner);
        if (known != slot->sessions.end() && Clock::now() - known->second.used < kSessionAge) {
            session = known->second.id;
            version = known->second.version;  // Another one may have been found out since then
            return true;
        }
    }
    std::optional<json> reply;
    if (version.empty()) {
        const auto sent = post(server, mcp::request(1, "server/discover", json::object(), mcp::kNewVersion), mcp::kNewVersion, "", end, reply);
        if (refused(sent)) return false;
        const json versions = !reply ? json() : reply->contains("result") && (*reply)["result"].is_object()
            ? (*reply)["result"].value("supportedVersions", json()) : json();
        if (versions.is_array() && std::find(versions.begin(), versions.end(), json(mcp::kNewVersion)) != versions.end()) version = mcp::kNewVersion;
    }
    if (version != mcp::kNewVersion) {
        const auto sent = post(server, mcp::request(1, "initialize", json::object(), ""), "", "", end, reply);
        if (refused(sent)) return false;
        const json result = reply && reply->contains("result") ? (*reply)["result"] : json();
        const json offered = result.is_object() ? result.value("protocolVersion", json()) : json();
        if (!offered.is_string()) {
            answer.error = "This is not an MCP server that SnapLLM understands (HTTP status " + std::to_string(sent.status) + ")";
            return false;
        }
        version = offered.get<std::string>();
        if (!mcp::is_old_version(version)) {
            answer.error = "The server speaks version '" + shortened(version) + "' of MCP, which SnapLLM does not know";
            return false;
        }
        session = sent.session;
        if (session.size() > 1024 || !std::all_of(session.begin(), session.end(), [](char c) { return c > 0x20 && c < 0x7f; })) {
            answer.error = "The server sent a session that is not valid";
            return false;
        }
        std::optional<json> none;
        const auto greeted = post(server, mcp::request(0, "notifications/initialized", json::object(), version), version, session, end, none);
        if (refused(greeted)) return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (Slot* slot = find_slot(revision)) {
        slot->version = version;
        if (version != mcp::kNewVersion) {
            if (slot->sessions.size() >= kMaxSessions && slot->sessions.count(owner) == 0) {
                slot->sessions.erase(std::min_element(slot->sessions.begin(), slot->sessions.end(),
                                                      [](const auto& a, const auto& b) { return a.second.used < b.second.used; }));
            }
            slot->sessions[owner] = {session, version, Clock::now()};
        }
    }
    return true;
}

ToolServers::Answer ToolServers::ask(const ToolServer& server, uint64_t revision, const std::string& owner,
                                     const std::string& method, const json& params, Clock::time_point end) {
    Answer answer;
    if (!server.unreadable_key.empty()) {
        answer.error = "The saved API key cannot be decrypted. Enter it again";
        return answer;
    }
    for (int attempt = 0;; ++attempt) {
        std::string version;
        std::string session;
        if (!prepare(server, revision, owner, version, session, end, answer)) return answer;
        std::optional<json> reply;
        const auto sent = post(server, mcp::request(2, method, params, version), version, session, end, reply);
        // The session is over, or the server was updated. Neither did anything yet. Tools can have
        // errors that look similar, and then the call must not be sent again
        const bool forgotten = !session.empty() && sent.status == 404 && !reply;
        if ((forgotten || (sent.status == 400 && refuses_version(reply))) && attempt == 0) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (Slot* slot = find_slot(revision)) {
                slot->sessions.erase(owner);
                if (!forgotten) slot->version.clear();
            }
            continue;
        }
        if (reply && reply->contains("result")) {
            answer.result = std::move((*reply)["result"]);
            std::lock_guard<std::mutex> lock(mutex_);
            if (Slot* slot = find_slot(revision)) {
                const auto known = slot->sessions.find(owner);
                if (known != slot->sessions.end()) known->second.used = Clock::now();
            }
            return answer;
        }
        const json error = reply ? (*reply)["error"] : json();
        if (error.is_object() && error.contains("message") && error["message"].is_string()) {
            answer.error = shortened(security::without_secret(error["message"].get<std::string>(), server.api_key));
            answer.from_tool = true;
        } else if (sent.status == 0) {
            answer.error = sent.problem;
        } else if (sent.status == 401 || sent.status == 403) {
            answer.error = "The server refused the API key";
        } else if (sent.body.size() >= kMaxReplyBytes) {
            answer.error = "The answer is longer than 4 MB";
        } else if (sent.status == 200 && !sent.complete) {
            answer.error = "The server did not finish its answer in time";
            answer.status = 504;
        } else {
            answer.error = "The server answered with HTTP status " + std::to_string(sent.status);
        }
        return answer;
    }
}

void ToolServers::refresh(const ToolServer& server, uint64_t revision) {
    const auto end = Clock::now() + kLongestRefresh;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        Slot* slot = find_slot(revision);
        if (!slot) return;
        if (slot->refreshing) {         // Its result is as good as that of another one
            refreshed_.wait_until(lock, end, [&] {
                const Slot* now = find_slot(revision);
                return !now || !now->refreshing;
            });
            return;
        }
        slot->refreshing = true;
    }
    struct Finished {                   // Also if something throws
        ToolServers& owner;
        uint64_t revision;
        ~Finished() {
            std::lock_guard<std::mutex> lock(owner.mutex_);
            if (Slot* slot = owner.find_slot(revision)) slot->refreshing = false;
            owner.refreshed_.notify_all();
        }
    } finished{*this, revision};

    std::vector<mcp::OfferedTool> offered;
    json params = json::object();
    std::string error;
    for (int page = 0; page < kMaxPages; ++page) {
        const Answer answer = ask(server, revision, "", "tools/list", params, end);
        error = answer.error;
        if (error.empty() && !mcp::read_tools(answer.result, server.name, offered)) error = "The server sent no list of tools";
        if (!error.empty() || !answer.result.contains("nextCursor") || !answer.result["nextCursor"].is_string()) break;
        params["cursor"] = answer.result["nextCursor"];  // An empty text is a valid one
    }
    for (auto& one : offered) one.fingerprint = fingerprint(one.tool);
    std::lock_guard<std::mutex> lock(mutex_);
    Slot* slot = find_slot(revision);
    if (!slot) return;
    slot->state = error.empty() ? State::Online : State::Offline;
    slot->error = error;
    if (!error.empty()) return;
    slot->offered = std::move(offered);
    slot->checked = Clock::now();
}

bool ToolServers::check(const std::string& name) {
    ToolServer server;
    uint64_t revision = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& slot) { return slot.server.name == name; });
        if (found == slots_.end()) return false;
        if (!found->server.enabled) return true;
        server = connection(*found);
        revision = found->revision;
        found->version.clear();         // It may have been updated
        found->sessions.erase("");
    }
    refresh(server, revision);
    return true;
}

ToolServers::Outcome ToolServers::call(const Usable& tool, const json& arguments, const std::string& owner,
                                       const std::function<bool()>& wanted) {
    ToolServer server;
    uint64_t revision = 0;
    std::string offline;
    const auto look = [&](bool& old) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = std::find_if(slots_.begin(), slots_.end(), [&](const Slot& slot) { return slot.server.name == tool.server; });
        if (found == slots_.end()) return false;
        server = connection(*found);
        revision = found->revision;
        old = found->checked == Clock::time_point{} || Clock::now() - found->checked > kListAge;
        offline = found->error;
        return true;
    };
    Outcome outcome;
    bool old = false;
    if (look(old) && old) {
        refresh(server, revision);
        look(old);
    }
    if (old) {  // Without the list nobody knows whether the tool is still the one that was allowed
        outcome.error = "The tool server '" + tool.server + "' cannot be used: " +
                        (offline.empty() ? "it did not send its tools" : offline);
        return outcome;
    }
    const auto now = find(tool.name);
    if (!now || !(now->tool == tool.tool)) {
        outcome.error = "The tool '" + tool.name + "' has changed. An admin has to look at it and allow it again";
        outcome.status = 409;
        return outcome;
    }
    if (!wanted()) {                    // Asking for the tools can take a while
        outcome.error = "The client has gone";
        outcome.status = 499;
        return outcome;
    }
    Answer answer = ask(server, revision, owner, "tools/call", {{"name", tool.tool.name}, {"arguments", arguments}}, Clock::now() + kLongestCall);
    if (answer.error.empty()) {
        outcome.result = mcp::clean_result(answer.result);
    } else if (answer.from_tool) {
        outcome.result = mcp::failed_result(answer.error);
    } else {
        outcome.error = "The tool server '" + tool.server + "' cannot be used: " + answer.error;
        outcome.status = answer.status;
    }
    return outcome;
}

}  // namespace snapllm
