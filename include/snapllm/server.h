/**
 * @file server.h
 * @brief SnapLLM HTTP Server - OpenAI & Anthropic compatible API server
 *
 * Provides HTTP endpoints for LLM inference, eliminating the need for
 * a separate Python backend. Models stay loaded in memory for
 * selection between models that are already resident.
 *
 * Endpoints:
 *   GET  /health                      - Server health check
 *   GET  /v1/models                   - List models (OpenAI format)
 *   POST /v1/chat/completions         - Chat completion (OpenAI format)
 *   POST /v1/responses                - Responses API (OpenAI format)
 *   POST /v1/embeddings               - Texts as vectors (OpenAI format)
 *   POST /v1/rerank                   - Texts sorted by how well they answer a question
 *   *    /api/v1/collections           - Documents that can be searched
 *   POST /v1/messages                 - Messages API (Anthropic format) - Claude Code compatible
 *   GET  /api/v1/config               - Live and saved settings
 *   POST /api/v1/config               - Save settings, applying what can be applied live
 *   POST /api/v1/auth/key             - Set or generate the API key
 *   POST /api/v1/server/restart       - Restart the server process
 *   GET  /api/v1/keys                 - List named API keys
 *   POST /api/v1/keys                 - Create a named API key
 *   POST /api/v1/keys/:id             - Change a named API key
 *   DELETE /api/v1/keys/:id           - Delete a named API key
 *   GET  /api/v1/teams                - List teams, whose keys and people share limits
 *   POST /api/v1/teams                - Create a team
 *   POST /api/v1/teams/:id            - Change a team
 *   DELETE /api/v1/teams/:id          - Delete a team without members
 *   GET  /api/v1/routes               - List routes: names that stand for models
 *   POST /api/v1/routes               - Create or change a route
 *   DELETE /api/v1/routes/:name       - Delete a route
 *   GET  /api/v1/usage                - Requests and tokens per day, key and model
 *   GET  /api/v1/models               - List models (extended format)
 *   POST /api/v1/models/load          - Load a model
 *   POST /api/v1/models/switch        - Switch active model
 *   POST /api/v1/models/unload        - Unload a model
 *   GET  /api/v1/models/cache/stats   - Get cache statistics
 *   POST /api/v1/models/cache/clear   - Clear cache
 *   POST /api/v1/generate             - Text generation (non-chat)
 *   POST /api/v1/generate/batch       - Batch text generation
 *   POST /v1/images/generations       - Create pictures (OpenAI, if enabled)
 *   POST /api/v1/diffusion/generate   - Image generation (if enabled)
 *   POST /api/v1/diffusion/video      - Video generation (if enabled)
 *   POST /api/v1/vision/generate      - Vision/multimodal (if enabled)
 *
 * Context API (vPID L2 - KV Cache Persistence):
 *   POST /api/v1/contexts/ingest      - Ingest context (pre-compute KV cache)
 *   GET  /api/v1/contexts             - List all contexts
 *   GET  /api/v1/contexts/:id         - Get context info
 *   POST /api/v1/contexts/:id/query   - Query using cached context
 *   DELETE /api/v1/contexts/:id       - Delete context
 *   POST /api/v1/contexts/:id/promote - Promote to hot tier
 *   POST /api/v1/contexts/:id/demote  - Demote to cold tier
 *   GET  /api/v1/contexts/stats       - Get context statistics
 *
 * Anthropic/Claude Code Integration:
 *   Set ANTHROPIC_BASE_URL=http://localhost:6930 to use with Claude Code
 *   The /v1/messages endpoint follows Anthropic's Messages API format
 */

#pragma once

#include "snapllm/model_advice.h"
#include "access_control.h"
#include "client_address.h"
#include "metrics.h"
#include "audit_log.h"
#include "running_requests.h"
#include "batches.h"
#include "model_manager.h"
#include "document_store.h"
#include "model_routes.h"
#include "remote_servers.h"
#include "alerts.h"
#include "traces.h"
#include "audit_forwarder.h"
#include "model_downloads.h"
#include "guardrails.h"
#include "tool_servers.h"
#include "image_request.h"
#include "speech_engine.h"
#include "reply_cache.h"
#include "request_router.h"
#include "server_certificate.h"
#include "sign_on.h"
#include "context_manager.h"
#include "cache_precision.h"
#include <string>
#include <memory>
#include <optional>
#include <atomic>
#include <functional>
#include <map>
#include <vector>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <condition_variable>
#include <exception>

// Forward declarations
namespace httplib {
    class Server;
    struct Request;
    struct Response;
    class DataSink;
}

