/**
 * @file server.cpp
 * @brief SnapLLM HTTP Server Implementation
 *
 * OpenAI-compatible REST API server for LLM inference.
 * Uses cpp-httplib for HTTP and nlohmann/json for JSON parsing.
 */

#include "http_library.h"  // First: it sets up the Windows socket headers
#include "reading_limit.h"
#include "found_passages.h"
#include "limits_json.h"
#include "openapi.h"

#ifdef _WIN32
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#else
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "snapllm/computer.h"
#include "snapllm/cpu_threads.h"
#include "snapllm/gpu_offload.h"
#include "snapllm/server.h"
#include "snapllm/conversation.h"
#include "snapllm/json_input.h"
#include "snapllm/log_line.h"
#include "snapllm/server_limits.h"
#include "snapllm/reply_parser.h"
#include "snapllm/server_security.h"
#include "snapllm/chat_pictures.h"
#include "snapllm/tool_messages.h"
#include "snapllm/answer_format.h"
#include "snapllm/embedding_request.h"
#include "snapllm/ranking_request.h"
#include "snapllm/responses_api.h"
#include "snapllm/listening_port.h"
#include "snapllm/utf8_stream.h"
#include "snapllm/version.h"
#include "snapllm/websocket.h"
#include "snapllm/workspace_paths.h"
#include "snapllm/model_types.h"
#include "snapllm/request_router.h"

#include <filesystem>
namespace fs = std::filesystem;

#ifdef SNAPLLM_HAS_DIFFUSION
#include "snapllm/diffusion_bridge.h"
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
#include "snapllm/multimodal_bridge.h"
#include "gguf.h"
#endif

// Include vendor libraries
#include "llama.h"
#include "nlohmann/json.hpp"

#include <iostream>
#include <chrono>
#include <random>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <mutex>
#include <cstring>
#include <cctype>
#include <fstream>
#include <limits>
#include <cmath>
#include <cstdio>
#include <utility>
#include <vector>
#include <thread>

using json = nlohmann::ordered_json;

namespace snapllm {
namespace {

bool read_bounded_integer(
    const json& object,
    const char* field,
    std::int64_t default_value,
    std::int64_t minimum,
    std::int64_t maximum,
    int& result,
    std::string& error) {
    std::int64_t value = default_value;
    if (object.contains(field)) {
        const json& input = object[field];
        if (input.is_number_unsigned()) {
            const auto unsigned_value = input.get<std::uint64_t>();
            if (unsigned_value >
                static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)())) {
                error = std::string("'") + field + "' is outside the supported integer range";
                return false;
            }
            value = static_cast<std::int64_t>(unsigned_value);
        } else if (input.is_number_integer()) {
            value = input.get<std::int64_t>();
        } else {
            error = std::string("'") + field + "' must be an integer";
            return false;
        }
    }
    if (value < minimum || value > maximum) {
        error = std::string("'") + field + "' must be between " +
                std::to_string(minimum) + " and " + std::to_string(maximum);
        return false;
    }
    result = static_cast<int>(value);
    return true;
}

bool read_bounded_float(
    const json& object,
    const char* field,
    double default_value,
    double minimum,
    double maximum,
    float& result,
    std::string& error) {
    double value = default_value;
    if (object.contains(field)) {
        const json& input = object[field];
        if (!input.is_number()) {
            error = std::string("'") + field + "' must be a number";
            return false;
        }
        value = input.get<double>();
    }
    if (!std::isfinite(value) || value < minimum || value > maximum) {
        error = std::string("'") + field + "' must be finite and between " +
            std::to_string(minimum) + " and " + std::to_string(maximum);
        return false;
    }
    result = static_cast<float>(value);
    return true;
}

bool read_bounded_string(
    const json& object,
    const char* field,
    std::string_view default_value,
    std::size_t maximum_bytes,
    bool allow_empty,
    std::string& result,
    std::string& error) {
    if (!object.contains(field)) {
        result.assign(default_value);
        if ((!allow_empty && result.empty()) || result.size() > maximum_bytes) {
            error = std::string("'") + field + "' has an invalid length";
            return false;
        }
        return true;
    }
    if (!object[field].is_string()) {
        error = std::string("'") + field + "' must be a string";
        return false;
    }
    result = object[field].get<std::string>();
    if ((!allow_empty && result.empty()) || result.size() > maximum_bytes) {
        error = std::string("'") + field + "' has an invalid length";
        return false;
    }
    return true;
}

bool read_bounded_string_alias(
    const json& object,
    const char* primary_field,
    const char* fallback_field,
    std::string_view default_value,
    std::size_t maximum_bytes,
    bool allow_empty,
    std::string& result,
    std::string& error) {
    if (object.contains(primary_field)) {
        return read_bounded_string(
            object, primary_field, default_value, maximum_bytes,
            allow_empty, result, error);
    }
    return read_bounded_string(
        object, fallback_field, default_value, maximum_bytes,
        allow_empty, result, error);
}

bool validate_text_messages(
    const json& messages,
    std::string& error,
    std::size_t& total_text_bytes) {
    if (!messages.is_array() ||
        !limits::is_valid_message_count(messages.size())) {
        error = "'messages' must contain between 1 and " +
                std::to_string(limits::kMaximumMessages) + " entries";
        return false;
    }

    total_text_bytes = 0;
    for (const auto& message : messages) {
        if (!message.is_object() || !message.contains("content") ||
            !message["content"].is_string()) {
            error = "Each message must be an object with string 'content'";
            return false;
        }
        if (message.contains("role") && !message["role"].is_string()) {
            error = "Each message 'role' must be a string";
            return false;
        }
        if (!is_known_role(message.value("role", "user"))) {
            error = "The 'role' of a message must be system, developer, user, assistant or tool";
            return false;
        }
        const std::size_t content_bytes =
            message["content"].get_ref<const std::string&>().size();
        if (!limits::is_valid_message_size(content_bytes, true) ||
            total_text_bytes > limits::kMaximumPromptBytes - content_bytes) {
            error = "Message content exceeds the request limits";
            return false;
        }
        total_text_bytes += content_bytes;
    }
    return true;
}

std::vector<fs::path> request_path_roots(const ServerConfig& config) {
    return {
        fs::path(config.default_models_path),
        fs::path(config.workspace_root)
    };
}

int hex_digit_value(char value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

std::optional<std::string> decode_model_path_component(std::string_view encoded) {
    if (encoded.empty() || encoded.size() > limits::kMaximumStringBytes) {
        return std::nullopt;
    }
    std::string decoded;
    decoded.reserve(encoded.size());
    for (size_t index = 0; index < encoded.size(); ++index) {
        unsigned char value = static_cast<unsigned char>(encoded[index]);
        if (value == '%') {
            if (index + 2 >= encoded.size()) return std::nullopt;
            const int high = hex_digit_value(encoded[index + 1]);
            const int low = hex_digit_value(encoded[index + 2]);
            if (high < 0 || low < 0) return std::nullopt;
            value = static_cast<unsigned char>((high << 4) | low);
            index += 2;
        } else if (value == '+') {
            value = ' ';
        }
        if (value < 0x20 || value == 0x7f || value == '/' || value == '\\') {
            return std::nullopt;
        }
        decoded.push_back(static_cast<char>(value));
    }
    return !limits::is_valid_identifier_component(decoded) ? std::nullopt
                           : std::optional<std::string>(std::move(decoded));
}

}  // namespace

// Get default workspace path based on OS
static std::string get_default_workspace() {
#ifdef _WIN32
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\SnapLLM_Workspace";
    }
    return "C:\\SnapLLM_Workspace";
#else
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/SnapLLM_Workspace";
    }
    return "/tmp/SnapLLM_Workspace";
#endif
}

// Get default models path based on OS
static std::string get_default_models_path() {
    const char* env_models = std::getenv("SNAPLLM_MODELS_PATH");
    if (env_models && std::strlen(env_models) > 0) {
        return std::string(env_models);
    }
#ifdef _WIN32
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\Models";
    }
    return "C:\\Models";
#else
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/Models";
    }
    return "/tmp/Models";
#endif
}

static std::string get_default_config_path() {
    const char* env_config = std::getenv("SNAPLLM_CONFIG_PATH");
    if (env_config && std::strlen(env_config) > 0) {
        return std::string(env_config);
    }
#ifdef _WIN32
    const char* appdata = std::getenv("APPDATA");
    if (appdata) {
        return std::string(appdata) + "\\SnapLLM\\config.json";
    }
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) {
        return std::string(userprofile) + "\\SnapLLM\\config.json";
    }
    return "C:\\SnapLLM\\config.json";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg) {
        return std::string(xdg) + "/snapllm/config.json";
    }
    const char* home = std::getenv("HOME");
    if (home) {
        return std::string(home) + "/.config/snapllm/config.json";
    }
    return "/tmp/snapllm/config.json";
#endif
}

// Resolve workspace root (use default if empty)
static std::string resolve_workspace(const std::string& workspace_root) {
    return workspace_root.empty() ? get_default_workspace() : workspace_root;
}

static std::string origin_for(bool https, const std::string& host, int port) {
    std::string authority = host;
    if (authority.find(':') != std::string::npos &&
        !(authority.front() == '[' && authority.back() == ']')) {
        authority = "[" + authority + "]";
    }
    return (https ? "https://" : "http://") + authority + ":" + std::to_string(port);
}

static bool is_safe_host_header(std::string_view value) {
    if (value.empty() || value.size() > 512) {
        return false;
    }
    for (char character : value) {
        const auto byte = static_cast<unsigned char>(character);
        if (byte < 0x21U || byte > 0x7eU ||
            character == '/' || character == '\\' ||
            character == '@' || character == '?' || character == '#') {
            return false;
        }
    }
    return true;
}

