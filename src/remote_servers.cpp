#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/remote_servers.h"
#include "snapllm/chat_pictures.h"

#include "snapllm/traces.h"
#include "snapllm/json_input.h"
#include "snapllm/log_line.h"

#include "snapllm/embedding_request.h"
#include "snapllm/ranking_request.h"
#include "snapllm/remote_address.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"
#include "trusted_certificates.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>

namespace snapllm {
namespace {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr size_t kMaxModelNameBytes = 300;
constexpr size_t kMaxModelsPerServer = 1000;
constexpr size_t kMaxListBytes = 4 * 1024 * 1024;
constexpr size_t kMaxErrorBytes = 64 * 1024;
constexpr size_t kMaxLineBytes = 4 * 1024 * 1024;
constexpr size_t kMaxReplyBytes = 64 * 1024 * 1024;
constexpr uint64_t kMaxPlausibleTokens = 100'000'000;
constexpr int kConnectSeconds = 5;
constexpr auto kCheckEvery = std::chrono::seconds(30);
constexpr auto kLongestCheck = std::chrono::seconds(15);
constexpr auto kLongestChat = std::chrono::hours(6);
constexpr int64_t kCheckProviderSeconds = 600;
constexpr int64_t kCheckOfflineProviderSeconds = 120;
constexpr int kFailuresBeforePause = 3;
constexpr int kPauseSeconds = 30;           // Doubles each time
constexpr int kMaxPauseSeconds = 300;
constexpr int kBusySeconds = 5;             // If the server does not say how long
constexpr int kMaxBusySeconds = 60;

std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

double elapsed_ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

bool is_printable(const std::string& text) {
    return std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

/// The other server is not trusted, so the type of every field is checked.
const json* find(const json& object, const char* field) {
    if (!object.is_object()) return nullptr;
    const auto it = object.find(field);
    return it == object.end() || it->is_null() ? nullptr : &*it;
}

std::string find_text(const json& object, const char* field) {
    const json* value = find(object, field);
    return value && value->is_string() ? value->get<std::string>() : std::string();
}

std::optional<size_t> find_count(const json& object, const char* field) {
    const json* value = find(object, field);
    if (!value || !value->is_number_unsigned() || value->get<uint64_t>() > kMaxPlausibleTokens) {
        return std::nullopt;
    }
    return static_cast<size_t>(value->get<uint64_t>());
}

void nobody_waits(ChatStats& stats) {
    stats.client_left = true;
    stats.error = "The client has gone";
    stats.error_status = 499;
}

/// The explanation in an error reply, short enough to show. Some servers repeat what they got, `secret` included.
std::string error_text(const std::string& body, const std::string& secret) {
    const json reply = parse_json_input(body);
    std::string text;
    if (const json* error = find(reply, "error")) {
        text = error->is_string() ? error->get<std::string>() : find_text(*error, "message");
    }
    if (text.empty()) text = find_text(reply, "message");
    for (char& c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    }
    text = security::without_secret(std::move(text), secret);
    constexpr size_t kShown = 300;
    if (text.size() > kShown) {
        size_t end = kShown;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        text = text.substr(0, end) + "...";
    }
    return text;
}

int read_seconds_header(const std::string& text) {
    const bool digits = !text.empty() && text.size() <= 6 &&
        std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
    return digits ? std::stoi(text) : 0;  // It can also be a date, which model servers do not use
}

int64_t unix_time() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

/// Providers differ in the fields that they accept, and some refuse unknown ones.
struct ProviderRules {
    const char* host;
    const char* token_limit;
    bool asks_for_usage;        ///< Knows stream_options
};
constexpr ProviderRules kProviderRules[] = {
    {"api.openai.com", "max_completion_tokens", true},  // Refuses max_tokens for reasoning models
    {"api.groq.com", "max_completion_tokens", true},
    {"api.anthropic.com", "max_completion_tokens", true},
    {"api.mistral.ai", "max_tokens", false},
};
ProviderRules rules_of(const std::string& address) {
    std::string error;
    const auto url = parse_server_url(address, error);
    for (const auto& rules : kProviderRules) {
        if (url && url->host == rules.host) return rules;
    }
    return {"", "max_tokens", true};
}

/// A price per token, written as text, as OpenRouter does it. Returned per million.
double read_price(const json& model, const char* field) {
    const json* prices = find(model, "pricing");
    if (!prices) return 0.0;
    try {
        const double price = std::stod(find_text(*prices, field)) * 1e6;
        return price >= 0.0 && price <= servers_file::kMaxPrice ? std::round(price * 1e6) / 1e6 : 0.0;
    } catch (const std::exception&) {
        return 0.0;
    }
}

/// Turns the event stream of a chat into text, with reasoning in <think> tags as
/// models on this computer write it.
class ChatStream {
public:
    using Emit = std::function<bool(const std::string&)>;
    /// `plain` for the text of /v1/completions, which has no reasoning.
    ChatStream(ChatStats& stats, bool plain, std::string secret, Emit emit)
        : stats_(stats), plain_(plain), secret_(std::move(secret)), emit_(std::move(emit)) {}

    /// Returns false once nothing more is wanted.
    bool push(const char* data, size_t length) {
        received_ += length;
        if (received_ > kMaxReplyBytes) return fail("sent too much data");
        size_t from = line_.size();      // What was there has no end of a line
        line_.append(data, length);
        size_t start = 0;
        for (size_t end; (end = line_.find('\n', std::max(start, from))) != std::string::npos; start = end + 1) {
            if (!read_line(line_.substr(start, end - start))) return false;
        }
        line_.erase(0, start);
        return line_.size() <= kMaxLineBytes || fail("sent too much data");
    }

    /// Call when the connection has ended.
    void finish() {
        if (!stopped_ && error_.empty() && !line_.empty()) read_line(line_);
        if (!stopped_ && error_.empty() && !ended_) {
            error_ = events_ > 0 ? "stopped in the middle of the reply" : "sent something that is not a chat reply";
        }
        if (!stopped_ && error_.empty()) close_reasoning();
    }

    void stop() { stopped_ = true; }                    ///< Nobody waits for more
    bool stopped() const { return stopped_; }           ///< The caller has enough
    const std::string& error() const { return error_; }
    size_t pieces() const { return pieces_; }
    size_t events() const { return events_; }
    bool has_usage() const { return has_usage_; }

private:
    bool fail(const std::string& error) {
        error_ = error;
        return false;
    }

    bool read_line(std::string line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 5, "data:") != 0) return true;
        line.erase(0, line.size() > 5 && line[5] == ' ' ? 6 : 5);
        if (line == "[DONE]") {
            ended_ = true;
            return true;
        }
        const json event = parse_json_input(line);
        if (event.is_discarded()) return fail("sent something that is not a chat reply");
        if (find(event, "error")) {
            const std::string text = error_text(line, secret_);
            return fail(text.empty() ? "reported an error" : "reported: " + text);
        }
        ++events_;
        if (const json* usage = find(event, "usage")) read_usage(*usage);
        const json* choices = find(event, "choices");
        if (!choices || !choices->is_array() || choices->empty()) return true;
        const json& choice = choices->front();
        const json* delta = find(choice, "delta");
        if (plain_) {
            // Together AI sends the same text in both places, for chats too
            std::string text = find_text(choice, "text");
            if (text.empty() && delta) text = find_text(*delta, "content");
            if (!text.empty() && !emit(text)) return false;
        } else if (delta) {
            std::string reasoning = find_text(*delta, "reasoning_content");
            if (reasoning.empty()) reasoning = find_text(*delta, "reasoning");
            if (!reasoning.empty()) {
                if (!std::exchange(reasoning_open_, true)) reasoning = "<think>\n" + reasoning;
                if (!emit(reasoning)) return false;
            }
            const std::string content = find_text(*delta, "content");
            if (!content.empty() && (!close_reasoning() || !emit(content))) return false;
        }
        const std::string finish = find_text(choice, "finish_reason");
        if (!finish.empty()) {
            ended_ = true;
            stats_.hit_length_limit = finish == "length";
            stats_.withheld = finish != "length" && finish != "stop" && finish != "tool_calls";
        }
        return true;
    }

