#include "snapllm/audit_forwarder.h"

#include "snapllm/log_line.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>

namespace snapllm::audit_forward {
namespace {

using Clock = std::chrono::steady_clock;

constexpr const char* kPurpose = "audit forwarding positions";
constexpr size_t kMaxReplyBytes = 1024 * 1024;  // Elasticsearch answers for each entry
constexpr const char* kNoKey = "The encryption key cannot be read, so nobody knows which entries are real. See the output of the server";

int64_t unix_time() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

}  // namespace

Forwarder::Forwarder(std::filesystem::path path, std::filesystem::path positions_path, Source source, encryption::SecretBox& secrets,
                     std::vector<Log> logs, NameOf name_of)
    : path_(std::move(path)), positions_path_(std::move(positions_path)), source_(std::move(source)), secrets_(secrets),
      logs_(std::move(logs)), name_of_(std::move(name_of)) {
    for (const auto& log : logs_) {
        log.log->on_add([this] {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!settings_.enabled || more_) return;
            more_ = true;
            wake_.notify_all();
        });
    }
    std::error_code missing;
    if (!std::filesystem::exists(path_, missing) && !missing) return;
    try {
        settings_ = read(read_file(path_), secrets_);
    } catch (const std::exception&) {
        problem_ = saved_file::problem(path_, kVersion);
        LogLine(std::cerr) << "[Audit] " << path_.string() << " could not be read, so no entries are sent. " << problem_ << std::endl;
        return;
    }
    std::string ignored;
    const auto key = secrets_.derive(kPurpose, false, ignored);
    // Without them it begins with the oldest entry. Twice is better than never
    if (auto known = key ? read_positions(read_file(positions_path_), *key) : std::nullopt) positions_ = std::move(*known);
}

Forwarder::~Forwarder() { stop(); }

void Forwarder::start() {
    thread_ = std::thread([this] {
        loop();
        std::lock_guard<std::mutex> lock(mutex_);
        finished_ = true;
        wake_.notify_all();
    });
}

void Forwarder::stop() {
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

Settings Forwarder::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

bool Forwarder::save(const Settings& settings, std::string& error) {
    error = !problem_.empty() ? problem_ : check(settings);
    if (!error.empty()) return false;
    std::string text;
    if (const auto written = write(settings, secrets_, error)) text = *written;
    else return false;
    const bool first = this->settings().url.empty() && !settings.url.empty();
    if (first) {
        Positions ends;
        for (const auto& log : logs_) ends[log.name] = log.log->end();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            positions_ = std::move(ends);
        }
        save_positions();  // Before the settings: these begin to count when there is an address
    }
    {
        std::lock_guard<std::mutex> saving(saving_);
        if (!security::write_private_file(path_, text)) {
            error = "The settings could not be saved in " + path_.string();
            return false;
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    settings_ = settings;
    ++changes_;
    status_.problem.clear();
    status_.failing_since.reset();
    status_.last_success = 0;  // Nobody knows whether the new ones work
    at_once_ = kMaxInOnePost;
    more_ = now_ = true;
    wake_.notify_all();
    return true;
}

void Forwarder::save_positions() {
    std::string error;
    const auto key = secrets_.derive(kPurpose, true, error);
    std::lock_guard<std::mutex> saving(saving_);
    Positions positions;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        positions = positions_;
    }
    if (key && security::write_private_file(positions_path_, write_positions(positions, *key))) return;
    LogLine(std::cerr) << "[Audit] Could not write to " << positions_path_.string() << ". After a restart, entries are sent again." << std::endl;
}

Forwarder::Status Forwarder::status() const {
    Status status;
    Positions positions;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        status = status_;
        if (settings_.url.empty()) return status;
        positions = positions_;
    }
    for (const auto& log : logs_) {
        const auto end = log.log->end();
        const auto& position = positions[log.name];
        const uint64_t arrived = position.series == end.series && position.number <= end.number ? position.number : 0;
        status.waiting += end.number - arrived;
    }
    return status;
}

void Forwarder::flush(std::chrono::seconds longest) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!settings_.enabled || stopping_) return;
    const uint64_t mine = ++asked_;
    more_ = now_ = true;
    wake_.notify_all();
    wake_.wait_for(lock, longest, [&] { return answered_ >= mine || stopping_; });
}

Forwarder::Outcome Forwarder::send(const Settings& settings, const std::vector<Item>& items, OutgoingPosts& posts,
                                   std::chrono::seconds longest) const {
    Outcome outcome;
    if (!settings.unreadable_headers.empty() && settings.headers.empty()) {
        outcome.verdict.problem = "The headers cannot be decrypted. Enter them again";
        return outcome;
    }
    std::string url = endpoint(settings);
    // Otherwise it repeats a lot for each entry
    if (settings.format == Format::Elasticsearch) url += "?filter_path=errors,items.*.status,items.*.error.type";
    const auto reply = posts.post(url, {settings.headers.begin(), settings.headers.end()}, body_of(settings.format, items, source_),
                                  kMaxReplyBytes, longest);
    if (reply.status == 0) {
        outcome.verdict.problem = reply.problem;
        return outcome;
    }
    outcome.verdict = judge(settings.format, reply.status, reply.body, items.size());
    if (!outcome.verdict.problem.empty()) outcome.verdict.problem.insert(0, reply.server);
    outcome.retry_after = reply.retry_after;
    return outcome;
}