static bool open_url_without_shell(const std::string& url) {
#ifdef _WIN32
    const auto result = reinterpret_cast<std::intptr_t>(
        ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return result > 32;
#else
    const pid_t child = fork();
    if (child < 0) {
        return false;
    }
    if (child == 0) {
#ifdef __APPLE__
        execlp("open", "open", url.c_str(), static_cast<char*>(nullptr));
#else
        execlp("xdg-open", "xdg-open", url.c_str(), static_cast<char*>(nullptr));
#endif
        _exit(127);
    }
    int status = 0;
    if (waitpid(child, &status, 0) < 0) {
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

static json build_persisted_config(const ServerConfig& config) {
    json persisted{
        {"schema_version", 1},
        {"server", {
            {"host", config.host},
            {"port", config.port},
            {"cors_enabled", config.cors_enabled},
            {"timeout_seconds", config.timeout_seconds},
            {"max_concurrent_requests", config.max_concurrent_requests},
            {"max_active_inferences", config.max_active_inferences}
        }},
        {"workspace", {
            {"root", resolve_workspace(config.workspace_root)},
            {"default_models_path", config.default_models_path.empty() ? get_default_models_path() : config.default_models_path}
        }},
        {"runtime", {
            {"max_models", config.max_models},
            {"default_ram_budget_mb", config.default_ram_budget_mb},
            {"default_strategy", config.default_strategy},
            {"enable_gpu", config.enable_gpu},
            {"cache_precision", cache_precision_name(config.cache_precision)},
            {"chat_context_size", config.chat_context_size},
            {"parallel_chats", config.parallel_chats},
            {"batch_parallel", config.batch_parallel},
            {"chat_memory", config.chat_memory},
            {"context_compaction", config.context_compaction},
            {"guess_ahead", config.guess_ahead},
            {"save_replies", config.save_replies},
            {"saved_replies_minutes", config.saved_replies_minutes},
            {"saved_replies_mb", config.saved_replies_mb},
            {"cloud_providers", config.cloud_providers},
            {"compaction_percent", config.compaction_percent}
        }}
    };
    // Remember which deployment these paths were chosen for. Startup prefers
    // them over the environment only while that deployment is unchanged, so a
    // config shared with another machine cannot redirect a container.
    if (!config.deployment_workspace_root.empty()) {
        persisted["workspace"]["deployment_root"] = config.deployment_workspace_root;
    }
    if (!config.deployment_models_path.empty()) {
        persisted["workspace"]["deployment_models_path"] = config.deployment_models_path;
    }
    return persisted;
}

/** Saved settings that the running process has not picked up yet. */
static std::vector<std::string> pending_restart_fields(
    const ServerConfig& saved, const ServerConfig& live) {
    std::vector<std::string> fields;
    if (saved.host != live.host) fields.push_back("host");
    if (saved.port != live.port) fields.push_back("port");
    if (saved.workspace_root != live.workspace_root) fields.push_back("workspace_root");
    if (saved.cors_enabled != live.cors_enabled) fields.push_back("cors_enabled");
    if (saved.timeout_seconds != live.timeout_seconds) fields.push_back("timeout_seconds");
    if (saved.max_concurrent_requests != live.max_concurrent_requests) {
        fields.push_back("max_concurrent_requests");
    }
    return fields;
}

static json editable_config_json(const ServerConfig& config) {
    return json{
        {"host", config.host},
        {"port", config.port},
        {"workspace_root", config.workspace_root},
        {"default_models_path", config.default_models_path},
        {"cors_enabled", config.cors_enabled},
        {"timeout_seconds", config.timeout_seconds},
        {"max_concurrent_requests", config.max_concurrent_requests},
        {"max_active_inferences", config.max_active_inferences},
        {"parallel_chats", config.parallel_chats},
        {"batch_parallel", config.batch_parallel},
        {"chat_memory", config.chat_memory},
        {"max_models", config.max_models},
        {"default_ram_budget_mb", config.default_ram_budget_mb},
        {"default_strategy", config.default_strategy},
        {"enable_gpu", config.enable_gpu},
        {"cache_precision", cache_precision_name(config.cache_precision)},
        {"chat_context_size", config.chat_context_size},
        {"context_compaction", config.context_compaction},
        {"guess_ahead", config.guess_ahead},
        {"save_replies", config.save_replies},
        {"saved_replies_minutes", config.saved_replies_minutes},
        {"saved_replies_mb", config.saved_replies_mb},
        {"cloud_providers", config.cloud_providers},
        {"compaction_percent", config.compaction_percent}
    };
}

/**
 * Normalize a directory typed in Settings. The path is resolved by the server
 * process, which inside Docker sees container paths rather than host paths.
 */
static std::optional<std::string> resolve_settings_directory(
    const char* field, const std::string& value, bool create, std::string& error) {
    const fs::path path(value);
    const std::string prefix = std::string("'") + field + "' ";
    if (!path.is_absolute()) {
        error = prefix + "must be an absolute path on the machine running the server";
        return std::nullopt;
    }
    std::error_code code;
    if (create) fs::create_directories(path, code);
    if (!fs::is_directory(path, code)) {
        error = prefix + (create ? "could not be created: " : "is not a folder the server can see: ") +
            value + ". In Docker, use the path inside the container (for example /models)";
        return std::nullopt;
    }
    return path.lexically_normal().string();
}

// Generated text can end mid-character (a token limit can split an emoji), and
// the default dump() throws on that. Responses replace such bytes instead.
static std::string dump_response(const json& payload) {
    return payload.dump(-1, ' ', false, json::error_handler_t::replace);
}

/// The folders in which nothing can be saved, for example because they belong to another user
static json folders_without_access(const fs::path& settings, const fs::path& data) {
    json result = json::array();
#ifdef _WIN32
    const json user = nullptr;
#else
    const json user = geteuid();
#endif
    for (const auto& [what, folder] : {std::pair{"settings", settings}, std::pair{"data", data}}) {
        std::error_code ignored;
        fs::create_directories(folder, ignored);
        const fs::path probe = folder / (".write_test_" + security::generate_api_key().substr(0, 16));
        std::ofstream output(probe, std::ios::binary);
        const bool written = output && output.put('x') && output.flush();
        output.close();
        fs::remove(probe, ignored);
        if (written) continue;
        std::cerr << "[Server] Warning: cannot write to " << folder.string() << ", so "
                  << (std::string(what) == "settings" ? "keys and settings" : "documents, contexts and batches") << " will not be kept.";
        if (!user.is_null()) std::cerr << " SnapLLM runs as user " << user << ", who needs the right to write there.";
        std::cerr << std::endl;
        result.push_back({{"what", what}, {"path", folder.string()}, {"user", user}});
    }
    return result;
}

static bool write_config_file(const std::string& path, const json& payload, std::string& error) {
    static std::mutex config_write_mutex;
    std::lock_guard<std::mutex> write_lock(config_write_mutex);
    const fs::path target(path);
    // Somebody may have made a mistake in it by hand, and all of it would be lost
    std::error_code failed;
    if (fs::file_size(target, failed) > 0 && !failed) {
        std::ifstream input(target, std::ios::binary);
        const bool readable = json::accept(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        input.close();
        fs::path aside = target;
        aside += ".damaged";
        if (!readable) {
            fs::copy_file(target, aside, fs::copy_options::overwrite_existing, failed);
            LogLine(std::cerr) << "[Config] " << target.string() << " was not readable. It is kept as " << aside.string() << std::endl;
        }
    }
    if (security::write_private_file(target, payload.dump(2))) return true;
    error = "The settings could not be saved in " + path + ". Is the disk full, or the folder read-only?";
    return false;
}

// Constants
static constexpr const char* MIMETYPE_JSON = "application/json; charset=utf-8";
static constexpr const char* MIMETYPE_SSE = "text/event-stream";

// Shared DiffusionBridge instance (initialized lazily)
#ifdef SNAPLLM_HAS_DIFFUSION
static DiffusionBridge* get_diffusion_bridge(const std::string& workspace_root) {
    static std::unique_ptr<DiffusionBridge> instance;
    static std::once_flag flag;
    std::call_once(flag, [&]() {
        instance = std::make_unique<DiffusionBridge>(
            (std::filesystem::path(workspace_root) / "diffusion").string());
    });
    return instance.get();
}
#endif

// Shared MultimodalBridge instance (initialized lazily)
#ifdef SNAPLLM_HAS_MULTIMODAL
static MultimodalBridge* get_multimodal_bridge() {
    static std::unique_ptr<MultimodalBridge> instance;
    static std::once_flag flag;
    std::call_once(flag, []() {
        instance = std::make_unique<MultimodalBridge>();
    });
    return instance.get();
}

#ifdef SNAPLLM_HAS_MULTIMODAL
static const std::vector<std::string>& get_supported_projector_types() {
    static const std::vector<std::string> types = {
        "mlp",
        "ldp",
        "ldpv2",
        "resampler",
        "adapter",
        "qwen2vl_merger",
        "qwen2.5vl_merger",
        "gemma3",
        "idefics3",
        "pixtral",
        "ultravox",
        "internvl",
        "llama4",
        "qwen2a",
        "qwen2.5o",
        "voxtral",
        "lfm2",
        "kimivl",
        "lightonocr"
    };
    return types;
}

static bool is_supported_projector_type(const std::string& proj_type) {
    const auto& types = get_supported_projector_types();
    return std::find(types.begin(), types.end(), proj_type) != types.end();
}

static std::string format_supported_projector_types() {
    const auto& types = get_supported_projector_types();
    std::ostringstream oss;
    for (size_t i = 0; i < types.size(); ++i) {
        if (i > 0) {
            oss << ", ";
        }
        oss << types[i];
    }
    return oss.str();
}

static std::string read_mmproj_projector_type(const std::string& mmproj_path) {
    if (mmproj_path.empty()) {
        return "";
    }

    gguf_init_params params{};
    params.no_alloc = true;
    params.ctx = nullptr;

    gguf_context* ctx = gguf_init_from_file(mmproj_path.c_str(), params);
    if (!ctx) {
        return "";
    }

    std::string result;
    int64_t key_id = gguf_find_key(ctx, "clip.projector_type");
    if (key_id < 0) {
        key_id = gguf_find_key(ctx, "clip.vision.projector_type");
    }
    if (key_id >= 0 && gguf_get_kv_type(ctx, key_id) == GGUF_TYPE_STRING) {
        const char* val = gguf_get_val_str(ctx, key_id);
        if (val) {
            result = val;
        }
    }

    gguf_free(ctx);
    return result;
}
#endif
#endif

// ============================================================================
// Constructor / Destructor
// ============================================================================

SnapLLMServer::SnapLLMServer(const ServerConfig& config)
    : config_(config)
    , manager_(std::make_shared<ModelManager>(resolve_workspace(config.workspace_root)))
    , workspace_paths_(WorkspacePaths::from_home(fs::path(resolve_workspace(config.workspace_root))))
    , start_time_(std::chrono::steady_clock::now())
{
    if (!security::is_valid_bind_host(config_.host)) {
        throw std::invalid_argument("Invalid server bind host");
    }
    if (config_.port < 1 || config_.port > 65535) {
        throw std::invalid_argument("Server port must be between 1 and 65535");
    }
    if (!config_.api_key.empty() && !security::meets_api_key_policy(config_.api_key)) {
        throw std::invalid_argument(
            "SNAPLLM_API_KEY must contain 32-4096 visible ASCII characters");
    }
    if (!security::is_loopback_host(config_.host) && config_.api_key.empty()) {
        throw std::invalid_argument(
            "A strong API key is required when binding SnapLLM beyond loopback");
    }
    if (config_.tls_cert.empty() != config_.tls_key.empty()) {
        throw std::invalid_argument("HTTPS needs both a certificate (--tls-cert) and its private key (--tls-key)");
    }
    if (!config_.tls_cert.empty()) {
        certificate_ = std::make_unique<ServerCertificate>(config_.tls_cert, config_.tls_key);
        svr_ = certificate_->make_server();
        certificate_->watch();
    } else {
        svr_ = std::make_unique<httplib::Server>();
    }
    for (const auto& text : config_.trusted_proxies) {
        const auto network = parse_network(text);
        if (!network) throw std::invalid_argument("Trusted proxies must be addresses such as 127.0.0.1 or 10.0.0.0/8, not '" + text + "'");
        trusted_proxies_.push_back(*network);
        if (network->bits < 128) {
            LogLine() << "[Server] Every computer in the trusted network " << network->text()
                      << " can claim to be any address. It should only have proxies." << std::endl;
        }
    }
    const char* network_guard = std::getenv("SNAPLLM_NETWORK_GUARD");
    if (!security::is_loopback_host(config_.host) && !certificate_ &&
        (!network_guard || !security::is_valid_network_guard(network_guard))) {
        throw std::invalid_argument(
            "Non-loopback binds require a certificate (--tls-cert and --tls-key), or "
            "SNAPLLM_NETWORK_GUARD=reverse-proxy or loopback-port-publish");
    }
    if (config_.max_payload_bytes == 0 ||
        config_.max_payload_bytes > 256ULL * 1024ULL * 1024ULL) {
        throw std::invalid_argument("HTTP payload limit must be between 1 byte and 256 MiB");
    }
    if (config_.max_concurrent_requests < 1 ||
        config_.max_concurrent_requests > 128) {
        throw std::invalid_argument("HTTP worker count must be between 1 and 128");
    }
    const size_t http_workers = static_cast<size_t>(config_.max_concurrent_requests);
    // Keep admission bounded, but allow a normal burst to drain behind the
    // serialized GPU inference slot. Requests beyond this queue are rejected
    // instead of consuming unbounded memory.
    const size_t maximum_queued_requests = std::min<size_t>(http_workers * 8, 256);
    // A chat with another server needs a worker but no inference slot, so more workers
    // are added while all of them are in use.
    const size_t maximum_workers = std::max<size_t>(http_workers, 64);
    svr_->new_task_queue = [http_workers, maximum_workers, maximum_queued_requests] {
        return new httplib::ThreadPool(http_workers, maximum_workers, maximum_queued_requests);
    };

    std::vector<std::string> effective_origins{
        origin_for(certificate_ != nullptr, config_.host, config_.port)
    };
    if (security::is_loopback_host(config_.host)) {
        effective_origins.push_back("tauri://localhost");
        effective_origins.push_back("https://tauri.localhost");
        // Tauri 2 serves the Windows webview over http unless opted out.
        effective_origins.push_back("http://tauri.localhost");
    }
    if (config_.cors_enabled) {
        effective_origins.insert(
            effective_origins.end(),
            config_.allowed_origins.begin(),
            config_.allowed_origins.end());
    }
    config_.allowed_origins = std::move(effective_origins);

    svr_->set_payload_max_length(config_.max_payload_bytes);
    // Bound receipt of unauthenticated headers/bodies independently from
    // potentially long inference and response-write durations.
    constexpr time_t kRequestReadTimeoutSeconds = 2;
    svr_->set_read_timeout(kRequestReadTimeoutSeconds, 0);
    svr_->set_write_timeout((std::min)(config_.timeout_seconds, kMaxWriteSeconds), 0);
    // On macOS the listener notices only after this time that it was closed, so it
    // is also how long a restart or shutdown waits.
    svr_->set_idle_interval(0, 200 * 1000);

    // Resolve workspace_root if empty
    if (config_.workspace_root.empty()) {
        config_.workspace_root = resolve_workspace(config.workspace_root);
    }
    if (config_.config_path.empty()) {
        config_.config_path = get_default_config_path();
    }
    if (config_.default_models_path.empty()) {
        config_.default_models_path = get_default_models_path();
        // So that new users only have to put a file into it. A read-only disk is fine too.
        std::error_code ignored;
        fs::create_directories(config_.default_models_path, ignored);
    }
    cannot_write_ = folders_without_access(fs::path(config_.config_path).parent_path(), config_.workspace_root);
    // Ensure workspace directories exist
    try {
        for (const auto& dir : workspace_paths_.get_required_directories()) {
            fs::create_directories(dir);
        }
    } catch (const std::exception& e) {
        std::cerr << "[SnapLLM Server] Warning: Failed to create workspace directories: "
                  << e.what() << std::endl;
    }
    saved_config_ = config_;
    // Next to the config file: the API key file may be a read-only secret
    const fs::path access_dir = fs::path(config_.config_path).parent_path();
    api_keys_ = std::make_unique<ApiKeyStore>(access_dir / "keys.json");
    usage_ = std::make_unique<UsageStore>(access_dir / "usage.json");
    routes_ = std::make_unique<ModelRouteStore>(access_dir / "routes.json");
    instance_id_ = security::generate_api_key().substr(0, 16);
    secrets_ = std::make_unique<encryption::SecretBox>(access_dir);
    // Each log has a key of its own, so that entries cannot be moved from one to the other
    audit_log_ = std::make_unique<AuditLog>(access_dir / "audit.log", [this](bool create, std::string& error) {
        return secrets_->derive("audit log", create, error);
    });
    tool_log_ = std::make_unique<AuditLog>(access_dir / "tool_calls.log", [this](bool create, std::string& error) {
        return secrets_->derive("log of tool calls", create, error);
    });
    speech_ = std::make_unique<SpeechEngine>();
    remote_ = std::make_unique<RemoteServers>(access_dir / "servers.json", *secrets_, instance_id_,
                                              config_.timeout_seconds);
    remote_->set_cloud_allowed(config_.cloud_providers);
    sign_on_ = std::make_unique<sign_on::SignOn>(access_dir / "sign_on.json", *secrets_);

    document_keys_ = std::make_unique<DocumentKeys>(access_dir / "document_keys.json", *secrets_);
    documents_ = std::make_unique<DocumentStore>(fs::path(config_.workspace_root) / "documents", *document_keys_);

    // Initialize context manager (vPID L2)
    context_manager_ = std::make_unique<ContextManager>(manager_.get(), workspace_paths_, *document_keys_);

    // Configure inference concurrency limits.  Keep the conservative serial
    // default for GPU safety, but allow an explicit deployment opt-in so a
    // server with enough VRAM can serve multiple independent contexts.
    int max_active = (std::max)(1, (std::min)(config_.max_active_inferences,
                                              config_.max_concurrent_requests));
    if (const char* configured = std::getenv("SNAPLLM_MAX_ACTIVE_INFERENCES")) {
        try {
            const long parsed = std::stol(configured);
            if (parsed >= 1 && parsed <= config_.max_concurrent_requests) {
                max_active = static_cast<int>(parsed);
            } else {
                std::cerr << "[SnapLLM] Ignoring SNAPLLM_MAX_ACTIVE_INFERENCES outside 1.."
                          << config_.max_concurrent_requests << std::endl;
            }
        } catch (const std::exception&) {
            std::cerr << "[SnapLLM] Ignoring invalid SNAPLLM_MAX_ACTIVE_INFERENCES" << std::endl;
        }
    }
    std::cout << "[SnapLLM] HTTP inference gate: max " << max_active << " concurrent, "
              << config_.parallel_chats << " chats per model" << std::endl;

    inference_gate_.set_limit(static_cast<size_t>(max_active));
    apply_chat_limits(config_.parallel_chats, config_.chat_memory);
    configure_saved_replies(config_);

    // Also configure VPIDBridge-level semaphore as a safety net
    if (auto bridge = manager_->get_bridge()) {
        bridge->set_max_concurrent_inferences(max_active);
        bridge->set_cache_precision(config_.cache_precision);
    }

    tools_ = std::make_unique<ToolServers>(access_dir / "tool_servers.json", *secrets_);
    guardrails_ = std::make_unique<guardrails::Guardrails>(access_dir / "guardrails.json");
    if (!guardrails_->problem().empty()) {
        std::cerr << "[Guardrails] " << guardrails_->problem() << " Until then nothing is sent to other servers." << std::endl;
    }
    start_audit_forwarding(access_dir);
    start_downloads(access_dir);
    alerts_ = std::make_unique<alerts::Alerts>(access_dir / "alerts.json", access_dir / "alerts_state.json", *secrets_);
    alerts_->start([this] {
        replies_.numbers();            // Also removes those that are too old
        return alert_situation();
    });

    traces_ = std::make_unique<traces::Exporter>(access_dir / "traces.json",
        json{{"service.name", "snapllm"}, {"service.version", SNAPLLM_VERSION}, {"service.instance.id", instance_id_}}, *secrets_);
    traces_->start();
    batches_ = std::make_unique<batches::Queue>(fs::path(config_.workspace_root) / "batches", *document_keys_);

    setup_middleware();
    setup_routes();
}

SnapLLMServer::~SnapLLMServer() {
    if (restart_thread_.joinable()) restart_thread_.join();
    stop();
    if (hub_model_thread_.joinable()) hub_model_thread_.join();
    batches_->stop();
    if (downloads_) downloads_->stop();
    alerts_->stop();
    traces_->stop();
    audit_forwarder_->stop();  // After everything that writes to the log
#ifdef SNAPLLM_HAS_MULTIMODAL
    get_multimodal_bridge()->unload();  // At the end of the program the graphics library may be gone first
#endif
#ifdef SNAPLLM_HAS_DIFFUSION
    get_diffusion_bridge(config_.workspace_root)->unload_all();
#endif
}

/// While this thread works on a request of a batch
static thread_local const Caller* background_caller = nullptr;
static thread_local const httplib::Request* background_request = nullptr;

// ============================================================================
// Inference Gate: HTTP-level concurrency control
// Prevents GPU OOM by limiting how many requests enter inference simultaneously.
// Requests that can't acquire a slot within timeout get HTTP 503.
// ============================================================================

bool SnapLLMServer::acquire_inference_gate(int timeout_ms, const std::string& group, const std::function<bool()>& wanted) {
    if (!background_caller) return inference_gate_.acquire(group, std::chrono::milliseconds(timeout_ms), wanted);
    ++batches_waiting_;                // People do not wait for each other because of these
    const bool acquired = inference_gate_.acquire(group, std::chrono::milliseconds(timeout_ms), wanted);
    --batches_waiting_;
    return acquired;
}

bool SnapLLMServer::wait_for_turn(const httplib::Request& req, httplib::Response& res, const std::string& group) {
    if (acquire_inference_gate(config_.timeout_seconds * 1000, group, [&req] { return !req.is_connection_closed(); })) return true;
    total_errors_++;
    send_error(res, "Server busy - too many concurrent inference requests. Please retry.", "server_busy", 503);
    return false;
}

void SnapLLMServer::release_inference_gate(const std::string& group) {
    inference_gate_.release(group);
}

void SnapLLMServer::apply_chat_limits(int parallel_chats, int chat_memory) {
    inference_gate_.set_group_limit(static_cast<size_t>(parallel_chats));
    if (const auto bridge = manager_->get_bridge()) bridge->set_chat_limits(parallel_chats, chat_memory);
}

// RAII guard for inference gate - ensures release on all exit paths
namespace {
class InferenceGateGuard {
    SnapLLMServer* server_;
    bool acquired_;
    std::function<void()> release_fn_;
public:
    InferenceGateGuard(bool acquired, std::function<void()> release_fn)
        : acquired_(acquired), release_fn_(std::move(release_fn)) {}
    ~InferenceGateGuard() { if (acquired_) release_fn_(); }
    bool acquired() const { return acquired_; }
    // Prevent double-release
    InferenceGateGuard(const InferenceGateGuard&) = delete;
    InferenceGateGuard& operator=(const InferenceGateGuard&) = delete;
};
} // anonymous namespace

void SnapLLMServer::record_usage(const Caller& caller, const std::string& model_id,
                                 const UsageAmount& amount) {
    if (model_id.empty()) return;
    usage_->record(caller.key_id, model_id, amount, caller.limits.team);
    trace_usage(model_id, amount);
    std::lock_guard<std::mutex> lock(model_metrics_mutex_);
    auto& metrics = model_metrics_[model_id];
    metrics.requests += amount.requests;
    metrics.tokens_generated += amount.output_tokens;
    metrics.input_tokens += amount.input_tokens;
    metrics.cached_tokens += amount.cached_tokens;
    metrics.cost += amount.cost;
    metrics.total_latency_ms += amount.latency_ms;
}

void SnapLLMServer::record_chat_metrics(const Caller& caller, const std::string& model_id,
                                        const ChatStats& stats) {
    UsageAmount amount;
    amount.requests = 1;
    if (stats.from_cache) {        // No model worked on it, so it says nothing about one
        usage_->record(caller.key_id, model_id, amount, caller.limits.team);
        return;
    }
    amount.input_tokens = stats.prompt_tokens;
    amount.cached_tokens = stats.reused_tokens;
    amount.output_tokens = stats.generated_tokens;
    amount.latency_ms = stats.prefill_ms + stats.generation_ms;
    amount.cost = stats.cost;
    record_usage(caller, model_id, amount);
    if (model_id.empty() || stats.generation_ms <= 0.0) return;
    if (stats.error.empty()) recorder_.chat(model_id, stats.prefill_ms / 1000.0, amount.latency_ms / 1000.0);
    const double per_second = static_cast<double>(stats.generated_tokens) * 1000.0 / stats.generation_ms;
    if (stats.error.empty() && stats.generated_tokens >= 64) learn_speed(model_id, per_second);
    std::lock_guard<std::mutex> lock(model_metrics_mutex_);
    model_metrics_[model_id].last_tokens_per_second = per_second;
}

ChatOptions SnapLLMServer::default_chat_options() const {
    ChatOptions options;
    std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
    options.context_size = config_.chat_context_size;
    options.compaction = config_.context_compaction;
    options.guess_ahead = config_.guess_ahead;
    options.compaction_percent = config_.compaction_percent;
    return options;
}

void SnapLLMServer::configure_saved_replies(const ServerConfig& config) {
    replies_.configure({config.save_replies, std::chrono::minutes(config.saved_replies_minutes),
                        static_cast<size_t>(config.saved_replies_mb) * 1024 * 1024});
}

void SnapLLMServer::read_cache_wishes(ChatOptions& options, const httplib::Request& req) {
    std::string wishes = req.get_header_value("Cache-Control");
    std::transform(wishes.begin(), wishes.end(), wishes.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    options.save_reply = wishes.find("no-store") == std::string::npos;
    options.use_saved_reply = options.save_reply && wishes.find("no-cache") == std::string::npos;
}

void SnapLLMServer::model_request_started(const std::string& model_id) {
    if (model_id.empty()) return;
    std::lock_guard<std::mutex> lock(model_metrics_mutex_);
    ++model_metrics_[model_id].in_flight;
}

void SnapLLMServer::model_request_finished(const std::string& model_id) {
    if (model_id.empty()) return;
    std::lock_guard<std::mutex> lock(model_metrics_mutex_);
    auto it = model_metrics_.find(model_id);
    if (it != model_metrics_.end() && it->second.in_flight > 0) {
        --it->second.in_flight;
    }
}

RouteDecision SnapLLMServer::choose_scheduled_model(const RouteRequest& request,
                                                    const Caller& caller) {
    auto loaded = manager_->get_loaded_models();
    const bool any_loaded = !loaded.empty();
    loaded.erase(std::remove_if(loaded.begin(), loaded.end(), [&](const std::string& name) {
        return !caller.may_use(name);
    }), loaded.end());
    if (any_loaded && loaded.empty() && request.requested_model.empty()) {
        RouteDecision none;
        none.error = "None of the models that this API key may use is loaded";
        return none;
    }
    std::vector<ModelType> types;
    std::vector<ModelLoad> loads;
    types.reserve(loaded.size());
    loads.reserve(loaded.size());
    std::lock_guard<std::mutex> metrics_lock(model_metrics_mutex_);
    for (const auto& name : loaded) {
        types.push_back(manager_->get_model_type(name));
        ModelLoad load;
        const auto it = model_metrics_.find(name);
        if (it != model_metrics_.end()) {
            load.in_flight = it->second.in_flight;
            load.average_latency_ms = it->second.requests > 0
                ? it->second.total_latency_ms / static_cast<double>(it->second.requests) : 0.0;
        }
        loads.push_back(load);
    }
    return RequestRouter::choose(request, loaded, types, manager_->get_current_model(),
                                 loads, routing_cursor_.fetch_add(1, std::memory_order_relaxed));
}

std::string SnapLLMServer::default_model_for(const Caller& caller) const {
    const std::string current = manager_->get_current_model();
    return caller.may_use(current) ? current : std::string();
}

ModelChoice SnapLLMServer::resolve_model(const std::string& name,
                                         const std::vector<std::string>& loaded,
                                         const Caller& caller) {
    return choose_models(
        {name, loaded,
         [&caller](const std::string& model, const std::string& route) { return caller.may_use(model, route); }},
        routes_->match(name));
}

std::map<std::string, size_t> SnapLLMServer::chats_in_progress() {
    std::vector<std::pair<std::string, size_t>> busy;
    {
        std::lock_guard<std::mutex> lock(model_metrics_mutex_);
        for (const auto& [name, metrics] : model_metrics_) {
            if (metrics.in_flight > 0) busy.emplace_back(name, metrics.in_flight);
        }
    }
    std::map<std::string, size_t> chats;
    for (const auto& [name, count] : busy) {
        const auto server = manager_->is_loaded(name) ? std::nullopt : remote_->server_of(name);
        chats[server ? server->server.name : ""] += count;
    }
    return chats;
}

constexpr size_t kUsualReplyTokens = 500;  // Few replies are as long as they may be

std::optional<double> SnapLLMServer::usual_price(const std::string& model) const {
    if (manager_->is_loaded(model)) return 0.0;
    const auto server = remote_->server_of(model);
    if (!server) return std::nullopt;
    return RemoteServers::likely_cost(server->server, model, 4000, false, kUsualReplyTokens, 0);
}

uint64_t SnapLLMServer::next_turn(const ModelChoice& choice) {
    if (choice.mode == RouteMode::Split && choice.models.size() > 1) {
        std::lock_guard<std::mutex> lock(split_turns_mutex_);
        if (split_turns_.size() > ModelRouteStore::kMaxRoutes) split_turns_.clear();  // Of routes that are gone
        return split_turns_[choice.route]++;
    }
    const bool turns = keeps_conversations(choice.mode) && choice.models.size() > 1;
    return turns ? route_turn_.fetch_add(1, std::memory_order_relaxed) : 0;
}

std::vector<std::string> SnapLLMServer::arrange(const ModelChoice& choice, const std::string& preferred,
                                                uint64_t turn, const Attempt* attempt) {
    if (choice.models.size() < 2) return choice.models;
    const auto chats = chats_in_progress();
    int parallel_chats = 1;
    {
        std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
        parallel_chats = config_.parallel_chats;
    }
    const auto chats_on = [&](const std::string& server) {
        const auto found = chats.find(server);
        return found == chats.end() ? size_t{0} : found->second;
    };
    // Embeddings and so on have no comparable times
    const RouteMode mode = choice.mode == RouteMode::Fastest && attempt && !attempt->timed ? RouteMode::Share : choice.mode;
    const size_t bytes = mode == RouteMode::Cheapest && attempt && attempt->bytes ? attempt->bytes() : 0;
    return arrange_models(choice.models, mode, [&](const std::string& model) {
        ModelState state;
        if (const auto share = choice.shares.find(model); share != choice.shares.end()) state.share = share->second;
        const auto server = manager_->is_loaded(model) ? std::nullopt : remote_->server_of(model);
        if (server) {
            state.chats = chats_on(server->server.name);
            state.parallel = static_cast<size_t>(server->server.parallel);
            state.paused = server->status.paused_seconds > 0;
        } else {
            state.chats = chats_on("");
            state.parallel = static_cast<size_t>(parallel_chats);
        }
        if (mode == RouteMode::Cheapest && server) {
            // The provider probably still has a conversation that it answered, and takes less for reading it
            const size_t reply = attempt && attempt->max_tokens > 0 ? (std::min)(static_cast<size_t>(attempt->max_tokens), kUsualReplyTokens)
                               : attempt ? 0 : kUsualReplyTokens;
            state.price = RemoteServers::likely_cost(server->server, model, bytes, model == preferred, reply,
                                                     attempt ? attempt->pictures : 0).value_or(1e9);
        }
        if (mode == RouteMode::Fastest) {
            if (const auto speed = speeds_.find(model)) {
                state.seconds = speed->seconds;
                state.failing = speed->failing;
                state.tried_ago = std::chrono::duration<double>(ModelSpeeds::Clock::now() - speed->tried).count();
            }
            std::lock_guard<std::mutex> lock(model_metrics_mutex_);
            const auto metrics = model_metrics_.find(model);
            state.being_tried = metrics != model_metrics_.end() && metrics->second.in_flight > 0;
        }
        return state;
    }, preferred, turn, attempt != nullptr);
}

void SnapLLMServer::send_choice_error(const ModelChoice& choice, httplib::Response& res) {
    const bool forbidden = choice.problem == ModelChoice::Problem::NotAllowed;
    send_error(res, choice.error, forbidden ? "permission_error" : "route_rejected",
               forbidden ? 403 : 422);
}

bool SnapLLMServer::may_use_cloud(const Caller& caller, const httplib::Request& req) {
    return caller.may_use_cloud() && !req.has_header(RemoteServers::kLocalOnlyHeader);
}

void SnapLLMServer::bill_to(ChatOptions& options, const Caller& caller, const httplib::Request& req) {
    options.owner = caller.key_id;
    options.wanted = [closed = req.is_connection_closed] { return !closed(); };
    options.allow_cloud = may_use_cloud(caller, req);
    options.cost_per_month = caller.limits.cost_per_month;
    options.team = caller.limits.team;
    options.team_cost_per_month = caller.team ? caller.team->limits.cost_per_month : 0.0;
}

std::vector<std::string> SnapLLMServer::text_models(bool with_cloud) const {
    auto models = manager_->get_loaded_models();
    for (auto& name : remote_->models(with_cloud)) {
        // A loaded model comes before one with the same name on another server
        if (std::find(models.begin(), models.end(), name) == models.end()) models.push_back(std::move(name));
    }
    return models;
}

ModelChoice SnapLLMServer::pick_text_models(
    const RouteRequest& request, const Caller& caller, httplib::Response& res, bool local_only,
    bool with_cloud) {
    auto loaded = local_only ? manager_->get_loaded_models() : text_models(with_cloud);
    const std::string seeing = request.chat ? vision_model() : std::string();
    if (!seeing.empty()) loaded.push_back(seeing);
    if (request.requested_model.empty()) {
        const auto automatic = choose_scheduled_model(request, caller);
        if (automatic.accepted) return {{automatic.model}, {}, {}, {}};
        if (!seeing.empty() && caller.may_use(seeing)) return {{seeing}, {}, {}, {}};
        // The key may be allowed to use routes instead of models
        for (const auto* limits : {&caller.limits, caller.team ? &caller.team->limits : nullptr}) {
            if (!limits) continue;
            for (const auto& name : limits->allowed_models) {
                const auto choice = resolve_model(name, loaded, caller);
                if (!choice.models.empty()) return choice;
            }
        }
        send_error(res, automatic.error, "route_rejected", 422);
        return {};
    }

    auto choice = resolve_model(request.requested_model, loaded, caller);
    if (choice.models.empty()) {
        if (local_only && choice.problem == ModelChoice::Problem::NotLoaded &&
            !resolve_model(request.requested_model, remote_->models(), caller).models.empty()) {
            send_error(res, "Models on other servers can only be used with /v1/chat/completions, "
                            "/v1/completions, /v1/responses, /v1/messages, /v1/embeddings and /v1/rerank", "route_rejected", 422);
            return {};
        }
        if (const auto kind = speech_->find(request.requested_model); kind && caller.may_use(request.requested_model)) {
            send_error(res, "The model '" + request.requested_model + "' is for speech. Use it with /v1/audio/" +
                                (*kind == SpeechKind::Listens ? "transcriptions" : "speech"), "route_rejected", 422);
            return {};
        }
        if (!with_cloud && choice.problem == ModelChoice::Problem::NotLoaded &&
            !resolve_model(request.requested_model, text_models(), caller).models.empty()) {
            send_error(res, "This API key may not use models of cloud providers", "permission_error", 403);
            return {};
        }
        send_choice_error(choice, res);
        return {};
    }
    // Access was checked above. This only checks what the models can do.
    Caller anyone;
    anyone.role = Caller::Role::Admin;
    std::vector<std::string> models;
    std::string error;
    for (const auto& model : choice.models) {
        if (!seeing.empty() && model == seeing && !manager_->is_loaded(model)) {
            models.push_back(model);
            continue;
        }
        if (!manager_->is_loaded(model) && remote_->has(model)) {
            if (request.modality == "text" || request.modality == "chat" || request.modality == "embedding" ||
                request.modality == "ranking") models.push_back(model);
            else if (error.empty()) error = "Models on other servers only support text here";
            continue;
        }
        RouteRequest one = request;
        one.requested_model = model;
        const auto decision = choose_scheduled_model(one, anyone);
        if (decision.accepted) {
            models.push_back(decision.model);
        } else if (error.empty()) {
            const ModelType type = manager_->get_model_type(model);
            error = "The model '" + model + "' ";
            if (request.modality == "embedding") {
                error += "does not make embeddings. Load one that does, such as nomic-embed-text";
            } else if (request.modality == "ranking") {
                error += "does not rank texts. Load one that does, such as bge-reranker-v2-m3";
            } else if (type == ModelType::EMBEDDING) {
                error += "makes embeddings and cannot write text. Use it with /v1/embeddings";
            } else if (type == ModelType::RANKING) {
                error += "ranks texts and cannot write. Use it with /v1/rerank";
            } else {
                error = decision.error;
            }
        }
    }
    if (models.empty()) send_error(res, error, "route_rejected", 422);
    choice.models = std::move(models);
    return choice;
}

std::string SnapLLMServer::vision_model() const {
#ifdef SNAPLLM_HAS_MULTIMODAL
    return get_multimodal_bridge()->get_model_name();
#else
    return {};
#endif
}

void SnapLLMServer::see(const std::string& name, const std::vector<ChatMessageData>& messages, const TokenCallback& callback,
                        const ChatOptions& options, ChatStats& stats, const std::function<bool()>& wanted) {
#ifdef SNAPLLM_HAS_MULTIMODAL
    get_multimodal_bridge()->chat(name, messages, callback, options, stats, wanted);
#else
    (void)messages, (void)callback, (void)options, (void)wanted;
    stats.error = "The model '" + name + "' is not loaded";
    stats.error_status = 503;
#endif
}

bool SnapLLMServer::keep_seeing_models(ModelChoice& choice, const std::string& requested, const Caller& caller,
                                       httplib::Response& res) {
    // What models of other servers can do is not known here. They refuse pictures themselves
    choice.models.erase(std::remove_if(choice.models.begin(), choice.models.end(), [&](const std::string& name) {
        return manager_->is_loaded(name);
    }), choice.models.end());
    if (!choice.models.empty()) return true;
    const std::string seeing = vision_model();
    if (requested.empty() && !seeing.empty() && caller.may_use(seeing)) {
        choice.models = {seeing};
        return true;
    }
    send_error(res, (requested.empty() ? "The active model" : "The model '" + requested + "'") +
                        " cannot see pictures. Load a vision model with its mmproj file" +
                        (seeing.empty() || !caller.may_use(seeing) ? "" : ", or use '" + seeing + "'"), "route_rejected", 422);
    return false;
}

void SnapLLMServer::run_with_fallback(
    const ModelChoice& choice, const std::string& preferred, uint64_t turn, const Attempt& attempt,
    const ChatOptions& options, ChatStats& stats, std::string& model) {
    const auto start = std::chrono::steady_clock::now();
    std::string first_error;
    int first_status = 400;
    const auto wanted = [&attempt] {
        return background_request ? !background_request->is_connection_closed() : !attempt.wanted || attempt.wanted();
    };

    /// Returns true if there is a reply, or a part of one.
    const auto try_model = [&] {
        const InferenceGateGuard in_flight(true, [this, &model] { model_request_finished(model); });
        stats = {};
        bool wrote = false;
        std::optional<std::chrono::steady_clock::time_point> first_word;
        const std::string span = trace_model_started();
        const auto began = std::chrono::steady_clock::now();
        const auto mark = [&] {
            wrote = true;
            first_word = std::chrono::steady_clock::now();
        };
        const bool remote = !manager_->is_loaded(model) && remote_->server_of(model);
        if (attempt.begin && attempt.begin(model, remote, mark)) {
            // Answered or refused
        } else if (remote) {
            std::shared_ptr<void> reserved;
            std::string refusal;
            if (const auto cost = remote_->highest_cost(model, attempt.texts, place_of(model, true) == guardrails::Place::Cloud ? attempt.bytes() : 0,
                                                         attempt.max_tokens, attempt.pictures)) {
                const auto server = remote_->server_of(model);
                reserved = usage_->reserve({options.owner, options.cost_per_month, options.team, options.team_cost_per_month},
                                           server ? server->server.name : "",
                                           server ? server->server.monthly_budget : 0.0, *cost, refusal);
            }
            if (refusal.empty()) {
                attempt.run(model, true, mark);
                stats.reserved_budget = std::move(reserved);
            } else {
                stats.error = refusal;
                stats.error_status = 429;
            }
        } else if (!acquire_inference_gate(config_.timeout_seconds * 1000, model, wanted)) {
            stats.error = "Server busy - too many concurrent inference requests. Please retry.";
            stats.error_status = 503;
        } else {
            const InferenceGateGuard gate_guard(true, [this, group = model] { release_inference_gate(group); });
            attempt.run(model, false, mark);
        }
        trace_model_ended(span, attempt, model, remote, began, first_word, stats);
        if (stats.error.empty() || wrote) return true;
        if (stats.cost > 0.0) {  // Only the attempt that answers is recorded by the caller
            UsageAmount lost;
            lost.input_tokens = std::exchange(stats.prompt_tokens, 0);
            lost.output_tokens = std::exchange(stats.generated_tokens, 0);
            lost.cost = std::exchange(stats.cost, 0.0);
            usage_->record(options.owner, model, lost, options.team);
        }
        LogLine(std::cerr) << "[Routes] '" << model << "' could not answer: " << stats.error << std::endl;
        if (first_error.empty()) {
            first_error = stats.error;
            first_status = stats.error_status;
        }
        return false;
    };
    /// Nobody waits for the reply, so no other model has to do the work, or gets to see the request.
    const auto client_left = [&] {
        if (stats.error_status != 499 && wanted()) return false;
        stats.error = "The client has gone";
        stats.error_status = 499;
        return true;
    };

    std::vector<std::string> models;
    {
        std::lock_guard<std::mutex> lock(arrange_mutex_);
        models = arrange(choice, preferred, turn, &attempt);
        model = models.front();
        model_request_started(model);
    }
    std::vector<std::string> again;
    for (size_t i = 0; i < models.size(); ++i) {
        if (i > 0) {
            if (client_left()) return;
            model = models[i];
            model_request_started(model);
        }
        if (try_model()) return;
        if (stats.may_retry) again.push_back(model);
    }
    // Something may have been restarting, or busy for a moment
    if (!again.empty() && std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
        if (client_left()) return;
        std::this_thread::sleep_for(std::chrono::seconds(1));
        for (const auto& name : again) {
            if (client_left()) return;
            model = name;
            model_request_started(model);
            if (try_model()) return;
        }
    }
    stats.error = first_error;  // Of the preferred model
    stats.error_status = first_status;
}

void SnapLLMServer::chat_with_fallback(
    const ModelChoice& choice, const std::vector<ChatMessageData>& messages,
    const TokenCallback& callback, const ChatOptions& options, ChatStats& stats,
    std::string& model) {
    const bool share = keeps_conversations(choice.mode) && choice.models.size() > 1;
    const bool split = share && choice.mode == RouteMode::Split;
    const bool known = !choice.route.empty() && !options.conversation.empty();
    // Texts of a program often begin alike and are no conversation. With shares, each one counts
    const auto place = split ? std::vector<ChatMessageData>() : share && options.plain ? pieces_of_text(options.owner, messages.front().content) : messages;
    const bool caching = replies_.on();
    Attempt attempt;
    attempt.texts = messages.size();
    attempt.timed = true;
    attempt.wanted = options.wanted;
    if (options.plain) attempt.operation = "text_completion";
    attempt.max_tokens = options.max_tokens;
    std::vector<std::string_view> texts;
    for (const auto& message : messages) texts.push_back(message.content);
    auto guard = guardrails_->check(std::move(texts), options.response_format);
    attempt.bytes = [&] {
        size_t bytes = 0;
        for (const auto& message : messages) bytes += message.content.size();
        size_t masked_bytes = 0;                // Can be more
        if (const auto* masked = guard.masked()) for (const auto& text : *masked) masked_bytes += text.size();
        return std::max(bytes, masked_bytes);
    };
    attempt.pictures = count_pictures(messages);
    std::vector<ChatMessageData> masked;
    const std::vector<ChatMessageData>* usable = &messages;
    ChatOptions checked = options;
    ReplyCache::Key key{};
    uint64_t version = 0;
    /// Finds out what this model may get. Returns false with the reason in the stats if that is nothing.
    const auto prepare = [&](const std::string& name, bool remote, bool count) {
        const auto allowed = guard.look(place_of(name, remote), count);
        if (!allowed.refusal.empty()) {
            stats.error = allowed.refusal;
            stats.error_status = allowed.status;
            stats.refused_by_rule = true;
            return false;
        }
        checked.allow_cloud = options.allow_cloud && !allowed.stay_in_network;
        if (allowed.texts && masked.empty()) {
            masked = messages;
            for (size_t i = 0; i < masked.size(); ++i) masked[i].content = (*allowed.texts)[i];
        }
        usable = allowed.texts ? &masked : &messages;
        // The grammar makes the model write what is in it
        if (!remote && !options.grammar.empty()) {
            const auto grammar = guardrails_->check({}, options.grammar).look(guardrails::Place::Here, count);
            if (!grammar.refusal.empty()) {
                stats.error = grammar.refusal;
                stats.error_status = grammar.status;
                stats.refused_by_rule = true;
                return false;
            }
        }
        return true;
    };
    const auto remember_place = [&](const std::string& name, const std::string& reply) {
        if (share && !split) placement_.remember(place, name);
        if (!known) return;
        // Many conversations begin with the same words. The reply tells them apart
        conversations_.remember_key(options.conversation.back(), name);
        conversations_.remember_key(conversation_with_reply(options.conversation.back(), reply, options.stops), name);
    };
    /// Sends the saved reply of this model, if there is one.
    const auto repeat = [&](const std::string& name, const std::function<void()>& wrote) {
        version = replies_.version();
        key = ReplyCache::key(name, *usable, checked);
        const auto saved = options.use_saved_reply ? replies_.find(key) : nullptr;
        if (!saved) return false;
        stats.from_cache = true;
        stats.prompt_tokens = saved->prompt_tokens;
        stats.generated_tokens = saved->generated_tokens;
        stats.hit_length_limit = saved->hit_length_limit;
        wrote();
        callback(saved->text, 0, false);
        callback("", -1, true);
        if (known) remember_place(name, saved->text);
        return true;
    };
    attempt.begin = [&](const std::string& name, bool remote, const std::function<void()>& wrote) {
        return !prepare(name, remote, true) || (caching && repeat(name, wrote));
    };
    attempt.run = [&](const std::string& name, bool remote, const std::function<void()>& wrote) {
        const size_t most = caching && options.save_reply ? replies_.max_reply_bytes() : 0;
        std::string reply;
        bool started = false;
        // Without the wait for a free place on this computer
        const auto began = std::chrono::steady_clock::now();
        const auto since = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
        std::optional<double> first_piece;
        double last_piece = 0.0;
        const auto guarded = [&](const std::string& token, int token_id, bool is_done) {
            if (!token.empty()) {
                last_piece = since();
                if (!first_piece) first_piece = last_piece;
            }
            // Errors are handled by the caller
            if (is_done && !started && !stats.error.empty()) return true;
            if (!std::exchange(started, true)) wrote();
            if (known || reply.size() <= most) reply += token;
            return callback(token, token_id, is_done);
        };
        if (remote) remote_->chat(name, *usable, guarded, checked, stats);
        else if (!manager_->is_loaded(name) && vision_model() == name) {
            see(name, *usable, guarded, checked, stats, [&] { return callback("", -1, false); });
        }
        else manager_->chat(name, *usable, guarded, checked, stats);
        const bool left = stats.client_left || stats.error_status == 499;
        // A wrong request says nothing about the model
        const bool wrong_request = stats.error_status == 400 || stats.error_status == 413 || stats.error_status == 422;
        if (!stats.error.empty() || left) speeds_.add_failure(name, !left && !wrong_request);
        else speeds_.add(name, first_piece.value_or(since()), first_piece ? last_piece : since(), stats.generated_tokens);
        if (!stats.error.empty()) return;
        remember_place(name, reply);
        if (caching) replies_.count_miss();
        // An empty reply is more likely a mishap than an answer
        if (!reply.empty() && reply.size() <= most && !stats.client_left && !stats.withheld) {
            replies_.put(key, {name, std::move(reply), stats.prompt_tokens, stats.generated_tokens,
                               stats.hit_length_limit, stats.cost}, version);
        }
    };
    // With shares, somebody decided which models should answer, and how often
    if (caching && options.use_saved_reply && choice.models.size() > 1 && !split) {
        // A saved reply of any model will do before another one has to work or is paid. It does
        // not matter whether its model is busy or paused.
        for (const auto& name : choice.models) {
            stats = {};
            const bool remote = !manager_->is_loaded(name) && remote_->server_of(name);
            if (!prepare(name, remote, false)) continue;
            model = name;
            if (!repeat(name, [] {})) continue;
            guard.look(place_of(name, remote));  // Now it counts
            return;
        }
        stats = {};
    }
    if (!split) return run_with_fallback(choice, share ? placement_.find(place) : std::string(), next_turn(choice), attempt, options, stats, model);
    std::string preferred;
    if (known) {
        // Without the last question: the same first question of somebody else is another conversation
        auto earlier = options.conversation;
        earlier.pop_back();
        preferred = conversations_.find_keys(earlier);
    }
    // Only new conversations count
    const auto share_of = choice.shares.find(preferred);
    const bool stays = share_of != choice.shares.end() && share_of->second > 0;
    run_with_fallback(choice, preferred, stays ? route_turn_.fetch_add(1, std::memory_order_relaxed) : next_turn(choice),
                      attempt, options, stats, model);
}

// ============================================================================
// Server Lifecycle
// ============================================================================

bool SnapLLMServer::start() {
    std::cout << "\n";
    std::cout << "================================================================\n";
    std::cout << "  SnapLLM HTTP Server v" << SNAPLLM_VERSION << "\n";
    std::cout << "================================================================\n";
    const std::string scheme = certificate_ ? "https://" : "http://";
    std::cout << "  Listening on: " << scheme << config_.host << ":" << config_.port << "\n";
    std::cout << "  Workspace:    " << config_.workspace_root << "\n";
    std::cout << "  CORS:         " << (config_.cors_enabled ? "enabled" : "disabled") << "\n";
    if (!config_.ui_dir.empty()) {
        std::cout << "  Web UI:       " << scheme << config_.host << ":" << config_.port << "/\n";
        std::cout << "  UI Files:     " << config_.ui_dir << "\n";
    }
    std::cout << "================================================================\n";
    std::cout << "\n";
    std::cout << "  API Endpoints:\n";
    std::cout << "    GET  /health                      - Health check\n";
    std::cout << "    GET  /v1/models                   - List models (OpenAI)\n";
    std::cout << "    POST /v1/chat/completions         - Chat completion (OpenAI)\n";
    std::cout << "    POST /v1/completions              - Go on with a text, or fill a gap (OpenAI)\n";
    std::cout << "    POST /v1/responses                - Responses API (OpenAI)\n";
    std::cout << "    POST /v1/embeddings               - Texts as vectors (OpenAI)\n";
    std::cout << "    POST /v1/images/generations       - Create pictures (OpenAI)\n";
    std::cout << "    POST /v1/rerank                   - Sort texts by how well they answer (Cohere, Jina)\n";
    std::cout << "    POST /mcp                         - Tools of connected servers (MCP)\n";
    std::cout << "    GET/POST /api/v1/collections      - Documents that can be searched\n";
    std::cout << "    POST /v1/messages                 - Messages API (Anthropic/Claude Code)\n";
    std::cout << "    GET  /api/v1/models               - List models (extended)\n";
    std::cout << "    POST /api/v1/models/load          - Load model\n";
    std::cout << "    POST /api/v1/models/switch        - Select a loaded model\n";
    std::cout << "    POST /api/v1/models/unload        - Unload model\n";
    std::cout << "    GET  /api/v1/models/cache/stats   - Cache statistics\n";
    std::cout << "    GET  /ws/stream                   - Unsupported; use SSE streaming\n";
    std::cout << "    POST /api/v1/models/cache/clear   - Unsupported in this runtime\n";
    std::cout << "    GET  /api/v1/keys                 - Named API keys\n";
    std::cout << "    GET  /api/v1/teams                - Teams with shared limits\n";
    std::cout << "    GET  /api/v1/routes               - Names that stand for models\n";
    std::cout << "    GET  /api/v1/usage                - Token usage per day, key and model\n";
    std::cout << "    GET  /api/v1/metrics              - Counters for Prometheus\n";
    std::cout << "    POST /api/v1/backup               - Encrypted backup of the settings\n";
    std::cout << "    POST /api/v1/generate             - Text generation\n";
    std::cout << "    POST /api/v1/generate/batch       - Batch generation\n";
#ifdef SNAPLLM_HAS_DIFFUSION
    std::cout << "    POST /api/v1/diffusion/generate   - Image generation\n";
    std::cout << "    POST /api/v1/diffusion/video      - Unsupported in this runtime\n";
#endif
#ifdef SNAPLLM_HAS_MULTIMODAL
    std::cout << "    POST /api/v1/vision/generate      - Vision/multimodal\n";
#endif
    std::cout << "\n";
    std::cout << "  Context API (vPID L2 - KV Cache Persistence):\n";
    std::cout << "    POST /api/v1/contexts/ingest      - Ingest context (pre-compute KV)\n";
    std::cout << "    GET  /api/v1/contexts             - List contexts\n";
    std::cout << "    GET  /api/v1/contexts/:id         - Get context info\n";
    std::cout << "    POST /api/v1/contexts/:id/query   - Query with cached context\n";
    std::cout << "    DELETE /api/v1/contexts/:id       - Delete context\n";
    std::cout << "    POST /api/v1/contexts/:id/promote - Promote to hot tier\n";
    std::cout << "    POST /api/v1/contexts/:id/demote  - Demote to cold tier\n";
    std::cout << "    GET  /api/v1/contexts/stats       - Context statistics\n";
    std::cout << "\n";
    if (!config_.ui_dir.empty()) {
        const std::string host = security::is_loopback_host(config_.host) ? config_.host : "localhost";
        std::cout << "  To load a model and chat, open " << scheme << host << ":" << config_.port << "/ in your browser.\n";
    }
    std::cout << "  Press Ctrl+C to stop the server.\n";
    std::cout << "================================================================\n\n";

    // Mount Web UI static files directory if configured
    if (!config_.ui_dir.empty()) {
        if (svr_->set_mount_point("/", config_.ui_dir)) {
            std::cout << "[Server] Serving Web UI from: " << config_.ui_dir << std::endl;
        } else {
            std::cerr << "[Server] Warning: Failed to mount UI directory: " << config_.ui_dir << std::endl;
        }
    }

    // Again, because somebody else may have taken the port while the models were loaded
    const auto problem = take_port(*svr_, config_.host, config_.port);
    if (!problem.empty()) std::cerr << "[Server] " << problem << std::endl;
    const bool bound = problem.empty();

    // Auto-open browser for Web UI after server starts. After a restart from
    // Settings the user already has it open. A server for others has no browser.
    if (bound && !config_.ui_dir.empty() && !std::getenv("SNAPLLM_RESTARTED") &&
        security::is_loopback_host(config_.host)) {
        std::string url = scheme + config_.host + ":" + std::to_string(config_.port) + "/";
        std::thread([url]() {
            // Brief delay until the server answers
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            if (open_url_without_shell(url)) {
                std::cout << "[Server] Opened Web UI in browser: " << url << std::endl;
            } else {
                std::cerr << "[Server] Could not open Web UI automatically; visit: "
                          << url << std::endl;
            }
        }).detach();
    }

    running_ = true;
    bool result = bound;
    if (result) {
        start_batches();
        if (!config_.hub_model.empty()) hub_model_thread_ = std::thread([this] { provide_hub_model(); });
        result = svr_->listen_after_bind();
    }
    running_ = false;
    // Nobody else uses other servers any more, so the requests of batches need not wait for them
    batches_->stop([this] { remote_->cancel(); });

    if (!result) {
        std::cerr << "[SnapLLM Server] Failed to start server on "
                  << config_.host << ":" << config_.port << std::endl;
    }

    return result;
}

void SnapLLMServer::stop() {
    if (running_.exchange(false)) LogLine() << "\n[SnapLLM Server] Shutting down...\n";
    alerts_->cancel();                 // A test could wait for a webhook
    traces_->cancel();
    audit_forwarder_->cancel();
    tools_->cancel();
    sign_on_->cancel();
    batches_->cancel_running();
    stopping_hub_model_ = true;
    if (downloads_) downloads_->cancel();
    svr_->stop();                      // Does nothing if it is not listening
}

void SnapLLMServer::cut_off_other_servers() { remote_->cancel(); }

void SnapLLMServer::save_usage() { usage_->flush(); }

bool SnapLLMServer::is_running() const {
    return running_;
}

std::shared_ptr<ModelManager> SnapLLMServer::get_model_manager() {
    return manager_;
}

// ============================================================================
// Middleware Setup
// ============================================================================

namespace {
/// Who sent the request that this thread works on. Set when access is checked: the
/// request itself can replace the key that it was sent with.
thread_local std::string current_key_id;
thread_local bool current_is_admin = false;
/// Whether this request came as far as the check. The library answers some broken ones before, and then only
/// calls the last handler, on a thread that still knows the caller of an earlier request.
thread_local bool current_was_routed = false;
}  // namespace

nlohmann::json SnapLLMServer::https_json() const {
    if (!certificate_) return nullptr;
    const auto state = certificate_->state();
    return {{"starts_at", state.starts_at}, {"ends_at", state.ends_at}, {"names", state.names}, {"problem", state.problem.empty() ? nlohmann::json(nullptr) : nlohmann::json(state.problem)}};
}

std::string SnapLLMServer::caller_id() { return current_key_id; }

void SnapLLMServer::setup_middleware() {
    svr_->set_default_headers({
        // The page may not be shown inside another site, and only loads its own files
        {"Content-Security-Policy",
         "default-src 'self'; connect-src 'self' http://localhost:* http://127.0.0.1:*; "
         "img-src 'self' blob: data: http://localhost:* http://127.0.0.1:*; "
         "style-src 'self' 'unsafe-inline'; font-src 'self' data:; script-src 'self'; "
         "media-src 'self' blob:; worker-src 'self' blob:; object-src 'none'; frame-src 'none'; frame-ancestors 'none'; "
         "base-uri 'self'; form-action 'self'"},
        {"X-Frame-Options", "DENY"},
        {"X-Content-Type-Options", "nosniff"},
        {"Referrer-Policy", "no-referrer"}});
    svr_->set_pre_routing_handler([](const httplib::Request&, httplib::Response& res) {
        current_key_id.clear();
        current_is_admin = false;
        current_was_routed = true;
        traces::active().reset();
        res.set_header("X-Request-Id", "req_" + security::generate_api_key().substr(0, 24));
        return httplib::Server::HandlerResponse::Unhandled;
    });
    svr_->set_post_routing_handler([this](const httplib::Request& req, httplib::Response& res) {
        if (!std::exchange(current_was_routed, false)) {
            current_key_id.clear();
            current_is_admin = false;
            traces::active().reset();
        }
        audit_request(req, res);
        recorder_.request(req.method, req.path, res.status);
        // The status of a stream is sent before anything can fail, so streams count that themselves
        if (is_model_endpoint(req.method, req.path)) count_model_failure(res.status);
        end_trace(res);
    });

    // Exception handler
    svr_->set_exception_handler([this](const httplib::Request&, httplib::Response& res, std::exception_ptr ep) {
        try {
            std::rethrow_exception(ep);
        } catch (const std::exception& e) {
            LogLine(std::cerr) << "[SnapLLM Server] " << res.get_header_value("X-Request-Id")
                      << ": unhandled exception: " << e.what() << std::endl;
            send_error(res, "Internal server error", "server_error", 500);
        } catch (...) {
            send_error(res, "Unknown server error", "server_error", 500);
        }
    });
}

void SnapLLMServer::handle_for(const Caller& caller, const httplib::Request& req, httplib::Response& res) {
    struct Background {
        Background(const Caller& caller, const httplib::Request& req) {
            background_caller = &caller;
            background_request = &req;
        }
        ~Background() {
            background_caller = nullptr;
            background_request = nullptr;
        }
    } background(caller, req);
    current_key_id = caller.key_id;
    current_is_admin = caller.role == Role::Admin;
    traces::active().reset();
    res.set_header("X-Request-Id", "req_" + security::generate_api_key().substr(0, 24));
    begin_trace(req, res, caller);
    try {
        if (!dispatch_model_request(req, res)) send_error(res, "Not found: " + req.path, "not_found", 404);
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
    if (res.status < 0) res.status = 200;
    recorder_.request(req.method, req.path, res.status);
    count_model_failure(res.status);
    end_trace(res);
}

Caller SnapLLMServer::identify(const httplib::Request& req) const {
    if (background_caller) return *background_caller;
    const std::string authorization = req.get_header_value("Authorization");
    const std::string x_api_key = req.get_header_value("X-API-Key");
    // A browser adds the cookie by itself, so a key that was sent on purpose counts first
    if (authorization.empty() && x_api_key.empty()) {
        if (auto person = signed_in(req)) return with_team(std::move(*person));
    }
    const std::string admin_key = current_api_key();
    Caller admin;
    admin.role = Caller::Role::Admin;
    admin.key_id = Caller::kAdminId;
    if (!admin_key.empty() &&
        (security::bearer_api_key_matches(authorization, admin_key) ||
         security::x_api_key_matches(x_api_key, admin_key))) {
        return admin;
    }

    const size_t space = authorization.find(' ');
    const std::string bearer =
        space == std::string::npos ? std::string() : authorization.substr(space + 1);
    bool looks_named = false;
    Caller refused;
    for (const auto& secret : {bearer, x_api_key}) {
        if (secret.rfind(ApiKeyStore::kPrefix, 0) != 0) continue;
        looks_named = true;
        const FoundKey found = api_keys_->look_up(secret);
        if (found.state == FoundKey::State::Unknown) continue;
        const ApiKey& key = found.key;
        // Whoever sends such a secret had the key, so the reason is no news to a stranger
        const auto refuse = [&](const std::string& reason) {
            refused.key_id = key.id;
            refused.refused = reason;
        };
        if (found.state == FoundKey::State::Expired) {
            refuse(key.owner.empty() ? "This API key has expired. Ask an admin for a new one"
                                     : "This personal key has expired. Renew it in the web UI of SnapLLM");
        } else if (found.state == FoundKey::State::Replaced) {
            refuse("This API key was renewed, and the old one has ended. Use the new one");
        } else if (const auto client = client_of(req); !key.access.networks.empty() && !client.is_in(key.access.networks)) {
            refuse(client.known ? "This API key may not be used from the address " + client.text
                                : "This API key works only from some addresses, and a proxy hides yours. An admin can name "
                                  "the proxy in SNAPLLM_TRUSTED_PROXIES");
            refused.wrong_address = true;
        } else if (!key.owner.empty()) {
            std::string problem;
            if (auto owner = sign_on_->find_owner(key.owner, api_keys_->now(), problem)) {
                owner->personal_key = key.id;
                return with_team(std::move(*owner));
            }
            refuse(problem);
        } else {
            // Whoever may change limits has none
            Caller caller{key.limits.role, key.id, key.limits.role == Role::Admin ? ApiKeyLimits{} : key.limits, {}};
            caller.limits.team = key.limits.team;
            return with_team(std::move(caller));
        }
    }
    if (!refused.refused.empty()) return refused;
    // Without an admin key only local programs can connect, and many of them
    // send a made-up key. A named key that no longer works is still refused.
    return admin_key.empty() && !looks_named ? admin : Caller{};
}

ClientAddress SnapLLMServer::client_of(const httplib::Request& req) const {
    std::vector<std::string> forwarded_for;
    for (size_t i = 0; i < req.get_header_value_count("X-Forwarded-For"); ++i) {
        forwarded_for.push_back(req.get_header_value("X-Forwarded-For", "", i));
    }
    const bool other_signs = req.has_header("Forwarded") || req.has_header("X-Real-IP") || req.has_header("Via");
    return find_client(req.remote_addr, forwarded_for, other_signs, trusted_proxies_);
}

/// Programs repeat what fails, so this is written once per hour, key and reason.
void SnapLLMServer::report_refused_key(const Caller& caller, const httplib::Request& req, const std::string& request_id) {
    {
        const auto now = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(refused_keys_mutex_);
        const auto [last, first] = refused_keys_.try_emplace(caller.key_id + "|" + caller.refused.substr(0, 40), now);
        if (!first && now - last->second < std::chrono::hours(1)) return;
        last->second = now;
    }
    const auto [address, known] = client_of(req);
    const std::string name = api_keys_->name_of(caller.key_id);
    audit_log_->add({{}, caller.wrong_address ? "access.key_from_wrong_address" : "access.ended_key", caller.key_id + " " + name,
                     caller.key_id, address, request_id, caller.wrong_address ? 403 : 401});
    // Behind an unknown proxy the address would point at the wrong computer
    if (caller.wrong_address && known) alerts_->key_from_wrong_place(caller.key_id, name, address);
}

Caller SnapLLMServer::with_team(Caller caller) const {
    // The usage of admins counts for their team, but its limits do not apply to them
    if (caller.role != Role::Admin && !caller.limits.team.empty()) caller.team = api_keys_->team(caller.limits.team);
    return caller;
}

/// What operators may change. Reading and testing are not among it.
static bool is_operator_change(const httplib::Request& req) {
    if (req.method != "POST" && req.method != "DELETE") return false;
    return req.path == "/api/v1/routes" || req.path.rfind("/api/v1/routes/", 0) == 0 ||
           (req.path.rfind("/api/v1/models/", 0) == 0 && req.path != "/api/v1/models/scan");
}

static bool is_context_question(const httplib::Request& req) {
    static constexpr std::string_view kStart = "/api/v1/contexts/", kEnd = "/query";
    const std::string_view path = req.path;
    return req.method == "POST" && path.size() > kStart.size() + kEnd.size() && path.substr(0, kStart.size()) == kStart &&
           path.substr(path.size() - kEnd.size()) == kEnd;
}

/// Whether there were too many from this address. Then the reply says when to try again.
bool SnapLLMServer::count_wrong_key(const std::string& address, const httplib::Request& req, httplib::Response& res) {
    const auto wrong = wrong_keys_.add(address);
    const bool too_many = wrong.retry_after > 0;
    const auto all = wrong.report ? all_wrong_keys_.add("") : WrongKeyCounter::Result{};
    if (all.report && all.retry_after > 0) {
        tool_log_->add({{}, "access.not_listed", "more wrong keys in this minute, from many addresses", {}, address,
                        res.get_header_value("X-Request-Id"), 429});
    } else if (wrong.report && all.retry_after == 0) {
        tool_log_->add({{}, too_many ? "access.many_wrong_keys" : "access.wrong_key", req.path, {},
                         address, res.get_header_value("X-Request-Id"), too_many ? 429 : 401});
    }
    if (wrong.report && too_many) alerts_->wrong_keys(address);
    if (too_many) res.set_header("Retry-After", std::to_string(wrong.retry_after));
    return too_many;
}

bool SnapLLMServer::authorize_request(
    const httplib::Request& req,
    httplib::Response& res,
    bool require_authentication
) {
    const std::string host = req.get_header_value("Host");
    if (!is_safe_host_header(host) ||
        (security::is_loopback_host(config_.host) &&
         !security::is_valid_loopback_host_header(
             host, static_cast<std::uint16_t>(config_.port)))) {
        send_error(res, "Invalid Host header", "invalid_request_error", 400);
        return false;
    }

    const std::string origin = req.get_header_value("Origin");
    if (!origin.empty()) {
        if (!security::is_browser_origin_allowed(origin, config_.allowed_origins) &&
            !(sign_on_->enabled() && origin == sign_on_->settings().public_url) &&
            // The web UI under a name of the certificate. Other names could be made to lead here (DNS rebinding)
            !(certificate_ && origin == "https://" + host && certificate_->covers(host))) {
            send_error(res, "Browser origin is not allowed", "forbidden", 403);
            return false;
        }
        res.set_header("Access-Control-Allow-Origin", origin);
        res.set_header("Access-Control-Expose-Headers", "X-Request-Id, Retry-After, X-SnapLLM-Saved-Reply, X-SnapLLM-Model");
        res.set_header("Vary", "Origin");
    }

    if (!require_authentication) return true;
    const Caller caller = identify(req);
    if (!caller.refused.empty()) {
        report_refused_key(caller, req, res.get_header_value("X-Request-Id"));
        if (!caller.wrong_address) res.set_header("WWW-Authenticate", "Bearer");
        send_error(res, caller.refused, caller.wrong_address ? "permission_error" : "authentication_error",
                   caller.wrong_address ? 403 : 401);
        return false;
    }
    if (caller.role == Caller::Role::Rejected) {
        const std::string address = client_of(req).text;
        if (req.has_header("Authorization") || req.has_header("X-API-Key")) {
            if (count_wrong_key(address, req, res)) {
                send_error(res, "Too many wrong API keys", "rate_limit_error", 429);
                return false;
            }
        }
        res.set_header("WWW-Authenticate", "Bearer");
        send_error(res, "Authentication required", "authentication_error", 401);
        return false;
    }
    current_key_id = caller.key_id;
    current_is_admin = caller.role == Role::Admin;
    if (!caller.personal_key.empty()) usage_->mark_used(caller.personal_key);
    if (is_model_endpoint(req.method, req.path) || is_context_question(req)) begin_trace(req, res, caller);
    if (!role_allows(caller.role, req.method, req.path)) {
        const bool person = sign_on_->person(caller.key_id).has_value();
        send_error(res, std::string(person ? "Your role (" : "The role of this API key (") + role_name(caller.role) +
                            ") does not allow this", "permission_error", 403);
        return false;
    }
    if (caller.role == Role::Operator && is_operator_change(req)) {
        if (const auto count = operator_changes_.add(caller.key_id); count.retry_after > 0) {
            res.set_header("Retry-After", std::to_string(count.retry_after));
            send_error(res, "Too many changes in this minute", "rate_limit_error", 429);
            return false;
        }
    }
    if (caller.role != Role::Admin && is_model_endpoint(req.method, req.path)) {
        if (const auto problem = caller.team_problem(); !problem.empty()) {
            send_error(res, problem, "permission_error", 403);
            return false;
        }
        // Each waits in a thread of its own. If one key had all of them, nobody else would get an answer
        auto place = running_requests_.begin(caller.key_id);
        if (!place) {
            res.set_header("Retry-After", "1");
            send_error(res, "This API key already has " + std::to_string(RunningRequests::kMost) + " requests that are not finished",
                       "rate_limit_error", 429);
            return false;
        }
        res.user_data.set("place", std::move(place));  // Until the reply is sent
        if (const auto refusal = usage_->admit(caller)) {
            res.set_header("Retry-After", std::to_string(refusal->retry_after));
            send_error(res, refusal->message, "rate_limit_error", 429);
            return false;
        }
    }
    return true;
}

// ============================================================================
// Route Setup
// ============================================================================

bool SnapLLMServer::dispatch_post(const httplib::Request& req, httplib::Response& res) {
    if (is_scim(req)) {
        handle_scim(req, res);
        return true;
    }
    if (!authorize_request(req, res, true)) {
        return true;
    }
    if (const auto problem = json_size_problem(req.body); !problem.empty()) {   // Before anything reads it
        send_error(res, "The request has " + std::string(problem));
        return true;
    }
    const std::string& path = req.path;

    if (path == "/api/v1/config") {
        handle_config_update(req, res);
        return true;
    }
    if (path == "/api/v1/auth/key") {
        handle_api_key_update(req, res);
        return true;
    }
    if (path == "/api/v1/auth/logout") {
        handle_sign_out(req, res);
        return true;
    }
    if (path == "/api/v1/sign-on/scim") {
        handle_scim_start(req, res);
        return true;
    }
    if (path == "/api/v1/sign-on") {
        handle_sign_on_save(req, res);
        return true;
    }
    if (path.rfind("/api/v1/people/", 0) == 0) {
        handle_person_update(req, res, path.substr(std::string("/api/v1/people/").size()));
        return true;
    }
    if (path == "/api/v1/routes") {
        handle_route_save(req, res);
        return true;
    }
    if (path == "/api/v1/collections") {
        handle_collection_create(req, res);
        return true;
    }
    if (path.rfind("/api/v1/collections/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/collections/").size());
        const size_t slash = rest.find('/');
        const std::string id = rest.substr(0, slash);
        if (slash == std::string::npos) handle_collection_update(req, res, id);
        else if (rest.substr(slash) == "/documents") handle_document_add(req, res, id);
        else if (rest.substr(slash) == "/search") handle_document_search(req, res, id);
        else return false;
        return true;
    }
    if (path == "/mcp") {
        handle_mcp(req, res);
        return true;
    }
    if (path == "/api/v1/tools/call") {
        handle_tool_call(req, res);
        return true;
    }
    if (path == "/api/v1/tool-servers") {
        handle_tool_server_save(req, res);
        return true;
    }
    if (path.rfind("/api/v1/tool-servers/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/tool-servers/").size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos) return false;
        if (rest.substr(slash) == "/check") handle_tool_server_check(req, res, rest.substr(0, slash));
        else if (rest.substr(slash) == "/tools") handle_tool_server_choose(req, res, rest.substr(0, slash));
        else return false;
        return true;
    }
    if (path == "/api/v1/servers") {
        handle_server_save(req, res);
        return true;
    }
    if (path.rfind("/api/v1/servers/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/servers/").size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos || rest.substr(slash) != "/check") return false;
        handle_server_check(req, res, rest.substr(0, slash));
        return true;
    }
    if (path == "/api/v1/me/keys") {
        handle_own_key_create(req, res);
        return true;
    }
    if (path.rfind("/api/v1/me/keys/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/me/keys/").size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos || rest.substr(slash) != "/renew") return false;
        handle_own_key_renew(req, res, rest.substr(0, slash));
        return true;
    }
    if (path == "/api/v1/keys") {
        handle_key_create(req, res);
        return true;
    }
    if (path.rfind("/api/v1/keys/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/keys/").size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos) handle_key_update(req, res, rest);
        else if (rest.substr(slash) == "/renew") handle_key_renew(req, res, rest.substr(0, slash));
        else return false;
        return true;
    }
    if (path == "/api/v1/teams") {
        handle_team_create(req, res);
        return true;
    }
    if (path.rfind("/api/v1/teams/", 0) == 0) {
        handle_team_update(req, res, path.substr(std::string("/api/v1/teams/").size()));
        return true;
    }
    if (path == "/api/v1/guardrails") {
        handle_guardrails_save(req, res);
        return true;
    }
    if (path == "/api/v1/guardrails/test") {
        handle_guardrails_test(req, res);
        return true;
    }
    if (path == "/api/v1/traces") {
        handle_traces_save(req, res);
        return true;
    }
    if (path == "/api/v1/traces/test") {
        handle_traces_test(req, res);
        return true;
    }
    if (path == "/api/v1/model-downloads/token") {
        handle_hub_token_save(req, res);
        return true;
    }
    if (path == "/api/v1/model-downloads") {
        handle_download_start(req, res);
        return true;
    }
    if (path == "/api/v1/audit/forwarding") {
        handle_audit_forwarding_save(req, res);
        return true;
    }
    if (path == "/api/v1/audit/forwarding/test") {
        handle_audit_forwarding_test(req, res);
        return true;
    }
    if (path == "/api/v1/alerts") {
        handle_alerts_save(req, res);
        return true;
    }
    if (path == "/api/v1/alerts/webhooks") {
        handle_webhook_save(req, res, "");
        return true;
    }
    if (path.rfind("/api/v1/alerts/webhooks/", 0) == 0) {
        const std::string rest = path.substr(std::string("/api/v1/alerts/webhooks/").size());
        const size_t slash = rest.find('/');
        const std::string id = rest.substr(0, slash);
        if (id.empty()) return false;
        if (slash == std::string::npos) handle_webhook_save(req, res, id);
        else if (rest.substr(slash) == "/test") handle_webhook_test(req, res, id);
        else return false;
        return true;
    }
    if (path == "/api/v1/backup") {
        handle_backup_create(req, res);
        return true;
    }
    if (path == "/api/v1/backup/check") {
        handle_backup_check(req, res);
        return true;
    }
    if (path == "/api/v1/backup/restore") {
        handle_backup_restore(req, res);
        return true;
    }
    if (path == "/api/v1/server/restart") {
        handle_restart(req, res);
        return true;
    }

    // Model management POST routes
    if (path == "/api/v1/models/load") {
        handle_load_model(req, res);
        return true;
    }
    if (path == "/api/v1/models/switch") {
        handle_switch_model(req, res);
        return true;
    }
    if (path == "/api/v1/models/unload") {
        handle_unload_model(req, res);
        return true;
    }
    if (path == "/api/v1/models/scan" || path == "/models/scan") {
        handle_scan_folder(req, res);
        return true;
    }
    if (path == "/api/v1/models/cache/clear") {
        handle_cache_clear(req, res);
        return true;
    }

    if (path == "/v1/files") {
        handle_file_add(req, res);
        return true;
    }
    if (path == "/v1/batches") {
        handle_batch_create(req, res);
        return true;
    }
    if (path.rfind("/v1/batches/", 0) == 0) {
        const std::string rest = path.substr(std::string("/v1/batches/").size());
        const size_t slash = rest.find('/');
        if (slash == std::string::npos || rest.substr(slash) != "/cancel") return false;
        handle_batch_cancel(req, res, rest.substr(0, slash));
        return true;
    }

    return dispatch_model_request(req, res);
}

bool SnapLLMServer::dispatch_model_request(const httplib::Request& req, httplib::Response& res) {
    const std::string& path = req.path;
    if (path == "/v1/chat/completions") {
        handle_chat_completions(req, res);
        return true;
    }
    if (path == "/v1/completions") {
        handle_completions(req, res);
        return true;
    }
    if (path == "/v1/responses") {
        handle_responses(req, res);
        return true;
    }
    if (path == "/v1/embeddings") {
        handle_embeddings(req, res);
        return true;
    }
    if (path == "/v1/images/generations") {
        handle_images(req, res);
        return true;
    }
    if (path == "/v1/audio/transcriptions") {
        handle_transcription(req, res);
        return true;
    }
    if (path == "/v1/audio/speech") {
        handle_speech(req, res);
        return true;
    }
    if (path == "/v1/rerank" || path == "/v2/rerank") {
        handle_rerank(req, res);
        return true;
    }
    if (path == "/v1/messages") {
        handle_messages(req, res);
        return true;
    }

    // Generation POST routes
    if (path == "/api/v1/generate") {
        handle_generate(req, res);
        return true;
    }
    if (path == "/api/v1/generate/batch") {
        handle_generate_batch(req, res);
        return true;
    }

    // Context POST routes
    if (path == "/api/v1/contexts/ingest") {
        handle_context_ingest(req, res);
        return true;
    }
    // Context routes with ID patterns
    if (path.rfind("/api/v1/contexts/", 0) == 0) {
        // Extract context_id from paths like /api/v1/contexts/{id}/query
        std::string suffix = path.substr(17); // Remove "/api/v1/contexts/"
        size_t slash_pos = suffix.find('/');
        if (slash_pos != std::string::npos) {
            std::string context_id = suffix.substr(0, slash_pos);
            std::string action = suffix.substr(slash_pos + 1);
            if (action == "query") {
                handle_context_query(req, res, context_id);
                return true;
            }
            if (action == "promote") {
                handle_context_promote(req, res, context_id);
                return true;
            }
            if (action == "demote") {
                handle_context_demote(req, res, context_id);
                return true;
            }
        }
        return false;
    }

    // Diffusion POST routes
    if (path == "/api/v1/diffusion/generate") {
        handle_diffusion_generate(req, res);
        return true;
    }
    if (path == "/api/v1/diffusion/video") {
        handle_diffusion_video(req, res);
        return true;
    }

    // Vision POST routes
    if (path == "/api/v1/vision/generate") {
        handle_vision_generate(req, res);
        return true;
    }

    return false;
}

namespace {
struct AuditedRequest {
    const char* method;
    const char* path;          ///< Ends in "/" if the target follows
    const char* action;
};
constexpr AuditedRequest kAuditedRequests[] = {
    {"POST", "/api/v1/config", "config.update"},
    {"POST", "/api/v1/auth/key", "admin_key.replace"},
    {"POST", "/api/v1/auth/logout", "sign_out"},
    {"POST", "/api/v1/sign-on", "sign_on.save"},
    {"POST", "/api/v1/sign-on/scim", "scim.start"},
    {"DELETE", "/api/v1/sign-on/scim", "scim.stop"},
    {"POST", "/api/v1/people/", "person.update"},
    {"POST", "/api/v1/server/restart", "server.restart"},
    {"POST", "/api/v1/me/keys", "personal_key.create"},
    {"POST", "/api/v1/me/keys/", "personal_key.renew"},
    {"DELETE", "/api/v1/me/keys/", "personal_key.delete"},
    {"POST", "/api/v1/keys", "key.create"},
    {"POST", "/api/v1/keys/", "key.update"},
    {"DELETE", "/api/v1/keys/", "key.delete"},
    {"POST", "/api/v1/teams", "team.create"},
    {"POST", "/api/v1/teams/", "team.update"},
    {"DELETE", "/api/v1/teams/", "team.delete"},
    {"POST", "/api/v1/guardrails", "guardrails.save"},
    {"DELETE", "/api/v1/saved-replies", "saved_replies.clear"},
    {"POST", "/api/v1/traces", "traces.save"},
    {"POST", "/api/v1/audit/forwarding", "audit_forwarding.save"},
    {"POST", "/api/v1/alerts", "alerts.save"},
    {"POST", "/api/v1/alerts/webhooks", "webhook.create"},
    {"POST", "/api/v1/alerts/webhooks/", "webhook.update"},
    {"DELETE", "/api/v1/alerts/webhooks/", "webhook.delete"},
    {"POST", "/api/v1/routes", "route.save"},
    {"DELETE", "/api/v1/routes/", "route.delete"},
    {"POST", "/api/v1/collections", "collection.create"},
    {"POST", "/api/v1/collections/", "collection.update"},
    {"DELETE", "/api/v1/collections/", "collection.delete"},
    {"POST", "/api/v1/tool-servers", "tool_server.save"},
    {"POST", "/api/v1/tool-servers/", "tool_server.allow"},
    {"DELETE", "/api/v1/tool-servers/", "tool_server.delete"},
    {"POST", "/api/v1/servers", "server.save"},
    {"DELETE", "/api/v1/servers/", "server.delete"},
    {"POST", "/api/v1/backup", "backup.create"},
    {"POST", "/api/v1/backup/restore", "backup.restore"},
    {"POST", "/api/v1/model-downloads", "model.download"},
    {"POST", "/api/v1/model-downloads/token", "hugging_face_token.save"},
    {"DELETE", "/api/v1/model-downloads/token", "hugging_face_token.delete"},
    {"DELETE", "/api/v1/model-downloads/", "model.download_remove"},
    {"POST", "/api/v1/models/load", "model.load"},
    {"POST", "/api/v1/models/switch", "model.switch"},
    {"POST", "/api/v1/models/unload", "model.unload"},
    {"DELETE", "/api/v1/models/", "model.unload"},
    {"POST", "/api/v1/contexts/ingest", "context.create"},
    {"DELETE", "/api/v1/contexts/", "context.delete"},
};

/// What everybody who uses models may do, to things of their own.
bool is_everyday_change(const std::string& action) {
    for (const char* start : {"collection.", "document.", "personal_key.", "sign_out"}) {
        if (action.rfind(start, 0) == 0) return true;
    }
    return false;
}

/// Who was given which role or team must be easy to find.
std::string audit_role(const json& body, const ApiKeyStore& keys) {
    if (!body.is_object()) return {};
    const auto role = body.contains("role") && body["role"].is_string()
        ? parse_role(body["role"].get<std::string>()) : std::nullopt;
    std::string text = role ? std::string(", role ") + role_name(*role) : "";
    std::string team;
    std::string ignored;
    if (body.contains("team") && read_team(body, team, ignored)) {
        const auto known = keys.team(team);
        text += team.empty() ? ", no team" : known ? ", team " + known->name : ", unknown team";
    }
    return text;
}

/// When and from where a key works after a change, read from the reply: a request can ask for
/// something else, and could have a secret in a wrong field.
std::string audit_access(const json& body, const json& reply, bool renewed) {
    std::string text;
    if (!body.is_object() || !reply.is_object() || !reply.contains("key")) return text;
    const json& key = reply["key"];
    const auto date = [](const json& value) -> std::string {
        const auto time = static_cast<std::time_t>(value.get<int64_t>());
        std::tm parts{};
#ifdef _WIN32
        const bool valid = gmtime_s(&parts, &time) == 0;
#else
        const bool valid = gmtime_r(&time, &parts) != nullptr;
#endif
        char shown[40]{};
        return valid && std::strftime(shown, sizeof(shown), "%Y-%m-%d %H:%M UTC", &parts) > 0 ? shown : value.dump();
    };
    if (body.contains("expires_at")) {
        text += key["expires_at"].is_null() ? ", never expires" : ", expires " + date(key["expires_at"]);
    }
    if (body.contains("allowed_networks")) {
        const json& networks = key["allowed_networks"];
        constexpr size_t kMaxShown = 5;
        text += networks.empty() ? ", from everywhere" : ", from";
        for (size_t i = 0; i < std::min(networks.size(), kMaxShown); ++i) text += " " + networks[i].get<std::string>();
        if (networks.size() > kMaxShown) text += " and " + std::to_string(networks.size() - kMaxShown) + " more";
    }
    if (renewed) text += key["old_key"].is_null() ? ", old key ended" : ", old key works until " + date(key["old_key"]["works_until"]);
    else if (body.value("stop_old_key", json()) == json(true)) text += ", old key stopped";
    return text;
}

/// Limits are no secret, and who raised one must be easy to find.
std::string audit_limits(const json& body) {
    std::string text;
    if (!body.is_object()) return text;
    for (const char* field : {"requests_per_minute", "tokens_per_day", "tokens_per_month", "allow_cloud", "cost_per_month"}) {
        if (body.contains(field) && (body[field].is_number() || body[field].is_boolean())) {
            text += std::string(", ") + field + " " + body[field].dump();
        }
    }
    if (body.contains("allowed_models") && body["allowed_models"].is_array()) {
        text += body["allowed_models"].empty() ? ", all models" : ", " + std::to_string(body["allowed_models"].size()) + " allowed models";
    }
    if (body.contains("tool_servers") && body["tool_servers"].is_array()) {
        text += body["tool_servers"].empty() ? ", no tools" : ", tools of";
        for (const auto& server : body["tool_servers"]) if (server.is_string()) text += " " + server.get<std::string>();
    }
    return text;
}

/// Where alerts go must be easy to find. The rest of the address can be a secret.
std::string audit_webhook(const json& body) {
    std::string text;
    if (!body.is_object()) return text;
    if (body.contains("url") && body["url"].is_string()) text += ", to " + alerts::shown_address(body["url"].get<std::string>());
    if (body.contains("format") && body["format"].is_string()) text += ", format " + body["format"].get<std::string>();
    if (body.contains("topics") && body["topics"].is_array()) {
        text += ", topics";
        for (const auto& topic : body["topics"]) {
            if (topic.is_string()) text += " " + topic.get<std::string>();
        }
    }
    if (body.contains("enabled") && body["enabled"].is_boolean()) text += body["enabled"].get<bool>() ? ", active" : ", paused";
    if (body.contains("new_signing_secret") && body["new_signing_secret"] == json(true)) text += ", new signing secret";
    return text;
}

/// Where the server is and what it may do, without the path, which can have a secret.
std::string audit_tool_server(const json& body) {
    std::string text;
    if (body.contains("previous_name") && body["previous_name"].is_string()) text += ", before " + body["previous_name"].get<std::string>().substr(0, 32);
    if (body.contains("url") && body["url"].is_string()) text += ", at " + alerts::shown_address(body["url"].get<std::string>());
    if (body.contains("internet") && body["internet"] == json(true)) text += ", internet";
    if (body.contains("enabled") && body["enabled"] == json(false)) text += ", off";
    if (body.contains("api_key") && body["api_key"].is_string()) text += body["api_key"] == json("") ? ", without a key" : ", new key";
    return text;
}

/// Names what a request is about. Values are left out, except for names, roles, teams and limits.
std::string audit_target(const httplib::Request& req, const std::string& action, const ApiKeyStore& keys) {
    const json body = json::parse(req.body, nullptr, false);
    if (!body.is_object()) return {};
    if (action == "config.update") {
        std::string fields;
        for (const auto& [name, value] : body.items()) {
            if (!value.is_object()) {
                fields += (fields.empty() ? "" : ", ") + name;
                continue;
            }
            for (const auto& setting : value.items()) fields += (fields.empty() ? "" : ", ") + setting.key();
        }
        return fields;
    }
    if (action == "admin_key.replace" || action == "hugging_face_token.save") return {};
    if (action == "guardrails.save") {
        std::string changes;
        const auto add = [&changes](const std::string& change) { changes += (changes.empty() ? "" : ", ") + change; };
        // Only known names, since a word that is entered in the wrong place must not get into the log
        if (body.contains("applies_to") && body["applies_to"].is_string() && guardrails::parse_reach(body["applies_to"].get<std::string>())) {
            add("models " + body["applies_to"].get<std::string>());
        }
        if (body.contains("rules") && body["rules"].is_object()) {
            for (const auto& [rule, value] : body["rules"].items()) {
                const bool known = std::find(std::begin(guardrails::kRuleNames), std::end(guardrails::kRuleNames), rule) != std::end(guardrails::kRuleNames);
                if (known && value.is_string() && guardrails::parse_action(value.get<std::string>())) add(rule + " " + value.get<std::string>());
            }
        }
        // Not the words, since more people can read the log
        if (body.contains("words") && body["words"].is_array()) add(std::to_string(body["words"].size()) + " words");
        return changes;
    }
    if (action == "model.download") {
        const auto text = [&](const char* name) { return body.contains(name) && body[name].is_string() ? body[name].get<std::string>() : std::string(); };
        return text("repository") + " " + text("file");
    }
    if (action == "traces.save" || action == "audit_forwarding.save") {  // Never the headers, which can have an API key
        std::string changes = body.contains("enabled") && body["enabled"].is_boolean() ? (body["enabled"].get<bool>() ? "on" : "off") : "changed";
        if (body.contains("headers")) changes += ", headers";
        if (body.contains("url") && body["url"].is_string()) changes += ", to " + alerts::shown_address(body["url"].get<std::string>());
        return changes;
    }
    if (action == "alerts.save") {
        const bool number = body.contains("warn_at_percent") && body["warn_at_percent"].is_number_integer();
        return number ? "warn_at_percent " + body["warn_at_percent"].dump() : "";
    }
    if (action == "sign_on.save") {
        std::string target = body.contains("name") && body["name"].is_string() ? body["name"].get<std::string>() : "changed";
        target += audit_role(body, keys) + audit_limits(body);
        constexpr size_t kMaxRules = 20;
        const json rules = body.value("rules", json::array());
        for (size_t i = 0; rules.is_array() && i < rules.size(); ++i) {
            if (i == kMaxRules) return target + " and " + std::to_string(rules.size() - i) + " more rules";
            if (!rules[i].is_object() || !rules[i].contains("match") || !rules[i]["match"].is_string()) continue;
            target += "; " + rules[i]["match"].get<std::string>() + audit_role(rules[i], keys);
        }
        return target;
    }
    if (action == "backup.restore") {
        std::string parts;
        if (!body.contains("parts") || !body["parts"].is_array()) return parts;
        for (const auto& part : body["parts"]) {
            if (part.is_string()) parts += (parts.empty() ? "" : ", ") + part.get<std::string>();
        }
        return parts;
    }
    for (const char* field : {"name", "model_id", "model", "context_id"}) {
        if (!body.contains(field) || !body[field].is_string()) continue;
        std::string target = body[field].get<std::string>();
        if (action == "key.create") target += audit_role(body, keys);
        if (action == "team.create") target += audit_limits(body);
        if (action == "webhook.create") target += audit_webhook(body);
        if (action == "tool_server.save") target += audit_tool_server(body);
        return target;
    }
    return {};
}
}  // namespace

void SnapLLMServer::audit_request(const httplib::Request& req, const httplib::Response& res) {
    if (current_key_id.empty()) return;  // Refused keys are recorded where they are checked
    const bool readable = json_size_problem(req.body).empty();   // Nobody else may have checked it: the role comes first
    for (const auto& known : kAuditedRequests) {
        const std::string path = known.path;
        const bool has_target = path.back() == '/';
        if (req.method != known.method ||
            (has_target ? req.path.rfind(path, 0) != 0 : req.path != path)) continue;
        std::string action = known.action;
        std::string target = has_target ? req.path.substr(path.size()) : readable ? audit_target(req, action, *api_keys_) : "";
        if (!readable) return record_change({{}, action, target, current_key_id, client_of(req).text, res.get_header_value("X-Request-Id"), res.status});
        if (action.rfind("collection.", 0) == 0) {
            // Only ids: others can read the log, and names may be private
            const auto part = target.find('/');
            if (action == "collection.create") {
                const json reply = json::parse(res.body, nullptr, false);
                target = res.status == 201 && reply.is_object() ? reply["collection"].value("id", "") : "";
            } else if (part != std::string::npos) {
                if (target.substr(part) == "/search") return;  // Changes nothing
                action = req.method == "POST" ? "document.add" : "document.delete";
                target.erase(part, req.method == "POST" ? std::string::npos : std::string("/documents").size());
            }
        }
        if (action == "personal_key.renew" || action == "personal_key.delete") {
            if (const auto part = target.find('/'); part != std::string::npos) target.erase(part);
            const json reply = json::parse(res.body, nullptr, false);
            if (res.status == 200 && reply.contains("name")) target += " " + reply["name"].get<std::string>();
            if (res.status == 200 && reply.contains("key")) target += " " + reply["key"]["name"].get<std::string>();
        }
        if (action == "key.create" || action == "personal_key.create") {
            target += audit_access(json::parse(req.body, nullptr, false), json::parse(res.body, nullptr, false), false);
        }
        if (path == "/api/v1/keys/" && target.rfind("key_", 0) == 0) {
            if (const auto part = target.find('/'); part != std::string::npos) {
                if (target.substr(part) != "/renew") return;  // There is no such request
                target.erase(part);
                action = "key.renew";
            }
            const std::string name = api_keys_->name_of(target);
            if (name != target) target += " " + name;
            else if (req.method == "DELETE" && res.status == 200) {  // Nothing is kept of a personal key
                target += " " + json::parse(res.body, nullptr, false).value("name", "");
            }
            if (req.method == "POST") {
                const json body = json::parse(req.body, nullptr, false);
                if (action != "key.renew") target += audit_role(body, *api_keys_);
                target += audit_access(body, json::parse(res.body, nullptr, false), action == "key.renew");
            }
        }
        if (path == "/api/v1/teams/" && target.rfind("team_", 0) == 0) {
            const std::string name = api_keys_->team_name_of(target);
            if (name != target) target += " " + name;
            const json body = json::parse(req.body, nullptr, false);
            if (body.is_object() && body.contains("enabled") && body["enabled"].is_boolean()) {
                target += body["enabled"].get<bool>() ? ", active" : ", paused";
            }
            target += audit_limits(body);
        }
        if (path == "/api/v1/alerts/webhooks/") {
            if (const auto webhook = alerts_->get(target.substr(0, target.find('/')))) target += " " + webhook->name;
            if (target.find('/') != std::string::npos) return;  // A test changes nothing
            if (req.method == "POST") {
                target += audit_webhook(json::parse(req.body, nullptr, false));
            } else if (const json reply = json::parse(res.body, nullptr, false); reply.is_object() && res.status == 200) {
                target += " " + reply.value("name", "");
            }
        }
        if (path == "/api/v1/tool-servers/" && req.method == "POST") {
            const auto part = target.find('/');
            if (part == std::string::npos || target.substr(part) != "/tools") return;  // Asking for its tools changes nothing
            target.erase(part);
            const json body = json::parse(req.body, nullptr, false);
            const auto add = [&](const char* what, const json& list) {
                if (!list.is_structured() || list.empty()) return;
                target += std::string(", ") + what + " " + std::to_string(list.size()) + ":";
                constexpr size_t kMaxBytes = 100;  // An entry has room for 300
                size_t bytes = 0;
                size_t names = 0;
                for (const auto& item : list.items()) {
                    const std::string name = list.is_object() ? item.key() : item.value().is_string() ? item.value().get<std::string>() : "?";
                    if (names > 0 && bytes + name.size() + 1 > kMaxBytes) break;
                    ++names;
                    bytes += name.size() + 1;
                    target += " " + name.substr(0, kMaxBytes);
                }
                if (names < list.size()) target += " and " + std::to_string(list.size() - names) + " more";
            };
            if (body.is_object()) {
                add("allowed", body.value("allow", json()));
                add("not allowed", body.value("forbid", json()));
            }
        }
        if (action == "model.download_remove" && res.status == 200) {
            const json reply = json::parse(res.body, nullptr, false);
            if (reply.contains("download")) target = reply["download"].value("repository", "") + " " + reply["download"].value("file", "");
        }
        if (path == "/api/v1/people/") {
            if (const auto person = sign_on_->person(target)) {
                target += " " + person->label() + (person->blocked ? " (blocked)" : " (not blocked)");
            }
        }
        return record_change({{}, action, target, current_key_id, client_of(req).text,
                              res.get_header_value("X-Request-Id"), res.status});
    }
}

/// Entries that others than admins can cause at will go to the other log, and only so many per minute.
/// Otherwise anyone with a key could push out the entries about changes, which only keep 25 MB.
void SnapLLMServer::record_change(AuditEntry entry) {
    const bool refused = entry.status >= 400;
    const bool everyday = is_everyday_change(entry.action);
    if (current_is_admin || (!refused && !everyday)) {
        audit_log_->add(std::move(entry));
        return;
    }
    if (entry.action == "sign_out" && !sign_on_->person(entry.actor)) return;  // A key has nothing to end
    const auto count = (refused ? refused_changes_ : everyday_changes_).add(entry.actor);
    if (count.retry_after > 0) {
        if (!count.report) return;
        entry.action = "access.not_listed";
        entry.target = refused ? "more refused requests in this minute" : "more changes to documents and own keys in this minute";
    }
    tool_log_->add(std::move(entry));
}

void SnapLLMServer::setup_routes() {
    LogLine() << "[Server] Registering routes..." << std::endl;

    // =========================================================================
    // WORKAROUND: Use catch-all POST handler due to httplib routing bug
    // When many routes are registered, individual POST routes return 404.
    // Using a single regex catch-all that manually routes works.
    // =========================================================================

    svr_->Post(R"(/(.*))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!dispatch_post(req, res)) {
            send_error(res, "Not found: " + req.path, "not_found", 404);
        }
    });
    svr_->Options(R"(/(.*))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        if (req.get_header_value("Origin").empty()) {
            send_error(res, "CORS preflight requires an allowed Origin", "forbidden", 403);
            return;
        }
        res.status = 204;
        res.set_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
        res.set_header(
            "Access-Control-Allow-Headers",
            "Content-Type, Authorization, X-API-Key, Cache-Control");
        res.set_header("Access-Control-Max-Age", "600");
    });

    LogLine() << "[Server] Registered catch-all POST handler" << std::endl;

    // =========================================================================
    // ALL GET ROUTES
    // =========================================================================

    // API info endpoint (always available)
    svr_->Get("/api", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        json response = {
            {"name", "SnapLLM API"},
            {"version", SNAPLLM_VERSION},
            {"status", "running"},
            {"description", "Local multi-model LLM inference with resident model selection"},
            {"endpoints", {
                {"health", "/health"},
                {"models", "/api/v1/models"},
                {"load_model", "/api/v1/models/load"},
                {"switch_model", "/api/v1/models/switch"},
                {"chat", "/v1/chat/completions"},
                {"generate", "/api/v1/generate"},
                {"vision", "/api/v1/vision/generate"},
                {"diffusion", "/api/v1/diffusion/generate"}
            }}
        };
        send_json(res, dump_response(response));
    });

    // Root path - serve Web UI index.html if available, otherwise API info
    svr_->Get("/", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        if (!config_.ui_dir.empty()) {
            auto index_path = fs::path(config_.ui_dir) / "index.html";
            if (fs::exists(index_path)) {
                std::ifstream file(index_path, std::ios::binary);
                if (file) {
                    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
                    res.set_content(content, "text/html");
                    return;
                }
            }
        }
        // Fallback: JSON API info
        json response = {
            {"name", "SnapLLM API"},
            {"version", SNAPLLM_VERSION},
            {"status", "running"},
            {"description", "Local multi-model LLM inference with resident model selection"},
            {"ui", config_.ui_dir.empty() ? "not configured" : "enabled at /"},
            {"endpoints", {
                {"health", "/health"},
                {"models", "/api/v1/models"},
                {"load_model", "/api/v1/models/load"},
                {"switch_model", "/api/v1/models/switch"},
                {"chat", "/v1/chat/completions"},
                {"generate", "/api/v1/generate"},
                {"vision", "/api/v1/vision/generate"},
                {"diffusion", "/api/v1/diffusion/generate"}
            }}
        };
        send_json(res, dump_response(response));
    });
    svr_->Get("/health", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        handle_health(req, res);
    });
    svr_->Get("/v1/health", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        handle_health(req, res);
    });

    // Needs no key, so that tools can import it from its address; it is the same for everyone
    svr_->Get("/api/v1/openapi.json", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        res.set_content(reinterpret_cast<const char*>(kOpenApi), kOpenApiSize, MIMETYPE_JSON);
    });

    // Config and recommendations endpoints for Settings page
    svr_->Get("/api/v1/config", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        const auto gate = inference_gate_.state();
        std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
        json response = editable_config_json(config_);
        response["max_active_inferences"] = gate.limit;
        response.update(json{
            {"status", "success"},
            {"config_path", config_.config_path},
            {"instance_id", instance_id_},
            {"saved", editable_config_json(saved_config_)},
            {"restart_required_fields", pending_restart_fields(saved_config_, config_)},
            {"restart_supported", config_.restart_supported},
            {"launch_managed_fields", config_.launch_managed_fields},
            {"auth", {
                {"required", !config_.api_key.empty()},
                {"source", config_.api_key.empty() ? "none"
                    : config_.api_key_from_environment ? "environment" : "generated"}
            }},
            {"https", https_json()},
            {"cannot_write", cannot_write_},
            {"scheduler", {
                {"max_active_inferences", gate.limit},
                {"active_inferences", gate.active},
                {"active_chats", gate.grouped},
                {"waiting_inferences", gate.waiting},
                {"queue_limit", std::min(config_.max_concurrent_requests * 8, 256)}
            }},
            {"features", {
                {"llm", true},
#ifdef SNAPLLM_HAS_DIFFUSION
                {"diffusion", true},
#else
                {"diffusion", false},
#endif
#ifdef SNAPLLM_HAS_MULTIMODAL
                {"vision", true},
#else
                {"vision", false},
#endif
                {"video", false}
            }}
        });
        send_json(res, dump_response(response));
    });

    // Docker Compose publishes the port only on this computer, but the server cannot see
    // that, and a request can claim any Host. So the web UI gets the key without asking
    // the user only if the Compose file says so. A key that somebody chose is never
    // returned, nor anything if a proxy or single sign-on shows that others can connect.
    svr_->Get("/api/v1/auth/bootstrap", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        const char* guard = std::getenv("SNAPLLM_NETWORK_GUARD");
        const char* share = std::getenv("SNAPLLM_SHARE_LOCAL_KEY");
        const std::string api_key = current_api_key();
        const bool proxied = req.has_header("Forwarded") || req.has_header("X-Forwarded-For") ||
                             req.has_header("X-Real-IP") || req.has_header("Via");
        // The published port is loopback-only, so a genuine caller always uses
        // a loopback name. Anything else may be a DNS-rebinding web page. The
        // host port can differ from the container port, so ignore it here.
        std::string host = req.get_header_value("Host");
        if (const auto colon = host.rfind(':');
            colon != std::string::npos && host.find(']', colon) == std::string::npos) {
            host.resize(colon);
        }
        if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
            host = host.substr(1, host.size() - 2);
        }
        if (!guard || std::string_view(guard) != "loopback-port-publish" ||
            !share || std::string_view(share) != "1" || config_.api_key_from_environment ||
            certificate_ ||  // Made for a network, and the port may be published there
            proxied || sign_on_->enabled() || api_key.empty() || !security::is_loopback_host(host)) {
            send_error(res, "This server does not hand out its API key. Enter it in the web UI.", "forbidden", 403);
            return;
        }
        send_json(res, json{{"status", "success"}, {"api_key", api_key}}.dump());
    });
    svr_->Get("/api/v1/auth/methods", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, false)) handle_auth_methods(req, res);
    });
    svr_->Get("/api/v1/auth/login", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, false)) handle_sign_in(req, res);
    });
    svr_->Get("/api/v1/auth/callback", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, false)) handle_sign_in_callback(req, res);
    });
    svr_->Get("/api/v1/sign-on", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, true)) handle_sign_on_get(req, res);
    });
    svr_->Delete("/api/v1/sign-on/scim", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, true)) handle_scim_stop(req, res);
    });
    // POST has a handler of its own for all paths
    const auto scim = [this](const httplib::Request& req, httplib::Response& res) { handle_scim(req, res); };
    svr_->Get(R"(/scim/v2/(.*))", scim);
    svr_->Put(R"(/scim/v2/(.*))", scim);
    svr_->Patch(R"(/scim/v2/(.*))", scim);
    svr_->Delete(R"(/scim/v2/(.*))", scim);
    svr_->Get("/api/v1/people", [this](const httplib::Request& req, httplib::Response& res) {
        if (authorize_request(req, res, true)) handle_people_list(req, res);
    });
    svr_->Get("/api/v1/config/recommendations", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        const uint64_t memory = computer_memory();
        const size_t total_ram_mb = memory > 0 ? static_cast<size_t>(memory / (1024 * 1024)) : 32768;
        size_t recommended_budget = (total_ram_mb * 70) / 100;  // 70% of RAM
        int max_concurrent = static_cast<int>(total_ram_mb / 8192);  // 8GB per model estimate
        if (max_concurrent < 1) max_concurrent = 1;
        if (max_concurrent > 10) max_concurrent = 10;

        json response = {
            {"status", "success"},
            {"recommended_ram_budget_mb", recommended_budget},
            {"recommended_strategy", total_ram_mb > 32768 ? "performance" : "balanced"},
            {"total_ram_gb", total_ram_mb / 1024.0},
            {"max_concurrent_models", max_concurrent}
        };
        send_json(res, dump_response(response));
    });
    // Server metrics endpoint for Dashboard
    svr_->Get("/api/v1/server/metrics", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_server_metrics(req, res);
    });
    svr_->Get("/api/v1/metrics", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_prometheus(req, res);
    });
    svr_->Get("/api/v1/me", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_me(req, res);
    });
    svr_->Get("/api/v1/teams", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_teams_list(req, res);
    });
    svr_->Get("/api/v1/saved-replies", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_saved_replies(req, res);
    });
    svr_->Delete("/api/v1/saved-replies", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_saved_replies_clear(req, res);
    });
    svr_->Get("/api/v1/guardrails", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_guardrails_get(req, res);
    });
    svr_->Get("/api/v1/traces", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_traces_get(req, res);
    });
    svr_->Get("/api/v1/audit/forwarding", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_audit_forwarding_get(req, res);
    });
    svr_->Get("/api/v1/alerts", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_alerts_get(req, res);
    });
    svr_->Get("/api/v1/keys", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_keys_list(req, res);
    });
    svr_->Get("/api/v1/routes", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_routes_list(req, res);
    });
    svr_->Get("/api/v1/collections", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_collections_list(req, res);
    });
    svr_->Get(R"(/api/v1/collections/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_collection_get(req, res, req.matches[1]);
    });
    svr_->Get("/v1/files", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_files_list(req, res);
    });
    svr_->Get(R"(/v1/files/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_file_get(req, res, req.matches[1]);
    });
    svr_->Get(R"(/v1/files/([^/]+)/content)", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_file_content(req, res, req.matches[1]);
    });
    svr_->Delete(R"(/v1/files/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_file_delete(req, res, req.matches[1]);
    });
    svr_->Get("/v1/batches", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_batches_list(req, res);
    });
    svr_->Get(R"(/v1/batches/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_batch_get(req, res, req.matches[1]);
    });
    svr_->Delete(R"(/v1/batches/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_batch_delete(req, res, req.matches[1]);
    });
    svr_->Get("/api/v1/tools", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_tools_list(req, res);
    });
    svr_->Get("/api/v1/tool-servers", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_tool_servers_list(req, res);
    });
    svr_->Delete(R"(/api/v1/tool-servers/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_tool_server_delete(req, res, req.matches[1]);
    });
    // Newer programs only send requests here. Older ones ask for a stream, which is not offered
    const auto only_post = [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, false)) return;
        res.set_header("Allow", "POST");
        send_error(res, "Use POST", "invalid_request_error", 405);
    };
    svr_->Get("/mcp", only_post);
    svr_->Delete("/mcp", only_post);
    svr_->Get("/api/v1/servers", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_servers_list(req, res);
    });
    svr_->Get("/api/v1/model-downloads", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_downloads_get(req, res);
    });
    svr_->Get("/api/v1/model-downloads/search", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_downloads_search(req, res);
    });
    svr_->Get("/api/v1/model-downloads/files", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_downloads_files(req, res);
    });
    svr_->Get("/api/v1/model-downloads/suggestions", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_model_suggestions(req, res);
    });
    svr_->Delete("/api/v1/model-downloads/token", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_hub_token_delete(req, res);
    });
    svr_->Delete(R"(/api/v1/model-downloads/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_download_delete(req, res, req.matches[1]);
    });
    svr_->Get("/api/v1/audit", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_audit(req, res);
    });
    svr_->Get("/api/v1/audit/check", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_audit_check(req, res);
    });
    svr_->Get("/api/v1/usage", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_usage(req, res);
    });
    svr_->Get("/v1/models", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_models_openai(req, res);
    });
    svr_->Get("/api/v1/models", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_models_extended(req, res);
    });
    svr_->Get("/api/v1/models/", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_models_extended(req, res);
    });
    svr_->Get("/api/v1/models/cache/stats", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_cache_stats(req, res);
    });
    svr_->Get("/api/v1/contexts", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_context_list(req, res);
    });
    svr_->Get("/api/v1/contexts/stats", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_context_stats(req, res);
    });
    svr_->Get(R"(/api/v1/contexts/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        std::string context_id = req.matches[1];
        handle_context_get(req, res, context_id);
    });
    svr_->Get("/ws/stream", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_websocket_upgrade(req, res);
    });

