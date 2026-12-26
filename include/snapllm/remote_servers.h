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

struct RemoteServer {
    std::string name;
    std::string url;
    std::string api_key;                ///< Never sent to clients or logged
    bool enabled = true;
};

struct RemoteServerStatus {
    enum class State { Unknown, Online, Offline };
    State state = State::Unknown;
    std::string error;                  ///< Why it is offline
    std::vector<std::string> models;    ///< As the server names them
    double latency_ms = 0.0;
    int64_t checked_at = 0;             ///< Unix time, 0 if never
};

/// Stores the servers in a private file and checks regularly which are online.
class RemoteServers {
public:
    using TokenCallback = std::function<bool(const std::string& token, int token_id, bool is_done)>;
    struct Entry {
        RemoteServer server;
        RemoteServerStatus status;
    };

    static constexpr size_t kMaxServers = 50;
    /// Names the SnapLLM servers that a request went through, to stop circles.
    static constexpr const char* kViaHeader = "X-SnapLLM-Via";

    RemoteServers(std::filesystem::path path, std::string instance_id, int timeout_seconds);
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
    /// Asks the server for its models now. Returns false if there is no such server.
    bool check(const std::string& name);

    std::vector<Entry> list() const;
    /// The models that can be used now, as "<server>/<model>".
    std::vector<std::string> models() const;
    bool has(const std::string& model) const;
    /// Whether the name belongs to one of the servers, also while that one is offline.
    bool owns(const std::string& model) const;

    /// Same contract as ModelManager::chat, except that errors are only in `stats`.
    void chat(const std::string& model, const std::vector<ChatMessageData>& messages,
              const TokenCallback& callback, const ChatOptions& options, ChatStats& stats);

private:
    struct Slot {
        Entry entry;
        uint64_t revision = 0;          ///< Changes when the server is edited
    };

    bool write(std::vector<Slot> slots, std::string& error);
    RemoteServerStatus ask(const RemoteServer& server) const;
    void check_all();
    void set_status(uint64_t revision, RemoteServerStatus status);
    void monitor();

    std::filesystem::path path_;
    std::string instance_id_;
    int timeout_seconds_;
    mutable std::mutex mutex_;
    std::vector<Slot> slots_;
    uint64_t next_revision_ = 1;
    bool damaged_ = false;              ///< Do not overwrite a file that could not be read
    bool stopping_ = false;
    std::condition_variable wake_;
    std::thread monitor_;
};

}  // namespace snapllm