std::string Forwarder::test(AuditEntry entry) {
    const Settings settings = this->settings();
    if (settings.url.empty()) return "Enter the address where entries should go";
    Item item{"test", {std::move(entry), "test", 0}, ""};
    item.actor_name = name_of_(item.kept.entry.actor);
    const auto outcome = send(settings, {std::move(item)}, tests_, std::chrono::seconds(15));
    const bool arrived = outcome.verdict.delivered && outcome.verdict.refused == 0;
    std::lock_guard<std::mutex> lock(mutex_);
    if (arrived) {
        status_.last_success = unix_time();
        more_ = now_ = true;
        wake_.notify_all();
    }
    return outcome.verdict.problem;
}

bool Forwarder::send_waiting(bool last, int& retry_after) {
    const auto began = Clock::now();
    bool some = true;
    while (some) {
        some = false;
        for (const auto& log : logs_) {  // By turns, so that one of them cannot hold up the other
            Settings settings;
            AuditLog::Position position;
            uint64_t change = 0;
            size_t count = 0;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                // At the end only what can be sent soon. The rest is sent after the next start
                if (stopping_ && (!last || Clock::now() - began > std::chrono::seconds(2))) return true;
                if (!settings_.enabled) return true;
                settings = settings_;
                change = changes_;
                position = positions_[log.name];
                count = at_once_;
            }
            auto following = log.log->after(position, count);
            Outcome outcome;
            outcome.verdict.delivered = !following.no_key;
            if (following.no_key) outcome.verdict.problem = kNoKey;
            const size_t sent = following.entries.size();
            if (sent > 0) {
                std::vector<Item> items;
                items.reserve(sent);
                for (auto& kept : following.entries) {
                    std::string name = kept.entry.actor.empty() ? "" : name_of_(kept.entry.actor);
                    items.push_back({log.name, std::move(kept), std::move(name)});
                }
                outcome = send(settings, items, posts_, std::chrono::seconds(last ? 2 : 10));
            } else if (!following.no_key && following.end == position) {
                continue;
            }
            some = true;
            const Verdict& verdict = outcome.verdict;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (change != changes_) continue;  // The new settings decide where these go
                if (!verdict.problem.empty() && verdict.problem != status_.problem) {
                    LogLine(std::cerr) << "[Audit] Problem with sending entries: " << verdict.problem << std::endl;
                }
                status_.problem = verdict.problem;
                if (!verdict.delivered) {
                    if (verdict.too_large && at_once_ > 1 && sent > 1) {
                        at_once_ = (std::max)(size_t{1}, (std::min)(at_once_, sent) / 2);
                        continue;
                    }
                    if (!status_.failing_since) status_.failing_since = Clock::now();
                    retry_after = outcome.retry_after;
                    return false;
                }
                status_.failing_since.reset();
                if (sent > 0) status_.last_success = unix_time();
                status_.sent += sent - verdict.refused;
                status_.lost += following.missing + verdict.refused;
                positions_[log.name] = following.end;
            }
            if (following.missing > 0) {
                LogLine(std::cerr) << "[Audit] " << following.missing << " entries were gone from the log before they could be sent" << std::endl;
            }
            save_positions();
        }
    }
    return true;
}

void Forwarder::loop() {
    int failures = 0;
    Clock::time_point next{};
    std::unique_lock<std::mutex> lock(mutex_);
    while (true) {
        const auto at_once = [this] { return stopping_ || now_; };
        if (failures > 0) {
            wake_.wait_until(lock, next, at_once);
        } else {
            wake_.wait(lock, [&] { return at_once() || more_; });
            // Changes often come together
            wake_.wait_for(lock, std::chrono::seconds(1), at_once);
        }
        const bool last = stopping_;
        if (last && failures > 0 && !now_) return;
        now_ = more_ = false;
        const uint64_t asked = asked_;
        lock.unlock();
        int retry_after = 0;
        bool good = false;
        try {
            good = send_waiting(last, retry_after);
        } catch (const std::exception& problem) {
            LogLine(std::cerr) << "[Audit] Problem with sending entries: " << problem.what() << std::endl;
            lock.lock();
            status_.problem = "Entries could not be sent. See the output of the server";
            if (!status_.failing_since) status_.failing_since = Clock::now();
            lock.unlock();
        }
        lock.lock();
        answered_ = asked;
        wake_.notify_all();
        if (last) return;
        if (good) {
            failures = 0;
            continue;
        }
        constexpr int kPauses[] = {5, 10, 30, 60, 120};
        next = Clock::now() + std::chrono::seconds((std::max)(kPauses[(std::min)(failures++, 4)], (std::min)(retry_after, 300)));
    }
}

}  // namespace snapllm::audit_forward