namespace snapllm {

/**
 * @brief Server configuration
 */
struct ServerConfig {
    std::string host = "127.0.0.1";         ///< Bind address (local-only by default)
    int port = 6930;                         ///< Port number (default 6930)
    std::string workspace_root = "";         ///< Model workspace (default: ~/SnapLLM_Workspace)
    std::string default_models_path = "";    ///< Default models folder (default: ~/Models or C:\Models)
    std::string config_path = "";            ///< Config file path (auto-resolved if empty)
    int gpu_layers = -1;                     ///< For models whose request names none; -1 for as many as fit
    size_t vram_budget_mb = 0;               ///< 0 for as much as the GPU has free
    bool cors_enabled = true;                ///< Enable strict allowlisted CORS for browser access
    std::string api_key = "";                ///< Runtime API key; never returned by normal config
    std::vector<std::string> allowed_origins; ///< Exact additional browser origins
    std::string tls_cert;                    ///< With a private key, the server answers only https://
    std::string tls_key;
    std::vector<std::string> trusted_proxies; ///< Networks whose X-Forwarded-For header is believed
    size_t max_payload_bytes = 32 * 1024 * 1024; ///< Maximum HTTP request body (32 MiB)
    int timeout_seconds = 600;               ///< Request timeout
    int max_concurrent_requests = 8;         ///< HTTP worker count; inference is GPU-gated with bounded backpressure
    int max_active_inferences = 1;           ///< Simultaneous inference slots; bounded by HTTP workers
    int max_models = 10;                     ///< UI default: max models allowed
    int default_ram_budget_mb = 16384;       ///< UI default RAM budget
    std::string default_strategy = "balanced"; ///< UI default strategy
    bool enable_gpu = true;                  ///< UI hint for GPU availability
    std::string ui_dir = "";                 ///< Web UI static files directory (auto-detected)
    CachePrecision cache_precision = CachePrecision::FP8; ///< KV cache storage precision
    int chat_context_size = 8192;            ///< Tokens a conversation may use
    bool cloud_providers = false;            ///< Chats may go to providers on the internet
    int parallel_chats = 4;                  ///< Chats with a model that are answered at the same time
    int batch_parallel = 2;                  ///< Requests of batches that are answered at the same time
    int chat_memory = 1;                     ///< Conversations of full size that fit into memory
    bool context_compaction = true;          ///< Summarise older messages of long chats
    int compaction_percent = 75;             ///< Context use that triggers compaction
    bool guess_ahead = true;                 ///< Write repeated text faster
    bool save_replies = false;               ///< Answer the same request again without a model
    int saved_replies_minutes = 60;          ///< How long a reply is kept
    int saved_replies_mb = 64;               ///< Memory for all of them
    std::string api_key_path = "";           ///< File holding the generated API key
    bool api_key_from_environment = false;   ///< Key is owned by SNAPLLM_API_KEY; do not rotate it
    std::string deployment_workspace_root = ""; ///< SNAPLLM_WORKSPACE_ROOT, when set
    std::string deployment_models_path = "";    ///< SNAPLLM_MODELS_PATH, when set
    std::string hub_model;                   ///< "owner/name:kind" on Hugging Face, to download and load at the start
    std::vector<std::string> launch_managed_fields; ///< Settings fixed by command-line options
    bool restart_supported = false;          ///< Owner restarts the process after start() returns
};

/**
 * @brief SnapLLM HTTP Server
 *
 * Provides OpenAI-compatible REST API for LLM inference.
 * Models can persist in memory across requests to avoid unnecessary reloads.
 *
 * Usage:
 *   ServerConfig config;
 *   config.port = 6930;
 *   SnapLLMServer server(config);
 *
 *   // Pre-load models
 *   server.get_model_manager()->load_model("medicine", "D:\\Models\\medicine.gguf");
 *
 *   // Start server (blocking)
 *   server.start();
 */
class SnapLLMServer {
public:
    /**
     * @brief Construct server with configuration
     * @param config Server configuration
     */
    explicit SnapLLMServer(const ServerConfig& config);

    /**
     * @brief Destructor - stops server if running
     */
    ~SnapLLMServer();

    // Non-copyable
    SnapLLMServer(const SnapLLMServer&) = delete;
    SnapLLMServer& operator=(const SnapLLMServer&) = delete;

    /**
     * @brief Start the HTTP server (blocking)
     *
     * This call blocks until stop() is called or an error occurs.
     * @return true if started successfully, false on error
     */
    bool start();

    /**
     * @brief Stop the server gracefully
     *
     * Can be called from another thread or signal handler.
     */
    void stop();
    /// Writes what was counted but not saved yet.
    /// Ends the requests to other servers, so that their replies do not hold up the end.
    void cut_off_other_servers();
    void save_usage();

    /**
     * @brief Check if server is currently running
     */
    bool is_running() const;

    /** True when start() returned because a client asked for a restart. */
    bool restart_requested() const { return restart_requested_; }

    /**
     * @brief Get the model manager for pre-loading models
     *
     * Use this before calling start() to pre-load models:
     *   server.get_model_manager()->load_model("name", "path.gguf");
     */
    std::shared_ptr<ModelManager> get_model_manager();

