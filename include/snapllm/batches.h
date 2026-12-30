/**
 * @file batches.h
 * @brief Files with many requests that are answered in the background
 *
 * Everything is encrypted on disk. Each result is saved as soon as it is there, so after a
 * restart only the requests that were running are sent again. Works without a network.
 */

#pragma once

#include "snapllm/document_keys.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace snapllm::batches {

constexpr size_t kMaxRequests = 50'000;                    ///< In a batch
constexpr size_t kMaxFilesOfOwner = 500;
constexpr uint64_t kMaxBytesOfOwner = 1024ULL * 1024 * 1024;
constexpr size_t kMaxActiveOfOwner = 20;
constexpr size_t kMaxBatchesOfOwner = 500;                 ///< The oldest ones that ended make room
constexpr uint64_t kMaxResultBytes = 128ULL * 1024 * 1024; ///< Of a batch
constexpr int64_t kKeepSeconds = 30 * 24 * 3600;           ///< Files and finished batches

struct File {
    std::string id;
    std::string owner;                 ///< Id of the API key or person
    std::string name;
    std::string purpose;               ///< "batch" or "batch_output"
    uint64_t bytes = 0;
    int64_t created_at = 0;
    int64_t expires_at = 0;
};

enum class Status { Failed, InProgress, Finalizing, Completed, Expired, Cancelling, Cancelled };
const char* status_name(Status status);

struct LineProblem {
    std::string message;
    size_t line = 0;                   ///< From 1; 0 if it is about the whole file
};

struct Batch {
    std::string id;
    std::string owner;
    std::string endpoint;
    std::string input_file;
    std::string output_file;           ///< Reserved from the start. See has_output
    std::string error_file;
    bool has_output = false;
    bool has_errors = false;
    bool local_only = false;
    std::string personal_key;   ///< Id of the key if it was made with one. It then stops with this key
    std::string window = "24h";
    std::map<std::string, std::string> metadata;
    std::vector<LineProblem> problems;
    Status status = Status::InProgress;
    int64_t created_at = 0;
    int64_t expires_at = 0;
    int64_t finalizing_at = 0;
    int64_t cancelling_at = 0;
    int64_t ended_at = 0;
    size_t total = 0;
    size_t completed = 0;
    size_t failed = 0;
    std::string waits_for;             ///< Why it does not go on now, or empty

    bool active() const { return status == Status::InProgress || status == Status::Finalizing || status == Status::Cancelling; }
};

/// One line of an input file.
struct Request {
    std::string custom_id;
    std::string model;
    std::string body;
};
/// Reads all lines. Returns nothing and the problems of up to 20 lines if one cannot be used.
std::optional<std::vector<Request>> read_requests(const std::string& text, const std::string& endpoint,
                                                  std::vector<LineProblem>& problems);

/// Why something cannot be done, with a status for HTTP.
struct Problem {
    int status = 0;
    std::string message;
};

/// What became of a request.
struct Answer {
    enum class Kind {
        Done,
        ModelMissing,                  ///< Requests with this model have to wait
        Wait,                          ///< The whole batch has to wait
        Again,                         ///< The model failed. It may work later
        OwnerGone,                     ///< Nobody may send requests for this batch any more
        Stopped                        ///< `wanted` returned false
    };
    Kind kind = Kind::Done;
    int status = 200;
    std::string body;
    std::string request_id;
    std::string reason;                ///< For people, when it has to wait
    std::chrono::seconds wait{10};
};

class Queue {
public:
    using Clock = std::function<int64_t()>;
    /// Answers one request. Has to end soon after `wanted` returns false.
    using Run = std::function<Answer(const Batch& batch, const std::string& body, const std::function<bool()>& wanted)>;
    /// Returns false while others need this model more.
    using MayBegin = std::function<bool(const Batch& batch, const std::string& model)>;

    Queue(std::filesystem::path folder, DocumentKeys& keys, Clock clock = {});
    ~Queue();
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;

    /// Reads what is saved. Fails while another SnapLLM works in the folder. Without a call,
    /// this happens in the background after the start.
    bool open();
    /// Why nothing can be done yet, or empty.
    std::string not_ready() const;

    void start(Run run, MayBegin may_begin, size_t parallel);
    void set_parallel(size_t requests);
    /// Tells the running requests to end. They are sent again after the next start.
    void cancel_running();
    /// As cancel_running, and waits for them. Meanwhile calls `hurry` again and again.
    void stop(const std::function<void()>& hurry = {});

