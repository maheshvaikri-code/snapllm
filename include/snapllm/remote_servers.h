/**
 * @file remote_servers.h
 * @brief Models on other servers: vLLM, SGLang, Ollama, another SnapLLM, ...
 *
 * They only need the OpenAI endpoints /v1/models and /v1/chat/completions. A model
 * is called "<server>/<model>" here.
 */

#pragma once

#include "snapllm/chat_message.h"
#include "snapllm/chat_session.h"
#include "snapllm/servers_file.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace snapllm {

struct RemoteServerStatus {
    enum class State { Unknown, Online, Offline };
    State state = State::Unknown;
    std::string error;                  ///< Why it is offline
    std::vector<std::string> models;    ///< As the server names them; of a provider only the chosen ones
    std::vector<CloudModel> offered;    ///< What a provider has, with prices of 0 if unknown
    double latency_ms = 0.0;
    int64_t checked_at = 0;             ///< Unix time, 0 if never
    int paused_seconds = 0;             ///< Routes prefer other servers for this long
    std::string pause_reason;
};

/// Stores the servers in a private file and checks regularly which are online.
class RemoteServers {
public:
    using TokenCallback = std::function<bool(const std::string& token, int token_id, bool is_done)>;
    struct Entry {
        RemoteServer server;
        RemoteServerStatus status;
    };

    static constexpr size_t kMaxServers = servers_file::kMaxServers;
    static constexpr int kMaxParallel = servers_file::kMaxParallel;
    /// Asks another SnapLLM not to use its cloud providers for this request.
    static constexpr const char* kLocalOnlyHeader = "X-SnapLLM-Local-Only";
    /// Names the SnapLLM servers that a request went through, to stop circles.
    static constexpr const char* kViaHeader = "X-SnapLLM-Via";

    /// `secrets` encrypts the API keys in the file and must outlive this object.
    RemoteServers(std::filesystem::path path, encryption::SecretBox& secrets, std::string instance_id,
                  int timeout_seconds);
    ~RemoteServers();
    RemoteServers(const RemoteServers&) = delete;
    RemoteServers& operator=(const RemoteServers&) = delete;

    /// False if this program was built without OpenSSL.
    static bool https_supported();

    /// Adds a server, or replaces the one called `previous_name`, or else the one
    /// with the same name. Without `api_key` the saved key stays, but only for the
    /// same address. On failure returns false and explains why.
    bool save(RemoteServer server, const std::optional<std::string>& api_key,
              const std::string& previous_name, std::string& error);
    /// Returns false and sets no error if there is no such server.
    bool remove(const std::string& name, std::string& error);
    /// Without it nothing outside this network is contacted. Off at first.
    void set_cloud_allowed(bool allowed);
    /// Highest price of a chat, or nothing if the model is not one of a provider.
    std::optional<double> highest_cost(const std::string& model, const std::vector<ChatMessageData>& messages,
                                       int max_tokens) const;

    /// Asks the server for its models now. Returns false if there is no such server.
    bool check(const std::string& name);

    std::vector<Entry> list() const;
    /// The models that can be used now, as "<server>/<model>".
    std::vector<std::string> models(bool with_cloud = true) const;
    bool has(const std::string& model) const;
    /// The server that a model name belongs to, also while that one is offline. Without
    /// its models.
    std::optional<Entry> server_of(const std::string& model) const;

    /// Same contract as ModelManager::chat, except that errors are only in `stats`.
    void chat(const std::string& model, const std::vector<ChatMessageData>& messages,
              const TokenCallback& callback, const ChatOptions& options, ChatStats& stats);

private:
    struct Slot {
        Entry entry;
        uint64_t revision = 0;          ///< Changes when the server is edited
        int failures = 0;               ///< Chats in a row
        int pauses = 0;                 ///< Since the last chat that worked
        bool overloaded = false;        ///< It asked for the current pause itself
        std::chrono::steady_clock::time_point paused_until{};
        std::string pause_reason;

        Entry with_pause() const;
    };

    bool write(std::vector<Slot> slots, std::string& error);
    RemoteServerStatus ask(const RemoteServer& server) const;
    void check_all(bool all);  ///< Without `all`, providers are asked less often
    void chat_worked(uint64_t revision);
    /// `busy_seconds` is how long a busy server wants to be left alone, 0 if it failed.
    void chat_failed(uint64_t revision, const std::string& reason, int busy_seconds);
    void set_status(uint64_t revision, RemoteServerStatus status);
    void monitor();

    std::filesystem::path path_;
    encryption::SecretBox& secrets_;
    std::string instance_id_;
    int timeout_seconds_;
    mutable std::mutex mutex_;
    std::vector<Slot> slots_;
    uint64_t next_revision_ = 1;
    std::string problem_;               ///< Why the file could not be read. It is then not overwritten
    std::atomic<bool> cloud_allowed_{false};
    bool check_now_ = false;
    bool stopping_ = false;
    std::condition_variable wake_;
    std::thread monitor_;
};

}  // namespace snapllm