    /**
     * @brief Get server configuration
     */
    const ServerConfig& get_config() const { return config_; }

private:
    // Values in effect. Fields that can change while running (API key, models
    // path, UI defaults, cache precision) are guarded by config_mutex_.
    ServerConfig config_;
    // Values in the config file; they differ from config_ until a restart.
    ServerConfig saved_config_;
    nlohmann::json cannot_write_;  // Folders in which nothing can be saved, found at the start
    mutable std::shared_mutex config_mutex_;
    std::mutex config_update_mutex_;
    std::string instance_id_;
    std::atomic<bool> restart_requested_{false};
    std::thread restart_thread_;
    std::shared_ptr<ModelManager> manager_;
    std::unique_ptr<SpeechEngine> speech_;
    std::unique_ptr<ApiKeyStore> api_keys_;
    /// Held from reading to writing keys, teams and sign-on settings, so that two admins
    /// cannot undo each other's changes, and a team is not deleted while it is given to someone.
    std::mutex access_changes_;
    std::unique_ptr<UsageStore> usage_;
    std::unique_ptr<ModelRouteStore> routes_;
    std::unique_ptr<encryption::SecretBox> secrets_;  // Used by the next ones
    std::unique_ptr<RemoteServers> remote_;
    std::unique_ptr<sign_on::SignOn> sign_on_;
    std::unique_ptr<DocumentKeys> document_keys_;     // Used by the next two
    std::unique_ptr<DocumentStore> documents_;
    std::unique_ptr<ContextManager> context_manager_;
    std::mutex backup_mutex_;          // One at a time: each needs 64 MB
    ChatPlacement placement_;
    /// Of all routes, so that a conversation also stays when its route begins to split. Two entries for each chat
    ChatPlacement conversations_{100000};
    std::mutex arrange_mutex_;  ///< So that chats arriving together see each other
    std::timed_mutex audit_read_mutex_;      ///< One search of all files at a time
    std::unique_ptr<AuditLog> audit_log_;
    /// Everything that people without the role admin can cause often: calls of tools, documents, refused requests.
    /// It must not push out the entries about changes
    std::unique_ptr<AuditLog> tool_log_;
    WrongKeyCounter wrong_keys_;
    RunningRequests running_requests_;
    WrongKeyCounter all_wrong_keys_{100};     ///< Entries about them, of all addresses together
    WrongKeyCounter refused_changes_{20};     ///< Entries per caller
    WrongKeyCounter everyday_changes_{120};   ///< Entries per caller
    WrongKeyCounter operator_changes_{60};    ///< Per operator; more are refused, so that each one has its entry
    std::vector<Network> trusted_proxies_;
    std::mutex refused_keys_mutex_;
    std::map<std::string, std::chrono::steady_clock::time_point> refused_keys_;  ///< Last report, per key and reason
    WrongKeyCounter own_key_changes_;   ///< Per person
    WrongKeyCounter busy_tools_;        ///< Calls that were refused because there were too many
    std::unique_ptr<guardrails::Guardrails> guardrails_;
    std::unique_ptr<ToolServers> tools_;
    std::mutex tool_calls_mutex_;
    std::map<std::string, size_t> tool_calls_;  ///< Running now, per key
    ReplyCache replies_;
    std::unique_ptr<alerts::Alerts> alerts_;  // Its thread uses the ones above
    std::unique_ptr<traces::Exporter> traces_;
    std::unique_ptr<hub::Account> hub_account_;
    std::unique_ptr<ModelDownloads> downloads_;              // None if they are turned off
    std::mutex audit_forwarding_changes_;
    std::unique_ptr<audit_forward::Forwarder> audit_forwarder_;  // Its thread uses the logs and the names of keys
    std::unique_ptr<batches::Queue> batches_;  // Its threads use the ones above
    WorkspacePaths workspace_paths_;
    std::unique_ptr<ServerCertificate> certificate_;  ///< Nothing if the server answers http://
    std::unique_ptr<httplib::Server> svr_;
    std::atomic<bool> running_{false};

    // Server metrics tracking
    std::chrono::steady_clock::time_point start_time_;
    std::atomic<uint64_t> total_requests_{0};
    std::atomic<uint64_t> total_tokens_{0};
    std::atomic<uint64_t> total_errors_{0};
    /// Without requests that were refused or that found everything busy, which any user could cause.
    std::atomic<uint64_t> model_failures_{0};
    void count_model_failure(int status) {
        if (status == 500 || status == 502 || status == 504) model_failures_++;
    }

    // HTTP-level inference gate: prevents concurrent inference from crashing GPU
    // Requests wait within the configured request budget; overload is rejected
    // after the bounded HTTP queue is full.
    InferenceGate inference_gate_;
    std::atomic<size_t> batches_waiting_{0};  ///< Of the waiting requests, those of batches
    std::atomic<size_t> batches_here_{0};     ///< Requests of batches with a model on this computer
    /// Chats name their model as `group`, because they are computed together.
    bool acquire_inference_gate(int timeout_ms = 30000, const std::string& group = {}, const std::function<bool()>& wanted = {});
    /// The same for a request that is refused otherwise. It does not wait for a client that has left.
    bool wait_for_turn(const httplib::Request& req, httplib::Response& res, const std::string& group = {});
    void release_inference_gate(const std::string& group = {});
    void apply_chat_limits(int parallel_chats, int chat_memory);

    // Model switching mutex: prevents concurrent model switches from racing
    std::mutex model_switch_mutex_;