    void read_usage(const json& usage) {
        const auto prompt = find_count(usage, "prompt_tokens");
        const auto written = find_count(usage, "completion_tokens");
        if (!prompt || !written) return;
        has_usage_ = true;
        stats_.prompt_tokens = *prompt;
        stats_.generated_tokens = *written;
        std::optional<size_t> reused = find_count(usage, "context_tokens");  // SnapLLM
        if (const json* details = find(usage, "prompt_tokens_details")) {
            if (const auto cached = find_count(*details, "cached_tokens")) reused = cached;
        }
        stats_.reused_tokens = std::min(reused.value_or(0), *prompt);
    }

    bool close_reasoning() {
        return !std::exchange(reasoning_open_, false) || emit("\n</think>\n\n");
    }

    bool emit(const std::string& text) {
        ++pieces_;
        stopped_ = !emit_(text);
        return !stopped_;
    }

    ChatStats& stats_;
    const bool plain_;
    const std::string secret_;
    Emit emit_;
    std::string line_;
    std::string error_;
    size_t received_ = 0;
    size_t events_ = 0;
    size_t pieces_ = 0;
    bool reasoning_open_ = false;
    bool has_usage_ = false;
    bool ended_ = false;
    bool stopped_ = false;
};

}  // namespace

struct RemoteServers::Reply {
    int status = 0;             ///< 0 if there was no answer
    bool complete = false;      ///< The whole body arrived
    std::string error_body;
    std::string problem;        ///< Why there was no answer
    int retry_after = 0;        ///< Seconds, 0 if not given
    std::string content_type;
    std::string secret;         ///< What the error must not show
};

struct RemoteServers::Open {
    httplib::Client& client;
    const std::function<bool()>& wanted;
    const Clock::time_point end;
    bool ended = false;         ///< Took too long, or nobody waits for it
};

