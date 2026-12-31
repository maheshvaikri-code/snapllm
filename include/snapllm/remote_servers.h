/**
 * @file remote_servers.h
 * @brief Models on other servers: vLLM, SGLang, Ollama, another SnapLLM, ...
 *
 * They only need the OpenAI endpoints /v1/models and /v1/chat/completions, and for
 * embeddings /v1/embeddings, for ranking /v1/rerank, for speech /v1/audio/... A model
 * is called "<server>/<model>" here.
 */

#pragma once

#include "snapllm/audio_request.h"
#include "snapllm/chat_message.h"
#include "snapllm/chat_session.h"
#include "snapllm/servers_file.h"

#include "nlohmann/json.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace httplib { class Client; }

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

    /// Ends all connections, for the end of the program. A request that only just begins does not notice it.
    void cancel();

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
    /// Highest price of a request, or nothing if the model is not one of a provider.
    /// `texts` is their number and `bytes` the size of all together.
    std::optional<double> highest_cost(const std::string& model, size_t texts, size_t bytes, int max_tokens,
                                       size_t pictures = 0) const;

    /// What a request will probably cost, to compare models. Nothing if the price is not known.
    static std::optional<double> likely_cost(const RemoteServer& server, const std::string& model, size_t bytes,
                                             bool cached, size_t reply_tokens, size_t pictures);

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

    /// Turns texts into vectors. `dimensions` is left out if it is 0. Errors are in `stats`.
    void embed(const std::string& model, const std::vector<std::string>& texts, size_t dimensions,
               const ChatOptions& options, std::vector<std::vector<float>>& vectors, ChatStats& stats);

    /// Judges how well documents answer a query. The scores are as the server sends them.
    void rank(const std::string& model, const std::string& query, const std::vector<std::string>& documents,
              size_t max_document_tokens, const ChatOptions& options, std::vector<float>& scores, ChatStats& stats);

    /// Speech to text. Of `file_name` only the ending is sent.
    void transcribe(const std::string& model, const TranscriptionRequest& request, const std::string& file,
                    const std::string& file_name, const ChatOptions& options, Transcript& transcript, ChatStats& stats);
    /// Text to speech. `type` is the media type of the sound.
    void speak(const std::string& model, const SpeechRequest& request, const ChatOptions& options,
               std::string& sound, std::string& type, ChatStats& stats);

private:
    struct Slot {
        Entry entry;
        uint64_t revision = 0;          ///< Changes when the server is edited
        bool check_soon = false;        ///< Offline because of a chat, which can be a short break
        int failures = 0;               ///< Chats in a row
        int pauses = 0;                 ///< Since the last chat that worked
        bool overloaded = false;        ///< It asked for the current pause itself
        std::chrono::steady_clock::time_point paused_until{};
        std::string pause_reason;

        Entry with_pause() const;
    };
    /// A model that a request may use now.
    struct Target {
        Slot slot;
        std::string model;              ///< As the server names it
        std::optional<CloudModel> priced;
    };
    struct Failure {
        std::string reason;
        int status = 502;
        bool passing = false;           ///< It can be over soon. Too much of it pauses the server
        int busy_seconds = 0;
        std::string offline{};          ///< Why there was no answer at all
    };
    struct Reply;
    /// How long a request may take.
    struct Patience {
        int silent_seconds;                       ///< Without anything new
        std::chrono::seconds longest;             ///< All together
        std::function<bool()> wanted{};           ///< Whether somebody still waits. Asked on another thread
    };
    struct Open;

    struct Question {
        std::string path;
        /// Gets the model as the server names it.
        std::function<std::string(const std::string& model)> body;
        size_t bytes = 0;               ///< Of text. They count if the server does not report tokens
        std::string content_type = "application/json";
    };
    /// Sends a request that is answered in one piece. `read` says what is wrong with the reply;
    /// without a reason it is fine. It may take the text of the reply.
    void ask(const std::string& model, const Question& question,
             const std::function<Failure(std::string& text, const Reply& reply)>& read,
             const ChatOptions& options, ChatStats& stats);
    std::optional<Target> find_target(const std::string& model, const ChatOptions& options, ChatStats& stats) const;
    static Failure failure_of(const Reply& reply);
    void fail(const Target& target, const Failure& failure, ChatStats& stats);
    std::string via(const ChatOptions& options) const;
    Reply send(const RemoteServer& server, const std::string& method, const std::string& path,
                      const std::string& body, const std::string& via, bool cloud_allowed, bool local_only,
                      const Patience& patience, const std::function<bool(const char*, size_t)>& receive,
                      const char* cache_wish = "", const std::string& content_type = "application/json") const;

    bool write(std::vector<Slot> slots, std::string& error);
    RemoteServerStatus ask(const RemoteServer& server) const;
    void check_all(bool all);  ///< Without `all`, providers are asked less often
    void chat_worked(uint64_t revision);
    /// `busy_seconds` is how long a busy server wants to be left alone, 0 if it failed.
    void chat_failed(uint64_t revision, const std::string& reason, int busy_seconds);
    void set_status(uint64_t revision, RemoteServerStatus status, bool check_soon = false);
    void monitor();
    void watch();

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
    mutable std::mutex connections_mutex_;
    mutable std::set<Open*> connections_;
    mutable std::condition_variable watch_;
    bool closing_ = false;              ///< Every request ends now
    bool watching_ = true;
    bool stopping_ = false;
    std::condition_variable wake_;
    std::thread monitor_;
    std::thread watcher_;               ///< Ends requests that take too long, or that nobody waits for
};

}  // namespace snapllm