    struct ModelRuntimeMetrics {
        uint64_t requests = 0;
        uint64_t tokens_generated = 0;
        uint64_t input_tokens = 0;
        uint64_t cached_tokens = 0;
        double cost = 0.0;
        double total_latency_ms = 0.0;
        double last_tokens_per_second = 0.0;  ///< Writing speed of the latest chat reply
        uint32_t in_flight = 0;
    };
    std::unordered_map<std::string, ModelRuntimeMetrics> model_metrics_;
    std::mutex model_metrics_mutex_;
    metrics::Recorder recorder_;
    std::atomic<uint64_t> routing_cursor_{0};
    std::atomic<uint64_t> route_turn_{0};
    std::mutex split_turns_mutex_;
    std::map<std::string, uint64_t> split_turns_;  ///< Of each route that splits, so that others do not disturb it
    ModelSpeeds speeds_;

    void record_chat_metrics(const Caller& caller, const std::string& model_id,
                             const ChatStats& stats);
    /// Chat options as set in Settings.
    ChatOptions default_chat_options() const;
    /// Adds to the live metrics of the model and to the saved usage of the caller.
    void record_usage(const Caller& caller, const std::string& model_id,
                      const UsageAmount& amount);
    void model_request_started(const std::string& model_id);
    void model_request_finished(const std::string& model_id);
    /// Chooses among the loaded models that the caller may use.
    RouteDecision choose_scheduled_model(const RouteRequest& request, const Caller& caller);
    /// The selected model, or empty if the caller may not use it.
    std::string default_model_for(const Caller& caller) const;
    /// Resolves a model or route name among the loaded models.
    ModelChoice resolve_model(const std::string& name, const std::vector<std::string>& loaded,
                              const Caller& caller);
    /// The loaded text models, followed by those on other servers.
    std::vector<std::string> text_models(bool with_cloud = true) const;
    /// The loaded models that listen or speak; without `kind` all of them.
    std::vector<std::string> speech_models(std::optional<SpeechKind> kind = std::nullopt) const;
    /// Loaded speech models and models on other servers in this network. Sends an error and
    /// returns an empty choice if there is none.
    ModelChoice pick_speech_models(const std::string& name, SpeechKind kind, const Caller& caller,
                                   httplib::Response& res);
    void finish_audio(const Caller& caller, const std::string& model, const ChatStats& stats);
    /// It went through this server before.
    bool came_in_circle(const httplib::Request& req) const;
    /// Whether a request may use providers on the internet, if they are switched on.
    static bool may_use_cloud(const Caller& caller, const httplib::Request& req);
    /// Whose limits and budgets a chat counts against.
    static void bill_to(ChatOptions& options, const Caller& caller, const httplib::Request& req);
    /// Adds the team that the limits name.
    Caller with_team(Caller caller) const;
    /// The text models that a request may use. Sends an error and returns an empty
    /// choice if there is none. Models on other servers are only used if the
    /// request names them or a route with them.
    ModelChoice pick_text_models(const RouteRequest& request, const Caller& caller,
                                 httplib::Response& res, bool local_only = false,
                                 bool with_cloud = false);
    /// The loaded vision model, or an empty text.
    std::string vision_model() const;
    /// Leaves out the models that cannot see pictures. Sends an error and returns false if none is left.
    bool keep_seeing_models(ModelChoice& choice, const std::string& requested, const Caller& caller,
                            httplib::Response& res);
    /// A chat with the vision model.
    static void see(const std::string& name, const std::vector<ChatMessageData>& messages, const TokenCallback& callback,
                    const ChatOptions& options, ChatStats& stats, const std::function<bool()>& wanted);
    /// Chats in progress by server name; those on this computer under "".
    std::map<std::string, size_t> chats_in_progress();
    struct Attempt;
    /// About what a usual chat costs in US dollars. Nothing if that is not known.
    std::optional<double> usual_price(const std::string& model) const;
    /// The models of a choice, best first at this moment. Without `attempt` no model gets a try
    /// because its speed is not known, since nobody would measure it.
    std::vector<std::string> arrange(const ModelChoice& choice, const std::string& preferred = {},
                                     uint64_t turn = 0, const Attempt* attempt = nullptr);
    /// Different each time if equal models of this choice take turns.
    uint64_t next_turn(const ModelChoice& choice);
    /// Sends the error of a choice that found no model.
    void send_choice_error(const ModelChoice& choice, httplib::Response& res);
    /// Calls `attempt` for the models of a choice, best first, until one works or wrote
    /// something. The attempt gets a function that has to be called when it writes.
    struct Attempt {
        /// Called before anything is reserved or waited for. Returns true if the model is not
        /// needed: there is a reply already, or the reason in the stats why it gets nothing.
        std::function<bool(const std::string& model, bool remote, const std::function<void()>& wrote)> begin;
        std::function<void(const std::string& model, bool remote, const std::function<void()>& wrote)> run;
        size_t texts = 0;          ///< What a provider will charge for at most
        std::function<size_t()> bytes;  ///< Of all texts, as a provider gets them
        size_t pictures = 0;
        int max_tokens = 0;
        const char* operation = "chat";  ///< For traces
        bool timed = false;        ///< `run` measures the speed. Others are not compared by it
        /// Whether the client still waits. Asked before another model is tried. Empty: always
        std::function<bool()> wanted;
    };
    static void read_cache_wishes(ChatOptions& options, const httplib::Request& req);
    void configure_saved_replies(const ServerConfig& config);
    void run_with_fallback(const ModelChoice& choice, const std::string& preferred, uint64_t turn,
                           const Attempt& attempt, const ChatOptions& options, ChatStats& stats,
                           std::string& model);
    /// The models that make embeddings for this name. Sends an error and returns an empty
    /// choice if there is none, or if a route has different ones.
    ModelChoice pick_embedding_models(const std::string& name, const Caller& caller,
                                      const httplib::Request& req, httplib::Response& res);
    /// Turns texts into vectors. `stats` has the error, and `model` the one that was used.
    void embed_texts(const httplib::Request& req, const Caller& caller, const ModelChoice& choice,
                     const std::vector<std::string>& texts, size_t dimensions,
                     std::vector<std::vector<float>>& vectors, ChatStats& stats, std::string& model);
    /// The models that rank texts for this name. Sends an error and returns an empty choice if
    /// there is none.
    ModelChoice pick_ranking_models(const std::string& name, const Caller& caller,
                                    const httplib::Request& req, httplib::Response& res);
    /// Judges how well documents answer a query. `stats` has the error, and `model` the one that was used.
    void rank_texts(const httplib::Request& req, const Caller& caller, const ModelChoice& choice,
                    const std::string& query, const std::vector<std::string>& documents, size_t max_document_tokens,
                    std::vector<float>& scores, ChatStats& stats, std::string& model);
    /// Chats with the best model. If it fails before it wrote anything, the next one
    /// takes over. `model` is the one in use, already while the callback runs.
    void chat_with_fallback(const ModelChoice& choice,
                            const std::vector<ChatMessageData>& messages,
                            const TokenCallback& callback, const ChatOptions& options,
                            ChatStats& stats, std::string& model);