/// Sends a request and passes the body of a successful answer to `receive`.
RemoteServers::Reply RemoteServers::send(
    const RemoteServer& server, const std::string& method, const std::string& path, const std::string& body,
    const std::string& via, bool cloud_allowed, bool local_only, const Patience& patience,
    const std::function<bool(const char*, size_t)>& receive, const char* cache_wish, const std::string& content_type) const {
    Reply reply;
    reply.secret = server.api_key;
    if (!server.unreadable_key.empty()) {
        reply.problem = "The saved API key cannot be decrypted. Enter it again.";
        return reply;
    }
    if (server.cloud && !cloud_allowed) {
        reply.problem = "Cloud providers are switched off in Settings";
        return reply;
    }
    if (server.cloud && local_only) {
        reply.problem = "This request may not leave the network";
        return reply;
    }
    const auto url = parse_server_url(server.url, reply.problem);
    if (!url) return reply;
    if (url->https && !RemoteServers::https_supported()) {
        reply.problem = "This build of SnapLLM cannot use https:// addresses";
        return reply;
    }
    const auto address = resolve_soon(*url, server.cloud, [&] {
        if (patience.wanted && !patience.wanted()) return true;
        std::lock_guard<std::mutex> lock(connections_mutex_);
        return closing_;
    }, reply.problem);
    if (!address) return reply;

    httplib::Client client(url->origin());
    if (!client.is_valid()) {
        reply.problem = "The connection could not be set up";
        return reply;
    }
    trust_like_this_computer(client);
    client.set_direct_hostname_addr_map({{url->host, *address}});
    client.set_follow_location(false);  // It could lead to an address that is not allowed
    client.set_connection_timeout(kConnectSeconds);
    client.set_write_timeout(30);
    client.set_read_timeout(patience.silent_seconds);

    httplib::Request request;
    request.method = method;
    request.path = url->path + path;
    request.headers = {{"Accept", "application/json, text/event-stream, audio/*"},
                       {"User-Agent", "SnapLLM"}};
    if (!server.cloud) request.set_header(RemoteServers::kViaHeader, via);
    if (const auto parent = traces::outgoing_parent(); !server.cloud && !parent.empty()) request.set_header("traceparent", parent);
    if (!server.cloud && *cache_wish) request.set_header("Cache-Control", cache_wish);  // It may be another SnapLLM
    if (local_only) request.set_header(RemoteServers::kLocalOnlyHeader, "1");
    if (url->host == "api.anthropic.com" && method == "GET") {  // Its list needs its own headers
        request.set_header("x-api-key", server.api_key);
        request.set_header("anthropic-version", "2023-06-01");
    }
    if (!server.api_key.empty()) request.set_header("Authorization", "Bearer " + server.api_key);
    if (!body.empty()) {
        request.body = body;
        request.set_header("Content-Type", content_type);
    }
    request.response_handler = [&](const httplib::Response& response) {
        reply.status = response.status;
        reply.content_type = response.get_header_value("Content-Type");
        reply.retry_after = read_seconds_header(response.get_header_value("Retry-After"));
        return true;
    };
    request.content_receiver = [&](const char* data, size_t length, size_t, size_t) {
        if (reply.status == 200) return receive(data, length);
        reply.error_body.append(data, std::min(length, kMaxErrorBytes - reply.error_body.size()));
        return reply.error_body.size() < kMaxErrorBytes;
    };
    Open open{client, patience.wanted, Clock::now() + patience.longest};
    struct Registered {
        const RemoteServers& servers;
        Open* open;
        Registered(const RemoteServers& all, Open* one) : servers(all), open(one) {
            std::lock_guard<std::mutex> lock(servers.connections_mutex_);
            servers.connections_.insert(open);
            servers.watch_.notify_all();
        }
        ~Registered() {
            std::lock_guard<std::mutex> lock(servers.connections_mutex_);
            servers.connections_.erase(open);
        }
    };
    std::optional<Registered> registered(std::in_place, *this, &open);
    const auto result = client.send(request);
    registered.reset();
    reply.complete = static_cast<bool>(result);
    if (reply.status == 0) {
        if (open.ended) {
            reply.problem = "It did not answer in time";
            return reply;
        }
        switch (result.error()) {
            case httplib::Error::ConnectionTimeout:
            case httplib::Error::Connection:
                reply.problem = "No connection. Is it running, and is the address right?";
                break;
            case httplib::Error::Read:
                reply.problem = "It did not answer in time";
                break;
            case httplib::Error::SSLConnection:
            case httplib::Error::SSLLoadingCerts:
            case httplib::Error::SSLServerVerification:
            case httplib::Error::SSLServerHostnameVerification:
                reply.problem = "Its https certificate is not trusted";
                break;
            default:
                reply.problem = "The connection failed: " + httplib::to_string(result.error());
        }
    }
    return reply;
}

void RemoteServers::cancel() {
    std::lock_guard<std::mutex> lock(connections_mutex_);
    for (auto* open : connections_) open->client.stop();
}

void RemoteServers::watch() {
    constexpr std::chrono::milliseconds kLook{500};
    std::unique_lock<std::mutex> lock(connections_mutex_);
    while (watching_) {
        if (connections_.empty()) {
            watch_.wait(lock);
            continue;
        }
        watch_.wait_for(lock, kLook);
        for (auto* open : connections_) {
            // Again each time, because a request that only just begins does not notice it
            open->ended = open->ended || closing_ || Clock::now() >= open->end || (open->wanted && !open->wanted());
            if (open->ended) open->client.stop();
        }
    }
}

bool RemoteServers::https_supported() {
#ifdef CPPHTTPLIB_SSL_ENABLED
    return true;
#else
    return false;
#endif
}

// =============================================================================
// Settings
// =============================================================================

