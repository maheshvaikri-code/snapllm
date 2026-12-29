#include "snapllm/traces.h"

#include "snapllm/json_input.h"
#include "snapllm/log_line.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <utility>

namespace snapllm::traces {
namespace {

using json = nlohmann::json;

constexpr auto kSendEvery = std::chrono::seconds(5);
constexpr size_t kMaxReplyBytes = 64 * 1024;

int64_t unix_time() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

size_t spans_of(const Trace& trace) { return 1 + trace.models.size(); }

}  // namespace

// ============================================================================
// The request that a thread works on
// ============================================================================

std::optional<Active>& active() {
    static thread_local std::optional<Active> current;
    return current;
}

std::string outgoing_parent() {
    const auto& current = active();
    if (!current) return {};
    return "00-" + current->trace.id + "-" + (current->current.empty() ? current->trace.request.id : current->current) +
           (current->sampled ? "-01" : "-00");
}

// ============================================================================
// Sending
// ============================================================================

Exporter::Exporter(std::filesystem::path path, json resource, encryption::SecretBox& secrets)
    : path_(std::move(path)), resource_(std::move(resource)), secrets_(secrets) {
    std::error_code missing;
    if (!std::filesystem::exists(path_, missing) && !missing) return;
    try {
        std::ifstream input(path_, std::ios::binary);
        settings_ = read({std::istreambuf_iterator<char>(input), {}}, secrets_);
    } catch (const std::exception&) {
        problem_ = saved_file::problem(path_, kVersion);
        LogLine(std::cerr) << "[Traces] " << path_.string() << " could not be read, so no traces are sent. "
                           << problem_ << std::endl;
    }
}

Exporter::~Exporter() { stop(); }

void Exporter::start() {
    thread_ = std::thread([this] {
        loop();
        std::lock_guard<std::mutex> lock(mutex_);
        finished_ = true;
        wake_.notify_all();
    });
}

void Exporter::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    tests_.stop();
    if (!thread_.joinable()) return;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, std::chrono::seconds(3), [this] { return finished_; });
    }
    posts_.stop();
    thread_.join();
}

Settings Exporter::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

bool Exporter::save(const Settings& settings, std::string& error) {
    error = !problem_.empty() ? problem_ : check(settings);
    if (!error.empty()) return false;
    std::lock_guard<std::mutex> saving(saving_);
    const auto text = write(settings, secrets_, error);
    if (!text) return false;
    if (!security::write_private_file(path_, *text)) {
        error = "The settings could not be saved in " + path_.string();
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    // What was recorded for one address must not go to another
    if (!settings.enabled || settings.url != settings_.url) {
        waiting_.clear();
        spans_ = 0;
    }
    settings_ = settings;
    status_.problem.clear();
    now_ = true;
    wake_.notify_all();
    return true;
}

std::optional<Active> Exporter::begin(std::string_view parent_header) const {
    int percent = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!settings_.enabled || stopping_) return std::nullopt;
        percent = settings_.percent;
    }
    Active request;
    if (auto parent = parse_parent(parent_header)) {  // The caller has decided for the whole trace
        request.trace.id = std::move(parent->trace);
        request.trace.parent = std::move(parent->span);
        request.sampled = parent->sampled;
    } else {
        static thread_local std::mt19937 random{std::random_device{}()};
        request.trace.id = new_trace_id();
        request.sampled = std::uniform_int_distribution<int>(1, 100)(random) <= percent;
    }
    request.trace.request.id = new_span_id();
    return request;
}

void Exporter::add(Trace trace) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!settings_.enabled || stopping_) return;
    const size_t spans = spans_of(trace);
    while (waiting_.size() >= kMaxWaiting || (!waiting_.empty() && spans_ + spans > kMaxWaitingSpans)) drop_oldest();
    spans_ += spans;
    waiting_.push_back(std::move(trace));
    if (waiting_.size() == kMaxInOnePost) wake_.notify_all();
}

void Exporter::drop_oldest() {
    spans_ -= spans_of(waiting_.front());
    waiting_.pop_front();
    ++status_.dropped;
}

std::deque<Trace> Exporter::take_batch() {
    std::deque<Trace> batch;
    size_t spans = 0;
    while (!waiting_.empty() && batch.size() < kMaxInOnePost) {
        const size_t more = spans_of(waiting_.front());
        if (!batch.empty() && spans + more > kMaxSpansInOnePost) break;
        spans += more;
        batch.push_back(std::move(waiting_.front()));
        waiting_.pop_front();
    }
    spans_ -= spans;
    sending_ = batch.size();
    return batch;
}