#ifdef SNAPLLM_HAS_DIFFUSION
    svr_->Get(R"(/api/v1/images/([^/]+\.png))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        std::string filename = req.matches[1];
        const fs::path images_dir = fs::path(config_.workspace_root) / "images";
        auto filepath = security::canonical_path_within_root(
            images_dir, images_dir / filename);
        if (!filepath || !fs::exists(*filepath)) {
            send_error(res, "Image not found: " + filename, "not_found", 404);
            return;
        }
        const auto file_size = limits::bounded_regular_file_size(*filepath);
        if (!file_size) {
            send_error(res, "Image is not a bounded regular file", "invalid_asset", 413);
            return;
        }
        std::ifstream file(*filepath, std::ios::binary);
        if (!file) {
            send_error(res, "Failed to read image", "server_error", 500);
            return;
        }
        std::vector<char> buffer(static_cast<std::size_t>(*file_size));
        if (!buffer.empty() &&
            !file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()))) {
            send_error(res, "Failed to read image", "server_error", 500);
            return;
        }
        res.set_content(buffer.data(), buffer.size(), "image/png");
    });
    svr_->Get(R"(/api/v1/videos/([^/]+)/([^/]+\.png))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        std::string video_id = req.matches[1];
        std::string filename = req.matches[2];
        const fs::path videos_dir = fs::path(config_.workspace_root) / "videos";
        auto filepath = security::canonical_path_within_root(
            videos_dir, videos_dir / video_id / filename);
        if (!filepath || !fs::exists(*filepath)) {
            send_error(res, "Frame not found: " + filename, "not_found", 404);
            return;
        }
        const auto file_size = limits::bounded_regular_file_size(*filepath);
        if (!file_size) {
            send_error(res, "Frame is not a bounded regular file", "invalid_asset", 413);
            return;
        }
        std::ifstream file(*filepath, std::ios::binary);
        if (!file) {
            send_error(res, "Failed to read frame", "server_error", 500);
            return;
        }
        std::vector<char> buffer(static_cast<std::size_t>(*file_size));
        if (!buffer.empty() &&
            !file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()))) {
            send_error(res, "Failed to read frame", "server_error", 500);
            return;
        }
        res.set_content(buffer.data(), buffer.size(), "image/png");
    });