RemoteServers::RemoteServers(std::filesystem::path path, encryption::SecretBox& secrets,
                             std::string instance_id, int timeout_seconds)
    : path_(std::move(path)), secrets_(secrets), instance_id_(std::move(instance_id)),
      timeout_seconds_(timeout_seconds) {
    std::error_code error;
    if (std::filesystem::exists(path_, error) || error) {
        try {
            std::ifstream input(path_, std::ios::binary);
            auto content = servers_file::read({std::istreambuf_iterator<char>(input), {}}, secrets_);
            input.close();  // Windows cannot replace an open file, which `write` does below
            for (auto& server : content.servers) {
                if (!server.unreadable_key.empty()) {
                    LogLine(std::cerr) << "[Servers] The API key of '" << server.name << "' could not be decrypted"
                              << std::endl;
                }
                Slot slot;
                slot.entry.server = std::move(server);
                slot.revision = next_revision_++;
                slots_.push_back(std::move(slot));
            }
            std::string problem;
            if (content.plain_keys && !write(slots_, problem)) {
                LogLine(std::cerr) << "[Servers] The API keys in " << path_ << " are still not encrypted: "
                          << problem << std::endl;
            }
        } catch (const std::exception&) {
            slots_.clear();
            problem_ = saved_file::problem(path_, servers_file::kVersion);
            LogLine(std::cerr) << "[Servers] " << path_ << " could not be read, so other servers are not used. "
                      << problem_ << std::endl;
        }
    }
    watcher_ = std::thread([this] { watch(); });
    monitor_ = std::thread([this] { monitor(); });
}

RemoteServers::~RemoteServers() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    {
        std::lock_guard<std::mutex> lock(connections_mutex_);
        closing_ = true;
    }
    watch_.notify_all();
    monitor_.join();
    {
        std::lock_guard<std::mutex> lock(connections_mutex_);
        watching_ = false;
    }
    watch_.notify_all();
    watcher_.join();
}

bool RemoteServers::write(std::vector<Slot> slots, std::string& error) {
    if (!problem_.empty()) {
        error = problem_;
        return false;
    }
    std::vector<RemoteServer> servers;
    for (const auto& slot : slots) servers.push_back(slot.entry.server);
    const auto content = servers_file::write(servers, secrets_, error);
    if (!content) return false;
    if (!security::write_private_file(path_, *content)) {
        error = "The servers could not be saved";
        return false;
    }
    slots_ = std::move(slots);
    return true;
}

bool RemoteServers::save(RemoteServer server, const std::optional<std::string>& api_key,
                         const std::string& previous_name, std::string& error) {
    const auto url = parse_server_url(server.url, error);
    if (!url) return false;
    if (url->https && !https_supported()) {
        error = "This build of SnapLLM cannot use https:// addresses. It has to be built with "
                "-DSNAPLLM_HTTPS=ON, like the downloads and the Docker images.";
        return false;
    }
    server.url = url->text();
    server.api_key = api_key.value_or("");
    error = servers_file::check(server);
    if (!error.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    auto slots = slots_;
    const auto find_slot = [&](const std::string& name) {
        return std::find_if(slots.begin(), slots.end(),
                            [&](const Slot& slot) { return slot.entry.server.name == name; });
    };
    const std::string& old_name = previous_name.empty() ? server.name : previous_name;
    auto target = find_slot(old_name);
    if (target == slots.end() && !previous_name.empty()) {
        error = "There is no server called '" + previous_name + "'";
        return false;
    }
    if (server.name != old_name && find_slot(server.name) != slots.end()) {
        error = "Another server already has this name";
        return false;
    }
    if (target == slots.end()) {
        if (slots.size() >= kMaxServers) {
            error = "There can be at most " + std::to_string(kMaxServers) + " servers";
            return false;
        }
        target = slots.insert(slots.end(), Slot{});
    } else if (!api_key && target->entry.server.has_api_key()) {
        // Otherwise the key could be sent to a stranger by changing the address
        if (target->entry.server.url != server.url) {
            error = "Enter the API key again, because the address has changed";
            return false;
        }
        server.api_key = target->entry.server.api_key;
        server.unreadable_key = target->entry.server.unreadable_key;
    }
    Slot changed;
    changed.entry.server = std::move(server);
    changed.revision = next_revision_++;
    *target = std::move(changed);
    return write(std::move(slots), error);
}

bool RemoteServers::remove(const std::string& name, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    auto slots = slots_;
    const auto found = std::find_if(slots.begin(), slots.end(),
                                    [&](const Slot& slot) { return slot.entry.server.name == name; });
    if (found == slots.end()) return false;
    slots.erase(found);
    return write(std::move(slots), error);
}

std::vector<RemoteServers::Entry> RemoteServers::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Entry> entries;
    for (const auto& slot : slots_) entries.push_back(slot.with_pause());
    return entries;
}

std::vector<std::string> RemoteServers::models(bool with_cloud) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> names;
    for (const auto& slot : slots_) {
        if (!slot.entry.server.enabled || slot.entry.status.state != RemoteServerStatus::State::Online) continue;
        if (slot.entry.server.cloud && (!with_cloud || !cloud_allowed_)) continue;
        for (const auto& model : slot.entry.status.models) names.push_back(slot.entry.server.name + "/" + model);
    }
    return names;
}