    // Route setup
    void setup_routes();
    void setup_middleware();
    bool authorize_request(const httplib::Request& req, httplib::Response& res,
                           bool require_authentication);
    bool dispatch_post(const httplib::Request& req, httplib::Response& res);
    /// The part for models and contexts.
    bool dispatch_model_request(const httplib::Request& req, httplib::Response& res);
    /// Who sent the request, judged by its key.
    Caller identify(const httplib::Request& req) const;
    /// Where the request comes from, also behind trusted proxies.
    ClientAddress client_of(const httplib::Request& req) const;
    /// Tells admins that a key was used after its end, or where it is not allowed.
    void report_refused_key(const Caller& caller, const httplib::Request& req, const std::string& request_id);
    /// The person that the session cookie belongs to.
    std::optional<Caller> signed_in(const httplib::Request& req) const;
    /// Of an API key or a person.
    std::string caller_name(const std::string& id) const;
    std::string current_api_key() const;
    void handle_api_key_update(const httplib::Request& req, httplib::Response& res);
    void handle_restart(const httplib::Request& req, httplib::Response& res);

    // === Endpoint Handlers ===

    // Named API keys and token usage (server_access.cpp)
    void handle_keys_list(const httplib::Request& req, httplib::Response& res);
    void handle_key_create(const httplib::Request& req, httplib::Response& res);
    void handle_key_update(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_own_keys(const httplib::Request& req, httplib::Response& res);
    void handle_own_key_create(const httplib::Request& req, httplib::Response& res);
    void handle_own_key_renew(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_own_key_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    /// The person who has signed in, not with a key. Answers the request if there is none.
    std::optional<sign_on::Person> key_owner(const httplib::Request& req, httplib::Response& res, bool changes);
    void renew_key(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_key_renew(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_key_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_usage(const httplib::Request& req, httplib::Response& res);
    void handle_audit(const httplib::Request& req, httplib::Response& res);
    void audit_busy(httplib::Response& res);
    void handle_audit_check(const httplib::Request& req, httplib::Response& res);
    void handle_saved_replies(const httplib::Request& req, httplib::Response& res);
    void handle_saved_replies_clear(const httplib::Request& req, httplib::Response& res);
    /// Records a finished request in the audit log if it was meant to change something.
    void audit_request(const httplib::Request& req, const httplib::Response& res);
    void record_change(AuditEntry entry);

    // Single sign-on (server_sign_on.cpp)
    void handle_auth_methods(const httplib::Request& req, httplib::Response& res);
    void handle_sign_in(const httplib::Request& req, httplib::Response& res);
    void handle_sign_in_callback(const httplib::Request& req, httplib::Response& res);
    void handle_sign_out(const httplib::Request& req, httplib::Response& res);
    void handle_sign_on_get(const httplib::Request& req, httplib::Response& res);
    void handle_sign_on_save(const httplib::Request& req, httplib::Response& res);
    // Accounts from the login provider (server_scim.cpp)
    static constexpr const char* kScimPath = "/scim/v2";
    static constexpr const char* kScimActor = "scim";   ///< In the audit log
    static bool is_scim(const httplib::Request& req);
    void handle_scim(const httplib::Request& req, httplib::Response& res);
    void handle_scim_start(const httplib::Request& req, httplib::Response& res);
    void handle_scim_stop(const httplib::Request& req, httplib::Response& res);
    bool count_wrong_key(const std::string& address, const httplib::Request& req, httplib::Response& res);
    std::atomic<int64_t> scim_used_{0};                 ///< Unix time of the last request with the right token
    std::map<std::string, size_t> keys_per_team() const;
    void handle_teams_list(const httplib::Request& req, httplib::Response& res);
    void handle_team_create(const httplib::Request& req, httplib::Response& res);
    void handle_team_update(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_team_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    // Tools of other servers (server_tools.cpp)
    std::vector<ToolServers::Usable> tools_for(const Caller& caller) const;
    ToolServers::Outcome use_tool(const Caller& caller, const std::string& name, const std::string& arguments,
                                  const httplib::Request& req, httplib::Response& res);
    void handle_mcp(const httplib::Request& req, httplib::Response& res);
    void handle_tools_list(const httplib::Request& req, httplib::Response& res);
    void handle_tool_call(const httplib::Request& req, httplib::Response& res);
    void handle_tool_servers_list(const httplib::Request& req, httplib::Response& res);
    void handle_tool_server_save(const httplib::Request& req, httplib::Response& res);
    void handle_tool_server_check(const httplib::Request& req, httplib::Response& res, const std::string& name);
    void handle_tool_server_choose(const httplib::Request& req, httplib::Response& res, const std::string& name);
    void handle_tool_server_delete(const httplib::Request& req, httplib::Response& res, const std::string& name);

    // Batches (server_batches.cpp)
    void start_batches();
    /// Whom a batch belongs to, with the rights of this moment. Nothing if there is nobody any more.
    std::optional<Caller> owner_of(const batches::Batch& batch, std::string& paused) const;
    batches::Answer answer_in_background(const batches::Batch& batch, const std::string& body, const std::function<bool()>& wanted);
    /// Whether a request for this model would leave the local models to people.
    bool may_begin(const batches::Batch& batch, const std::string& model);
    /// Sends an error and returns false while batches cannot be used.
    bool batches_ready(httplib::Response& res);
    /// Handles a request that did not come over the network, with everything that belongs to one.
    void handle_for(const Caller& caller, const httplib::Request& req, httplib::Response& res);
    void handle_file_add(const httplib::Request& req, httplib::Response& res);
    void handle_files_list(const httplib::Request& req, httplib::Response& res);
    void handle_file_get(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_file_content(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_file_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_batch_create(const httplib::Request& req, httplib::Response& res);
    void handle_batches_list(const httplib::Request& req, httplib::Response& res);
    void handle_batch_get(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_batch_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_batch_cancel(const httplib::Request& req, httplib::Response& res, const std::string& id);

    // Guardrails (server_guardrails.cpp)
    /// Where a model runs, according to its name.
    guardrails::Place place_of(const std::string& model, bool remote) const;
    /// Checks texts for a model that runs here and masks them if needed. Sends an error and
    /// returns false if it must not get them.
    bool guard_local(const std::vector<std::string*>& texts, httplib::Response& res);
    /// Leaves out models that must not get this text, before it is cut into parts. Sends an error and
    /// returns false if none is left. `matches` is what the parts must not have.
    bool guard_parts(ModelChoice& choice, const std::string& text, std::vector<guardrails::Match>& matches,
                     httplib::Response& res);
    /// Shortens a conversation after a reply. The model gets the same text as for the reply.
    void compact_after_reply(const std::string& model, const std::vector<ChatMessageData>& messages,
                             const ChatStats& stats, const ChatOptions& options);
    void handle_guardrails_get(const httplib::Request& req, httplib::Response& res);
    void handle_guardrails_save(const httplib::Request& req, httplib::Response& res);
    void handle_guardrails_test(const httplib::Request& req, httplib::Response& res);

    // Traces (server_traces.cpp)
    void begin_trace(const httplib::Request& req, const httplib::Response& res, const Caller& caller);
    /// Called before the reply is sent. For a stream, the trace ends with it.
    void end_trace(httplib::Response& res);
    /// A model begins to work. Returns the id of its span, or an empty text.
    static std::string trace_model_started();
    void trace_model_ended(const std::string& span, const Attempt& attempt, const std::string& model, bool remote,
                           std::chrono::steady_clock::time_point start,
                           std::optional<std::chrono::steady_clock::time_point> first_word, const ChatStats& stats);
    /// For requests that do not use `run_with_fallback`.
    static void trace_usage(const std::string& model, const UsageAmount& amount);
    void handle_traces_get(const httplib::Request& req, httplib::Response& res);
    void handle_traces_save(const httplib::Request& req, httplib::Response& res);
    void handle_traces_test(const httplib::Request& req, httplib::Response& res);

    // Copies of the audit log elsewhere (server_audit.cpp)
    void start_downloads(const std::filesystem::path& folder);
    void handle_downloads_get(const httplib::Request& req, httplib::Response& res);
    void handle_downloads_search(const httplib::Request& req, httplib::Response& res);
    void handle_downloads_files(const httplib::Request& req, httplib::Response& res);
    std::filesystem::path models_folder() const;
    void handle_model_suggestions(const httplib::Request& req, httplib::Response& res);
    /// What this server may use, with the speed of earlier chats.
    advice::Computer computer_for_models();
    void learn_speed(const std::string& model, double tokens_per_second);
    advice::SpeedHistory speed_history_;
    /// Downloads and loads the model that the server was started with.
    void provide_hub_model();
    /// Waits for a while. Returns false if the server stops.
    bool wait_for_hub_model(int milliseconds);
    std::thread hub_model_thread_;
    std::atomic<bool> stopping_hub_model_{false};
    void handle_hub_token_save(const httplib::Request& req, httplib::Response& res);
    void handle_hub_token_delete(const httplib::Request& req, httplib::Response& res);
    void handle_download_start(const httplib::Request& req, httplib::Response& res);
    void handle_download_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void start_audit_forwarding(const std::filesystem::path& folder);
    void handle_audit_forwarding_get(const httplib::Request& req, httplib::Response& res);
    void handle_audit_forwarding_save(const httplib::Request& req, httplib::Response& res);
    void handle_audit_forwarding_test(const httplib::Request& req, httplib::Response& res);
    /// About the certificate, or null without one.
    nlohmann::json https_json() const;
    /// Id of who sent the request that this thread works on.
    static std::string caller_id();

    // Alerts (server_alerts.cpp)
    alerts::Situation alert_situation() const;
    void handle_alerts_get(const httplib::Request& req, httplib::Response& res);
    void handle_alerts_save(const httplib::Request& req, httplib::Response& res);
    /// Creates one if the id is empty.
    void handle_webhook_save(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_webhook_test(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_webhook_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_people_list(const httplib::Request& req, httplib::Response& res);
    void handle_person_update(const httplib::Request& req, httplib::Response& res, const std::string& id);

    // Routes (server_access.cpp)
    void handle_routes_list(const httplib::Request& req, httplib::Response& res);
    void handle_route_save(const httplib::Request& req, httplib::Response& res);
    void handle_route_delete(const httplib::Request& req, httplib::Response& res, const std::string& name);

    // Collections of documents (server_documents.cpp)
    void handle_collections_list(const httplib::Request& req, httplib::Response& res);
    void handle_collection_get(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_collection_create(const httplib::Request& req, httplib::Response& res);
    void handle_collection_update(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_collection_delete(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_document_add(const httplib::Request& req, httplib::Response& res, const std::string& id);
    void handle_document_delete(const httplib::Request& req, httplib::Response& res, const std::string& id,
                                const std::string& document);
    void handle_document_search(const httplib::Request& req, httplib::Response& res, const std::string& id);
    std::string collection_json(const DocumentCollection& collection, const Caller& caller, bool with_documents) const;
    /// Sends an error and returns nothing if the caller may not search or change it.
    std::optional<DocumentCollection> usable_collection(const Caller& caller, const std::string& id,
                                                        httplib::Response& res, bool to_change);
    void send_documents_error(httplib::Response& res, const std::string& error, bool conflict);
    /// The vectors one after the other. Records the tokens. Returns false with the error in `stats`.
    bool embed_for_collection(const httplib::Request& req, Caller caller, const DocumentCollection& collection,
                              const ModelChoice& choice, const std::vector<std::string>& texts,
                              std::vector<float>& vectors, size_t& dimensions, std::string& model_hash,
                              ChatStats& stats);
    /// Sends an error and returns nothing if it fails.
    std::optional<std::vector<FoundPassage>> find_passages(const httplib::Request& req, const Caller& caller,
                                                           const std::string& id, const std::string& question,
                                                           size_t limit, httplib::Response& res);
    /// Adds what a collection says about the last question to its message. `body` is the chat request.
    std::optional<std::vector<FoundPassage>> add_passages_to_chat(
        const httplib::Request& req, const Caller& caller, const std::string& id, const std::string& body,
        std::vector<ChatMessageData>& messages, httplib::Response& res);

    // Other servers (server_access.cpp)
    void handle_servers_list(const httplib::Request& req, httplib::Response& res);
    void handle_backup_create(const httplib::Request& req, httplib::Response& res);
    void handle_backup_check(const httplib::Request& req, httplib::Response& res);
    void handle_backup_restore(const httplib::Request& req, httplib::Response& res);
    void handle_server_save(const httplib::Request& req, httplib::Response& res);
    void handle_server_check(const httplib::Request& req, httplib::Response& res, const std::string& name);
    void handle_server_delete(const httplib::Request& req, httplib::Response& res, const std::string& name);

    // Health & Info
    void handle_health(const httplib::Request& req, httplib::Response& res);
    void handle_models_openai(const httplib::Request& req, httplib::Response& res);
    void handle_models_extended(const httplib::Request& req, httplib::Response& res);

    // Chat Completions (OpenAI-compatible)
    struct ChatRequest {
        ModelChoice models;
        std::vector<ChatMessageData> messages;
        ChatOptions options;
        std::vector<std::string> stops;
        nlohmann::ordered_json sources;  ///< Passages of documents that the model gets, or null
        bool stream = false;
        bool has_tools = false;
        bool one_call = false;      ///< At most one tool call in the reply
    };
    /// Reads a chat request in the format of /v1/chat/completions. If it cannot be
    /// answered, sends the error and returns nothing.
    std::optional<ChatRequest> read_chat_request(const std::string& text, const httplib::Request& req,
                                                 const Caller& caller, httplib::Response& res);
    void handle_chat_completions(const httplib::Request& req, httplib::Response& res);
    void handle_completions(const httplib::Request& req, httplib::Response& res);
    void handle_responses(const httplib::Request& req, httplib::Response& res);

    // Messages API (Anthropic-compatible) - Claude Code support
    void handle_embeddings(const httplib::Request& req, httplib::Response& res);
    void handle_rerank(const httplib::Request& req, httplib::Response& res);
    // Speech (server_audio.cpp)
    void handle_transcription(const httplib::Request& req, httplib::Response& res);
    void handle_speech(const httplib::Request& req, httplib::Response& res);
    void handle_messages(const httplib::Request& req, httplib::Response& res);

    // Model Management
    void handle_config_update(const httplib::Request& req, httplib::Response& res);
    void handle_load_model(const httplib::Request& req, httplib::Response& res);
    struct SpeechFiles { std::string name, path, projector_path; };
    void load_speech_model(const SpeechFiles& files, SpeechKind kind, int gpu_layers, const nlohmann::ordered_json& body,
                           httplib::Response& res);
    void handle_switch_model(const httplib::Request& req, httplib::Response& res);
    void handle_unload_model(const httplib::Request& req, httplib::Response& res);
    void handle_scan_folder(const httplib::Request& req, httplib::Response& res);

    // Cache Management
    void handle_cache_stats(const httplib::Request& req, httplib::Response& res);
    void handle_cache_clear(const httplib::Request& req, httplib::Response& res);

    // Server Metrics
    void handle_server_metrics(const httplib::Request& req, httplib::Response& res);
    void handle_prometheus(const httplib::Request& req, httplib::Response& res);
    void handle_me(const httplib::Request& req, httplib::Response& res);

    // Text Generation (non-chat)
    void handle_generate(const httplib::Request& req, httplib::Response& res);
    void handle_generate_batch(const httplib::Request& req, httplib::Response& res);

    // Diffusion (Image/Video Generation)
    struct Pictures;
    std::optional<Pictures> make_pictures(ImageRequest request, const httplib::Request& req, const Caller& caller,
                                          httplib::Response& res);
    std::optional<std::string> save_picture(const std::string& png, httplib::Response& res);
    void handle_images(const httplib::Request& req, httplib::Response& res);
    void handle_diffusion_generate(const httplib::Request& req, httplib::Response& res);
    void handle_diffusion_video(const httplib::Request& req, httplib::Response& res);

    // Vision/Multimodal
    void handle_vision_generate(const httplib::Request& req, httplib::Response& res);

    // WebSocket Streaming
    void handle_websocket_upgrade(const httplib::Request& req, httplib::Response& res);

    // Context Management (vPID L2)
    void handle_context_ingest(const httplib::Request& req, httplib::Response& res);
    void handle_context_list(const httplib::Request& req, httplib::Response& res);
    void handle_context_get(const httplib::Request& req, httplib::Response& res, const std::string& context_id);
    void handle_context_query(const httplib::Request& req, httplib::Response& res, const std::string& context_id);
    void handle_context_delete(const httplib::Request& req, httplib::Response& res, const std::string& context_id);
    void handle_context_promote(const httplib::Request& req, httplib::Response& res, const std::string& context_id);
    void handle_context_demote(const httplib::Request& req, httplib::Response& res, const std::string& context_id);
    void handle_context_stats(const httplib::Request& req, httplib::Response& res);

    // === Response Utilities ===

    /**
     * @brief Send JSON response
     * @param res HTTP response object
     * @param data JSON data to send
     * @param status HTTP status code (default 200)
     */
    void send_json(httplib::Response& res, const std::string& json_str, int status = 200);

    /**
     * @brief Send error response in OpenAI format
     * @param res HTTP response object
     * @param message Error message
     * @param error_type Error type (invalid_request_error, server_error, etc.)
     * @param status HTTP status code
     */
    void send_error(httplib::Response& res, const std::string& message,
                    const std::string& error_type = "invalid_request_error", int status = 400);
    void send_internal_error(httplib::Response& res, const char* operation,
                             const std::exception& error);

    /**
     * @brief Generate unique completion ID
     * @return ID like "chatcmpl-abc123def456"
     */
    std::string generate_completion_id();

    /**
     * @brief Get current Unix timestamp
     */
    int64_t get_timestamp();

    /**
     * @brief Estimate token count from text (rough: 1 token ≈ 4 chars)
     */
    int estimate_tokens(const std::string& text);

    /**
     * @brief Convert messages array to prompt string
     */
    std::string messages_to_prompt(const std::string& messages_json);
};

} // namespace snapllm