#endif

    LogLine() << "[Server] Registered all GET routes" << std::endl;

    // =========================================================================
    // DELETE ROUTES
    // =========================================================================

    svr_->Delete(R"(/api/v1/models/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        const auto decoded_name = decode_model_path_component(req.matches[1].str());
        if (!decoded_name) {
            send_error(res, "Invalid model identifier", "invalid_request_error", 400);
            return;
        }
        std::string name = *decoded_name;
        LogLine() << "[Server] DELETE model request (" << name.size()
                  << " identifier bytes)" << std::endl;

        bool unloaded = false;
        std::string model_type = "llm";

#ifdef SNAPLLM_HAS_DIFFUSION
        // Check if this is a diffusion model first
        auto* diffusion_bridge = get_diffusion_bridge(config_.workspace_root);
        auto loaded_diffusion = diffusion_bridge->get_loaded_models();

        if (diffusion_bridge->is_model_loaded(name)) {
            LogLine() << "[Server] Found in diffusion bridge, unloading..." << std::endl;
            diffusion_bridge->unload_model(name);
            unloaded = true;
            model_type = "diffusion";
            LogLine() << "[Server] Unloaded diffusion model: " << name << std::endl;
        } else {
            LogLine() << "[Server] Not found in diffusion bridge" << std::endl;
        }
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
        if (!unloaded && get_multimodal_bridge()->get_model_name() == name) {
            get_multimodal_bridge()->unload();
            unloaded = true;
            model_type = "vision";
            LogLine() << "[Server] Unloaded vision model: " << name << std::endl;
        }
#endif

        if (const auto kind = unloaded ? std::nullopt : speech_->find(name)) {
            unloaded = speech_->unload(name);
            model_type = *kind == SpeechKind::Listens ? "transcription" : "speech";
            LogLine() << "[Server] Unloaded speech model: " << name << std::endl;
        }

        // If not a diffusion or vision model, try unloading from LLM manager
        if (!unloaded) {
            LogLine() << "[Server] Checking LLM manager for: " << name << std::endl;
            if (manager_->is_loaded(name)) {
                manager_->unload_model(name);
                replies_.forget(name);
                unloaded = true;
                LogLine() << "[Server] Unloaded LLM model: " << name << std::endl;
            } else {
                LogLine() << "[Server] Not found in LLM manager either" << std::endl;
            }
        }

        if (unloaded) {
            json response = {
                {"status", "success"},
                {"message", "Model unloaded: " + name},
                {"model_type", model_type},
                {"current_model", manager_->get_current_model()}
            };
            send_json(res, dump_response(response));
        } else {
            send_error(res, "Model not found: " + name, "not_found", 404);
        }
    });
    svr_->Delete(R"(/api/v1/contexts/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        std::string context_id = req.matches[1];
        handle_context_delete(req, res, context_id);
    });

    svr_->Delete(R"(/api/v1/collections/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_collection_delete(req, res, req.matches[1]);
    });
    svr_->Delete(R"(/api/v1/collections/([^/]+)/documents/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_document_delete(req, res, req.matches[1], req.matches[2]);
    });
    // Route names may contain slashes, like the model names they stand for
    svr_->Delete(R"(/api/v1/routes/(.+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_route_delete(req, res, req.matches[1]);
    });
    svr_->Delete(R"(/api/v1/servers/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_server_delete(req, res, req.matches[1]);
    });
    svr_->Get("/api/v1/me/keys", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_own_keys(req, res);
    });

    svr_->Delete(R"(/api/v1/me/keys/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_own_key_delete(req, res, req.matches[1]);
    });

    svr_->Delete(R"(/api/v1/keys/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_key_delete(req, res, req.matches[1]);
    });

    svr_->Delete(R"(/api/v1/alerts/webhooks/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_webhook_delete(req, res, req.matches[1]);
    });

    svr_->Delete(R"(/api/v1/teams/([^/]+))", [this](const httplib::Request& req, httplib::Response& res) {
        if (!authorize_request(req, res, true)) return;
        handle_team_delete(req, res, req.matches[1]);
    });

    // SPA fallback is a normal final GET route. Keeping it out of the global
    // error handler prevents authentication and Origin failures from being
    // rewritten or accidentally dispatched a second time.
    svr_->Get(R"(/(.*))", [this](const httplib::Request& req, httplib::Response& res) {
        const bool is_api_path =
            req.path.rfind("/api/", 0) == 0 ||
            req.path.rfind("/v1/", 0) == 0 ||
            req.path.rfind("/ws/", 0) == 0;
        if (!authorize_request(req, res, is_api_path)) return;
        if (!config_.ui_dir.empty() && !is_api_path) {
            const auto index_path = fs::path(config_.ui_dir) / "index.html";
            std::ifstream file(index_path, std::ios::binary);
            if (file) {
                std::string content(
                    (std::istreambuf_iterator<char>(file)),
                    std::istreambuf_iterator<char>());
                res.set_content(content, "text/html");
                return;
            }
        }
        send_error(res, "Not found: " + req.path, "not_found", 404);
    });

    LogLine() << "[Server] Route registration complete" << std::endl;
}

// ============================================================================
// Health Endpoint
// ============================================================================

void SnapLLMServer::handle_health(const httplib::Request&, httplib::Response& res) {
    // Get ISO timestamp string
    auto now = std::chrono::system_clock::now();
    auto time_t_now = std::chrono::system_clock::to_time_t(now);
    std::stringstream ss;
    ss << std::put_time(std::gmtime(&time_t_now), "%Y-%m-%dT%H:%M:%SZ");
    std::string timestamp_iso = ss.str();

    json response = {
        {"status", "ok"},
        {"version", SNAPLLM_VERSION},
        {"timestamp", timestamp_iso}
    };

    send_json(res, dump_response(response));
}

// ============================================================================
// Models Endpoints
// ============================================================================

namespace {
/// Whether a request already passed through this server, or through too many.
bool is_circle(const std::string& via, const std::string& instance_id) {
    constexpr size_t kMaximumHops = 4;
    return via.find(instance_id) != std::string::npos || via.size() > 1000 ||
           static_cast<size_t>(std::count(via.begin(), via.end(), ',')) >= kMaximumHops;
}

/// Says that no model was asked for this reply.
constexpr const char* kSavedReplyHeader = "X-SnapLLM-Saved-Reply";

/// Whether somebody still reads the stream. A reply that nobody read to its end is not kept.
bool wanted(httplib::DataSink& sink, ChatStats& stats) {
    if (!sink.is_writable()) stats.client_left = true;
    return !stats.client_left;
}

/// Settings that SnapLLM does not use. Whoever changes them still wants a new reply, not a saved one.
json unused_settings(const json& body) {
    json unused = json::object();
    for (const char* field : {"seed", "n", "presence_penalty", "frequency_penalty", "logit_bias", "min_p"}) {
        if (body.contains(field)) unused[field] = body[field];
    }
    return unused;
}

/// For replies without a stream. Whoever closes the connection does not wait any more.
bool still_wanted(const httplib::Request& req, ChatStats& stats) {
    if (req.is_connection_closed()) stats.client_left = true;
    return !stats.client_left;
}

/// A failed reply counts for limits if a part of it was written or has to be paid.
bool counts_for_limits(const ChatStats& stats) {
    return stats.error.empty() || stats.cost > 0.0 || stats.generated_tokens > 0;
}

/// The sampling settings in the request, for servers that have their own defaults.
std::map<std::string, double> sent_sampling(const json& body) {
    std::map<std::string, double> sent;
    for (const char* field : {"temperature", "top_p", "top_k", "repeat_penalty"}) {
        if (body.contains(field) && body[field].is_number()) sent[field] = body[field].get<double>();
    }
    return sent;
}
}  // namespace

void SnapLLMServer::handle_models_openai(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    // Other SnapLLM servers get only what runs here. Passing on their models too would
    // add new names with every check if two servers are connected to each other.
    const std::string via = req.get_header_value(RemoteServers::kViaHeader);
    if (is_circle(via, instance_id_)) {
        send_error(res, "This address leads back to the same server", "loop_detected", 508);
        return;
    }
    auto models = via.empty() ? text_models(may_use_cloud(caller, req)) : manager_->get_loaded_models();
    for (auto& name : speech_models()) models.push_back(std::move(name));
    if (auto name = vision_model(); !name.empty()) models.push_back(std::move(name));
    std::string current = manager_->get_current_model();
    int64_t timestamp = get_timestamp();

    json data = json::array();
    for (const auto& model : models) {
        if (!caller.may_use(model)) continue;
        data.push_back({
            {"id", model},
            {"object", "model"},
            {"created", timestamp},
            {"owned_by", "snapllm"}
        });
    }

    // Routes can be used like models. Patterns are not names that a client can send.
    for (const auto& route : routes_->list()) {
        if (route.name.back() == '*' ||
            std::find(models.begin(), models.end(), route.name) != models.end() ||
            resolve_model(route.name, models, caller).models.empty()) {
            continue;
        }
        data.push_back({
            {"id", route.name},
            {"object", "model"},
            {"created", timestamp},
            {"owned_by", "snapllm-route"}
        });
    }

    json response = {
        {"object", "list"},
        {"data", data}
    };

    send_json(res, dump_response(response));
}

void SnapLLMServer::handle_models_extended(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    // Get type filter from query params (?type=llm, ?type=diffusion, ?type=vision, etc.)
    std::string type_filter = "";
    if (req.has_param("type")) {
        type_filter = req.get_param_value("type");
    }

    const auto place = [](const ModelPlacement& placement) {
        json entry = {{"device", placement.uses_gpu() ? "gpu" : "cpu"}, {"in_memory", placement.in_memory}};
        if (placement.layers > 0) {
            entry["gpu_layers"] = placement.gpu_layers;
            entry["layers"] = placement.layers;
        }
        return entry;
    };

    auto models = manager_->get_loaded_models();
    const std::string current = default_model_for(caller);

    json models_array = json::array();

    // Add LLM models (from ModelManager)
    for (const auto& model : models) {
        if (!caller.may_use(model)) continue;
        const ModelType made_for = manager_->get_model_type(model);
        const std::string model_type = made_for == ModelType::EMBEDDING ? "embedding"
                                     : made_for == ModelType::RANKING ? "ranking" : "llm";

        // Check if this model should be included based on filter
        if (!type_filter.empty() && type_filter != model_type &&
            !(type_filter == "text" && model_type == "llm")) {
            continue;
        }

        double tokens_per_second = 0.0;
        {
            std::lock_guard<std::mutex> metrics_lock(model_metrics_mutex_);
            const auto metrics = model_metrics_.find(model);
            if (metrics != model_metrics_.end()) {
                tokens_per_second = metrics->second.last_tokens_per_second;
            }
        }

        json entry = {
            {"id", model},
            {"name", model},
            {"type", model_type},
            {"active", model == current},
            {"throughput_toks", tokens_per_second},
            {"status", "loaded"},
            {"engine", "vpid"}
        };
        entry.update(place(manager_->get_bridge()->placement(model).value_or(ModelPlacement{})));
        models_array.push_back(std::move(entry));
    }

    if (type_filter.empty() || type_filter == "llm" || type_filter == "text") {
        for (const auto& name : remote_->models(may_use_cloud(caller, req))) {
            if (!caller.may_use(name) ||
                std::find(models.begin(), models.end(), name) != models.end()) continue;
            double tokens_per_second = 0.0;
            {
                std::lock_guard<std::mutex> metrics_lock(model_metrics_mutex_);
                const auto metrics = model_metrics_.find(name);
                if (metrics != model_metrics_.end()) tokens_per_second = metrics->second.last_tokens_per_second;
            }
            const std::string server = name.substr(0, name.find('/'));
            models_array.push_back({
                {"id", name}, {"name", name}, {"type", "llm"}, {"active", false},
                {"throughput_toks", tokens_per_second}, {"status", "loaded"},
                {"engine", server}, {"device", "remote"}, {"server", server}
            });
        }
    }

    for (const auto& model : speech_->models()) {
        const char* type = model.kind == SpeechKind::Listens ? "transcription" : "speech";
        if (!caller.may_use(model.name) || (!type_filter.empty() && type_filter != type)) continue;
        json entry = {
            {"id", model.name}, {"name", model.name}, {"type", type}, {"active", false},
            {"status", "loaded"}, {"engine", "mtmd"}
        };
        entry.update(place(model.placement));
        models_array.push_back(std::move(entry));
    }

#ifdef SNAPLLM_HAS_DIFFUSION
    // Add diffusion models (from shared DiffusionBridge)
    auto* diffusion_bridge_ptr = get_diffusion_bridge(config_.workspace_root);
    auto diffusion_models = diffusion_bridge_ptr->get_loaded_models();
    for (const auto& model : diffusion_models) {
        if (!caller.may_use(model)) continue;
        const auto image_info = diffusion_bridge_ptr->get_model_info(model);
        // Check if this model should be included based on filter
        if (!type_filter.empty() && type_filter != "diffusion" && type_filter != "sd" && type_filter != "image") {
            continue;  // Skip diffusion models if filtering for other types
        }

        models_array.push_back({
            {"id", model},
            {"name", model},
            {"type", "diffusion"},
            {"active", false},
            {"status", "loaded"},
            {"engine", "stable-diffusion"},
            {"device", image_info && image_info->on_gpu ? "gpu" : "cpu"}
        });
    }
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
    // Add vision models (from shared MultimodalBridge)
    auto* multimodal_bridge_ptr = get_multimodal_bridge();
    const std::string vision_model_name = multimodal_bridge_ptr->get_model_name();
    if (!vision_model_name.empty() && caller.may_use(vision_model_name)) {
        // Check if this model should be included based on filter
        if (type_filter.empty() || type_filter == "vision" || type_filter == "vl" || type_filter == "multimodal") {
            json entry = {
                {"id", vision_model_name},
                {"name", vision_model_name},
                {"type", "vision"},
                {"active", true},
                {"status", "loaded"},
                {"engine", "mtmd"}
            };
            entry.update(place(multimodal_bridge_ptr->placement()));
            models_array.push_back(std::move(entry));
        }
    }
#endif

    json response = {
        {"status", "success"},
        {"models", models_array},
        {"count", static_cast<int>(models_array.size())},
        {"current_model", current.empty() ? nullptr : json(current)}
    };

    send_json(res, dump_response(response));
}

// ============================================================================
// Chat Completions Endpoint (OpenAI-compatible)
// With MCB (Model Context Bucket) integration for automatic L2 Context caching
// ============================================================================