bool RemoteServers::has(const std::string& model) const {
    const auto names = models();
    return std::find(names.begin(), names.end(), model) != names.end();
}

RemoteServers::Entry RemoteServers::Slot::with_pause() const {
    Entry result = entry;
    const auto left = paused_until - Clock::now();
    if (left > Clock::duration::zero()) {
        result.status.paused_seconds =
            static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(left).count()) + 1;
        result.status.pause_reason = pause_reason;
    }
    return result;
}

std::optional<RemoteServers::Entry> RemoteServers::server_of(const std::string& model) const {
    const size_t slash = model.find('/');
    if (slash == std::string::npos) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& slot : slots_) {
        if (model.compare(0, slash, slot.entry.server.name) != 0) continue;
        Entry entry = slot.with_pause();
        entry.status.models.clear();
        return entry;
    }
    return std::nullopt;
}

// =============================================================================
// Checks
// =============================================================================

RemoteServerStatus RemoteServers::ask(const RemoteServer& server) const {
    RemoteServerStatus status;
    status.state = RemoteServerStatus::State::Offline;
    std::string body;
    const auto start = Clock::now();
    const Reply reply = send(server, "GET", "/v1/models", {}, instance_id_, cloud_allowed_, false, {10, kLongestCheck},
                             [&](const char* data, size_t length) {
                                 body.append(data, length);
                                 return body.size() <= kMaxListBytes;
                             });
    status.latency_ms = elapsed_ms(start);
    status.checked_at = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if (reply.status == 0) {
        status.error = reply.problem;
        return status;
    }
    if (reply.status == 401 || reply.status == 403) {
        status.error = server.api_key.empty() ? "It needs an API key" : "It refused the API key";
        return status;
    }
    if (reply.status == 508) {
        status.error = "This address leads back to this SnapLLM";
        return status;
    }
    const json list = parse_json_input(body);
    const json* models = reply.status == 200 && reply.complete ? find(list, "data") : nullptr;
    if (!models || !models->is_array()) {
        status.error = reply.status == 200 ? "It did not return a list of models"
                                           : "It answered with status " + std::to_string(reply.status);
        return status;
    }
    for (const auto& model : *models) {
        const std::string id = find_text(model, "id");
        if (id.empty() || id.size() > kMaxModelNameBytes || !is_printable(id) ||
            std::find(status.models.begin(), status.models.end(), id) != status.models.end()) continue;
        status.models.push_back(id);
        if (server.cloud) {
            CloudModel offer{id, read_price(model, "prompt"), 0.0, read_price(model, "completion")};
            offer.cached_price = read_price(model, "input_cache_read");
            if (offer.cached_price == 0.0) offer.cached_price = offer.input_price;
            status.offered.push_back(std::move(offer));
        }
        if (status.models.size() >= kMaxModelsPerServer) break;
    }
    if (server.cloud) {
        status.models.clear();
        for (const auto& model : server.cloud_models) status.models.push_back(model.name);
    }
    status.state = RemoteServerStatus::State::Online;
    return status;
}

void RemoteServers::set_status(uint64_t revision, RemoteServerStatus status, bool check_soon) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : slots_) {
        if (slot.revision != revision) continue;
        const bool was_online = slot.entry.status.state == RemoteServerStatus::State::Online;
        const bool online = status.state == RemoteServerStatus::State::Online;
        if (online != was_online) {
            LogLine() << "[Servers] '" << slot.entry.server.name << "' is "
                      << (online ? "online" : "offline: " + status.error) << std::endl;
        }
        slot.entry.status = std::move(status);
        slot.check_soon = check_soon;
        return;
    }
}

bool RemoteServers::check(const std::string& name) {
    std::optional<Slot> slot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& candidate : slots_) {
            if (candidate.entry.server.name == name) slot = candidate;
        }
    }
    if (!slot) return false;
    if (slot->entry.server.enabled) set_status(slot->revision, ask(slot->entry.server));
    return true;
}

void RemoteServers::set_cloud_allowed(bool allowed) {
    if (cloud_allowed_.exchange(allowed) == allowed) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        check_now_ = true;
    }
    wake_.notify_all();
}

void RemoteServers::check_all(bool all) {
    std::vector<Slot> slots;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        slots = slots_;
    }
    // At the same time, so that one slow server does not delay news about the others
    std::vector<std::thread> threads;
    for (const auto& slot : slots) {
        if (!slot.entry.server.enabled) continue;
        const auto& status = slot.entry.status;
        if (slot.entry.server.cloud && status.checked_at > 0 && !slot.check_soon && !all) {
            const bool online = status.state == RemoteServerStatus::State::Online;
            const int64_t age = unix_time() - status.checked_at;
            if (age < (online ? kCheckProviderSeconds : kCheckOfflineProviderSeconds)) continue;
        }
        threads.emplace_back([this, &slot] { set_status(slot.revision, ask(slot.entry.server)); });
    }
    for (auto& thread : threads) thread.join();
}

void RemoteServers::monitor() {
    bool all = true;
    while (true) {
        try {
            check_all(all);
        } catch (const std::exception& e) {
            LogLine(std::cerr) << "[Servers] The check failed: " << e.what() << std::endl;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, kCheckEvery, [this] { return stopping_ || check_now_; });
        if (stopping_) return;
        all = std::exchange(check_now_, false);
    }
}