Exporter::Status Exporter::status() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Status status = status_;
    status.waiting = waiting_.size() + sending_;
    return status;
}

Exporter::Outcome Exporter::send(const Settings& settings, const std::deque<Trace>& traces, OutgoingPosts& posts,
                                 std::chrono::seconds longest) const {
    if (!settings.unreadable_headers.empty() && settings.headers.empty()) {
        return {"The headers cannot be decrypted. Enter them again", true, 0, false};
    }
    const auto reply = posts.post(endpoint(settings.url), {settings.headers.begin(), settings.headers.end()},
                                  body_of(traces, resource_), kMaxReplyBytes, longest);
    if (reply.status == 0) return {reply.problem, reply.try_again, 0, false};
    if (reply.status < 200 || reply.status >= 300) {
        // These may pass. The protocol says that all others must not be repeated
        constexpr int kPassing[] = {408, 429, 502, 503, 504};
        const bool passes = std::find(std::begin(kPassing), std::end(kPassing), reply.status) != std::end(kPassing);
        return {reply.server + " answered with status " + std::to_string(reply.status), passes, reply.retry_after, false};
    }
    const json answer = parse_json_input(reply.body);
    if (!answer.is_object() || !answer.contains("partialSuccess") || !answer["partialSuccess"].is_object()) return {{}, false, 0, true};
    const json rejected = answer["partialSuccess"].value("rejectedSpans", json(0));  // A number or a text
    const std::string count = rejected.is_string() ? rejected.get<std::string>() : rejected.dump();
    if (count.find_first_not_of('0') == std::string::npos) return {{}, false, 0, true};
    return {reply.server + " did not accept all parts of the traces", false, 0, true};
}

std::string Exporter::test() {
    const Settings settings = this->settings();
    if (settings.url.empty()) return "Enter the address of your monitoring tool";
    Trace trace;
    trace.id = new_trace_id();
    trace.request.id = new_span_id();
    trace.request.name = "SnapLLM test";
    trace.request.start = trace.request.end = Clock::now();
    const auto outcome = send(settings, {std::move(trace)}, tests_, std::chrono::seconds(15));
    std::lock_guard<std::mutex> lock(mutex_);
    status_.problem = outcome.problem;
    if (outcome.delivered) {
        status_.last_success = unix_time();
        now_ = true;
        wake_.notify_all();
    }
    return outcome.problem;
}

void Exporter::loop() {
    int failures = 0;
    auto next = Clock::now();
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        wake_.wait_until(lock, std::max(next, Clock::now() + (failures > 0 ? std::chrono::seconds(0) : kSendEvery)),
                         [&] { return stopping_ || now_ || (failures == 0 && waiting_.size() >= kMaxInOnePost); });
        now_ = false;
        const bool last = stopping_;
        if (waiting_.empty() || (last && failures > 0)) {
            if (last) return;
            failures = 0;
            next = {};
            continue;
        }
        std::deque<Trace> batch = take_batch();
        const Settings settings = settings_;
        lock.unlock();
        Outcome outcome;
        try {
            outcome = send(settings, batch, posts_, std::chrono::seconds(last ? 2 : 10));
        } catch (const std::exception& problem) {
            outcome.problem = problem.what();
        }
        lock.lock();
        sending_ = 0;
        if (settings.url != settings_.url || !settings_.enabled) continue;  // Changed in the meantime
        if (outcome.delivered) {
            status_.last_success = unix_time();
            status_.sent += batch.size();
        }
        if (!outcome.problem.empty() && status_.problem != outcome.problem) {
            LogLine(std::cerr) << "[Traces] Problem with sending traces: " << outcome.problem << std::endl;
        }
        status_.problem = outcome.problem;
        if (outcome.try_again) {
            for (const auto& trace : batch) spans_ += spans_of(trace);
            waiting_.insert(waiting_.begin(), std::make_move_iterator(batch.begin()), std::make_move_iterator(batch.end()));
            while (waiting_.size() > kMaxWaiting || (waiting_.size() > 1 && spans_ > kMaxWaitingSpans)) drop_oldest();
            constexpr int kPauses[] = {5, 10, 30, 60, 120};
            const int pause = std::max(kPauses[std::min(failures++, 4)], std::min(outcome.retry_after, 300));
            next = Clock::now() + std::chrono::seconds(pause);
        } else {
            if (!outcome.delivered) status_.dropped += batch.size();
            failures = 0;
            next = {};
        }
        if (last) return;
    }
}

}  // namespace snapllm::traces