    // Files. Only their owner can read or delete them.
    std::optional<File> add_file(const std::string& owner, const std::string& name, const std::string& content, Problem& problem);
    std::vector<File> files(const std::string& owner) const;          ///< Newest first
    std::optional<File> file(const std::string& owner, const std::string& id) const;
    std::optional<std::string> content(const std::string& owner, const std::string& id) const;
    bool remove_file(const std::string& owner, const std::string& id);

    /// Needs the owner, endpoint, input file and window. Returns nothing with a reason if it cannot
    /// begin. A file with wrong lines makes a batch with the status Failed.
    std::optional<Batch> create(Batch batch, Problem& problem);
    /// Newest first. An empty owner means everybody.
    std::vector<Batch> list(const std::string& owner = {}) const;
    std::optional<Batch> find(const std::string& id) const;
    /// Returns false if it has already ended.
    bool cancel(const std::string& id);
    /// With its results, and its input file unless another batch has the same. Returns false while it is active.
    bool remove(const std::string& owner, const std::string& id);

private:
    using Steady = std::chrono::steady_clock;
    struct Place { uint64_t offset = 0; uint32_t size = 0; };
    struct Work {
        Batch batch;
        // Only while it is active
        std::vector<Place> requests;
        std::vector<uint32_t> model_of;                    ///< Index in `models` for each request
        struct Model {
            std::string name;
            std::deque<uint32_t> waiting;
            Steady::time_point from{};
            std::string reason;
            size_t answered = 0;
            size_t failed_in_row = 0;
            bool refused = false;                          ///< In refused_
        };
        std::vector<Model> models;
        struct Attempts { int all = 0; int alone = 0; size_t answered = 0; };
        std::map<uint32_t, Attempts> attempts;
        struct Result { uint32_t request = 0; bool good = false; Place place; size_t number = 0; };
        std::vector<Result> results;
        size_t records = 0;                                ///< In the file, also unreadable ones
        uint64_t result_bytes = 0;
        uint64_t results_end = 0;                          ///< Size of the file with results
        std::vector<std::pair<Result, std::string>> unsaved;  ///< If the disk was full
        Steady::time_point from{};
        std::string reason;
        size_t running = 0;
        bool closing = false;                              ///< A thread writes the files now
        Steady::time_point close_from{};                   ///< After that failed
    };
    using WorkPtr = std::shared_ptr<Work>;

    std::filesystem::path path(const std::string& id, const char* ending) const { return folder_ / (id + ending); }
    int64_t now() const { return clock_(); }
    bool save_info(const std::string& id, const nlohmann::json& info, std::string& error) const;
    std::optional<nlohmann::json> read_info(const std::filesystem::path& file, const std::string& id) const;
    bool save_file(const File& file, const std::string& content, std::string& error) const;
    bool save_batch(const Batch& batch, std::string& error) const;
    void load();
    void resume(Work& work) const;
    void erase_file(const std::string& id) const;
    std::string read_record(const std::string& id, const char* ending, Place place, size_t number) const;
    void add_result(Work& work, uint32_t request, bool good, const std::string& line);
    bool save_result(Work& work, Work::Result result, const std::string& line);
    /// All need mutex_.
    bool begin_next(WorkPtr& work, uint32_t& request);
    bool is_full(const std::string& owner, uint64_t more, Problem& problem) const;
    void put_back(Work& work, uint32_t request, bool to_the_end = false);
    bool gives_up(Work& work, uint32_t request);
    bool needs_closing(const Work& work) const;
    void clean_up();
    void close(const WorkPtr& work, std::unique_lock<std::mutex>& lock);
    void work_loop(size_t number);

    const std::filesystem::path folder_;
    DocumentKeys& keys_;
    const Clock clock_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::map<std::string, File> files_;
    std::map<std::string, WorkPtr> batches_;
    std::string last_;                 ///< The batch that got a turn last
    Run run_;
    MayBegin may_begin_;
    size_t parallel_ = 0;
    size_t running_ = 0;               ///< Threads with a request
    std::vector<std::pair<WorkPtr, size_t>> refused_;  ///< Models that had no free place. They get one when a request ends
    bool stopping_ = false;
    bool ready_ = false;
    std::string why_not_ = "The batches are being loaded. Try again in a moment";
    security::FileLock lock_;
    int64_t cleaned_at_ = 0;
    std::vector<std::thread> threads_;
};

}  // namespace snapllm::batches