// =============================================================================
// Pauses
// =============================================================================

void RemoteServers::chat_worked(uint64_t revision) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : slots_) {
        if (slot.revision != revision) continue;
        slot.failures = slot.pauses = 0;
        // A busy server also finishes chats that it had already begun
        if (!slot.overloaded) slot.paused_until = {};
    }
}

void RemoteServers::chat_failed(uint64_t revision, const std::string& reason, int busy_seconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = Clock::now();
    for (auto& slot : slots_) {
        // Chats that began before the pause say nothing new
        if (slot.revision != revision || now < slot.paused_until) continue;
        int seconds = busy_seconds;
        if (busy_seconds == 0) {
            if (++slot.failures < kFailuresBeforePause) continue;
            seconds = std::min(kPauseSeconds << std::min(slot.pauses, 4), kMaxPauseSeconds);
            ++slot.pauses;
        }
        slot.overloaded = busy_seconds > 0;
        slot.paused_until = now + std::chrono::seconds(seconds);
        slot.pause_reason = reason;
        LogLine() << "[Servers] '" << slot.entry.server.name << "' is paused for " << seconds
                  << " s: it " << reason << std::endl;
    }
}

// =============================================================================
// Requests to a model
// =============================================================================

std::string RemoteServers::via(const ChatOptions& options) const {
    return options.via.empty() ? instance_id_ : options.via + "," + instance_id_;
}

std::optional<RemoteServers::Target> RemoteServers::find_target(
    const std::string& model, const ChatOptions& options, ChatStats& stats) const {
    const size_t slash = model.find('/');
    const std::string server_name = model.substr(0, slash);
    std::optional<Target> target;
    if (slash != std::string::npos) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& slot : slots_) {
            if (slot.entry.server.name == server_name && slot.entry.server.enabled) {
                target = Target{slot, model.substr(slash + 1), {}};
            }
        }
    }
    const auto refuse = [&](int status, const std::string& reason) {
        stats.error = "The server '" + server_name + "' " + reason;
        stats.error_status = status;
        return std::nullopt;
    };
    if (!target) return refuse(502, "is not connected");
    const RemoteServer& server = target->slot.entry.server;
    for (const auto& candidate : server.cloud_models) {
        if (candidate.name == target->model) target->priced = candidate;
    }
    if (server.cloud && (!cloud_allowed_ || !options.allow_cloud || !target->priced)) {
        return refuse(403, !cloud_allowed_ ? "is a cloud provider, and those are switched off in Settings"
                           : !options.allow_cloud ? "is a cloud provider, and this request may not leave the network"
                                                  : "has no model '" + target->model + "' that may be used");
    }
    return target;
}

RemoteServers::Failure RemoteServers::failure_of(const Reply& reply) {
    if (reply.status == 0) return {"could not be reached", 502, true, 0, reply.problem};
    const std::string text = error_text(reply.error_body, reply.secret);
    const std::string details = text.empty() ? "" : ": " + text;
    const std::string answered = "answered with status " + std::to_string(reply.status) + details;
    switch (reply.status) {
        case 401: case 403: return {"refused its API key"};
        case 508: return {"leads back to this SnapLLM", 508};
        case 429: case 503:
            return {"is busy" + details, 503, true,
                    std::min(reply.retry_after > 0 ? reply.retry_after : kBusySeconds, kMaxBusySeconds)};
        case 400: case 413: case 422: return {"refused the request" + details, 400};
        default: return {answered, 502, reply.status >= 500};
    }
}

void RemoteServers::fail(const Target& target, const Failure& failure, ChatStats& stats) {
    stats.error = "The server '" + target.slot.entry.server.name + "' " + failure.reason;
    stats.error_status = failure.status;
    if (!failure.offline.empty()) {
        RemoteServerStatus offline;
        offline.state = RemoteServerStatus::State::Offline;
        offline.error = failure.offline;
        offline.checked_at = unix_time();
        set_status(target.slot.revision, std::move(offline), true);  // Until the next check
    }
    if (!failure.passing) return;
    stats.may_retry = true;
    chat_failed(target.slot.revision, failure.reason, failure.busy_seconds);
}