std::optional<SnapLLMServer::ChatRequest> SnapLLMServer::read_chat_request(
    const std::string& text, const httplib::Request& req, const Caller& caller, httplib::Response& res) {
    const std::string via = req.get_header_value(RemoteServers::kViaHeader);
    if (is_circle(via, instance_id_)) {
        send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
        return std::nullopt;
    }
    json body = json::parse(text);
    if (!body.is_object()) {
        send_error(res, "Request body must be a JSON object");
        return std::nullopt;
    }

    // Extract parameters
    std::string validation_error;
    std::string model;
    if (!read_bounded_string(
            body, "model", "",
            limits::kMaximumStringBytes, true, model, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }
    RouteRequest route_request;
    route_request.requested_model = model;
    if (body.contains("routing") && body["routing"].is_object()) {
        if (!read_bounded_string(body["routing"], "task", "", limits::kMaximumStringBytes,
                                 true, route_request.task, validation_error) ||
            !read_bounded_string(body["routing"], "modality", "text", limits::kMaximumStringBytes,
                                 true, route_request.modality, validation_error)) {
            send_error(res, validation_error);
            return std::nullopt;
        }
    }
    route_request.chat = true;
    ModelChoice usable_models = pick_text_models(
        route_request, caller, res, false, may_use_cloud(caller, req));
    if (usable_models.models.empty()) return std::nullopt;
    ToolRequest tool_request;
    if (!read_openai_tools(body, tool_request, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }
    const bool has_tools = !tool_request.tools.empty();
    AnswerFormat format;
    if (body.contains("response_format") || tool_request.required) {
        // Again, because `body` does not keep the order of the properties
        if (!read_openai_format(nlohmann::ordered_json::parse(text), tool_request, format, validation_error)) {
            send_error(res, validation_error);
            return std::nullopt;
        }
    }
    std::vector<std::string> stops;
    if (!read_stop_sequences(body, stops, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }
    // Clients may send null for a setting they leave out
    for (const char* field : {"stream", "max_tokens", "max_completion_tokens"}) {
        if (body.contains(field) && body[field].is_null()) body.erase(field);
    }
    // As in the OpenAI API; its SDKs leave `stream` out to get one JSON reply
    if (body.contains("stream") && !body["stream"].is_boolean()) {
        send_error(res, "'stream' must be a boolean");
        return std::nullopt;
    }
    const bool stream = body.value("stream", false);
    // `max_completion_tokens` is OpenAI's newer name for `max_tokens`
    int max_tokens = 0;
    if (!read_bounded_integer(
            body, body.contains("max_completion_tokens") ? "max_completion_tokens" : "max_tokens", 2000,
            limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
            max_tokens, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }
    float temperature = 0.0f;
    float top_p = 0.0f;
    float repeat_penalty = 0.0f;
    int top_k = 0;
    if (!read_bounded_float(body, "temperature", 0.8, 0.0, 2.0, temperature, validation_error) ||
        !read_bounded_float(body, "top_p", 0.95, 0.0, 1.0, top_p, validation_error) ||
        !read_bounded_integer(body, "top_k", 40, 0, 1000, top_k, validation_error) ||
        !read_bounded_float(body, "repeat_penalty", 1.1, 0.0, 10.0, repeat_penalty, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }

    // MCB: Option to enable L2 Context caching
    bool use_context_cache = body.value("use_context_cache", true);

    // Qwen3 and other reasoning models honor this flag through their chat
    // template. SnapLLM currently builds a portable prompt directly, so
    // also add the model-recognized /no_think directive as a compatibility
    // shim and strip any block that is nevertheless returned.
    bool enable_thinking = true;
    if (body.contains("chat_template_kwargs")) {
        const auto& kwargs = body["chat_template_kwargs"];
        if (!kwargs.is_object()) {
            send_error(res, "'chat_template_kwargs' must be an object");
            return std::nullopt;
        }
        if (kwargs.contains("enable_thinking")) {
            if (!kwargs["enable_thinking"].is_boolean()) {
                send_error(res, "'chat_template_kwargs.enable_thinking' must be a boolean");
                return std::nullopt;
            }
            enable_thinking = kwargs["enable_thinking"].get<bool>();
        }
    }

    if (!format.grammar.empty()) {
        enable_thinking = false;  // The reasoning would not fit the format
        // It is meant for text; JSON has to repeat its signs and names
        if (!body.contains("repeat_penalty")) repeat_penalty = 1.0f;
    }

    if (!body.contains("messages")) {
        send_error(res, "Missing 'messages' array in request body");
        return std::nullopt;
    }
    std::vector<ChatMessageData> chat_messages;
    if (!read_openai_messages(body["messages"],
                              tool_instructions(tool_request.tools, tool_request.required) + format.instructions,
                              chat_messages, validation_error)) {
        send_error(res, validation_error);
        return std::nullopt;
    }
    if (count_pictures(chat_messages) > 0 && !keep_seeing_models(usable_models, model, caller, res)) return std::nullopt;
    auto conversation = conversation_beginnings(caller.key_id, chat_messages);  // Before passages are added

    json sources;                    // Passages of documents that the model gets
    if (body.contains("collection") && !body["collection"].is_null()) {
        if (!body["collection"].is_string()) {
            send_error(res, "'collection' must be the id of a collection");
            return std::nullopt;
        }
        const auto found = add_passages_to_chat(req, caller, body["collection"].get<std::string>(), text,
                                                chat_messages, res);
        if (!found) return std::nullopt;
        sources = found_passages_json(*found);
    }

    ChatOptions options = default_chat_options();
    options.max_tokens = max_tokens;
    options.temperature = temperature;
    options.top_p = top_p;
    options.top_k = top_k;
    options.repeat_penalty = repeat_penalty;
    options.reuse_session = use_context_cache;
    options.no_think = !enable_thinking;
    options.grammar = format.grammar;
    options.response_format = format.forwarded;
    bill_to(options, caller, req);
    read_cache_wishes(options, req);
    options.ends_at = json{stops, has_tools, tool_request.parallel, unused_settings(body)}.dump(-1, ' ', false, json::error_handler_t::replace);
    options.sampling = sent_sampling(body);
    options.via = via;
    if (body.contains("context_compaction")) {
        if (!body["context_compaction"].is_boolean()) {
            send_error(res, "'context_compaction' must be a boolean");
            return std::nullopt;
        }
        options.compaction = body["context_compaction"].get<bool>();
    }

    ChatRequest request;
    request.models = usable_models;
    request.messages = std::move(chat_messages);
    options.conversation = std::move(conversation);
    options.stops = stops;
    request.options = std::move(options);
    request.stops = std::move(stops);
    request.sources = std::move(sources);
    request.stream = stream;
    request.has_tools = has_tools;
    request.one_call = !tool_request.parallel;
    return request;
}

void SnapLLMServer::handle_chat_completions(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;

    try {
        auto request = read_chat_request(req.body, req, caller, res);
        if (!request) return;
        const ModelChoice& usable_models = request->models;
        const std::vector<ChatMessageData>& chat_messages = request->messages;
        const ChatOptions& options = request->options;
        const std::vector<std::string>& stops = request->stops;
        json& sources = request->sources;
        const bool stream = request->stream;
        const bool has_tools = request->has_tools;
        const bool one_call = request->one_call;
        const bool enable_thinking = !options.no_think;
        const std::string completion_id = generate_completion_id();
        const int64_t created = get_timestamp();

        const auto usage_json = [](const ChatStats& stats) {
            return json{
                {"prompt_tokens", stats.prompt_tokens},
                {"completion_tokens", stats.generated_tokens},
                {"total_tokens", stats.prompt_tokens + stats.generated_tokens},
                {"tokens_per_second", stats.generation_ms > 0.0
                    ? static_cast<double>(stats.generated_tokens) * 1000.0 / stats.generation_ms : 0.0},
                {"prefill_ms", stats.prefill_ms},
                {"latency_ms", stats.prefill_ms + stats.generation_ms},
                {"context_tokens", stats.reused_tokens}
            };
        };

        const auto new_tool_call = [this](const ReplyPart& part) {
            return json{{"id", "call_" + generate_completion_id().substr(9)},
                        {"type", "function"},
                        {"function", {{"name", part.tool_name}, {"arguments", part.tool_input}}}};
        };
        if (stream) {
            res.set_header("Cache-Control", "no-cache");
            res.set_header("Connection", "keep-alive");
            res.set_chunked_content_provider(
                MIMETYPE_SSE,
                [this, caller, chat_messages, options, completion_id, created, usable_models, usage_json,
                 has_tools, one_call, new_tool_call, stops, sources](
                    size_t /*offset*/, httplib::DataSink& sink) {
                    limit_waiting(sink);
                    ChatStats stats;
                    std::string current_model = usable_models.models.front();
                    bool started = false;
                    const auto send_chunk = [&](json delta, json finish_reason, bool last) {
                        const bool first = !std::exchange(started, true);
                        if (first) delta["role"] = "assistant";
                        json chunk = {
                            {"id", completion_id},
                            {"object", "chat.completion.chunk"},
                            {"created", created},
                            {"model", current_model},
                            {"choices", json::array({
                                {
                                    {"index", 0},
                                    {"delta", std::move(delta)},
                                    {"finish_reason", std::move(finish_reason)}
                                }
                            })},
                            {"x_mcb_cache_hit", stats.reused_tokens > 0}
                        };
                        if (stats.from_cache) chunk["saved_reply"] = true;
                        if (last) chunk["usage"] = usage_json(stats);
                        if (first && !sources.is_null()) chunk["sources"] = sources;
                        const std::string data = "data: " + dump_response(chunk) + "\n\n";
                        sink.write(data.data(), data.size());
                    };
                    // They can be shown while the model still reads
                    if (!sources.is_null()) send_chunk({{"content", ""}}, nullptr, false);

                    int calls = 0;
                    const auto send_parts = [&](const std::vector<ReplyPart>& parts) {
                        for (const auto& part : parts) {
                            if (part.kind == ReplyPart::Kind::ToolCall) {
                                if (one_call && calls > 0) continue;
                                json call = new_tool_call(part);
                                call["index"] = calls++;
                                send_chunk({{"tool_calls", json::array({std::move(call)})}}, nullptr, false);
                            } else {
                                const bool thinking = part.kind == ReplyPart::Kind::Thinking;
                                send_chunk({{thinking ? "reasoning_content" : "content", part.text}}, nullptr, false);
                            }
                        }
                    };

                    Utf8StreamBuffer utf8;
                    chat::EmptyThinkFilter think_filter;
                    ReplyParser parser(!options.no_think, true);
                    StopFilter stop_filter(stops);
                    chat_with_fallback(
                        usable_models, chat_messages,
                        [&](const std::string& token, int /*token_id*/, bool is_done) {
                            if (!wanted(sink, stats)) return false;
                            std::string text = utf8.push(token);
                            if (is_done) text += utf8.finish();
                            if (options.no_think) {
                                text = think_filter.push(text);
                                if (is_done) text += think_filter.finish();
                            }
                            if (has_tools) {
                                if (is_done && !stats.error.empty()) return true;  // Reported below
                                send_parts(stop_filter.push(parser.push(text)));
                                if (is_done) send_parts(stop_filter.push(parser.finish(), true));
                                return wanted(sink, stats) && !parser.complete() && !stop_filter.complete() &&
                                       !(one_call && calls > 0);
                            }
                            text = stop_filter.push(text, is_done);
                            if (!text.empty()) {
                                send_chunk({{"content", text}}, nullptr, false);
                            }
                            return wanted(sink, stats) && !stop_filter.complete();
                        },
                        options, stats, current_model);

                    if (stats.error.empty()) {
                        const bool cut_off = stats.hit_length_limit && !stop_filter.complete();
                        send_chunk(json::object(), calls > 0 ? "tool_calls" : cut_off ? "length" : "stop", true);
                    } else {
                        total_errors_++;
                        count_model_failure(stats.error_status);
                        const std::string data = "data: " + dump_response(json{
                            {"error", {{"message", stats.error}, {"type", "server_error"}, {"code", stats.error_status}}}}) + "\n\n";
                        sink.write(data.data(), data.size());
                    }
                    const std::string done = "data: [DONE]\n\n";
                    sink.write(done.data(), done.size());
                    sink.done();

                    if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
                    record_chat_metrics(caller, current_model, stats);
                    // The client has the full reply, so this does not delay it
                    if (stats.error.empty() && !stats.raw_reply.empty()) {
                        compact_after_reply(current_model, chat_messages, stats, options);
                    }
                    return false;
                }
            );

        } else {
            Utf8StreamBuffer utf8;
            std::string result;
            std::string reasoning;
            json tool_calls = json::array();
            ReplyParser parser(enable_thinking, true);
            StopFilter stop_filter(stops);
            const auto add_parts = [&](const std::vector<ReplyPart>& parts) {
                for (const auto& part : parts) {
                    if (part.kind == ReplyPart::Kind::Thinking) reasoning += part.text;
                    else if (part.kind == ReplyPart::Kind::Text) result += part.text;
                    else if (!one_call || tool_calls.empty()) tool_calls.push_back(new_tool_call(part));
                }
            };
            chat::EmptyThinkFilter think_filter;
            ChatStats stats;
            std::string current_model;
            chat_with_fallback(
                usable_models, chat_messages,
                [&](const std::string& token, int /*token_id*/, bool is_done) {
                    std::string text = utf8.push(token);
                    if (is_done) text += utf8.finish();
                    if (!has_tools) {
                        result += stop_filter.push(text, is_done);
                        return still_wanted(req, stats) && !stop_filter.complete();
                    }
                    text = think_filter.push(text);
                    if (is_done) text += think_filter.finish();
                    add_parts(stop_filter.push(parser.push(text)));
                    if (is_done) add_parts(stop_filter.push(parser.finish(), true));
                    return still_wanted(req, stats) && !parser.complete() && !stop_filter.complete() &&
                           !(one_call && !tool_calls.empty());
                },
                options, stats, current_model);
            if (!stats.error.empty()) {
                total_errors_++;
                if (counts_for_limits(stats)) record_chat_metrics(caller, current_model, stats);
                send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error",
                           stats.error_status);
                return;
            }
            if (!enable_thinking && !has_tools) {
                result = chat::visible_reply(result);
            }

            if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
            record_chat_metrics(caller, current_model, stats);

            json message = {{"role", "assistant"}, {"content", result}};
            if (!reasoning.empty()) message["reasoning_content"] = reasoning;
            std::string finish_reason =
                stats.hit_length_limit && !stop_filter.complete() ? "length" : "stop";
            if (!tool_calls.empty()) {
                if (result.empty()) message["content"] = nullptr;
                message["tool_calls"] = std::move(tool_calls);
                finish_reason = "tool_calls";
            }

            const bool cache_hit = stats.reused_tokens > 0;
            json response = {
                {"id", completion_id},
                {"object", "chat.completion"},
                {"created", created},
                {"model", current_model},
                {"choices", json::array({
                    {
                        {"index", 0},
                        {"message", std::move(message)},
                        {"finish_reason", finish_reason}
                    }
                })},
                {"usage", usage_json(stats)},
                {"cache_hit", cache_hit},
                {"speedup", stats.from_cache ? "saved reply" : cache_hit ? "conversation already loaded" : "uncached"},
                {"x_mcb", {{"cache_hit", cache_hit}, {"context_id", ""}}}
            };
            if (!sources.is_null()) response["sources"] = std::move(sources);
            if (stats.from_cache) {
                response["saved_reply"] = true;
                res.set_header(kSavedReplyHeader, "true");
            }

            send_json(res, dump_response(response));
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Completions Endpoint (OpenAI-compatible), mostly for editors
// ============================================================================

void SnapLLMServer::handle_completions(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    try {
        const std::string via = req.get_header_value(RemoteServers::kViaHeader);
        if (is_circle(via, instance_id_)) {
            send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
            return;
        }
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }
        // Clients may send null for a setting they leave out
        for (auto field = body.begin(); field != body.end();) field = field->is_null() ? body.erase(field) : std::next(field);
        // SDKs also send a list with one text
        if (body.contains("prompt") && body["prompt"].is_array() && body["prompt"].size() == 1) {
            json only = body["prompt"][0];
            body["prompt"] = std::move(only);
        }
        std::string error;
        if (body.contains("prompt") && body["prompt"].is_array()) error = "'prompt' must be one text. Send a request for each text";
        for (const char* field : {"n", "best_of"}) {
            if (body.contains(field) && body[field] != 1) error = "'" + std::string(field) + "' can only be 1";
        }
        for (const char* field : {"echo", "logprobs"}) {
            if (body.contains(field) && body[field] != false && body[field] != 0) error = "'" + std::string(field) + "' is not supported";
        }
        if (body.contains("stream") && !body["stream"].is_boolean()) error = "'stream' must be a boolean";
        std::string model, prompt, suffix;
        std::vector<std::string> stops;
        ChatOptions options = default_chat_options();
        if (!error.empty() ||
            !read_bounded_string(body, "model", "", limits::kMaximumStringBytes, true, model, error) ||
            !read_bounded_string(body, "prompt", "", limits::kMaximumPromptBytes, true, prompt, error) ||
            !read_bounded_string(body, "suffix", "", limits::kMaximumPromptBytes, true, suffix, error) ||
            !read_stop_sequences(body, stops, error) ||
            !read_bounded_integer(body, "max_tokens", 16, limits::kMinimumMaxTokens, limits::kMaximumMaxTokens, options.max_tokens, error) ||
            !read_bounded_float(body, "temperature", 0.8, 0.0, 2.0, options.temperature, error) ||
            !read_bounded_float(body, "top_p", 0.95, 0.0, 1.0, options.top_p, error) ||
            !read_bounded_integer(body, "top_k", 40, 0, 1000, options.top_k, error) ||
            !read_bounded_float(body, "repeat_penalty", 1.0, 0.0, 10.0, options.repeat_penalty, error)) {
            send_error(res, error);
            return;
        }
        if (prompt.empty() && suffix.empty()) {
            send_error(res, "'prompt' must be a text that is not empty");
            return;
        }
        RouteRequest route_request;
        route_request.requested_model = model;
        const ModelChoice models = pick_text_models(route_request, caller, res, false, may_use_cloud(caller, req));
        if (models.models.empty()) return;

        std::vector<ChatMessageData> texts = {{"user", prompt}};
        if (!suffix.empty()) texts.push_back({"user", suffix});
        options.plain = true;
        bill_to(options, caller, req);
        read_cache_wishes(options, req);
        options.ends_at = json{stops, unused_settings(body)}.dump(-1, ' ', false, json::error_handler_t::replace);
        options.sampling = sent_sampling(body);
        options.via = via;
        const bool stream = body.value("stream", false);
        const std::string id = "cmpl-" + generate_completion_id().substr(9);
        const int64_t created = get_timestamp();

        // `write` returns false when nobody waits for more
        const auto run = [this, caller, models, texts, options, stops](
            const std::function<bool(const std::string&)>& write, ChatStats& stats, std::string& used) {
            Utf8StreamBuffer utf8;
            StopFilter stop_filter(stops, true);
            chat_with_fallback(models, texts, [&](const std::string& token, int /*token_id*/, bool is_done) {
                if (is_done && !stats.error.empty()) return true;
                std::string text = utf8.push(token);
                if (is_done) text += utf8.finish();
                if (!write(stop_filter.push(text, is_done))) stats.client_left = true;
                return !stats.client_left && !stop_filter.complete();
            }, options, stats, used);
            if (stop_filter.complete()) stats.hit_length_limit = false;
            if (!stats.error.empty()) total_errors_++;
            if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
            if (counts_for_limits(stats)) record_chat_metrics(caller, used, stats);
        };
        const auto reply_json = [id, created](const std::string& used, const std::string& text, json finish) {
            return json{{"id", id}, {"object", "text_completion"}, {"created", created}, {"model", used},
                        {"choices", json::array({{{"index", 0}, {"text", text}, {"logprobs", nullptr},
                                                  {"finish_reason", std::move(finish)}}})}};
        };
        const auto add_result = [](json& reply, const ChatStats& stats) {
            reply["usage"] = {{"prompt_tokens", stats.prompt_tokens}, {"completion_tokens", stats.generated_tokens},
                              {"total_tokens", stats.prompt_tokens + stats.generated_tokens},
                              {"prompt_tokens_details", {{"cached_tokens", stats.reused_tokens}}}};
            if (stats.from_cache) reply["saved_reply"] = true;
        };

        if (!stream) {
            std::string text, used;
            ChatStats stats;
            run([&](const std::string& more) {
                text += more;
                return !req.is_connection_closed();  // Editors often give up a request
            }, stats, used);
            if (!stats.error.empty()) {
                send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error", stats.error_status);
                return;
            }
            json reply = reply_json(used, text, stats.hit_length_limit ? "length" : "stop");
            add_result(reply, stats);
            if (stats.from_cache) res.set_header(kSavedReplyHeader, "true");
            send_json(res, dump_response(reply));
            return;
        }
        res.set_header("Cache-Control", "no-cache");
        res.set_header("Connection", "keep-alive");
        res.set_chunked_content_provider(MIMETYPE_SSE, [this, run, reply_json, add_result, first = models.models.front()](
                                                           size_t /*offset*/, httplib::DataSink& sink) {
            limit_waiting(sink);
            const auto send = [&sink](const json& event) {
                const std::string data = "data: " + dump_response(event) + "\n\n";
                sink.write(data.data(), data.size());
            };
            ChatStats stats;
            std::string used = first;
            run([&](const std::string& more) {
                if (!sink.is_writable()) return false;
                if (!more.empty()) send(reply_json(used, more, nullptr));
                return true;
            }, stats, used);
            if (stats.error.empty()) {
                json last = reply_json(used, "", stats.hit_length_limit ? "length" : "stop");
                add_result(last, stats);
                send(last);
            } else {
                count_model_failure(stats.error_status);
                send({{"error", {{"message", stats.error}, {"type", stats.error_status < 500 ? "invalid_request_error" : "server_error"},
                                 {"code", stats.error_status}}}});
            }
            const std::string done = "data: [DONE]\n\n";
            sink.write(done.data(), done.size());
            sink.done();
            return false;
        });
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Responses Endpoint (OpenAI-compatible)
// ============================================================================

void SnapLLMServer::handle_responses(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;

    try {
        std::string problem;
        const auto asked = read_responses_request(nlohmann::ordered_json::parse(req.body), problem);
        if (!asked) {
            send_error(res, problem);
            return;
        }
        const auto request = read_chat_request(asked->chat.dump(), req, caller, res);
        if (!request) return;
        if (!asked->left_out.empty()) {
            LogLine() << "[Server] Left out " << asked->left_out.size()
                      << " tools that only OpenAI can run" << std::endl;
        }
        const std::string name = asked->chat.value("model", std::string());

        // Answers the request with this writer. Returns how it went.
        const auto run = [this, caller, request = *request, name](
            ResponsesWriter& writer, const std::function<bool()>& wanted, ChatStats& stats, std::string& model) {
            const ChatOptions& options = request.options;
            model = request.models.models.front();
            writer.start(name.empty() ? model : name);
            Utf8StreamBuffer utf8;
            chat::EmptyThinkFilter think_filter;
            ReplyParser parser(!options.no_think, request.has_tools);
            StopFilter stop_filter(request.stops);
            chat_with_fallback(
                request.models, request.messages,
                [&](const std::string& token, int /*token_id*/, bool is_done) {
                    if (!wanted()) {
                        stats.client_left = true;
                        return false;
                    }
                    std::string text = utf8.push(token);
                    if (is_done) text += utf8.finish();
                    if (options.no_think) {
                        text = think_filter.push(text);
                        if (is_done) text += think_filter.finish();
                    }
                    if (is_done && !stats.error.empty()) return true;  // Reported below
                    writer.add(stop_filter.push(parser.push(text)), stats.generated_tokens, request.one_call);
                    if (is_done) {
                        writer.add(stop_filter.push(parser.finish(), true), stats.generated_tokens, request.one_call);
                    }
                    if (!wanted()) stats.client_left = true;
                    return !stats.client_left && !parser.complete() && !stop_filter.complete() &&
                           !(request.one_call && writer.calls() > 0);
                },
                options, stats, model);
            if (!stats.error.empty()) total_errors_++;
            if (!stats.error.empty() && request.stream) count_model_failure(stats.error_status);
            if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
            if (counts_for_limits(stats)) record_chat_metrics(caller, model, stats);

            ResponsesResult result;
            result.model = model;
            result.input_tokens = stats.prompt_tokens;
            result.cached_tokens = stats.reused_tokens;
            result.output_tokens = stats.generated_tokens;
            result.cut_off = stats.hit_length_limit && !stop_filter.complete();
            result.error = stats.error;
            result.busy = stats.error_status == 503;
            result.completed_at = get_timestamp();
            json reply = writer.finish(result);
            if (!request.sources.is_null()) reply["sources"] = request.sources;
            return reply;
        };
        const auto new_id = [this](const char* prefix) { return prefix + generate_completion_id().substr(9); };

        if (!request->stream) {
            ResponsesWriter writer(*asked, get_timestamp(), new_id, {});
            ChatStats stats;
            std::string model;
            const json reply = run(writer, [&req] { return !req.is_connection_closed(); }, stats, model);
            if (!stats.error.empty()) {
                send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error",
                           stats.error_status);
                return;
            }
            if (stats.from_cache) res.set_header(kSavedReplyHeader, "true");
            send_json(res, dump_response(reply));
            return;
        }

        res.set_header("Cache-Control", "no-cache");
        res.set_header("Connection", "keep-alive");
        res.set_chunked_content_provider(
            MIMETYPE_SSE,
            [this, asked = *asked, run, new_id, messages = request->messages, options = request->options,
             sources = request->sources](size_t /*offset*/, httplib::DataSink& sink) {
                limit_waiting(sink);
                ResponsesWriter writer(asked, get_timestamp(), new_id,
                                       [&](const std::string& event, const nlohmann::ordered_json& data) {
                    json sent = data;
                    if (!sources.is_null() && sent.contains("response")) sent["response"]["sources"] = sources;
                    const std::string text = "event: " + event + "\ndata: " + dump_response(sent) + "\n\n";
                    sink.write(text.data(), text.size());
                });
                ChatStats stats;
                std::string model;
                run(writer, [&] { return sink.is_writable(); }, stats, model);
                sink.done();
                // The client has the full reply, so this does not delay it
                if (stats.error.empty() && !stats.raw_reply.empty()) {
                    compact_after_reply(model, messages, stats, options);
                }
                return false;
            });
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Embeddings Endpoint (OpenAI-compatible)
// ============================================================================

ModelChoice SnapLLMServer::pick_embedding_models(const std::string& name, const Caller& caller,
                                                 const httplib::Request& req, httplib::Response& res) {
    RouteRequest route_request;
    route_request.requested_model = name;
    route_request.modality = "embedding";
    ModelChoice choice = pick_text_models(route_request, caller, res, false, may_use_cloud(caller, req));
    // Also if only one of them can be used now: the next request could get another
    if (!choice.models.empty() && choice.models != std::vector<std::string>{name}) {
        const auto route = routes_->match(name);
        if (route && !is_one_model(route->models)) {
            send_error(res, "The route '" + name + "' has different models. Their embeddings cannot be "
                            "compared, so it can only be used for them with one model, on one or more servers",
                       "route_rejected", 422);
            return {};
        }
    }
    return choice;
}

void SnapLLMServer::embed_texts(const httplib::Request& req, const Caller& caller, const ModelChoice& choice,
                                const std::vector<std::string>& texts, size_t dimensions,
                                std::vector<std::vector<float>>& vectors, ChatStats& stats, std::string& model) {
    ChatOptions options;
    bill_to(options, caller, req);
    options.via = req.get_header_value(RemoteServers::kViaHeader);
    Attempt attempt;
    attempt.operation = "embeddings";
    attempt.wanted = [&req] { return !req.is_connection_closed(); };
    attempt.texts = texts.size();
    auto guard = guardrails_->check({texts.begin(), texts.end()});
    attempt.bytes = [&] {
        size_t bytes = 0;
        for (const auto& text : guard.masked() ? *guard.masked() : texts) bytes += text.size();
        return bytes;
    };
    attempt.run = [&](const std::string& name, bool remote, const std::function<void()>&) {
        const auto allowed = guard.look(place_of(name, remote));
        if (!allowed.refusal.empty()) {
            stats.error = allowed.refusal;
            stats.error_status = allowed.status;
            stats.refused_by_rule = true;
            return;
        }
        const auto& usable = allowed.texts ? *allowed.texts : texts;
        if (remote) {
            ChatOptions checked = options;
            if (allowed.stay_in_network) checked.allow_cloud = false;
            remote_->embed(name, usable, dimensions, checked, vectors, stats);
        } else {
            manager_->embed(name, usable, dimensions, [&req] { return !req.is_connection_closed(); }, vectors, stats);
        }
    };
    run_with_fallback(choice, {}, next_turn(choice),
                      attempt, options, stats, model);
}

bool SnapLLMServer::came_in_circle(const httplib::Request& req) const {
    return is_circle(req.get_header_value(RemoteServers::kViaHeader), instance_id_);
}

void SnapLLMServer::handle_embeddings(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    if (is_circle(req.get_header_value(RemoteServers::kViaHeader), instance_id_)) {
        send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
        return;
    }
    try {
        EmbeddingRequest request;
        std::string error;
        if (!read_embedding_request(json::parse(req.body), request, error)) {
            send_error(res, error);
            return;
        }
        const ModelChoice choice = pick_embedding_models(request.model, caller, req, res);
        if (choice.models.empty()) return;
        ChatStats stats;
        std::string model;
        std::vector<std::vector<float>> vectors;
        embed_texts(req, caller, choice, request.texts, request.dimensions, vectors, stats, model);
        if (!stats.error.empty()) {
            if (stats.error_status == 499) record_chat_metrics(caller, model, stats);  // It was partly computed
            send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error",
                       stats.error_status);
            return;
        }
        record_chat_metrics(caller, model, stats);
        send_json(res, embedding_reply(vectors, request.base64, model, stats.prompt_tokens));
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Ranking Endpoint (compatible with Cohere, Jina and vLLM)
// ============================================================================

ModelChoice SnapLLMServer::pick_ranking_models(const std::string& name, const Caller& caller,
                                               const httplib::Request& req, httplib::Response& res) {
    RouteRequest route_request;
    route_request.requested_model = name;
    route_request.modality = "ranking";
    return pick_text_models(route_request, caller, res, false, may_use_cloud(caller, req));
}

void SnapLLMServer::rank_texts(const httplib::Request& req, const Caller& caller, const ModelChoice& choice,
                               const std::string& query, const std::vector<std::string>& documents,
                               size_t max_document_tokens, std::vector<float>& scores, ChatStats& stats,
                               std::string& model) {
    ChatOptions options;
    bill_to(options, caller, req);
    options.via = req.get_header_value(RemoteServers::kViaHeader);
    Attempt attempt;
    attempt.texts = documents.size();
    attempt.operation = "rerank";
    attempt.wanted = [&req] { return !req.is_connection_closed(); };
    std::vector<std::string_view> texts(documents.begin(), documents.end());
    texts.push_back(query);
    auto guard = guardrails_->check(std::move(texts));
    attempt.bytes = [&] {
        size_t bytes = documents.size() * (guard.masked() ? guard.masked()->back() : query).size();
        for (size_t i = 0; i < documents.size(); ++i) bytes += (guard.masked() ? (*guard.masked())[i] : documents[i]).size();
        return bytes;
    };
    attempt.run = [&](const std::string& name, bool remote, const std::function<void()>&) {
        const auto allowed = guard.look(place_of(name, remote));
        if (!allowed.refusal.empty()) {
            stats.error = allowed.refusal;
            stats.error_status = allowed.status;
            stats.refused_by_rule = true;
            return;
        }
        std::vector<std::string> masked;
        if (allowed.texts) masked.assign(allowed.texts->begin(), allowed.texts->end() - 1);
        const auto& usable = allowed.texts ? masked : documents;
        const auto& usable_query = allowed.texts ? allowed.texts->back() : query;
        if (remote) {
            ChatOptions checked = options;
            if (allowed.stay_in_network) checked.allow_cloud = false;
            remote_->rank(name, usable_query, usable, max_document_tokens, checked, scores, stats);
        } else {
            manager_->rank(name, usable_query, usable, max_document_tokens,
                           [&req] { return !req.is_connection_closed(); }, scores, stats);
        }
    };
    run_with_fallback(choice, {}, next_turn(choice),
                      attempt, options, stats, model);
}

void SnapLLMServer::handle_rerank(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    if (is_circle(req.get_header_value(RemoteServers::kViaHeader), instance_id_)) {
        send_error(res, "The connected servers lead back to this one", "loop_detected", 508);
        return;
    }
    try {
        RankingRequest request;
        std::string error;
        if (!read_ranking_request(json::parse(req.body), request, error)) {
            send_error(res, error);
            return;
        }
        const ModelChoice choice = pick_ranking_models(request.model, caller, req, res);
        if (choice.models.empty()) return;
        ChatStats stats;
        std::string model;
        std::vector<float> scores;
        rank_texts(req, caller, choice, request.query, request.documents, request.max_tokens_per_document,
                   scores, stats, model);
        if (!stats.error.empty()) {
            if (stats.error_status == 499) record_chat_metrics(caller, model, stats);  // It was partly computed
            send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "server_error",
                       stats.error_status);
            return;
        }
        record_chat_metrics(caller, model, stats);
        send_json(res, dump_response(ranking_reply(request, scores, model, stats.prompt_tokens)));
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Anthropic Messages API Endpoint (Claude Code Compatible)
// ============================================================================

namespace {
const char* messages_error_type(const ChatStats& stats) {
    return stats.error_status < 500 ? "invalid_request_error"
         : stats.error_status == 503 ? "overloaded_error" : "api_error";
}

const char* messages_stop_reason(const ChatStats& stats, const ReplyParser& parser, const StopFilter& stop) {
    return stop.complete() ? "stop_sequence" : parser.has_tool_calls() ? "tool_use"
         : stats.hit_length_limit ? "max_tokens" : "end_turn";
}
}  // namespace

void SnapLLMServer::handle_messages(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;

    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        // Extract parameters (Anthropic format)
        std::string validation_error;
        std::string model;
        if (!read_bounded_string(
                body, "model", default_model_for(caller),
                limits::kMaximumStringBytes, true, model, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        RouteRequest route_request;
        route_request.requested_model = model;
        route_request.chat = true;
        ModelChoice usable_models = pick_text_models(
            route_request, caller, res, false, may_use_cloud(caller, req));
        if (usable_models.models.empty()) return;
        bool stream = body.value("stream", false);
        int max_tokens = 0;
        if (!read_bounded_integer(
                body, "max_tokens", 4096,
                limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                max_tokens, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        float temperature = 0.0f;
        float top_p = 0.0f;
        int top_k = 0;
        if (!read_bounded_float(body, "temperature", 1.0, 0.0, 2.0, temperature, validation_error) ||
            !read_bounded_float(body, "top_p", 0.999, 0.0, 1.0, top_p, validation_error) ||
            !read_bounded_integer(body, "top_k", 0, 0, 1000, top_k, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        std::vector<std::string> stops;
        if (!read_stop_sequences(body, stops, validation_error, "stop_sequences")) {
            send_error(res, validation_error);
            return;
        }

        // System prompt (Anthropic puts it at top level, not in messages)
        std::string system_prompt;
        if (body.contains("system") &&
            (!read_text_content(body["system"], system_prompt) ||
             system_prompt.size() > limits::kMaximumPromptBytes)) {
            send_error(res, "'system' must be a string or an array of text blocks within the request limits");
            return;
        }

        // Extended thinking support (Anthropic feature)
        bool extended_thinking_enabled = false;
        int thinking_budget_tokens = 0;
        if (body.contains("thinking") && body["thinking"].is_object()) {
            std::string thinking_type = body["thinking"].value("type", "");
            if (thinking_type == "enabled") {
                extended_thinking_enabled = true;
                if (!read_bounded_integer(
                        body["thinking"], "budget_tokens", 1024, 100, 32000,
                        thinking_budget_tokens, validation_error)) {
                    send_error(res, validation_error);
                    return;
                }
            }
        }

        // Extract tools if provided (Anthropic tool calling)
        std::vector<ToolDefinition> tools;
        if (body.contains("tools") && !body["tools"].is_array()) {
            send_error(res, "'tools' must be an array");
            return;
        }
        if (body.contains("tools") && body["tools"].is_array()) {
            if (body["tools"].size() > limits::kMaximumBatchItems) {
                send_error(res, "Too many tool definitions");
                return;
            }
            for (const auto& tool : body["tools"]) {
                if (!tool.is_object()) {
                    send_error(res, "Each tool definition must be an object");
                    return;
                }
                std::string tool_name;
                std::string tool_description;
                if (!read_bounded_string(
                        tool, "name", "", limits::kMaximumStringBytes, false,
                        tool_name, validation_error) ||
                    !read_bounded_string(
                        tool, "description", "", limits::kMaximumMessageBytes, true,
                        tool_description, validation_error)) {
                    send_error(res, validation_error);
                    return;
                }
                const std::string schema = tool.contains("input_schema") ? tool["input_schema"].dump() : "";
                if (schema.size() > limits::kMaximumMessageBytes) {
                    send_error(res, "Tool input schema exceeds the request limits");
                    return;
                }
                tools.push_back({tool_name, tool_description, schema});
            }
        }
        ToolRequest tool_request;
        tool_request.tools = std::move(tools);
        if (!read_anthropic_tool_choice(body, tool_request, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        const bool has_tools = !tool_request.tools.empty();
        AnswerFormat format;
        if (body.contains("output_config") || tool_request.required) {
            if (!read_anthropic_format(nlohmann::ordered_json::parse(req.body), tool_request, format, validation_error)) {
                send_error(res, validation_error);
                return;
            }
        }
        if (!format.grammar.empty()) extended_thinking_enabled = false;  // It would not fit the format

        // Everything that is not part of the conversation goes into the system message
        std::string prompt = system_prompt;
        if (!prompt.empty() && (has_tools || extended_thinking_enabled)) prompt += "\n\n";

        // Add tool definitions to system prompt if tools are provided
        prompt += tool_instructions(tool_request.tools, tool_request.required);
        if (prompt.size() > limits::kMaximumPromptBytes) {
            send_error(res, "Tool definitions exceed the prompt limit");
            return;
        }

        // Add extended thinking instructions if enabled
        if (extended_thinking_enabled) {
            prompt += "EXTENDED THINKING MODE ENABLED (budget: " + std::to_string(thinking_budget_tokens) + " tokens)\n\n";
            prompt += "Before providing your final response, you MUST think through the problem step by step.\n";
            prompt += "Your thinking process should be wrapped in <thinking> tags like this:\n";
            prompt += "<thinking>\n[Your detailed step-by-step reasoning here...]\n</thinking>\n\n";
            prompt += "After your thinking, provide your final response.\n";
            prompt += "The thinking section helps you work through complex problems methodically.\n\n";
        }

        if (!format.instructions.empty()) prompt += (prompt.empty() || has_tools ? "" : "\n\n") + format.instructions;

        std::vector<ChatMessageData> chat_messages;
        if (!prompt.empty()) chat_messages.push_back({"system", prompt});

        if (body.contains("messages") && body["messages"].is_array() &&
            limits::is_valid_message_count(body["messages"].size())) {
            std::size_t prompt_bytes = prompt.size();
            for (const auto& msg : body["messages"]) {
                if (!msg.is_object() || !msg.contains("content") ||
                    (msg.contains("role") && !msg["role"].is_string())) {
                    send_error(res, "Each message must contain valid 'role' and 'content' fields");
                    return;
                }
                std::string role = msg.value("role", "user");
                if (role != "user" && role != "assistant" && role != "system") {
                    send_error(res, "Message 'role' must be 'user' or 'assistant'");
                    return;
                }

                // Anthropic content can be string or array of content blocks
                ChatMessageData message{role, "", {}};
                std::string& content = message.content;
                if (msg["content"].is_string()) {
                    content = without_marks(msg["content"].get<std::string>());
                } else if (msg["content"].is_array()) {
                    if (msg["content"].size() > limits::kMaximumMessages) {
                        send_error(res, "Too many content blocks in a message");
                        return;
                    }
                    // Array of content blocks (text, image, tool_use, tool_result, etc.)
                    for (const auto& block : msg["content"]) {
                        if (!block.is_object() ||
                            (block.contains("type") && !block["type"].is_string())) {
                            send_error(res, "Each content block must be an object with a string 'type'");
                            return;
                        }
                        std::string block_type = block.value("type", "");
                        if (block_type == "text") {
                            std::string text;
                            if (!read_bounded_string(
                                    block, "text", "",
                                    limits::kMaximumMessageBytes, true,
                                    text, validation_error)) {
                                send_error(res, validation_error);
                                return;
                            }
                            content += without_marks(std::move(text));
                        } else if (block_type == "image") {
                            if (role != "user") validation_error = "Only messages of the user can have pictures";
                            if (role != "user" || !add_picture_block(block, message, validation_error)) {
                                send_error(res, validation_error);
                                return;
                            }
                        } else if (block_type == "tool_use") {
                            // Assistant's tool call
                            std::string tool_name = block.value("name", "");
                            json tool_input = block.value("input", json::object());
                            content += tool_call_text(tool_name, tool_input);
                        } else if (block_type == "tool_result") {
                            // User's tool result
                            ChatMessageData found;
                            if (block.contains("content") && !read_content(block["content"], found, validation_error)) {
                                send_error(res, validation_error);
                                return;
                            }
                            if (role != "user" && !found.pictures.empty()) {
                                send_error(res, "Only messages of the user can have pictures");
                                return;
                            }
                            content += tool_result_text(found.content);
                            message.pictures.insert(message.pictures.end(), found.pictures.begin(), found.pictures.end());
                        }
                    }
                } else {
                    send_error(res, "Message 'content' must be a string or array");
                    return;
                }
                if (!limits::is_valid_message_size(content.size(), true) ||
                    prompt_bytes > limits::kMaximumPromptBytes - content.size()) {
                    send_error(res, "Message content exceeds the request limits");
                    return;
                }
                prompt_bytes += content.size();

                chat_messages.push_back(std::move(message));
                if (count_pictures(chat_messages) > kMaximumChatPictures) {
                    send_error(res, "A request can have at most " + std::to_string(kMaximumChatPictures) + " pictures");
                    return;
                }
            }
            if (count_pictures(chat_messages) > 0 &&
                !keep_seeing_models(usable_models, body.contains("model") ? model : "", caller, res)) return;
        } else {
            json error = {
                {"type", "error"},
                {"error", {
                    {"type", "invalid_request_error"},
                    {"message", "'messages' must be a non-empty bounded array"}
                }}
            };
            res.status = 400;
            res.set_content(dump_response(error), MIMETYPE_JSON);
            return;
        }

        // Generate message ID (Anthropic format: msg_...)
        std::string message_id = "msg_" + generate_completion_id().substr(9);
        const auto new_tool_use_id = [this] { return "toolu_" + generate_completion_id().substr(9); };

        ChatOptions options = default_chat_options();
        options.max_tokens = max_tokens;
        options.temperature = temperature;
        options.top_p = top_p;
        options.top_k = top_k > 0 ? top_k : 40;
        options.no_think = !extended_thinking_enabled;
        options.grammar = format.grammar;
        options.response_format = format.forwarded;
        if (!format.grammar.empty()) options.repeat_penalty = 1.0f;  // JSON has to repeat its signs
        bill_to(options, caller, req);
        read_cache_wishes(options, req);
        options.conversation = conversation_beginnings(caller.key_id, chat_messages);
        options.stops = stops;
        options.ends_at = json{stops, has_tools, true}.dump(-1, ' ', false, json::error_handler_t::replace);
        options.sampling = sent_sampling(body);

        if (stream) {
            // SSE Streaming response (Anthropic format)
            res.set_header("Cache-Control", "no-cache");
            res.set_header("Connection", "keep-alive");

            res.set_chunked_content_provider(
                MIMETYPE_SSE,
                [this, caller, chat_messages, options, message_id, usable_models, has_tools,
                 new_tool_use_id, stops](
                    size_t /*offset*/, httplib::DataSink& sink) {
                    limit_waiting(sink);
                    const auto send_event = [&sink](const char* event, const json& data) {
                        const std::string text = std::string("event: ") + event +
                            "\ndata: " + dump_response(data) + "\n\n";
                        sink.write(text.data(), text.size());
                    };

                    ChatStats stats;
                    std::string current_model = usable_models.models.front();
                    bool started = false;
                    // Sent with the first token, when the prompt size is known
                    const auto start_message = [&] {
                        if (std::exchange(started, true)) return;
                        send_event("message_start", {
                            {"type", "message_start"},
                            {"message", {
                                {"id", message_id},
                                {"type", "message"},
                                {"role", "assistant"},
                                {"content", json::array()},
                                {"model", current_model},
                                {"stop_reason", nullptr},
                                {"stop_sequence", nullptr},
                                {"usage", {
                                    {"input_tokens", stats.prompt_tokens},
                                    {"output_tokens", 0}
                                }}
                            }}
                        });
                    };

                    // Text and reasoning arrive in pieces; a tool call is sent once it is
                    // complete, so that clients never get half of one
                    int index = -1;
                    std::optional<ReplyPart::Kind> open;
                    const auto close_block = [&] {
                        if (!open) return;
                        send_event("content_block_stop", {{"type", "content_block_stop"}, {"index", index}});
                        open.reset();
                    };
                    const auto open_block = [&](ReplyPart::Kind kind, json block) {
                        close_block();
                        open = kind;
                        send_event("content_block_start", {
                            {"type", "content_block_start"}, {"index", ++index},
                            {"content_block", std::move(block)}});
                    };
                    const auto send_delta = [&](json delta) {
                        send_event("content_block_delta", {
                            {"type", "content_block_delta"}, {"index", index}, {"delta", std::move(delta)}});
                    };
                    const auto send_parts = [&](const std::vector<ReplyPart>& parts) {
                        for (const auto& part : parts) {
                            if (part.kind == ReplyPart::Kind::ToolCall) {
                                open_block(part.kind, {{"type", "tool_use"}, {"id", new_tool_use_id()},
                                                       {"name", part.tool_name}, {"input", json::object()}});
                                send_delta({{"type", "input_json_delta"}, {"partial_json", part.tool_input}});
                                close_block();
                            } else if (part.kind == ReplyPart::Kind::Thinking) {
                                if (open != part.kind) {
                                    open_block(part.kind, {{"type", "thinking"}, {"thinking", ""}, {"signature", ""}});
                                }
                                send_delta({{"type", "thinking_delta"}, {"thinking", part.text}});
                            } else {
                                if (open != part.kind) open_block(part.kind, {{"type", "text"}, {"text", ""}});
                                send_delta({{"type", "text_delta"}, {"text", part.text}});
                            }
                        }
                    };

                    Utf8StreamBuffer utf8;
                    chat::EmptyThinkFilter think_filter;
                    ReplyParser parser(!options.no_think, has_tools);
                    StopFilter stop_filter(stops);
                    chat_with_fallback(
                        usable_models, chat_messages,
                        [&](const std::string& token, int /*token_id*/, bool is_done) {
                            if (!wanted(sink, stats)) return false;
                            if (!stats.error.empty()) return true;  // Reported below
                            if (token.empty() && !is_done) return true;  // Only asks whether to go on
                            start_message();
                            std::string text = utf8.push(token);
                            if (is_done) text += utf8.finish();
                            if (options.no_think) {
                                text = think_filter.push(text);
                                if (is_done) text += think_filter.finish();
                            }
                            send_parts(stop_filter.push(parser.push(text)));
                            if (is_done) send_parts(stop_filter.push(parser.finish(), true));
                            return wanted(sink, stats) && !parser.complete() && !stop_filter.complete();
                        },
                        options, stats, current_model);

                    if (!stats.error.empty()) {
                        total_errors_++;
                        count_model_failure(stats.error_status);
                        if (counts_for_limits(stats)) record_chat_metrics(caller, current_model, stats);
                        send_event("error", {
                            {"type", "error"},
                            {"error", {{"type", messages_error_type(stats)}, {"message", stats.error}}}
                        });
                        sink.done();
                        return false;
                    }

                    start_message();
                    if (index < 0) open_block(ReplyPart::Kind::Text, {{"type", "text"}, {"text", ""}});
                    close_block();
                    send_event("message_delta", {
                        {"type", "message_delta"},
                        {"delta", {
                            {"stop_reason", messages_stop_reason(stats, parser, stop_filter)},
                            {"stop_sequence", stop_filter.complete() ? json(stop_filter.found()) : json(nullptr)}
                        }},
                        // Other servers may tell the size of the prompt only at the end
                        {"usage", {{"input_tokens", stats.prompt_tokens},
                                   {"output_tokens", stats.generated_tokens}}}
                    });
                    send_event("message_stop", {{"type", "message_stop"}});
                    sink.done();

                    if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
                    record_chat_metrics(caller, current_model, stats);
                    // The client has the full reply, so this does not delay it
                    if (!stats.raw_reply.empty()) {
                        compact_after_reply(current_model, chat_messages, stats, options);
                    }
                    return false;
                }
            );

        } else {
            // Non-streaming response (Anthropic format)
            Utf8StreamBuffer utf8;
            chat::EmptyThinkFilter think_filter;
            ReplyParser parser(!options.no_think, has_tools);
            StopFilter stop_filter(stops);
            json content_array = json::array();
            const auto add_parts = [&](const std::vector<ReplyPart>& parts) {
                for (const auto& part : parts) {
                    if (part.kind == ReplyPart::Kind::ToolCall) {
                        content_array.push_back({{"type", "tool_use"}, {"id", new_tool_use_id()},
                                                 {"name", part.tool_name},
                                                 {"input", json::parse(part.tool_input)}});
                        continue;
                    }
                    const bool thinking = part.kind == ReplyPart::Kind::Thinking;
                    const std::string type = thinking ? "thinking" : "text";
                    if (content_array.empty() || content_array.back()["type"] != type) {
                        content_array.push_back({{"type", type}, {type, ""}});
                        if (thinking) content_array.back()["signature"] = "";
                    }
                    content_array.back()[type].get_ref<std::string&>() += part.text;
                }
            };
            ChatStats stats;
            std::string current_model;
            chat_with_fallback(
                usable_models, chat_messages,
                [&](const std::string& token, int /*token_id*/, bool is_done) {
                    std::string text = think_filter.push(utf8.push(token));
                    if (is_done) text += think_filter.push(utf8.finish()) + think_filter.finish();
                    add_parts(stop_filter.push(parser.push(text)));
                    if (is_done) add_parts(stop_filter.push(parser.finish(), true));
                    return still_wanted(req, stats) && !parser.complete() && !stop_filter.complete();
                },
                options, stats, current_model);
            if (!stats.error.empty()) {
                total_errors_++;
                if (counts_for_limits(stats)) record_chat_metrics(caller, current_model, stats);
                res.status = stats.error_status == 503 ? 529 : stats.error_status;  // Anthropic's "overloaded"
                res.set_content(dump_response(json{
                    {"type", "error"},
                    {"error", {{"type", messages_error_type(stats)}, {"message", stats.error}}}
                }), MIMETYPE_JSON);
                return;
            }

            if (!stats.from_cache) total_tokens_ += stats.generated_tokens;
            record_chat_metrics(caller, current_model, stats);

            // Anthropic response format
            json response = {
                {"id", message_id},
                {"type", "message"},
                {"role", "assistant"},
                {"content", content_array},
                {"model", current_model},
                {"stop_reason", messages_stop_reason(stats, parser, stop_filter)},
                {"stop_sequence", stop_filter.complete() ? json(stop_filter.found()) : json(nullptr)},
                {"usage", {
                    {"input_tokens", stats.prompt_tokens},
                    {"output_tokens", stats.generated_tokens}
                }}
            };

            if (stats.from_cache) res.set_header(kSavedReplyHeader, "true");
            send_json(res, dump_response(response));

            LogLine() << "[Server] Anthropic Messages API: Generated " << stats.generated_tokens
                      << " tokens in " << stats.generation_ms / 1000.0 << "s" << std::endl;
        }

    } catch (const json::exception&) {
        json error = {
            {"type", "error"},
            {"error", {
                {"type", "invalid_request_error"},
                {"message", "Invalid JSON request body"}
            }}
        };
        res.status = 400;
        res.set_content(dump_response(error), MIMETYPE_JSON);
    } catch (const std::exception& e) {
        LogLine(std::cerr) << "[SnapLLM Server] messages request failed: "
                  << e.what() << std::endl;
        json error = {
            {"type", "error"},
            {"error", {
                {"type", "api_error"},
                {"message", "Internal server error"}
            }}
        };
        res.status = 500;
        res.set_content(dump_response(error), MIMETYPE_JSON);
    }
}

// ============================================================================
// Model Management Endpoints
// ============================================================================

void SnapLLMServer::handle_config_update(const httplib::Request& req, httplib::Response& res) {
    try {
        json body = json::parse(req.body.empty() ? "{}" : req.body);

        json merged = body;
        const char* sections[] = {"server", "workspace", "runtime"};
        for (const auto* section : sections) {
            if (body.contains(section) && body[section].is_object()) {
                for (auto& [key, value] : body[section].items()) {
                    merged[key] = value;
                }
            }
        }

        // Start from the saved values: settings that still wait for a restart
        // must survive a later, unrelated save.
        std::lock_guard<std::mutex> update_lock(config_update_mutex_);
        ServerConfig updated;
        {
            std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
            updated = saved_config_;
        }
        const ServerConfig previous = updated;
        std::vector<std::string> updated_fields;

        auto update_string = [&](const char* key, std::string& target, bool allow_empty) {
            if (!merged.contains(key)) return true;
            if (!merged[key].is_string()) {
                send_error(res, std::string("Invalid type for '") + key + "'", "invalid_request_error", 400);
                return false;
            }
            std::string value = merged[key].get<std::string>();
            if (!allow_empty && value.empty()) {
                send_error(res, std::string("'") + key + "' cannot be empty", "invalid_request_error", 400);
                return false;
            }
            if (target != value) {
                target = value;
                updated_fields.push_back(key);
            }
            return true;
        };

        auto update_int = [&](const char* key, int& target, int min_value, int max_value) {
            if (!merged.contains(key)) return true;
            if (!merged[key].is_number_integer()) {
                send_error(res, std::string("Invalid type for '") + key + "'", "invalid_request_error", 400);
                return false;
            }
            int value = merged[key].get<int>();
            if (value < min_value || value > max_value) {
                send_error(res, std::string("'") + key + "' must be between " + std::to_string(min_value) + " and " + std::to_string(max_value), "invalid_request_error", 400);
                return false;
            }
            if (target != value) {
                target = value;
                updated_fields.push_back(key);
            }
            return true;
        };

        auto update_bool = [&](const char* key, bool& target) {
            if (!merged.contains(key)) return true;
            if (!merged[key].is_boolean()) {
                send_error(res, std::string("Invalid type for '") + key + "'", "invalid_request_error", 400);
                return false;
            }
            bool value = merged[key].get<bool>();
            if (target != value) {
                target = value;
                updated_fields.push_back(key);
            }
            return true;
        };

        if (!update_string("host", updated.host, false)) return;
        if (!update_int("port", updated.port, 1, 65535)) return;
        if (!update_string("workspace_root", updated.workspace_root, false)) return;
        if (!update_string("default_models_path", updated.default_models_path, false)) return;
        if (!update_bool("cors_enabled", updated.cors_enabled)) return;
        if (!update_int("timeout_seconds", updated.timeout_seconds, 30, 86400)) return;
        if (!update_int("max_concurrent_requests", updated.max_concurrent_requests, 1, 128)) return;
        if (updated.max_active_inferences > updated.max_concurrent_requests) {
            send_error(res, "max_concurrent_requests cannot be lower than max_active_inferences", "invalid_request_error", 400);
            return;
        }
        if (merged.contains("max_active_inferences")) {
            if (!merged["max_active_inferences"].is_number_integer()) {
                send_error(res, "Invalid type for 'max_active_inferences'", "invalid_request_error", 400);
                return;
            }
            const int value = merged["max_active_inferences"].get<int>();
            if (value < 1 || value > updated.max_concurrent_requests) {
                send_error(res, "'max_active_inferences' must be between 1 and max_concurrent_requests", "invalid_request_error", 400);
                return;
            }
            if (updated.max_active_inferences != value) {
                updated.max_active_inferences = value;
                updated_fields.push_back("max_active_inferences");
            }
        }
        if (!update_int("max_models", updated.max_models, 1, 64)) return;
        if (!update_int("default_ram_budget_mb", updated.default_ram_budget_mb, 512, 1048576)) return;
        if (merged.contains("default_strategy")) {
            if (!merged["default_strategy"].is_string()) {
                send_error(res, "Invalid type for 'default_strategy'", "invalid_request_error", 400);
                return;
            }
            std::string strategy = merged["default_strategy"].get<std::string>();
            std::string normalized = strategy;
            std::transform(normalized.begin(), normalized.end(), normalized.begin(), ::tolower);
            const std::vector<std::string> allowed = {"balanced", "conservative", "aggressive", "performance"};
            if (std::find(allowed.begin(), allowed.end(), normalized) == allowed.end()) {
                send_error(res, "Invalid value for 'default_strategy'", "invalid_request_error", 400);
                return;
            }
            if (updated.default_strategy != normalized) {
                updated.default_strategy = normalized;
                updated_fields.push_back("default_strategy");
            }
        }
        if (!update_bool("enable_gpu", updated.enable_gpu)) return;
        if (merged.contains("cache_precision")) {
            const auto precision = merged["cache_precision"].is_string()
                ? parse_cache_precision(merged["cache_precision"].get<std::string>())
                : std::nullopt;
            if (!precision) {
                send_error(res, "'cache_precision' must be fp16, fp8, or fp4", "invalid_request_error", 400);
                return;
            }
            if (updated.cache_precision != *precision) {
                updated.cache_precision = *precision;
                updated_fields.push_back("cache_precision");
            }
        }
        if (!update_int("chat_context_size", updated.chat_context_size, 2048, 32768)) return;
        if (!update_int("parallel_chats", updated.parallel_chats, 1, 16)) return;
        if (!update_int("batch_parallel", updated.batch_parallel, 1, 32)) return;
        if (!update_int("chat_memory", updated.chat_memory, 1, 16)) return;
        if (!update_bool("context_compaction", updated.context_compaction)) return;
        if (!update_bool("guess_ahead", updated.guess_ahead)) return;
        if (!update_bool("save_replies", updated.save_replies)) return;
        if (!update_int("saved_replies_minutes", updated.saved_replies_minutes, 1, 10080)) return;
        if (!update_int("saved_replies_mb", updated.saved_replies_mb, 1, 4096)) return;
        if (!update_bool("cloud_providers", updated.cloud_providers)) return;
        if (!update_int("compaction_percent", updated.compaction_percent, 50, 90)) return;

        for (const auto& field : config_.launch_managed_fields) {
            if (std::find(updated_fields.begin(), updated_fields.end(), field) != updated_fields.end()) {
                send_error(res, "'" + field + "' is set by the command that starts the server; "
                    "change it there", "invalid_request_error", 400);
                return;
            }
        }

        if (!security::is_valid_bind_host(updated.host)) {
            send_error(res, "Invalid server host", "invalid_request_error", 400);
            return;
        }
        if (!security::is_loopback_host(updated.host) && current_api_key().empty()) {
            send_error(
                res,
                "A strong API key is required before configuring a non-loopback host",
                "invalid_request_error",
                400);
            return;
        }

        const char* network_guard = std::getenv("SNAPLLM_NETWORK_GUARD");
        if (updated.host != previous.host && !security::is_loopback_host(updated.host) && !certificate_ &&
            (!network_guard || !security::is_valid_network_guard(network_guard))) {
            send_error(res, "A non-loopback host requires a certificate (--tls-cert) or SNAPLLM_NETWORK_GUARD; "
                "the server would not start again without it", "invalid_request_error", 400);
            return;
        }

        std::string error;
        auto resolve_changed = [&](const char* field, std::string& value,
                                   const std::string& old_value, bool create) {
            if (value == old_value) return true;
            const auto resolved = resolve_settings_directory(field, value, create, error);
            if (!resolved) {
                send_error(res, error, "invalid_request_error", 400);
                return false;
            }
            value = *resolved;
            return true;
        };
        if (!resolve_changed("workspace_root", updated.workspace_root, previous.workspace_root, true) ||
            !resolve_changed("default_models_path", updated.default_models_path, previous.default_models_path, false)) {
            return;
        }

        json payload = build_persisted_config(updated);
        if (!write_config_file(config_.config_path.empty() ? get_default_config_path() : config_.config_path, payload, error)) {
            send_error(res, "Failed to persist configuration: " + error, "server_error", 500);
            return;
        }

        std::vector<std::string> restart_required;
        {
            std::unique_lock<std::shared_mutex> config_lock(config_mutex_);
            saved_config_ = updated;
            config_.default_models_path = updated.default_models_path;
            config_.max_active_inferences = updated.max_active_inferences;
            config_.max_models = updated.max_models;
            config_.default_ram_budget_mb = updated.default_ram_budget_mb;
            config_.default_strategy = updated.default_strategy;
            config_.enable_gpu = updated.enable_gpu;
            config_.cache_precision = updated.cache_precision;
            config_.chat_context_size = updated.chat_context_size;
            config_.parallel_chats = updated.parallel_chats;
            config_.batch_parallel = updated.batch_parallel;
            config_.chat_memory = updated.chat_memory;
            config_.context_compaction = updated.context_compaction;
            config_.guess_ahead = updated.guess_ahead;
            config_.save_replies = updated.save_replies;
            config_.saved_replies_minutes = updated.saved_replies_minutes;
            config_.saved_replies_mb = updated.saved_replies_mb;
            config_.compaction_percent = updated.compaction_percent;
            config_.cloud_providers = updated.cloud_providers;
            restart_required = pending_restart_fields(saved_config_, config_);
        }
        const auto bridge = manager_->get_bridge();
        if (updated.max_active_inferences != previous.max_active_inferences) {
            // The HTTP pool keeps its size until a restart.
            const int slots = std::min(updated.max_active_inferences, config_.max_concurrent_requests);
            inference_gate_.set_limit(static_cast<size_t>(slots));
            if (bridge) bridge->set_max_concurrent_inferences(slots);
        }
        apply_chat_limits(updated.parallel_chats, updated.chat_memory);
        batches_->set_parallel(static_cast<size_t>(updated.batch_parallel));
        remote_->set_cloud_allowed(updated.cloud_providers);
        configure_saved_replies(updated);
        if (bridge) bridge->set_cache_precision(updated.cache_precision);
        if (updated.cache_precision != previous.cache_precision) replies_.clear();  // It can change what models write

        json response = {
            {"status", "success"},
            {"updated_fields", updated_fields},
            {"restart_required", !restart_required.empty()},
            {"restart_required_fields", restart_required},
            {"config_path", config_.config_path}
        };
        send_json(res, dump_response(response));
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body", "invalid_request_error", 400);
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

std::string SnapLLMServer::current_api_key() const {
    std::shared_lock<std::shared_mutex> lock(config_mutex_);
    return config_.api_key;
}

void SnapLLMServer::handle_api_key_update(const httplib::Request& req, httplib::Response& res) {
    try {
        const json body = json::parse(req.body.empty() ? "{}" : req.body);
        if (!body.is_object() || (body.contains("api_key") && !body["api_key"].is_string())) {
            send_error(res, "'api_key' must be a string");
            return;
        }
        std::lock_guard<std::mutex> update_lock(config_update_mutex_);
        if (config_.api_key_from_environment) {
            send_error(res, "The API key is set by SNAPLLM_API_KEY; change it there and restart the server",
                       "conflict", 409);
            return;
        }
        if (current_api_key().empty()) {
            send_error(res, "This server only accepts connections from this computer and does not use an API key",
                       "conflict", 409);
            return;
        }
        const std::string api_key = body.contains("api_key")
            ? body["api_key"].get<std::string>()
            : security::generate_api_key();
        if (!security::meets_api_key_policy(api_key)) {
            send_error(res, "The API key must contain 32-4096 visible ASCII characters without spaces");
            return;
        }
        // Store first: a key that is lost on restart would lock clients out.
        if (!security::write_api_key_file(config_.api_key_path, api_key)) {
            send_error(res, "Failed to store the API key; the current key is unchanged", "server_error", 500);
            return;
        }
        {
            std::unique_lock<std::shared_mutex> lock(config_mutex_);
            config_.api_key = api_key;
        }
        res.set_header("Cache-Control", "no-store");
        send_json(res, json{{"status", "success"}, {"api_key", api_key}}.dump());
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body", "invalid_request_error", 400);
    } catch (const std::exception& e) {
        send_internal_error(res, "api key update", e);
    }
}

void SnapLLMServer::handle_restart(const httplib::Request&, httplib::Response& res) {
    if (!config_.restart_supported) {
        send_error(res, "This server cannot restart itself; stop it and start it again",
                   "not_implemented_error", 501);
        return;
    }
    std::string host;
    int port = 0;
    {
        std::shared_lock<std::shared_mutex> lock(config_mutex_);
        host = saved_config_.host;
        port = saved_config_.port;
    }
    if (port != config_.port) {
        // Fail here rather than after the running server is gone.
        if (!port_problem(host, port).empty()) {
            send_error(res, "Port " + std::to_string(port) + " is not available; the server was not restarted",
                       "conflict", 409);
            return;
        }
    }
    if (certificate_) {
        try {
            certificate_->check_files();
        } catch (const std::exception& problem) {
            send_error(res, std::string(problem.what()) + "; the server was not restarted", "conflict", 409);
            return;
        }
    }
    if (!restart_requested_.exchange(true)) {
        restart_thread_ = std::thread([this] {
            // Let this response reach the client before the listener closes.
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            stop();
        });
    }
    send_json(res, json{
        {"status", "restarting"}, {"instance_id", instance_id_}, {"host", host}, {"port", port}
    }.dump(), 202);
}

void SnapLLMServer::handle_load_model(const httplib::Request& req, httplib::Response& res) {
    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        // Support both "name"/"path" and "model_id"/"file_path" formats
        std::string validation_error;
        std::string name;
        std::string path;
        std::string model_type_str;
        if (!read_bounded_string_alias(
                body, "name", "model_id", "", limits::kMaximumStringBytes,
                false, name, validation_error) ||
            !read_bounded_string_alias(
                body, "path", "file_path", "", limits::kMaximumStringBytes,
                false, path, validation_error) ||
            !read_bounded_string(
                body, "model_type", "auto", limits::kMaximumStringBytes,
                false, model_type_str, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        if (!limits::is_valid_identifier_component(name)) {
            send_error(res, "'name' must be a safe model identifier");
            return;
        }

        // Multi-file model paths (for SD3, FLUX, Wan2)
        std::string vae_path;
        std::string t5xxl_path;
        std::string clip_l_path;
        std::string clip_g_path;
        std::string clip_vision_path;
        std::string high_noise_model_path;

        // Vision model paths (for Gemma, Qwen, etc.)
        std::string mmproj_path;
        if (!read_bounded_string(
                body, "vae_path", "", limits::kMaximumStringBytes,
                true, vae_path, validation_error) ||
            !read_bounded_string(
                body, "t5xxl_path", "", limits::kMaximumStringBytes,
                true, t5xxl_path, validation_error) ||
            !read_bounded_string(
                body, "clip_l_path", "", limits::kMaximumStringBytes,
                true, clip_l_path, validation_error) ||
            !read_bounded_string(
                body, "clip_g_path", "", limits::kMaximumStringBytes,
                true, clip_g_path, validation_error) ||
            !read_bounded_string(
                body, "clip_vision_path", "", limits::kMaximumStringBytes,
                true, clip_vision_path, validation_error) ||
            !read_bounded_string(
                body, "high_noise_model_path", "", limits::kMaximumStringBytes,
                true, high_noise_model_path, validation_error) ||
            !read_bounded_string_alias(
                body, "mmproj_path", "vision_projector", "",
                limits::kMaximumStringBytes, true, mmproj_path,
                validation_error)) {
            send_error(res, validation_error);
            return;
        }

        const auto roots = [this] {
            std::shared_lock<std::shared_mutex> lock(config_mutex_);
            return request_path_roots(config_);
        }();
        auto confine_path = [&](const char* label, std::string& value) {
            if (value.empty()) {
                return true;
            }
            auto canonical =
                limits::canonical_path_within_roots(roots, fs::path(value));
            if (!canonical) {
                validation_error = std::string("'") + label +
                                   "' must be within the configured model or workspace root";
                return false;
            }
            value = canonical->string();
            return true;
        };
        if (!confine_path("path", path) ||
            !confine_path("vae_path", vae_path) ||
            !confine_path("t5xxl_path", t5xxl_path) ||
            !confine_path("clip_l_path", clip_l_path) ||
            !confine_path("clip_g_path", clip_g_path) ||
            !confine_path("clip_vision_path", clip_vision_path) ||
            !confine_path("high_noise_model_path", high_noise_model_path) ||
            !confine_path("mmproj_path", mmproj_path)) {
            send_error(res, validation_error, "invalid_path", 400);
            return;
        }
        bool cache_only = false;
        if (body.contains("cache_only")) {
            if (!body["cache_only"].is_boolean()) {
                send_error(res, "'cache_only' must be a boolean");
                return;
            }
            cache_only = body["cache_only"].get<bool>();
        }
        if (cache_only) {
            send_error(
                res,
                "Cache-only model loading is not implemented",
                "not_supported",
                501);
            return;
        }
        std::string strategy;
        if (!read_bounded_string(
                body, "strategy", "auto", 16, false, strategy,
                validation_error)) {
            send_error(res, validation_error);
            return;
        }
        int requested_gpu_layers = -1;
        if (strategy == "cpu") {
            requested_gpu_layers = 0;
        } else if (strategy == "gpu") {
            requested_gpu_layers = 999;
        } else if (strategy != "auto") {
            send_error(res, "'strategy' must be auto, cpu, or gpu");
            return;
        }
        if (!read_bounded_integer(
                body, "n_gpu_layers", requested_gpu_layers, -1, 999,
                requested_gpu_layers, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        if (requested_gpu_layers < 0) requested_gpu_layers = config_.gpu_layers;
        if (!fs::exists(path)) {
            send_error(res, "Model file not found: " + path, "not_found", 404);
            return;
        }

        // Detect model type if auto
        ModelType detected_type = ModelType::TEXT_LLM;
        if (model_type_str == "auto") {
            // A projector is only meaningful for a vision model, and names such
            // as "gemma-3" do not reveal vision support on their own.
            detected_type = mmproj_path.empty()
                ? detect_model_type(path)
                : ModelType::MULTIMODAL_VL;
        } else if (model_type_str == "llm" || model_type_str == "text" || model_type_str == "embedding") {
            // The file says which of the two it is
            detected_type = ModelType::TEXT_LLM;
        } else if (model_type_str == "diffusion" || model_type_str == "sd") {
            detected_type = ModelType::IMAGE_DIFFUSION;
        } else if (model_type_str == "vision" || model_type_str == "vl") {
            detected_type = ModelType::MULTIMODAL_VL;
        } else if (model_type_str == "transcription") {
            detected_type = ModelType::AUDIO_STT;
        } else if (model_type_str == "speech") {
            detected_type = ModelType::AUDIO_TTS;
        } else if (model_type_str == "video") {
            detected_type = ModelType::VIDEO_DIFFUSION;
        } else {
            send_error(
                res,
                "'model_type' must be auto, llm, text, embedding, diffusion, sd, vision, vl, transcription, speech, or video");
            return;
        }

        // Check if this is a multi-file diffusion model (SD3, FLUX, Wan2)
        bool is_multifile = !vae_path.empty() && !t5xxl_path.empty();
        if (is_multifile) {
            const std::vector<std::pair<std::string, std::string>> required_paths = {
                {"vae_path", vae_path},
                {"t5xxl_path", t5xxl_path},
                {"clip_l_path", clip_l_path},
                {"clip_g_path", clip_g_path},
                {"clip_vision_path", clip_vision_path},
                {"high_noise_model_path", high_noise_model_path}
            };
            for (const auto& [label, p] : required_paths) {
                if (!p.empty() && !fs::exists(p)) {
                    send_error(res, "Missing " + label + ": " + p, "not_found", 404);
                    return;
                }
            }
        }
        if (!mmproj_path.empty() && !fs::exists(mmproj_path)) {
            send_error(res, "Vision projector not found: " + mmproj_path, "not_found", 404);
            return;
        }
        const bool wants_speech = detected_type == ModelType::AUDIO_STT || detected_type == ModelType::AUDIO_TTS;
        if (const auto kind = mmproj_path.empty() ? std::nullopt : SpeechEngine::kind_of(mmproj_path)) {
            load_speech_model({name, path, mmproj_path}, *kind, requested_gpu_layers, body, res);
            return;
        }
        if (wants_speech) {
            send_error(res, mmproj_path.empty() ? "Models for speech have a second file. Name it in 'mmproj_path'"
                                                : "The file in 'mmproj_path' is not one for speech");
            return;
        }
        if (speech_->find(name)) {
            send_error(res, "A speech model with this name is loaded. Choose another name, or unload it first",
                       "name_in_use", 409);
            return;
        }
#ifdef SNAPLLM_HAS_MULTIMODAL
        if (!mmproj_path.empty()) {
            const std::string proj_type = read_mmproj_projector_type(mmproj_path);
            if (!proj_type.empty() && !is_supported_projector_type(proj_type)) {
                std::string supported = format_supported_projector_types();
                send_error(
                    res,
                    "Unsupported multimodal projector type '" + proj_type +
                        "'. Supported types: " + supported,
                    "not_supported",
                    400
                );
                return;
            }
        }
#endif
        const bool sees = !mmproj_path.empty() && detected_type == ModelType::MULTIMODAL_VL;
        if (sees ? manager_->is_loaded(name) : vision_model() == name) {
            send_error(res, std::string(sees ? "A text model" : "A vision model") +
                                " with this name is loaded. Choose another name, or unload it first", "name_in_use", 409);
            return;
        }

        LogLine() << "[Server] Loading model '" << name << "' from " << path << std::endl;
        LogLine() << "[Server] Model type string: '" << model_type_str << "'" << std::endl;
        LogLine() << "[Server] Detected type: " << model_type_to_string(detected_type) << std::endl;
        if (detected_type == ModelType::VIDEO_DIFFUSION) {
            send_error(res, "Video models are not supported in this build", "not_supported", 501);
            return;
        }
        if (is_multifile) {
            LogLine() << "[Server] Multi-file model detected:" << std::endl;
            LogLine() << "[Server]   VAE: " << vae_path << std::endl;
            LogLine() << "[Server]   T5XXL: " << t5xxl_path << std::endl;
            if (!clip_l_path.empty()) LogLine() << "[Server]   CLIP-L: " << clip_l_path << std::endl;
            if (!clip_g_path.empty()) LogLine() << "[Server]   CLIP-G: " << clip_g_path << std::endl;
            if (!clip_vision_path.empty()) LogLine() << "[Server]   CLIP-Vision: " << clip_vision_path << std::endl;
        }
        if (!mmproj_path.empty()) {
            LogLine() << "[Server] Vision projector: " << mmproj_path << std::endl;
        }
        std::cout.flush();

        auto start_time = std::chrono::high_resolution_clock::now();
        bool success = false;
        bool loaded_as_text = false;

#ifdef SNAPLLM_HAS_DIFFUSION
        LogLine() << "[Server] DIFFUSION SUPPORT ENABLED" << std::endl;
        // Route diffusion models to shared DiffusionBridge
        if (detected_type == ModelType::IMAGE_DIFFUSION || detected_type == ModelType::VIDEO_DIFFUSION) {
            LogLine() << "[Server] Routing to DiffusionBridge..." << std::endl;
            manager_->get_bridge()->release_chat_sessions();  // Make room in GPU memory
            auto* diffusion_bridge = get_diffusion_bridge(config_.workspace_root);

            if (is_multifile) {
                // Use multi-file loading for SD3/FLUX/Wan2
                MultiFileModelParams params;
                params.model_name = name;
                params.diffusion_model_path = path;
                params.vae_path = vae_path;
                params.t5xxl_path = t5xxl_path;
                params.clip_l_path = clip_l_path;
                params.clip_g_path = clip_g_path;
                params.clip_vision_path = clip_vision_path;
                params.high_noise_model_path = high_noise_model_path;
                params.offload_to_cpu = body.value("offload_to_cpu", true);

                success = diffusion_bridge->load_multifile_model(params);
            } else {
                // Single-file model (SD1.5, SDXL single-file)
                success = diffusion_bridge->load_model(name, path, vae_path, false);
            }

            if (success) {
                LogLine() << "[Server] Diffusion model loaded via DiffusionBridge" << std::endl;
            } else {
                LogLine() << "[Server] DiffusionBridge failed to load model" << std::endl;
            }
        } else
#else
        LogLine() << "[Server] DIFFUSION SUPPORT DISABLED - compiling without SNAPLLM_HAS_DIFFUSION" << std::endl;
#endif
        {
#ifdef SNAPLLM_HAS_MULTIMODAL
            // Check if this is a vision/multimodal model with projector
            if (sees) {
                LogLine() << "[Server] Routing to MultimodalBridge (vision model)..." << std::endl;
                auto* multimodal_bridge = get_multimodal_bridge();

                // Configure multimodal model
                MultimodalConfig mm_config;
                mm_config.model_name = name;
                mm_config.cache_precision = manager_->get_bridge()->cache_precision();
                mm_config.model_path = path;
                mm_config.mmproj_path = mmproj_path;
                int multimodal_context_size = 0;
                int multimodal_threads = 0;
                if (!read_bounded_integer(
                        body, "ctx_size", 8192, 128, 131072,
                        multimodal_context_size, validation_error) ||
                    !read_bounded_integer(
                        body, "n_threads", 4, 1, 256,
                        multimodal_threads, validation_error)) {
                    send_error(res, validation_error);
                    return;
                }
                mm_config.n_gpu_layers = requested_gpu_layers;
                mm_config.vram_budget_left_mb = manager_->get_bridge()->vram_budget_left_mb(config_.vram_budget_mb);
                mm_config.ctx_size = multimodal_context_size;
                mm_config.n_threads = multimodal_threads;
                mm_config.use_gpu = body.value("use_gpu", requested_gpu_layers != 0);

                manager_->get_bridge()->release_chat_sessions();  // Make room in GPU memory
                success = multimodal_bridge->load_model(mm_config);

                if (success) {
                    LogLine() << "[Server] Vision model loaded via MultimodalBridge" << std::endl;
                    LogLine() << "[Server] Vision support: " << (multimodal_bridge->supports_vision() ? "yes" : "no") << std::endl;
                } else {
                    LogLine() << "[Server] MultimodalBridge failed to load vision model" << std::endl;
                }
            } else
#endif
            {
                LogLine() << "[Server] Routing to ModelManager (llama.cpp)..." << std::endl;
                // Regular LLM models go through ModelManager
                GPUConfig gpu_config = GPUConfig::with_layers(requested_gpu_layers);
                gpu_config.vram_budget_mb = config_.vram_budget_mb;
                success = manager_->load_model(
                    name, path, false, DomainType::General,
                    gpu_config);
                loaded_as_text = success;
            }
        }

        auto end_time = std::chrono::high_resolution_clock::now();
        double load_time_ms = std::chrono::duration<double, std::milli>(end_time - start_time).count();

        if (success) {
            replies_.forget(name);     // The name may stand for another file now
            bool active = false;
            // Vision-named models loaded without a projector are served as text.
            if (loaded_as_text) {
                const ModelType loaded_type = manager_->get_model_type(name);
                const bool writes = loaded_type != ModelType::EMBEDDING && loaded_type != ModelType::RANKING;
                detected_type = writes ? ModelType::TEXT_LLM : loaded_type;
                active = writes && manager_->switch_model(name);
                if (writes && !active) {
                    send_error(
                        res,
                        "Model loaded but could not be made ready: " + name,
                        "activation_failed",
                        500);
                    return;
                }
                if (active) LogLine() << "[Server] Auto-switched to model: " << name << std::endl;
            }

            json response = {
                {"status", "success"},
                {"message", "Model loaded: " + name},
                {"model", name},
                {"model_type", model_type_to_string(detected_type)},
                {"load_time_ms", load_time_ms},
                {"cache_only", cache_only},
                {"strategy", requested_gpu_layers == 0
                    ? "cpu"
                    : (requested_gpu_layers == 999 ? "gpu" : "auto")},
                {"n_gpu_layers", requested_gpu_layers},
                {"active", active}
            };
            send_json(res, dump_response(response), 201);
            LogLine() << "[Server] Model '" << name << "' loaded in " << load_time_ms << "ms" << std::endl;
        } else {
            if (detected_type == ModelType::MULTIMODAL_VL && !mmproj_path.empty()) {
#ifdef SNAPLLM_HAS_MULTIMODAL
                std::string supported = format_supported_projector_types();
                send_error(
                    res,
                    "Failed to load vision model: " + name +
                        ". Ensure the projector is compatible. Supported types: " + supported,
                    "load_failed",
                    500
                );
#else
                send_error(res, "Vision support not enabled in this build", "not_supported", 501);
#endif
            } else {
                send_error(res, "Failed to load model: " + name, "load_failed", 500);
            }
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::load_speech_model(const SpeechFiles& files, SpeechKind kind, int gpu_layers,
                                      const json& body, httplib::Response& res) {
    int threads = 4;
    std::string error;
    if (!read_bounded_integer(body, "n_threads", 4, 1, 256, threads, error)) {
        send_error(res, error);
        return;
    }
    if (manager_->is_loaded(files.name)) {
        send_error(res, "A model with this name is loaded. Choose another name, or unload it first", "name_in_use", 409);
        return;
    }
    // A model that speaks is tried at once, which needs its turn like every request
    if (!acquire_inference_gate(config_.timeout_seconds * 1000, files.name)) {
        send_error(res, "Server busy - too many concurrent inference requests. Please retry.", "server_busy", 503);
        return;
    }
    const InferenceGateGuard gate_guard(true, [&] { release_inference_gate(files.name); });
    const auto start = std::chrono::steady_clock::now();
    manager_->get_bridge()->release_chat_sessions();  // Make room in GPU memory
    const int layers = gpu_layers < 0
        ? automatic_gpu_layers(files.path, files.projector_path,
                               manager_->get_bridge()->vram_budget_left_mb(config_.vram_budget_mb))
        : gpu_layers;
    error = speech_->load(files.name, files.path, files.projector_path, layers, inference_threads(threads));
    if (!error.empty()) {
        LogLine(std::cerr) << "[Server] Speech model '" << files.name << "': " << error << std::endl;
        send_error(res, error, "load_failed", 422);
        return;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    LogLine() << "[Server] Speech model '" << files.name << "' loaded in " << ms << "ms" << std::endl;
    send_json(res, dump_response({
        {"status", "success"}, {"message", "Model loaded: " + files.name}, {"model", files.name},
        {"model_type", model_type_to_string(kind == SpeechKind::Listens ? ModelType::AUDIO_STT : ModelType::AUDIO_TTS)},
        {"load_time_ms", ms}, {"cache_only", false},
        {"strategy", gpu_layers == 0 ? "cpu" : (gpu_layers == 999 ? "gpu" : "auto")},
        {"n_gpu_layers", gpu_layers}, {"active", false}}), 201);
}

void SnapLLMServer::handle_switch_model(const httplib::Request& req, httplib::Response& res) {
    try {
        json body = json::parse(req.body);
        // Accept both 'model_id' (API standard) and 'name' (legacy) for compatibility
        std::string name;
        std::string validation_error;
        if (!read_bounded_string_alias(
                body, "model_id", "name", "", 255,
                false, name, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        if (!limits::is_valid_identifier_component(name)) {
            send_error(res, "'model_id' must be a safe model identifier");
            return;
        }

        const ModelType made_for = manager_->get_model_type(name);
        if (made_for == ModelType::EMBEDDING || made_for == ModelType::RANKING || speech_->find(name)) {
            send_error(res, "The model '" + name + "' cannot write text, so it cannot be the active model",
                       "invalid_request_error", 422);
            return;
        }

        auto start_time = std::chrono::high_resolution_clock::now();
        bool success;
        {
            std::lock_guard<std::mutex> switch_lock(model_switch_mutex_);
            success = manager_->switch_model(name);
        }
        auto end_time = std::chrono::high_resolution_clock::now();

        double switch_time_ms = std::chrono::duration<double, std::milli>(end_time - start_time).count();

        if (success) {
            json response = {
                {"status", "success"},
                {"message", "Switched to model: " + name},
                {"model", name},
                {"switch_time_ms", switch_time_ms}
            };
            send_json(res, dump_response(response));
            LogLine() << "[Server] Switched to '" << name << "' in " << switch_time_ms << "ms" << std::endl;
        } else {
            send_error(res, "Model not found: " + name, "not_found", 404);
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_unload_model(const httplib::Request& req, httplib::Response& res) {
    try {
        json body = json::parse(req.body);
        // Accept both 'model_id' (API standard) and 'name' (legacy) for compatibility
        std::string name;
        std::string validation_error;
        if (!read_bounded_string_alias(
                body, "model_id", "name", "", 255,
                false, name, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        if (!limits::is_valid_identifier_component(name)) {
            send_error(res, "'model_id' must be a safe model identifier");
            return;
        }

        bool unloaded = false;
        std::string model_type = "llm";

#ifdef SNAPLLM_HAS_DIFFUSION
        // Check if this is a diffusion model first
        auto* diffusion_bridge = get_diffusion_bridge(config_.workspace_root);
        if (diffusion_bridge->is_model_loaded(name)) {
            diffusion_bridge->unload_model(name);
            unloaded = true;
            model_type = "diffusion";
            LogLine() << "[Server] Unloaded diffusion model: " << name << std::endl;
        }
#endif

#ifdef SNAPLLM_HAS_MULTIMODAL
        if (!unloaded && get_multimodal_bridge()->get_model_name() == name) {
            get_multimodal_bridge()->unload();
            unloaded = true;
            model_type = "vision";
            LogLine() << "[Server] Unloaded vision model: " << name << std::endl;
        }
#endif

        if (const auto kind = unloaded ? std::nullopt : speech_->find(name)) {
            unloaded = speech_->unload(name);
            model_type = *kind == SpeechKind::Listens ? "transcription" : "speech";
            LogLine() << "[Server] Unloaded speech model: " << name << std::endl;
        }

        // If not a diffusion or vision model, try unloading from LLM manager
        if (!unloaded && manager_->is_loaded(name)) {
            manager_->unload_model(name);
            replies_.forget(name);
            unloaded = true;
            LogLine() << "[Server] Unloaded LLM model: " << name << std::endl;
        }

        if (unloaded) {
            json response = {
                {"status", "success"},
                {"message", "Model unloaded: " + name},
                {"model_type", model_type},
                {"current_model", manager_->get_current_model()}
            };
            send_json(res, dump_response(response));
        } else {
            send_error(res, "Model not found: " + name, "not_found", 404);
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Folder Scanning Endpoint
// ============================================================================

void SnapLLMServer::handle_scan_folder(const httplib::Request& req, httplib::Response& res) {
    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }
        std::string path;
        std::string validation_error;
        if (!read_bounded_string(
                body, "path", "", limits::kMaximumStringBytes,
                false, path, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        const auto roots = [this] {
            std::shared_lock<std::shared_mutex> lock(config_mutex_);
            return request_path_roots(config_);
        }();
        auto canonical = limits::canonical_path_within_roots(roots, fs::path(path));
        if (!canonical) {
            send_error(
                res,
                "'path' must be within the configured model or workspace root",
                "invalid_path",
                400);
            return;
        }
        path = canonical->string();

        LogLine() << "[Server] Scanning folder: " << path << std::endl;

        // Check if path exists
        if (!fs::exists(path)) {
            send_error(res, "Path does not exist: " + path, "not_found", 404);
            return;
        }

        if (!fs::is_directory(path)) {
            send_error(res, "Path is not a directory: " + path, "invalid_path", 400);
            return;
        }

        // Scan for GGUF models and safetensors diffusion checkpoints
        constexpr size_t kMaximumScannedModels = 10000;
        constexpr auto kMaximumScanDuration = std::chrono::seconds(5);
        const auto scan_started = std::chrono::steady_clock::now();
        std::vector<json> models;
        for (const auto& entry : fs::directory_iterator(path)) {
            if (models.size() >= kMaximumScannedModels ||
                std::chrono::steady_clock::now() - scan_started > kMaximumScanDuration) {
                send_error(
                    res,
                    "Folder scan exceeded its result or time limit",
                    "scan_limit_exceeded",
                    413);
                return;
            }
            if (entry.is_regular_file()) {
                std::string filename = entry.path().filename().string();
                std::string ext = entry.path().extension().string();
                const std::string model_name = entry.path().stem().string();

                // Convert extension to lowercase for comparison
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

                if (ext == ".gguf" || ext == ".safetensors") {
                    // Get file info
                    auto file_size = fs::file_size(entry.path());
                    auto last_write = fs::last_write_time(entry.path());

                    // Determine quantization from filename
                    std::string quantization = "unknown";
                    std::vector<std::string> quant_types = {
                        "Q8_0", "Q6_K", "Q5_K_M", "Q5_K_S", "Q5_K", "Q5_0", "Q5_1",
                        "Q4_K_M", "Q4_K_S", "Q4_K", "Q4_0", "Q4_1",
                        "Q3_K_M", "Q3_K_S", "Q3_K_L", "Q3_K",
                        "Q2_K", "IQ4_XS", "IQ3_M", "IQ2_S", "F16", "F32"
                    };
                    for (const auto& qt : quant_types) {
                        if (filename.find(qt) != std::string::npos) {
                            quantization = qt;
                            break;
                        }
                    }

                    models.push_back({
                        {"path", entry.path().string()},
                        {"filename", filename},
                        {"name", model_name},
                        {"size_bytes", file_size},
                        {"size_gb", static_cast<double>(file_size) / (1024.0 * 1024.0 * 1024.0)},
                        {"quantization", quantization}
                    });
                }
            }
        }

        // Sort by name
        std::sort(models.begin(), models.end(), [](const json& a, const json& b) {
            return a["name"].get<std::string>() < b["name"].get<std::string>();
        });

        json response = {
            {"status", "success"},
            {"path", path},
            {"count", models.size()},
            {"models", models},
            {"total_memory_bytes", computer_memory()}
        };

        send_json(res, dump_response(response));
        LogLine() << "[Server] Found " << models.size() << " models in " << path << std::endl;

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const fs::filesystem_error& e) {
        send_internal_error(res, "folder scan", e);
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Cache Management Endpoints
// ============================================================================

void SnapLLMServer::handle_cache_stats(const httplib::Request&, httplib::Response& res) {
    auto models = manager_->get_loaded_models();

    json models_array = json::array();
    size_t total_memory_bytes = 0;
    uint64_t total_cache_hits = 0;
    uint64_t total_cache_misses = 0;
    uint64_t total_reads = 0;
    uint64_t total_writes = 0;
    uint64_t total_bytes_read = 0;
    uint64_t total_bytes_written = 0;

    for (const auto& model : models) {
        // Get workspace for cache stats if available
        auto workspace = manager_->get_workspace(model);

        json model_stats = {
            {"model_id", model},
            {"is_current", model == manager_->get_current_model()},
            {"cache_hits", 0},
            {"cache_misses", 0},
            {"cache_hit_rate", 0.0},
            {"processing_hits", 0},
            {"processing_misses", 0},
            {"processing_hit_rate", 0.0},
            {"generation_hits", 0},
            {"generation_misses", 0},
            {"generation_hit_rate", 0.0},
            {"total_reads", 0},
            {"total_writes", 0},
            {"bytes_read", 0},
            {"bytes_written", 0},
            {"workspace_total_mb", 0},
            {"workspace_used_mb", 0},
            {"workspace_utilization", 0.0},
            {"tensor_cache_used_mb", 0},
            {"tensor_cache_budget_mb", 0},
            {"tensor_cache_utilization", 0.0},
            {"cached_tensor_count", 0},
            {"fragmentation", 0.0},
            {"estimated_speedup", 1.0},
            {"memory_usage_mb", 0}
        };

        if (workspace) {
            // Get VPIDStats from workspace
            const auto& stats = workspace->get_stats();

            uint64_t hits = stats.cache_hits.load();
            uint64_t misses = stats.cache_misses.load();
            uint64_t reads = stats.total_reads.load();
            uint64_t writes = stats.total_writes.load();
            uint64_t br = stats.bytes_read.load();
            uint64_t bw = stats.bytes_written.load();

            model_stats["cache_hits"] = hits;
            model_stats["cache_misses"] = misses;
            model_stats["cache_hit_rate"] = stats.get_hit_rate();
            model_stats["processing_hits"] = hits;
            model_stats["processing_misses"] = misses;
            model_stats["processing_hit_rate"] = stats.get_hit_rate();
            model_stats["generation_hits"] = 0;
            model_stats["generation_misses"] = 0;
            model_stats["generation_hit_rate"] = 0.0;
            model_stats["total_reads"] = reads;
            model_stats["total_writes"] = writes;
            model_stats["bytes_read"] = br;
            model_stats["bytes_written"] = bw;
            model_stats["workspace_total_mb"] = workspace->get_total_size() / (1024 * 1024);
            model_stats["workspace_used_mb"] = workspace->get_used_size() / (1024 * 1024);
            model_stats["workspace_utilization"] = workspace->get_total_size() > 0 ?
                (double)workspace->get_used_size() / workspace->get_total_size() : 0.0;
            model_stats["fragmentation"] = workspace->get_fragmentation();

            // Get tensor cache stats if available
            auto* tensor_cache = workspace->get_tensor_cache();
            if (tensor_cache) {
                size_t cache_used = tensor_cache->get_used_bytes();
                size_t cache_budget = tensor_cache->get_budget_bytes();

                model_stats["tensor_cache_used_mb"] = cache_used / (1024 * 1024);
                model_stats["tensor_cache_budget_mb"] = cache_budget / (1024 * 1024);
                model_stats["tensor_cache_utilization"] = tensor_cache->get_utilization();
                model_stats["tensor_cache_hit_rate"] = tensor_cache->get_hit_rate();
                model_stats["cached_tensor_count"] = tensor_cache->get_cached_count();
                model_stats["memory_usage_mb"] = static_cast<int64_t>(cache_used / (1024 * 1024));

                total_memory_bytes += cache_used;
            } else {
                model_stats["memory_usage_mb"] = model_stats["workspace_used_mb"];
            }

            // Estimate speedup based on hit rate (higher hit rate = faster inference)
            double hit_rate = stats.get_hit_rate();
            model_stats["estimated_speedup"] = 1.0 + (hit_rate * 2.0);  // Up to 3x with 100% hit rate

            // Aggregate totals
            total_cache_hits += hits;
            total_cache_misses += misses;
            total_reads += reads;
            total_writes += writes;
            total_bytes_read += br;
            total_bytes_written += bw;
        }

        models_array.push_back(model_stats);
    }

    // Calculate global hit rate
    double global_hit_rate = (total_cache_hits + total_cache_misses) > 0 ?
        (double)total_cache_hits / (total_cache_hits + total_cache_misses) : 0.0;

    json response = {
        {"status", "success"},
        {"models", models_array},
        {"total_memory_mb", static_cast<int64_t>(total_memory_bytes / (1024 * 1024))},
        {"summary", {
            {"total_models", models.size()},
            {"current_model", manager_->get_current_model()},
            {"total_memory_mb", static_cast<int64_t>(total_memory_bytes / (1024 * 1024))},
            {"total_cache_hits", total_cache_hits},
            {"total_cache_misses", total_cache_misses},
            {"global_hit_rate", global_hit_rate},
            {"total_reads", total_reads},
            {"total_writes", total_writes},
            {"total_bytes_read_mb", static_cast<int64_t>(total_bytes_read / (1024 * 1024))},
            {"total_bytes_written_mb", static_cast<int64_t>(total_bytes_written / (1024 * 1024))},
            {"average_speedup", 1.0 + (global_hit_rate * 2.0)}
        }}
    };

    send_json(res, dump_response(response));
}

void SnapLLMServer::handle_cache_clear(const httplib::Request&, httplib::Response& res) {
    send_error(
        res,
        "Prompt-cache clearing is not implemented by this runtime",
        "not_supported",
        501);
}

void SnapLLMServer::handle_server_metrics(const httplib::Request&, httplib::Response& res) {
    // Calculate uptime
    auto now = std::chrono::steady_clock::now();
    auto uptime = std::chrono::duration_cast<std::chrono::seconds>(now - start_time_).count();
    const auto gate = inference_gate_.state();

    // Get model metrics
    auto models = manager_->get_loaded_models();
    json models_array = json::array();

    for (const auto& model_id : models) {
        double tps = 0.0;
        double avg_latency = 0.0;
        uint64_t requests = 0;
        uint64_t tokens = 0;
        uint32_t in_flight = 0;

        {
            std::lock_guard<std::mutex> lock(model_metrics_mutex_);
            auto it = model_metrics_.find(model_id);
            if (it != model_metrics_.end()) {
                requests = it->second.requests;
                tokens = it->second.tokens_generated;
                in_flight = it->second.in_flight;
                avg_latency = (requests > 0) ? (it->second.total_latency_ms / requests) : 0.0;
                if (it->second.total_latency_ms > 0.0) {
                    tps = (tokens / (it->second.total_latency_ms / 1000.0));
                }
            }
        }

        models_array.push_back({
            {"model_name", model_id},
            {"tokens_per_second", tps},
            {"avg_latency_ms", avg_latency},
            {"requests", requests},
            {"tokens_generated", tokens}
            ,{"in_flight", in_flight}
        });
    }

    const std::string support = gpu_support();
    json gpus = json::array();
    for (const auto& gpu : recent_gpu_memory().devices) {
        json entry = {{"name", gpu.name}};
        entry["total_mb"] = gpu.total_mb ? json(*gpu.total_mb) : json();
        entry["free_mb"] = gpu.free_mb ? json(*gpu.free_mb) : json();
        gpus.push_back(std::move(entry));
    }

    json response = {
        {"status", "success"},
        {"gpu", {{"support", support.empty() ? json() : json(support)}, {"devices", std::move(gpus)}}},
        {"total_requests", total_requests_.load()},
        {"total_tokens_generated", total_tokens_.load()},
        {"total_errors", total_errors_.load()},
        {"uptime_seconds", uptime},
        {"scheduler", {
            {"active_inferences", gate.active},
            {"active_chats", gate.grouped},
            {"max_active_inferences", gate.limit},
            {"waiting_inferences", gate.waiting},
            {"admission", "bounded_fifo_gate"}
        }},
        {"models", models_array}
    };

    send_json(res, dump_response(response));
}

// ============================================================================
// Text Generation Endpoints (non-chat)
// ============================================================================

void SnapLLMServer::handle_generate(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;

    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        std::string validation_error;
        std::string prompt;
        if (!read_bounded_string(
                body, "prompt", "", limits::kMaximumPromptBytes,
                false, prompt, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        std::string model;
        if (!read_bounded_string(
                body, "model", default_model_for(caller),
                limits::kMaximumStringBytes, true, model, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        RouteRequest route_request;
        route_request.requested_model = model;
        const ModelChoice usable_models = pick_text_models(route_request, caller, res, true);
        if (usable_models.models.empty()) return;
        model = arrange(usable_models, {}, next_turn(usable_models)).front();
        int max_tokens = 0;
        if (!read_bounded_integer(
                body, "max_tokens", 512,
                limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                max_tokens, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        float temperature = 0.0f;
        float top_p = 0.0f;
        float repeat_penalty = 0.0f;
        int top_k = 0;
        if (!read_bounded_float(body, "temperature", 0.8, 0.0, 2.0, temperature, validation_error) ||
            !read_bounded_float(body, "top_p", 0.95, 0.0, 1.0, top_p, validation_error) ||
            !read_bounded_integer(body, "top_k", 40, 0, 1000, top_k, validation_error) ||
            !read_bounded_float(body, "repeat_penalty", 1.1, 0.0, 10.0, repeat_penalty, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        // Resolve the request model without mutating process-wide selection.
        std::string current_model = model.empty() ? manager_->get_current_model() : model;
        model_request_started(current_model);
        InferenceGateGuard model_metrics_guard(true, [this, current_model]() {
            model_request_finished(current_model);
        });
        if (current_model.empty()) {
            send_error(res, "No model loaded", "no_model", 400);
            return;
        }
        if (!wait_for_turn(req, res)) return;
        const InferenceGateGuard gate_guard(true, [this] { release_inference_gate(); });
        if (!manager_->is_loaded(current_model)) {
            send_error(res, "Model not loaded: " + current_model, "model_not_found", 404);
            return;
        }

        auto start_time = std::chrono::high_resolution_clock::now();

        size_t actual_tokens = 0;
        size_t prompt_tokens = 0;
        if (!guard_local({&prompt}, res)) return;
        std::string result = manager_->generate_for_model(
            current_model, prompt, static_cast<size_t>(max_tokens), &actual_tokens,
            temperature, top_p, top_k, repeat_penalty, &prompt_tokens, [&req] { return !req.is_connection_closed(); }
        );

        auto end_time = std::chrono::high_resolution_clock::now();
        double generation_time = std::chrono::duration<double>(end_time - start_time).count();

        int tokens = static_cast<int>(actual_tokens > 0 ? actual_tokens : estimate_tokens(result));
        double tokens_per_second = (generation_time > 0) ? (tokens / generation_time) : 0;

        total_tokens_ += tokens;
        UsageAmount used;
        used.requests = 1;
        used.input_tokens = prompt_tokens;
        used.output_tokens = static_cast<uint64_t>(tokens);
        used.latency_ms = generation_time * 1000.0;
        record_usage(caller, current_model, used);

        json response = {
            {"status", "success"},
            {"prompt", prompt},
            {"generated_text", result},
            {"model", current_model},
            {"max_tokens", max_tokens},
            {"generation_time_s", generation_time},
            {"tokens_per_second", tokens_per_second}
        };

        send_json(res, dump_response(response));

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_generate_batch(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;

    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        // Parse global defaults
        std::string validation_error;
        std::string model;
        if (!read_bounded_string(
                body, "model", default_model_for(caller),
                limits::kMaximumStringBytes, true, model, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        RouteRequest route_request;
        route_request.requested_model = model;
        const ModelChoice usable_models = pick_text_models(route_request, caller, res, true);
        if (usable_models.models.empty()) return;
        model = arrange(usable_models, {}, next_turn(usable_models)).front();
        int default_max_tokens = 0;
        if (!read_bounded_integer(
                body, "max_tokens", 512,
                limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                default_max_tokens, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        float default_temp = 0.0f;
        float default_top_p = 0.0f;
        float default_repeat = 0.0f;
        int default_top_k = 0;
        if (!read_bounded_float(body, "temperature", 0.8, 0.0, 2.0, default_temp, validation_error) ||
            !read_bounded_float(body, "top_p", 0.95, 0.0, 1.0, default_top_p, validation_error) ||
            !read_bounded_integer(body, "top_k", 40, 0, 1000, default_top_k, validation_error) ||
            !read_bounded_float(body, "repeat_penalty", 1.1, 0.0, 10.0, default_repeat, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        // Build BatchPromptItem list from either "items" (new) or "prompts" (legacy) format
        std::vector<snapllm::BatchPromptItem> items;

        if (body.contains("items") && body["items"].is_array()) {
            if (!limits::is_valid_batch_count(body["items"].size())) {
                send_error(res, "'items' exceeds the batch limit");
                return;
            }
            // New rich format with per-prompt messages and parameters
            for (const auto& item_json : body["items"]) {
                if (!item_json.is_object()) {
                    send_error(res, "Each batch item must be an object");
                    return;
                }
                snapllm::BatchPromptItem item;

                if (item_json.contains("messages") && item_json["messages"].is_array()) {
                    std::size_t total_message_bytes = 0;
                    if (!validate_text_messages(
                            item_json["messages"], validation_error,
                            total_message_bytes)) {
                        send_error(res, validation_error);
                        return;
                    }
                    for (const auto& msg : item_json["messages"]) {
                        item.messages.push_back({
                            msg.value("role", "user"),
                            msg.value("content", "")
                        });
                    }
                } else if (item_json.contains("prompt")) {
                    if (!read_bounded_string(
                            item_json, "prompt", "",
                            limits::kMaximumPromptBytes, false,
                            item.raw_prompt, validation_error)) {
                        send_error(res, validation_error);
                        return;
                    }
                } else {
                    send_error(res, "Each batch item requires 'messages' or 'prompt'");
                    return;
                }

                int item_max_tokens = 0;
                if (!read_bounded_integer(
                        item_json, "max_tokens", default_max_tokens,
                        limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                        item_max_tokens, validation_error)) {
                    send_error(res, validation_error);
                    return;
                }
                item.max_tokens = item_max_tokens;
                float item_temperature = 0.0f;
                float item_top_p = 0.0f;
                float item_repeat_penalty = 0.0f;
                int item_top_k = 0;
                if (!read_bounded_float(item_json, "temperature", default_temp, 0.0, 2.0, item_temperature, validation_error) ||
                    !read_bounded_float(item_json, "top_p", default_top_p, 0.0, 1.0, item_top_p, validation_error) ||
                    !read_bounded_integer(item_json, "top_k", default_top_k, 0, 1000, item_top_k, validation_error) ||
                    !read_bounded_float(item_json, "repeat_penalty", default_repeat, 0.0, 10.0, item_repeat_penalty, validation_error)) {
                    send_error(res, validation_error);
                    return;
                }
                item.temperature = item_temperature;
                item.top_p = item_top_p;
                item.top_k = item_top_k;
                item.repeat_penalty = item_repeat_penalty;
                if (item_json.contains("system_prompt")) {
                    std::string system_prompt;
                    if (!read_bounded_string(
                            item_json, "system_prompt", "",
                            limits::kMaximumPromptBytes, true,
                            system_prompt, validation_error)) {
                        send_error(res, validation_error);
                        return;
                    }
                    item.system_prompt = std::move(system_prompt);
                }

                items.push_back(std::move(item));
            }
        } else if (body.contains("prompts") && body["prompts"].is_array()) {
            if (!limits::is_valid_batch_count(body["prompts"].size())) {
                send_error(res, "'prompts' exceeds the batch limit");
                return;
            }
            // Legacy format: simple string array
            for (const auto& p : body["prompts"]) {
                if (!p.is_string() ||
                    !limits::is_valid_prompt_size(
                        p.get_ref<const std::string&>().size())) {
                    send_error(res, "Each prompt must be a non-empty bounded string");
                    return;
                }
                snapllm::BatchPromptItem item;
                item.raw_prompt = p.get<std::string>();
                item.max_tokens = default_max_tokens;
                items.push_back(std::move(item));
            }
        } else {
            send_error(res, "Missing 'items' or 'prompts' array in request body");
            return;
        }

        if (items.empty()) {
            send_error(res, "Empty batch request");
            return;
        }

        // Resolve the request model without mutating process-wide selection.
        std::string current_model = model.empty() ? manager_->get_current_model() : model;
        model_request_started(current_model);
        InferenceGateGuard model_metrics_guard(true, [this, current_model]() {
            model_request_finished(current_model);
        });
        if (current_model.empty()) {
            send_error(res, "No model loaded", "no_model", 400);
            return;
        }
        if (!wait_for_turn(req, res)) return;
        const InferenceGateGuard gate_guard(true, [this] { release_inference_gate(); });
        if (!manager_->is_loaded(current_model)) {
            send_error(res, "Model not loaded: " + current_model, "model_not_found", 404);
            return;
        }

        auto start_time = std::chrono::high_resolution_clock::now();

        std::vector<std::string*> texts;
        for (auto& item : items) {
            texts.push_back(&item.raw_prompt);
            if (item.system_prompt) texts.push_back(&*item.system_prompt);
            for (auto& message : item.messages) texts.push_back(&message.content);
        }
        if (!guard_local(texts, res)) return;

        // Each prompt counts as a request. The first one already did when access was checked
        const bool limited = caller.role != Role::Admin;
        if (limited && items.size() > 1) {
            if (const auto refusal = usage_->admit(caller, true, items.size() - 1)) {
                res.set_header("Retry-After", std::to_string(refusal->retry_after));
                send_error(res, refusal->message, "rate_limit_error", 429);
                return;
            }
        }

        // In groups that run at the same time, so that a limit on tokens stops the rest
        constexpr size_t kGroup = 8;
        std::vector<snapllm::BatchResult> results;
        for (size_t from = 0; from < items.size(); from += kGroup) {
            if (req.is_connection_closed()) return;
            const size_t count = (std::min)(kGroup, items.size() - from);
            const auto refusal = limited && from > 0 ? usage_->admit(caller, false) : std::nullopt;
            if (refusal) {
                snapllm::BatchResult stopped;
                stopped.success = false;
                stopped.error = refusal->message;
                results.insert(results.end(), items.size() - from, stopped);
                break;
            }
            const auto began = std::chrono::steady_clock::now();
            const auto group = manager_->generate_batch_for_model(
                current_model, {items.begin() + static_cast<std::ptrdiff_t>(from), items.begin() + static_cast<std::ptrdiff_t>(from + count)},
                default_temp, default_top_p, default_top_k, default_repeat, [&req] { return !req.is_connection_closed(); });
            UsageAmount used;
            used.requests = count;
            for (const auto& one : group) {
                used.input_tokens += one.prompt_tokens;
                used.output_tokens += one.tokens_generated;
            }
            used.latency_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
            record_usage(caller, current_model, used);
            results.insert(results.end(), group.begin(), group.end());
        }

        auto end_time = std::chrono::high_resolution_clock::now();
        double total_time = std::chrono::duration<double>(end_time - start_time).count();

        // Build response
        json results_array = json::array();
        int successful = 0;
        int total_generated_tokens = 0;
        for (size_t i = 0; i < results.size(); ++i) {
            json result_obj = {
                {"index", static_cast<int>(i)},
                {"generated_text", results[i].generated_text},
                {"tokens_generated", static_cast<int>(results[i].tokens_generated)},
                {"latency_ms", results[i].latency_ms},
                {"success", results[i].success}
            };
            if (!results[i].success) {
                result_obj["error"] = results[i].error;
            }
            // Include prompt info for reference
            if (i < items.size()) {
                if (!items[i].raw_prompt.empty()) {
                    result_obj["prompt"] = items[i].raw_prompt;
                } else if (!items[i].messages.empty()) {
                    result_obj["prompt"] = items[i].messages.back().content;
                }
            }
            results_array.push_back(result_obj);

            if (results[i].success) {
                successful++;
                total_generated_tokens += static_cast<int>(results[i].tokens_generated);
            }
        }

        double avg_time = (items.size() > 0) ? (total_time / items.size()) : 0;

        // Update aggregate metrics
        total_requests_.fetch_add(static_cast<uint64_t>(items.size()));
        total_tokens_ += total_generated_tokens;

        json response = {
            {"status", "success"},
            {"results", results_array},
            {"model", current_model},
            {"total_prompts", static_cast<int>(items.size())},
            {"successful", successful},
            {"total_time_s", total_time},
            {"avg_time_per_prompt_s", avg_time},
            {"parallel_sequences", (std::min)(static_cast<int>(items.size()), 8)}
        };

        send_json(res, dump_response(response));

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

// ============================================================================
// Diffusion Endpoints (Image/Video Generation)
// ============================================================================

#ifdef SNAPLLM_HAS_DIFFUSION
struct SnapLLMServer::Pictures {
    std::string model;
    ImageSize size;
    int64_t seed = 0;                 ///< Of the first one. The next ones count on from it
    double seconds = 0.0;
    std::vector<std::string> files;   ///< PNG or JPEG
};

/// Makes the pictures of a request that was checked. Otherwise, the error is in `res`.
std::optional<SnapLLMServer::Pictures> SnapLLMServer::make_pictures(
    ImageRequest request, const httplib::Request& req, const Caller& caller, httplib::Response& res) {
    auto* bridge = get_diffusion_bridge(config_.workspace_root);
    Pictures pictures;
    const auto loaded = bridge->get_loaded_models();
    if (!request.model.empty()) {
        pictures.model = request.model;
        const auto choice = resolve_model(request.model, loaded, caller);
        if (choice.problem == ModelChoice::Problem::NotAllowed) {
            send_choice_error(choice, res);
            return std::nullopt;
        }
        if (!choice.models.empty()) pictures.model = arrange(choice, {}, next_turn(choice)).front();
    } else {
        const auto usable = std::find_if(loaded.begin(), loaded.end(),
            [&](const std::string& name) { return caller.may_use(name); });
        if (usable == loaded.end()) {
            send_error(res, loaded.empty() ? "No diffusion model loaded"
                : "None of the image models that this API key may use is loaded", "no_model", 400);
            return std::nullopt;
        }
        pictures.model = *usable;
    }
    const auto info = bridge->get_model_info(pictures.model);
    if (!info) {
        send_error(res, "Diffusion model not loaded: " + pictures.model, "model_not_found", 404);
        return std::nullopt;
    }

    const auto defaults = image_defaults(
        info->architecture, info->model_path.empty() ? info->diffusion_model_path : info->model_path, request.effort);
    pictures.size = request.width > 0 ? ImageSize{request.width, request.height} : info->default_size;
    // All of them are in memory before the reply starts
    if (static_cast<uint64_t>(pictures.size.width) * static_cast<uint64_t>(pictures.size.height) *
            static_cast<uint64_t>(request.count) > limits::kMaximumImagePixels) {
        send_error(res, "These are too many pixels for one request. Ask for fewer or smaller images");
        return std::nullopt;
    }
    if (!guard_local({&request.prompt, &request.negative_prompt}, res)) return std::nullopt;

    if (!wait_for_turn(req, res)) return std::nullopt;
    const InferenceGateGuard gate_guard(true, [this]() { release_inference_gate(); });

    // Chosen here, so that the reply can say which one it was
    pictures.seed = request.seed >= 0 ? request.seed : static_cast<int64_t>(std::random_device{}() & 0x7fffffffU);
    ImageGenerationParams params;
    params.prompt = request.prompt;
    params.negative_prompt = request.negative_prompt;
    params.size = pictures.size;
    params.steps = request.steps > 0 ? request.steps : defaults.steps;
    params.cfg_scale = request.cfg_scale >= 0.0f ? request.cfg_scale : defaults.cfg_scale;

    const auto start = std::chrono::steady_clock::now();
    const auto finish = [&] {
        pictures.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        UsageAmount used;  // Image models do not count tokens
        used.requests = 1;
        used.latency_ms = pictures.seconds * 1000.0;
        record_usage(caller, pictures.model, used);
    };
    for (int i = 0; i < request.count; ++i) {
        if (req.is_connection_closed()) {  // One picture cannot be stopped, but the next ones can
            if (i > 0) finish();
            send_error(res, "The client has closed the connection", "client_closed_request", 499);
            return std::nullopt;
        }
        params.seed = pictures.seed + i;
        const GenerationResult result = bridge->generate_image(pictures.model, params);
        if (!result.success) {
            if (i > 0) finish();
            if (result.wrong_size) {
                send_error(res, result.error_message);
            } else if (!bridge->get_model_info(pictures.model)) {  // Someone has unloaded it meanwhile
                send_error(res, "Diffusion model not loaded: " + pictures.model, "model_not_found", 404);
            } else {
                send_error(res, result.error_message, "generation_failed", 500);
            }
            return std::nullopt;
        }
        auto file = DiffusionBridge::encode_image(result.images.front(), result.image_size,
                                                  request.jpeg ? request.jpeg_quality : 0);
        if (file.empty()) {
            finish();
            send_error(res, "The image could not be written", "save_failed", 500);
            return std::nullopt;
        }
        pictures.files.push_back(std::move(file));
    }
    finish();
    return pictures;
}

/// Saves a PNG. Returns its path on this server, or nothing with the error in `res`.
std::optional<std::string> SnapLLMServer::save_picture(const std::string& png, httplib::Response& res) {
    const fs::path folder = fs::path(config_.workspace_root) / "images";
    const std::string name = generate_completion_id() + ".png";
    std::error_code error;
    fs::create_directories(folder, error);
    std::ofstream file(folder / name, std::ios::binary);
    file.write(png.data(), static_cast<std::streamsize>(png.size()));
    file.close();
    if (!file) {
        send_error(res, "Failed to save generated image", "save_failed", 500);
        return std::nullopt;
    }
    LogLine() << "[Server] Image saved: " << name << std::endl;
    return "/api/v1/images/" + name;
}

/// The address of this server as the client knows it.
static std::string address_for(const httplib::Request& req, bool encrypted) {
    const std::string host = req.get_header_value("Host");
    const bool https = encrypted || req.get_header_value("X-Forwarded-Proto") == "https";  // Behind a proxy
    return std::string(https ? "https://" : "http://") + (host.empty() ? "localhost:6930" : host);
}
#endif

void SnapLLMServer::handle_images(const httplib::Request& req, httplib::Response& res) {
#ifdef SNAPLLM_HAS_DIFFUSION
    const Caller caller = identify(req);
    total_requests_++;
    try {
        ImageRequest request;
        std::string error;
        if (!read_image_request(json::parse(req.body), request, error)) {
            send_error(res, error);
            return;
        }
        const auto pictures = make_pictures(request, req, caller, res);
        if (!pictures) return;
        json data = json::array();
        for (const auto& file : pictures->files) {
            if (request.url) {
                const auto path = save_picture(file, res);
                if (!path) return;
                data.push_back({{"url", address_for(req, certificate_ != nullptr) + *path}});
            } else {
                data.push_back({{"b64_json", encryption::to_base64(file)}});
            }
        }
        send_json(res, json{{"created", get_timestamp()}, {"data", std::move(data)}, {"model", pictures->model},
                            {"background", "opaque"}, {"output_format", request.jpeg ? "jpeg" : "png"},
                            {"size", std::to_string(pictures->size.width) + "x" + std::to_string(pictures->size.height)},
                            {"seed", pictures->seed}}.dump());
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
#else
    (void)req;
    send_error(res, "Diffusion support not enabled. Build with SNAPLLM_HAS_DIFFUSION=1", "not_supported", 501);
#endif
}

void SnapLLMServer::handle_diffusion_generate(const httplib::Request& req, httplib::Response& res) {
#ifdef SNAPLLM_HAS_DIFFUSION
    const Caller caller = identify(req);
    total_requests_++;
    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }
        ImageRequest request;
        std::string error;
        if (!read_bounded_string(body, "prompt", "", ImageRequest::kMaxPromptBytes, false, request.prompt, error) ||
            !read_bounded_string(body, "negative_prompt", "", ImageRequest::kMaxPromptBytes, true, request.negative_prompt, error) ||
            !read_bounded_string(body, "model", "", limits::kMaximumStringBytes, true, request.model, error) ||
            !read_bounded_integer(body, "width", 512, limits::kMinimumImageDimension, limits::kMaximumImageDimension,
                                  request.width, error) ||
            !read_bounded_integer(body, "height", 512, limits::kMinimumImageDimension, limits::kMaximumImageDimension,
                                  request.height, error) ||
            !read_bounded_integer(body, "steps", 20, limits::kMinimumDiffusionSteps, limits::kMaximumDiffusionSteps,
                                  request.steps, error) ||
            !read_bounded_float(body, "cfg_scale", 7.0, 0.0, 30.0, request.cfg_scale, error)) {
            send_error(res, error);
            return;
        }
        if (!limits::is_valid_diffusion_request(request.width, request.height, request.steps)) {
            send_error(res, "Image dimensions exceed the pixel limit");
            return;
        }
        if (const auto seed = body.find("seed"); seed != body.end() && !seed->is_null()) {
            if (!seed->is_number_integer()) {
                send_error(res, "'seed' must be an integer");
                return;
            }
            // Unsigned ones could be too large for the other type
            request.seed = seed->is_number_unsigned()
                ? static_cast<int64_t>(std::min<uint64_t>(seed->get<uint64_t>(), ImageRequest::kMaxSeed))
                : std::max<int64_t>(seed->get<int64_t>(), -1);
        }

        const auto pictures = make_pictures(request, req, caller, res);
        if (!pictures) return;
        const auto path = save_picture(pictures->files.front(), res);
        if (!path) return;
        send_json(res, dump_response(json{
            {"status", "success"},
            {"images", json::array({address_for(req, certificate_ != nullptr) + *path})},
            {"image_url", *path},  // Keep for backward compatibility
            {"prompt", request.prompt},
            {"model", pictures->model},
            {"generation_time_s", pictures->seconds},
            {"seed", pictures->seed},
            {"width", request.width},
            {"height", request.height}
        }));
    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
#else
    (void)req;
    send_error(res, "Diffusion support not enabled. Build with SNAPLLM_HAS_DIFFUSION=1", "not_supported", 501);
#endif
}

void SnapLLMServer::handle_diffusion_video(const httplib::Request& req, httplib::Response& res) {
    (void)req;
    send_error(res, "Video generation is not supported in this build", "not_supported", 501);
}

// ============================================================================
// Vision/Multimodal Endpoint
// ============================================================================

void SnapLLMServer::handle_vision_generate(const httplib::Request& req, httplib::Response& res) {
#ifdef SNAPLLM_HAS_MULTIMODAL
    const Caller caller = identify(req);
    total_requests_++;

    try {
        json body = json::parse(req.body);
        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        std::string validation_error;
        std::string prompt;
        if (!read_bounded_string(
                body, "prompt", "", limits::kMaximumPromptBytes,
                false, prompt, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        // Accept both 'image' (single string) and 'images' (array) from frontend
        std::vector<std::string> image_data_list;
        if (body.contains("images") && !body["images"].is_array()) {
            send_error(res, "'images' must be an array");
            return;
        }
        if (body.contains("images") && body["images"].is_array()) {
            if (!limits::is_valid_vision_image_count(body["images"].size())) {
                send_error(res, "'images' exceeds the image count limit");
                return;
            }
            for (const auto& img : body["images"]) {
                if (!img.is_string() ||
                    !limits::is_valid_base64_image_size(
                        img.get_ref<const std::string&>().size())) {
                    send_error(res, "Each image must be a bounded base64 string");
                    return;
                }
                image_data_list.push_back(img.get<std::string>());
            }
        } else if (body.contains("image") && body["image"].is_string() &&
                   limits::is_valid_base64_image_size(
                       body["image"].get_ref<const std::string&>().size())) {
            image_data_list.push_back(body["image"].get<std::string>());
        } else if (body.contains("image")) {
            send_error(res, "'image' must be a bounded base64 string");
            return;
        }

        if (image_data_list.empty()) {
            send_error(res, "Missing 'image' or 'images' (base64) in request body");
            return;
        }

        std::string model;
        if (!read_bounded_string(
                body, "model", "", limits::kMaximumStringBytes,
                true, model, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        int max_tokens = 0;
        if (!read_bounded_integer(
                body, "max_tokens", 512,
                limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                max_tokens, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        ChatOptions options;
        options.max_tokens = max_tokens;
        if (!read_bounded_float(body, "temperature", 0.7, 0.0, 2.0, options.temperature, validation_error) ||
            !read_bounded_float(body, "top_p", 0.9, 0.0, 1.0, options.top_p, validation_error) ||
            !read_bounded_integer(body, "top_k", 40, 0, 1000, options.top_k, validation_error) ||
            !read_bounded_float(body, "repeat_penalty", 1.1, 0.0, 10.0, options.repeat_penalty, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        // Use the shared multimodal bridge
        auto* multimodal_bridge = get_multimodal_bridge();

        if (!multimodal_bridge->is_loaded()) {
            send_error(res, "No multimodal model loaded. Load a vision model first via POST /api/v1/models/load with model_type='vision' and mmproj_path", "no_model", 400);
            return;
        }
        const std::string vision_model = multimodal_bridge->get_model_name();
        if (!caller.may_use(vision_model)) {
            send_error(res, "This API key may not use the model '" + vision_model + "'",
                       "permission_error", 403);
            return;
        }

        if (!guard_local({&prompt}, res)) return;
        if (!wait_for_turn(req, res)) return;
        const InferenceGateGuard gate_guard(true, [this] { release_inference_gate(); });
        ChatMessageData message{"user", "", {}};
        for (const auto& image : image_data_list) {
            if (!add_picture(image, message, validation_error)) {
                send_error(res, validation_error);
                return;
            }
        }
        message.content += "\n" + without_marks(prompt);

        std::string answer;
        ChatStats stats;
        multimodal_bridge->chat(vision_model, {message}, [&](const std::string& token, int, bool) {
            answer += token;
            return !req.is_connection_closed();
        }, options, stats, [&] { return !req.is_connection_closed(); });
        if (!stats.error.empty()) {
            send_error(res, stats.error, stats.error_status < 500 ? "invalid_request_error" : "generation_failed", stats.error_status);
            return;
        }
        total_tokens_ += stats.generated_tokens;
        UsageAmount used;
        used.requests = 1;
        used.input_tokens = stats.prompt_tokens;
        used.output_tokens = stats.generated_tokens;
        used.latency_ms = stats.prefill_ms + stats.generation_ms;
        record_usage(caller, vision_model, used);
        send_json(res, dump_response({
            {"status", "success"},
            {"response", answer},
            {"model", vision_model},
            {"generation_time_s", used.latency_ms / 1000.0},
            {"tokens_per_second", stats.generation_ms > 0.0 ? static_cast<double>(stats.generated_tokens) * 1000.0 / stats.generation_ms : 0.0}
        }));

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
#else
    send_error(res, "Multimodal/vision support not enabled. Build with SNAPLLM_HAS_MULTIMODAL=1", "not_supported", 501);
#endif
}

// ============================================================================
// Response Utilities
// ============================================================================

void SnapLLMServer::send_json(httplib::Response& res, const std::string& json_str, int status) {
    res.status = status;
    res.set_content(json_str, MIMETYPE_JSON);
}

void SnapLLMServer::send_error(httplib::Response& res, const std::string& message,
                                const std::string& error_type, int status) {
    total_errors_++;
    json error = {
        {"error", {
            {"message", message},
            {"type", error_type},
            {"code", status}
        }}
    };
    res.status = status;
    res.set_content(dump_response(error), MIMETYPE_JSON);
}

void SnapLLMServer::send_internal_error(
    httplib::Response& res,
    const char* operation,
    const std::exception& error) {
    LogLine(std::cerr) << "[SnapLLM Server] " << res.get_header_value("X-Request-Id") << ": " << operation << " failed: "
              << error.what() << std::endl;
    send_error(res, "Internal server error", "server_error", 500);
}

std::string SnapLLMServer::generate_completion_id() {
    // Also names image files, so it must not be possible to guess
    return "chatcmpl-" + security::generate_api_key().substr(0, 24);
}

int64_t SnapLLMServer::get_timestamp() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

int SnapLLMServer::estimate_tokens(const std::string& text) {
    // Rough estimate: 1 token ≈ 4 characters
    return static_cast<int>(text.length() / 4);
}

// ============================================================================
// WebSocket Streaming Endpoint
// ============================================================================

void SnapLLMServer::handle_websocket_upgrade(const httplib::Request& req, httplib::Response& res) {
    (void)req;
    // WebSocket streaming is not supported in the local-only build.
    // Use SSE via /v1/chat/completions with stream=true instead.
    res.status = 426; // Upgrade Required
    json response = {
        {"status", "not_supported"},
        {"message", "WebSocket streaming is not supported in this build. Use SSE via /v1/chat/completions with stream=true."},
        {"recommended", {
            {"endpoint", "/v1/chat/completions"},
            {"stream", true}
        }}
    };
    send_json(res, dump_response(response), 426);
}

// ============================================================================
// Context API Endpoints (vPID L2 - KV Cache Persistence)
// ============================================================================

void SnapLLMServer::handle_context_ingest(const httplib::Request& req, httplib::Response& res) {
    const Caller caller = identify(req);
    total_requests_++;
    // === INFERENCE GATE: Context ingestion runs inference to build KV cache ===
    if (!wait_for_turn(req, res)) return;
    InferenceGateGuard gate_guard(true, [this]() { release_inference_gate(); });

    try {
        json body = json::parse(req.body);

        if (!body.is_object()) {
            send_error(res, "Request body must be a JSON object");
            return;
        }

        std::string validation_error;
        std::string content;
        std::string model_id;
        std::string name;
        std::string source;
        std::string priority;
        std::string dtype;
        if (!read_bounded_string(
                body, "content", "", limits::kMaximumPromptBytes,
                false, content, validation_error) ||
            !read_bounded_string_alias(
                body, "model_id", "model", manager_->get_current_model(),
                255, false, model_id, validation_error) ||
            !read_bounded_string(
                body, "name", "", 255, true, name, validation_error) ||
            !read_bounded_string(
                body, "source", "", limits::kMaximumStringBytes,
                true, source, validation_error) ||
            !read_bounded_string(
                body, "priority", "normal", 16,
                false, priority, validation_error) ||
            !read_bounded_string(
                body, "dtype", "fp16", 8,
                false, dtype, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        if (priority != "low" && priority != "normal" && priority != "high") {
            send_error(res, "'priority' must be low, normal, or high");
            return;
        }
        if (dtype != "fp16" && dtype != "fp32" &&
            dtype != "bf16" && dtype != "int8") {
            send_error(res, "'dtype' must be fp16, fp32, bf16, or int8");
            return;
        }
        int ttl_seconds = 0;
        if (!read_bounded_integer(
                body, "ttl_seconds", 0, 0, 31536000,
                ttl_seconds, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        // Build context spec
        ContextSpec spec;
        if (!guard_local({&content}, res)) return;
        spec.content = content;
        spec.model_id = model_id;
        spec.name = name;
        spec.source = source;
        spec.ttl_seconds = static_cast<uint32_t>(ttl_seconds);
        spec.priority = priority;
        {
            std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
            spec.context_size = config_.chat_context_size;
        }

        // Configure KV cache
        if (dtype == "fp32") spec.config.dtype = KVDataType::FP32;
        else if (dtype == "bf16") spec.config.dtype = KVDataType::BF16;
        else if (dtype == "int8") spec.config.dtype = KVDataType::INT8;
        else spec.config.dtype = KVDataType::FP16;

        spec.config.compress_on_store = body.value("compress", false);

        LogLine() << "[Server] Ingesting context for model '" << model_id << "'"
                  << " (" << content.size() << " chars)" << std::endl;

        auto start_time = std::chrono::high_resolution_clock::now();

        // Ingest context (synchronous for now)
        ContextIngestResult outcome;
        ContextHandle handle = context_manager_->ingest_sync(spec, &outcome);

        auto end_time = std::chrono::high_resolution_clock::now();
        double ingest_time_ms = std::chrono::duration<double, std::milli>(end_time - start_time).count();

        if (!handle.valid) {
            switch (outcome.error.kind) {
                case DocumentError::Kind::TooLong:
                    send_error(res, outcome.error.message, "context_too_long", 400);
                    break;
                case DocumentError::Kind::ModelUnavailable:
                    send_error(res, outcome.error.message, "model_not_loaded", 409);
                    break;
                default:
                    send_error(res, outcome.error.message, "ingest_failed", 500);
            }
            return;
        }

        // Get metadata for response
        auto metadata = context_manager_->get_metadata(handle);
        UsageAmount used;
        used.requests = 1;
        used.input_tokens = metadata ? metadata->token_count : 0;
        used.cached_tokens = outcome.reused ? used.input_tokens : 0;
        used.latency_ms = ingest_time_ms;
        record_usage(caller, model_id, used);

        json response = {
            {"status", "success"},
            {"context_id", handle.id},
            {"model_id", model_id},
            {"token_count", metadata ? metadata->token_count : 0},
            {"storage_size_mb", metadata ? (metadata->storage_size_bytes / (1024.0 * 1024.0)) : 0.0},
            {"name", metadata ? metadata->name : ""},
            {"tier", metadata ? metadata->tier : "hot"},
            {"reused", outcome.reused},
            {"saved", outcome.saved},
            {"ingest_time_ms", ingest_time_ms},
            {"message", std::string(outcome.reused
                ? "This text was ingested before; the existing context is used."
                : "Context ingested successfully.") + (outcome.saved ? ""
                : " It could not be saved to disk and will be lost when the server stops.")}
        };

        send_json(res, dump_response(response), outcome.reused ? 200 : 201);
        LogLine() << "[Server] Context '" << handle.id << "' ingested in " << ingest_time_ms << "ms" << std::endl;

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_list(const httplib::Request& req, httplib::Response& res) {
    try {
        context_manager_->remove_expired();

        // Get filter parameters
        std::string tier = req.get_param_value("tier");
        std::string model_id = req.get_param_value("model_id");

        std::vector<ContextHandle> handles;
        if (!tier.empty()) {
            handles = context_manager_->list_by_tier(tier);
        } else if (!model_id.empty()) {
            handles = context_manager_->list_by_model(model_id);
        } else {
            handles = context_manager_->list();
        }

        json contexts_array = json::array();
        for (const auto& handle : handles) {
            auto status = context_manager_->get_status(handle);
            auto metadata = context_manager_->get_metadata(handle);

            json ctx = {
                {"context_id", handle.id},
                {"model_id", metadata ? metadata->model_id : ""},
                {"name", metadata ? metadata->name : ""},
                {"token_count", status.token_count},
                {"memory_mb", status.memory_bytes / (1024.0 * 1024.0)},
                {"storage_size_mb", metadata ? metadata->storage_size_bytes / (1024.0 * 1024.0) : 0.0},
                {"tier", status.tier},
                {"saved", metadata && metadata->saved},
                {"access_count", metadata ? metadata->stats.access_count : 0},
                {"status", status.state == ResourceStatus::Ready ? "ready" :
                           status.state == ResourceStatus::Evicted ? "on_disk" : "loading"}
            };
            contexts_array.push_back(ctx);
        }

        json response = {
            {"status", "success"},
            {"contexts", contexts_array},
            {"count", contexts_array.size()},
            {"total_memory_mb", context_manager_->memory_usage() / (1024.0 * 1024.0)}
        };
        if (context_manager_->unreadable() > 0) response["unreadable"] = context_manager_->unreadable();

        send_json(res, dump_response(response));

    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_get(const httplib::Request& req, httplib::Response& res, const std::string& context_id) {
    try {
        ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;

        auto status = context_manager_->get_status(handle);
        auto metadata = context_manager_->get_metadata(handle);

        if (!metadata) {
            send_error(res, "Context not found: " + context_id, "not_found", 404);
            return;
        }

        json response = {
            {"status", "success"},
            {"context", {
                {"context_id", context_id},
                {"model_id", metadata->model_id},
                {"name", metadata->name},
                {"source", metadata->source},
                {"token_count", metadata->token_count},
                {"storage_size_mb", metadata->storage_size_bytes / (1024.0 * 1024.0)},
                {"tier", metadata->tier},
                {"priority", metadata->priority},
                {"ttl_seconds", metadata->ttl_seconds},
                {"is_compressed", metadata->is_compressed},
                {"saved", metadata->saved},
                {"shape", {
                    {"num_layers", metadata->shape.num_layers},
                    {"num_heads", metadata->shape.num_heads},
                    {"head_dim", metadata->shape.head_dim},
                    {"sequence_length", metadata->shape.sequence_length}
                }},
                {"access_count", metadata->stats.access_count},
                {"is_loaded", context_manager_->is_loaded(handle)},
                {"state", status.state == ResourceStatus::Ready ? "ready" :
                         status.state == ResourceStatus::Loading ? "loading" : "unloaded"}
            }}
        };

        send_json(res, dump_response(response));

    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_query(const httplib::Request& req, httplib::Response& res, const std::string& context_id) {
    const Caller caller = identify(req);
    total_requests_++;
    // === INFERENCE GATE: Context query runs inference ===
    if (!wait_for_turn(req, res)) return;
    InferenceGateGuard gate_guard(true, [this]() { release_inference_gate(); });

    try {
        json body = json::parse(req.body);

        std::string validation_error;
        std::string query;
        if (!read_bounded_string_alias(
                body, "query", "prompt", "",
                limits::kMaximumPromptBytes, false,
                query, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;

        // Check if context exists
        auto metadata = context_manager_->get_metadata(handle);
        if (!metadata) {
            send_error(res, "Context not found: " + context_id, "not_found", 404);
            return;
        }

        // Build query config
        int max_tokens = 0;
        if (!read_bounded_integer(
                body, "max_tokens", 1024,
                limits::kMinimumMaxTokens, limits::kMaximumMaxTokens,
                max_tokens, validation_error)) {
            send_error(res, validation_error);
            return;
        }

        ContextQueryConfig config;
        config.max_tokens = static_cast<uint32_t>(max_tokens);
        if (!read_bounded_float(body, "temperature", 0.7, 0.0, 2.0, config.temperature, validation_error) ||
            !read_bounded_float(body, "top_p", 0.95, 0.0, 1.0, config.top_p, validation_error) ||
            !read_bounded_integer(body, "top_k", 40, 0, 1000, config.top_k, validation_error) ||
            !read_bounded_float(body, "repeat_penalty", 1.1, 0.0, 10.0, config.repeat_penalty, validation_error)) {
            send_error(res, validation_error);
            return;
        }
        const bool stream = body.value("stream", false);
        if (body.contains("chat_template_kwargs")) {
            const auto& kwargs = body["chat_template_kwargs"];
            if (!kwargs.is_object() || (kwargs.contains("enable_thinking") &&
                                        !kwargs["enable_thinking"].is_boolean())) {
                send_error(res, "'chat_template_kwargs.enable_thinking' must be a boolean");
                return;
            }
            config.no_think = !kwargs.value("enable_thinking", true);
        }
        {
            std::shared_lock<std::shared_mutex> config_lock(config_mutex_);
            config.context_size = config_.chat_context_size;
        }

        LogLine() << "[Server] Query with context '" << context_id
                  << "' (" << query.size() << " bytes)" << std::endl;

        const auto error_status = [](ContextQueryResult::Status status) {
            using Status = ContextQueryResult::Status;
            return status == Status::ContextNotFound ? 404 :
                   status == Status::TooLong ? 400 :
                   status == Status::ModelNotLoaded || status == Status::ModelChanged ? 409 :
                   status == Status::Unsupported ? 501 : 503;
        };
        const auto to_json = [context_id](const ContextQueryResult& result, double total_time_ms) {
            return json{
                {"status", "success"},
                {"context_id", context_id},
                {"response", result.text},
                {"finish_reason", result.cut_off_by.empty() ? "stop" : "length"},
                {"cut_off_by", result.cut_off_by.empty() ? json(nullptr) : json(result.cut_off_by)},
                {"cache_hit", result.cache_hit},
                {"usage", {
                    {"context_tokens", result.usage.context_tokens},
                    {"query_tokens", result.usage.query_tokens},
                    {"generated_tokens", result.usage.generated_tokens},
                    {"total_tokens", result.usage.context_tokens + result.usage.query_tokens + result.usage.generated_tokens}
                }},
                {"latency_ms", result.latency_ms},
                {"total_time_ms", total_time_ms},
                {"speedup", result.cache_hit ? "indexed cache lookup" : "uncached"}
            };
        };
        if (!guard_local({&query}, res)) return;
        const auto milliseconds_since = [](std::chrono::steady_clock::time_point start) {
            return std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
        };

        const auto record = [this, caller, model = metadata->model_id](
                                const ContextQueryResult& result, double total_time_ms) {
            UsageAmount used;
            used.requests = 1;
            used.input_tokens = result.usage.context_tokens + result.usage.query_tokens;
            used.cached_tokens = result.usage.context_tokens;
            used.output_tokens = result.usage.generated_tokens;
            used.latency_ms = total_time_ms;
            record_usage(caller, model, used);
        };

        if (stream) {
            // Known before streaming starts, so it can still set the HTTP status
            if (!manager_->is_loaded(metadata->model_id)) {
                send_error(res, "Load the model '" + metadata->model_id + "' to use this context",
                           "context_query_error", 409);
                return;
            }
            res.set_header("Cache-Control", "no-cache");
            res.set_header("Connection", "keep-alive");
            res.set_chunked_content_provider(
                MIMETYPE_SSE,
                [this, handle, query, config, error_status, to_json, milliseconds_since, record](
                    size_t /*offset*/, httplib::DataSink& sink) {
                    limit_waiting(sink);
                    const auto send = [&sink](const std::string& data) {
                        const std::string event = "data: " + data + "\n\n";
                        sink.write(event.data(), event.size());
                    };
                    const auto start = std::chrono::steady_clock::now();
                    Utf8StreamBuffer utf8;
                    chat::EmptyThinkFilter think_filter;
                    const auto result = context_manager_->query_streaming(
                        handle, query,
                        [&](const std::string& token, int /*token_id*/, bool is_done) {
                            if (!sink.is_writable()) return false;  // Client disconnected
                            std::string text = utf8.push(token);
                            if (is_done) text += utf8.finish();
                            text = think_filter.push(text);
                            if (is_done) text += think_filter.finish();
                            if (!text.empty()) send(dump_response(json{{"content", text}}));
                            return sink.is_writable();
                        },
                        config);
                    if (result.ok()) {
                        record(result, milliseconds_since(start));
                        send(dump_response(to_json(result, milliseconds_since(start))));
                    } else {
                        total_errors_++;
                        count_model_failure(error_status(result.status));
                        send(dump_response(json{{"error", {
                            {"message", result.error_message.empty()
                                ? "Context query failed" : result.error_message},
                            {"type", "context_query_error"},
                            {"code", error_status(result.status)}
                        }}}));
                    }
                    send("[DONE]");
                    sink.done();
                    return false;
                });
            return;
        }

        const auto start = std::chrono::steady_clock::now();
        const ContextQueryResult result = context_manager_->query(handle, query, config);
        if (!result.ok()) {
            send_error(
                res,
                result.error_message.empty() ? "Context query failed" : result.error_message,
                "context_query_error",
                error_status(result.status));
            return;
        }
        const double total_time_ms = milliseconds_since(start);
        record(result, total_time_ms);
        send_json(res, dump_response(to_json(result, total_time_ms)));

        LogLine() << "[Server] Query completed in " << total_time_ms << "ms"
                  << (result.cache_hit ? " (cache hit)" : "") << std::endl;

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_delete(const httplib::Request& req, httplib::Response& res, const std::string& context_id) {
    try {
        ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;

        // Check if context exists
        auto metadata = context_manager_->get_metadata(handle);
        if (!metadata) {
            send_error(res, "Context not found: " + context_id, "not_found", 404);
            return;
        }

        bool removed = context_manager_->remove(handle);

        if (removed) {
            json response = {
                {"status", "success"},
                {"message", "Context deleted: " + context_id},
                {"remaining_contexts", context_manager_->count()}
            };
            send_json(res, dump_response(response));
            LogLine() << "[Server] Context '" << context_id << "' deleted" << std::endl;
        } else {
            send_error(res, "Failed to delete context: " + context_id, "delete_failed", 500);
        }

    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_promote(const httplib::Request& req, httplib::Response& res, const std::string& context_id) {
    try {
        json body = json::parse(req.body);
        std::string target_tier = body.value("tier", "hot");

        ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;

        // Check if context exists
        auto metadata = context_manager_->get_metadata(handle);
        if (!metadata) {
            send_error(res, "Context not found: " + context_id, "not_found", 404);
            return;
        }

        bool promoted = context_manager_->promote(handle, target_tier);

        if (promoted) {
            auto status = context_manager_->get_status(handle);
            json response = {
                {"status", "success"},
                {"message", "Context promoted to " + target_tier + " tier"},
                {"context_id", context_id},
                {"current_tier", status.tier},
                {"memory_mb", status.memory_bytes / (1024.0 * 1024.0)}
            };
            send_json(res, dump_response(response));
            LogLine() << "[Server] Context '" << context_id << "' promoted to " << target_tier << " tier" << std::endl;
        } else {
            const auto current = context_manager_->get_status(handle).tier;
            const bool possible = (target_tier == "hot" && current != "hot") ||
                                  (target_tier == "warm" && current == "cold");
            send_error(res, possible
                    ? "The saved context could not be read. Delete it and ingest the document again."
                    : "A " + current + " context cannot be promoted to " + target_tier,
                "promote_failed", possible ? 500 : 400);
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_demote(const httplib::Request& req, httplib::Response& res, const std::string& context_id) {
    try {
        json body = json::parse(req.body);
        std::string target_tier = body.value("tier", "cold");

        ContextHandle handle;
        handle.id = context_id;
        handle.valid = true;

        // Check if context exists
        auto metadata = context_manager_->get_metadata(handle);
        if (!metadata) {
            send_error(res, "Context not found: " + context_id, "not_found", 404);
            return;
        }

        bool demoted = context_manager_->demote(handle, target_tier);

        if (demoted) {
            auto status = context_manager_->get_status(handle);
            json response = {
                {"status", "success"},
                {"message", "Context demoted to " + target_tier + " tier"},
                {"context_id", context_id},
                {"current_tier", status.tier},
                {"is_loaded", context_manager_->is_loaded(handle)}
            };
            send_json(res, dump_response(response));
            LogLine() << "[Server] Context '" << context_id << "' demoted to " << target_tier << " tier" << std::endl;
        } else {
            const auto current = context_manager_->get_status(handle).tier;
            const bool possible = (target_tier == "cold" && current != "cold") ||
                                  (target_tier == "warm" && current == "hot");
            send_error(res, possible
                    ? "The context could not be saved to disk, so it stays in memory"
                    : "A " + current + " context cannot be demoted to " + target_tier,
                "demote_failed", possible ? 500 : 400);
        }

    } catch (const json::exception&) {
        send_error(res, "Invalid JSON request body");
    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

void SnapLLMServer::handle_context_stats(const httplib::Request& req, httplib::Response& res) {
    try {
        context_manager_->remove_expired();
        auto stats = context_manager_->get_stats();

        json chat_sessions = json::array();
        for (const auto& chat : manager_->get_bridge()->chat_session_infos()) {
            chat_sessions.push_back({
                {"model_id", chat.model_name},
                {"token_count", chat.token_count},
                {"context_size", chat.context_size},
                {"in_use", chat.in_use}
            });
        }

        json response = {
            {"status", "success"},
            {"stats", {
                {"total_contexts", stats.total_contexts},
                {"hot_contexts", stats.hot_contexts},
                {"warm_contexts", stats.warm_contexts},
                {"cold_contexts", stats.cold_contexts},
                {"total_memory_mb", stats.total_memory_bytes / (1024.0 * 1024.0)},
                {"hot_memory_mb", stats.hot_memory_bytes / (1024.0 * 1024.0)},
                {"warm_memory_mb", stats.warm_memory_bytes / (1024.0 * 1024.0)},
                {"cold_memory_mb", stats.cold_memory_bytes / (1024.0 * 1024.0)},
                {"queries_total", stats.queries_total},
                {"cache_hits", stats.cache_hits},
                {"cache_misses", stats.cache_misses},
                {"hit_rate", stats.hit_rate()},
                {"avg_query_latency_ms", stats.avg_query_latency_ms}
            }},
            {"tiering_summary", {
                {"hot_tier", {
                    {"description", "In memory, used recently"},
                    {"contexts", stats.hot_contexts},
                    {"memory_mb", stats.hot_memory_bytes / (1024.0 * 1024.0)}
                }},
                {"warm_tier", {
                    {"description", "In memory, loaded from disk"},
                    {"contexts", stats.warm_contexts},
                    {"memory_mb", stats.warm_memory_bytes / (1024.0 * 1024.0)}
                }},
                {"cold_tier", {
                    {"description", "On disk only; loaded when queried"},
                    {"contexts", stats.cold_contexts},
                    {"memory_mb", stats.cold_memory_bytes / (1024.0 * 1024.0)}
                }}
            }},
            {"chat_sessions", chat_sessions}
        };

        send_json(res, dump_response(response));

    } catch (const std::exception& e) {
        send_internal_error(res, "request", e);
    }
}

} // namespace snapllm