void RemoteServers::chat(const std::string& model, const std::vector<ChatMessageData>& messages,
                         const TokenCallback& callback, const ChatOptions& options, ChatStats& stats) {
    const auto target = find_target(model, options, stats);
    if (!target) return;
    const RemoteServer& server = target->slot.entry.server;

    json body = {{"model", target->model}, {"messages", json::array()}, {"stream", true}};
    if (server.cloud) {
        const ProviderRules rules = rules_of(server.url);
        body[rules.token_limit] = options.max_tokens;
        if (rules.asks_for_usage) body["stream_options"] = {{"include_usage", true}};
    } else {
        body["max_tokens"] = options.max_tokens;
        // With every piece: a reply that is stopped early has no last one
        body["stream_options"] = {{"include_usage", true}, {"continuous_usage_stats", true}};
    }
    size_t prompt_bytes = 0;
    for (const auto& message : messages) {
        prompt_bytes += message.content.size() + message.pictures.size() * 4000;  // About 1000 tokens for a picture
        if (!options.plain) body["messages"].push_back({{"role", message.role}, {"content", openai_content(message)}});
    }
    if (options.plain) {
        body.erase("messages");
        body["prompt"] = messages[0].content;
        if (messages.size() > 1) body["suffix"] = messages[1].content;
        body["max_tokens"] = options.max_tokens;  // Here, all have the old name
        body.erase("max_completion_tokens");
    }
    // Settings the client left out are up to the server, which knows its model best
    for (const auto& [name, value] : options.sampling) {
        if (server.cloud && name != "temperature" && name != "top_p") continue;  // Not known everywhere
        const bool whole = name == "top_k";
        body[name] = whole ? json(static_cast<int>(value)) : json(value);
        if (name == "repeat_penalty") body["repetition_penalty"] = value;  // vLLM and SGLang
    }
    if (!options.response_format.empty()) body["response_format"] = json::parse(options.response_format);
    if (options.no_think && !options.plain && !server.cloud) body["chat_template_kwargs"] = {{"enable_thinking", false}};

    const auto start = Clock::now();
    std::optional<Clock::time_point> first;
    ChatStream stream(stats, options.plain, server.api_key, [&](const std::string& text) {
        if (!first) {
            first = Clock::now();
            stats.prefill_ms = elapsed_ms(start);
        }
        return callback(text, 0, false);
    });
    size_t events = 0;
    auto last_event = Clock::now();
    const Reply reply = send(server, "POST", options.plain ? "/v1/completions" : "/v1/chat/completions",
                             body.dump(-1, ' ', false, json::error_handler_t::replace), via(options),
                             cloud_allowed_, !options.allow_cloud, {timeout_seconds_, kLongestChat, options.wanted},
                             [&](const char* data, size_t length) {
                                 if (!stream.push(data, length)) return false;
                                 // Comments that keep the connection open are no reply
                                 if (std::exchange(events, stream.events()) != stream.events()) last_event = Clock::now();
                                 return Clock::now() - last_event < std::chrono::seconds(timeout_seconds_);
                             },
                             !options.save_reply ? "no-store" : !options.use_saved_reply ? "no-cache" : "");
    if (options.wanted && !options.wanted()) {       // This says nothing about the server
        stats.client_left = true;
        if (reply.status == 0) return nobody_waits(stats);
        stream.stop();
    }
    if (reply.status != 200) return fail(*target, failure_of(reply), stats);
    stream.finish();
    if (first) stats.generation_ms = elapsed_ms(*first);
    if (!stream.has_usage()) {
        // Limits must also count for servers that do not report tokens
        stats.prompt_tokens = prompt_bytes / 4 + 1;
        stats.generated_tokens = stream.pieces();
    }
    if (target->priced) stats.cost = target->priced->cost(stats.prompt_tokens, stats.reused_tokens, stats.generated_tokens);
    if (!stream.error().empty()) return fail(*target, {stream.error(), 502, true}, stats);
    chat_worked(target->slot.revision);
    if (stream.stopped()) stats.hit_length_limit = false;
    callback("", -1, true);
}

void RemoteServers::ask(const std::string& model, const Question& question,
                        const std::function<Failure(std::string&, const Reply&)>& read,
                        const ChatOptions& options, ChatStats& stats) {
    const auto target = find_target(model, options, stats);
    if (!target) return;

    const auto start = Clock::now();
    std::string received;
    bool too_much = false;
    const Reply reply = send(target->slot.entry.server, "POST", question.path, question.body(target->model), via(options),
                             cloud_allowed_, !options.allow_cloud, {timeout_seconds_, std::chrono::seconds(timeout_seconds_), options.wanted},
                             [&](const char* data, size_t length) {
                                 too_much = received.size() + length > kMaxReplyBytes;
                                 if (!too_much) received.append(data, length);
                                 return !too_much;
                             }, "", question.content_type);
    const bool gone = !reply.complete && options.wanted && !options.wanted();
    if (gone && reply.status == 0) return nobody_waits(stats);
    if (reply.status != 200) return fail(*target, failure_of(reply), stats);
    const Failure problem = reply.complete ? read(received, reply) : Failure{};
    // Limits must also count for servers that do not report tokens
    if (stats.prompt_tokens == 0) stats.prompt_tokens = question.bytes / 4 + 1;
    if (target->priced) stats.cost = target->priced->cost(stats.prompt_tokens, 0, 0);
    if (gone) return nobody_waits(stats);
    if (too_much) return fail(*target, {"sent too much data. Send less at once", 502}, stats);
    if (!reply.complete) return fail(*target, {"stopped in the middle of the reply", 502, true}, stats);
    if (!problem.reason.empty()) return fail(*target, problem, stats);
    stats.prefill_ms = elapsed_ms(start);
    chat_worked(target->slot.revision);
}

void RemoteServers::embed(const std::string& model, const std::vector<std::string>& texts, size_t dimensions,
                          const ChatOptions& options, std::vector<std::vector<float>>& vectors, ChatStats& stats) {
    size_t bytes = 0;
    for (const auto& text : texts) bytes += text.size();
    ask(model, {"/v1/embeddings", [&](const std::string& name) {
            json body = {{"model", name}, {"input", texts}, {"encoding_format", "float"}};
            if (dimensions > 0) body["dimensions"] = dimensions;
            return dump(body);
        }, bytes},
        [&](const std::string& reply, const Reply&) {
            return read_embedding_reply(reply, texts.size(), vectors, stats.prompt_tokens)
                ? Failure{} : Failure{"sent something that is not a list of embeddings", 502, true};
        }, options, stats);
}

void RemoteServers::rank(const std::string& model, const std::string& query, const std::vector<std::string>& documents,
                         size_t max_document_tokens, const ChatOptions& options, std::vector<float>& scores,
                         ChatStats& stats) {
    size_t bytes = 0;
    for (const auto& document : documents) bytes += query.size() + document.size();
    ask(model, {"/v1/rerank", [&](const std::string& name) {
            json body = {{"model", name}, {"query", query}, {"documents", documents}, {"top_n", documents.size()},
                         {"return_documents", false}};
            if (max_document_tokens > 0) body["max_tokens_per_doc"] = max_document_tokens;
            return dump(body);
        }, bytes},
        [&](const std::string& reply, const Reply&) {
            return read_ranking_reply(reply, documents.size(), scores, stats.prompt_tokens)
                ? Failure{} : Failure{"sent something that is not a ranking of all documents", 502, true};
        }, options, stats);
}

void RemoteServers::transcribe(const std::string& model, const TranscriptionRequest& request, const std::string& file,
                               const std::string& file_name, const ChatOptions& options, Transcript& transcript,
                               ChatStats& stats) {
    // Servers recognise the format by the ending. The name itself is nobody's business
    std::string ending = file_name.substr(std::min(file_name.rfind('.'), file_name.size() - 1) + 1);
    if (ending.empty() || ending.size() > 5 || !std::all_of(ending.begin(), ending.end(), [](unsigned char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        })) ending = "wav";
    const httplib::MultipartFormDataWriter form;
    ask(model, {"/v1/audio/transcriptions", [&](const std::string& name) {
            httplib::UploadFormDataItems items = {{"model", name, "", ""},
                                                  {"response_format", request.needs_times() ? "verbose_json" : "json", "", ""}};
            if (request.needs_times()) items.push_back({"timestamp_granularities[]", "segment", "", ""});
            if (!request.language.empty()) items.push_back({"language", request.language, "", ""});
            if (!request.prompt.empty()) items.push_back({"prompt", request.prompt, "", ""});
            if (request.temperature > 0.0) items.push_back({"temperature", dump(request.temperature), "", ""});
            items.push_back({"file", file, "recording." + ending, "application/octet-stream"});
            return form.serialize(items);
        }, request.prompt.size(), form.content_type()},
        [&](const std::string& reply, const Reply&) -> Failure {
            std::string error;
            if (read_transcription_reply(reply, request.needs_times(), transcript, stats.prompt_tokens, stats.generated_tokens, error)) return {};
            return {error, 502};
        }, options, stats);
}

void RemoteServers::speak(const std::string& model, const SpeechRequest& request, const ChatOptions& options,
                          std::string& sound, std::string& type, ChatStats& stats) {
    ask(model, {"/v1/audio/speech", [&](const std::string& name) {
            json body = {{"model", name}, {"input", request.input}};
            for (const auto& [field, value] : {std::pair{"voice", &request.voice}, {"language", &request.language},
                                               {"instructions", &request.instructions}, {"response_format", &request.format}}) {
                if (!value->empty()) body[field] = *value;
            }
            if (request.speed != 1.0) body["speed"] = request.speed;
            return dump(body);
        }, request.input.size()},
        [&](std::string& reply, const Reply& about) -> Failure {
            // A browser could run other types
            type = sound_type(about.content_type);
            if (type.empty() || reply.empty()) return {"sent something that is not a sound", 502, true};
            sound = std::move(reply);
            return {};
        }, options, stats);
}

std::optional<double> RemoteServers::likely_cost(const RemoteServer& server, const std::string& model, size_t bytes,
                                                 bool cached, size_t reply_tokens, size_t pictures) {
    constexpr size_t kBytesPerToken = 4, kTokensPerPicture = 1000;
    if (!server.cloud) return 0.0;
    if (model.size() <= server.name.size()) return std::nullopt;
    const std::string name = model.substr(server.name.size() + 1);
    for (const auto& priced : server.cloud_models) {
        if (priced.name != name) continue;
        const size_t tokens = bytes / kBytesPerToken + 1 + pictures * kTokensPerPicture;
        return priced.cost(tokens, cached ? tokens : 0, reply_tokens);
    }
    return std::nullopt;
}

std::optional<double> RemoteServers::highest_cost(const std::string& model, size_t texts, size_t bytes,
                                                  int max_tokens, size_t pictures) const {
    const auto entry = server_of(model);
    if (!entry || !entry->server.cloud) return std::nullopt;
    const std::string name = model.substr(entry->server.name.size() + 1);
    for (const auto& priced : entry->server.cloud_models) {
        // Text rarely has more than one token for every two bytes
        if (priced.name == name) {
            const double picture = priced.cost(5000, 0, 0);
            return priced.cost((bytes + texts * 16) / 2 + 1, 0, static_cast<size_t>(std::max(0, max_tokens))) +
                   // Cheap models can count ten times as many tokens for a picture, which costs less than a cent
                   (picture > 0.0 ? std::max(picture, 0.01) : 0.0) * static_cast<double>(pictures);
        }
    }
    return 0.0;  // Refused later
}

}  // namespace snapllm
