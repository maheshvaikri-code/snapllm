#include "snapllm/alerts.h"

#include "snapllm/log_line.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <system_error>

namespace snapllm::alerts {
namespace {

using json = nlohmann::json;

constexpr auto kLookEvery = std::chrono::seconds(30);
constexpr int64_t kForgetAfter = 24 * 3600;

int64_t unix_time() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

Moment now() {
    return {unix_time(), std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::steady_clock::now().time_since_epoch()).count()};
}

std::chrono::seconds pause_after(int failures) {
    constexpr int kSeconds[] = {10, 30, 120, 600, 1800};
    return std::chrono::seconds(kSeconds[std::clamp(failures - 1, 0, 4)]);
}

std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::error_code problem;
    if (!input) return std::filesystem::exists(path, problem) ? std::optional<std::string>("") : std::nullopt;
    return std::string{std::istreambuf_iterator<char>(input), {}};
}

}  // namespace

Alerts::Alerts(std::filesystem::path path, std::filesystem::path state, encryption::SecretBox& secrets)
    : path_(std::move(path)), state_path_(std::move(state)), secrets_(secrets) {
    if (const auto text = read_file(path_)) {
        try {
            settings_ = read(*text, secrets_);
        } catch (const std::exception&) {
            problem_ = saved_file::problem(path_, kVersion);
            LogLine(std::cerr) << "[Alerts] " << path_.string() << " could not be read, so no alerts are sent. "
                               << problem_ << std::endl;
        }
    }
    if (const auto text = read_file(state_path_)) {
        try {  // Without it, a problem that lasts is reported once more
            const json file = json::parse(*text);
            if (file.at("version").get<int>() != 1) throw std::runtime_error("");
            auto lasting = file.at("lasting").get<std::set<std::string>>();
            std::deque<Alert> recent;
            for (const auto& alert : file.at("recent")) {
                if (recent.size() < kMaxRecent) recent.push_back(alert_from(alert));
            }
            watch_.set_lasting(std::move(lasting));
            recent_ = std::move(recent);
        } catch (const std::exception&) {
            LogLine(std::cerr) << "[Alerts] " << state_path_.string() << " could not be read and is replaced" << std::endl;
        }
    }
}

Alerts::~Alerts() { stop(); }

void Alerts::start(std::function<Situation()> look) {
    look_ = std::move(look);
    looker_ = std::thread([this] { look_loop(); });
    sender_ = std::thread([this] { send_loop(); });
}

void Alerts::cancel() { posts_.cancel(); }

void Alerts::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    looking_.notify_all();
    sending_.notify_all();
    posts_.stop();
    if (looker_.joinable()) looker_.join();
    if (sender_.joinable()) sender_.join();
}

// ============================================================================
// Settings
// ============================================================================

bool Alerts::store(const Settings& settings, std::string& error) {
    if (!problem_.empty()) {
        error = problem_;
        return false;
    }
    const auto text = write(settings, secrets_, error);
    if (!text) return false;
    if (security::write_private_file(path_, *text)) return true;
    error = "The settings could not be saved in " + path_.string();
    return false;
}

int Alerts::warn_at_percent() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_.warn_at_percent;
}

bool Alerts::set_warn_at_percent(int percent, std::string& error) {
    if (percent < 1 || percent > 100) {
        error = "'warn_at_percent' must be a whole number from 1 to 100";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Settings settings = settings_;
    settings.warn_at_percent = percent;
    if (!store(settings, error)) return false;
    settings_ = std::move(settings);
    look_now_ = true;
    looking_.notify_all();
    return true;
}

std::vector<Alerts::Entry> Alerts::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Entry> entries;
    for (const auto& webhook : settings_.webhooks) {
        entries.push_back({webhook, {}});
        const auto queue = queues_.find(webhook.id);
        if (queue == queues_.end()) continue;
        entries.back().delivery = queue->second.delivery;
        entries.back().delivery.waiting = queue->second.alerts.size();
    }
    return entries;
}

std::optional<Webhook> Alerts::get(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& webhook : settings_.webhooks) {
        if (webhook.id == id) return webhook;
    }
    return std::nullopt;
}

std::optional<Webhook> Alerts::save(Webhook webhook, bool new_secret, std::string& error) {
    if (!webhook.url.empty()) webhook.unreadable_url.clear();
    if (webhook.format != "json") {
        webhook.secret.clear();
        webhook.unreadable_secret.clear();
    } else if (new_secret || (webhook.secret.empty() && webhook.unreadable_secret.empty())) {
        webhook.secret = new_signing_secret();
        webhook.unreadable_secret.clear();
    }
    error = check(webhook);
    if (!error.empty()) return std::nullopt;

    std::lock_guard<std::mutex> lock(mutex_);
    Settings settings = settings_;
    auto place = std::find_if(settings.webhooks.begin(), settings.webhooks.end(),
                              [&](const Webhook& known) { return known.id == webhook.id; });
    if (webhook.id.empty()) {
        if (settings.webhooks.size() >= kMaxWebhooks) {
            error = "There can be at most " + std::to_string(kMaxWebhooks) + " webhooks";
            return std::nullopt;
        }
        webhook.id = "webhook_" + security::generate_api_key().substr(0, 16);
        settings.webhooks.push_back(webhook);
    } else if (place != settings.webhooks.end()) {
        *place = webhook;
    } else {
        error = "The webhook was deleted in the meantime";
        return std::nullopt;
    }
    if (!store(settings, error)) return std::nullopt;
    settings_ = std::move(settings);
    auto& queue = queues_[webhook.id];
    if (!webhook.enabled) queue.alerts.clear();
    queue.delivery.problem.clear();
    queue.failures = 0;
    queue.next = {};            // The change may be what was missing
    sending_.notify_all();
    return webhook;
}

bool Alerts::remove(const std::string& id, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    Settings settings = settings_;
    const auto place = std::find_if(settings.webhooks.begin(), settings.webhooks.end(),
                                    [&](const Webhook& known) { return known.id == id; });
    if (place == settings.webhooks.end()) return false;
    settings.webhooks.erase(place);
    if (!store(settings, error)) return false;
    settings_ = std::move(settings);
    queues_.erase(id);
    return true;
}

// ============================================================================
// Looking
// ============================================================================

void Alerts::report(std::vector<Alert> alerts) {
    for (auto& alert : alerts) {
        LogLine() << "[Alerts] " << alert.message << std::endl;
        for (const auto& webhook : settings_.webhooks) {
            if (!webhook.wants(alert.topic)) continue;
            auto& waiting = queues_[webhook.id].alerts;
            if (waiting.size() >= kMaxQueued) waiting.pop_front();
            waiting.push_back(alert);
            limit_security(waiting, true);
        }
        recent_.push_front(std::move(alert));
        limit_security(recent_, false);
        if (recent_.size() > kMaxRecent) recent_.pop_back();
    }
    if (!alerts.empty()) sending_.notify_all();
}

void Alerts::wrong_keys(const std::string& address) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (auto alert = watch_.wrong_keys(address, now())) {
        report({std::move(*alert)});
        look_now_ = true;       // Saves it, in the other thread
        looking_.notify_all();
    }
}

void Alerts::key_from_wrong_place(const std::string& id, const std::string& name, const std::string& address) {
    std::lock_guard<std::mutex> lock(mutex_);
    report({Watch::wrong_place(id, name, address, now().wall)});
    look_now_ = true;
    looking_.notify_all();
}

std::vector<Alert> Alerts::recent() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {recent_.begin(), recent_.end()};
}

void Alerts::save_state() {
    json file = {{"version", 1}, {"recent", json::array()}};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        file["lasting"] = watch_.lasting();
        for (const auto& alert : recent_) file["recent"].push_back(to_json(alert));
    }
    std::string text = file.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (text == saved_state_) return;
    if (security::write_private_file(state_path_, text)) saved_state_ = std::move(text);
}

void Alerts::look_loop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        look_now_ = false;
        lock.unlock();
        try {
            const Situation situation = look_();
            lock.lock();
            report(watch_.look(situation, settings_.warn_at_percent, now()));
            lock.unlock();
            save_state();
        } catch (const std::exception& problem) {
            if (lock.owns_lock()) lock.unlock();
            LogLine(std::cerr) << "[Alerts] Limits and servers could not be checked: " << problem.what() << std::endl;
        }
        lock.lock();
        looking_.wait_for(lock, kLookEvery, [&] { return stopping_ || look_now_; });
    }
}

// ============================================================================
// Sending
// ============================================================================

Alerts::Outcome Alerts::send(const Webhook& webhook, const Alert& alert) {
    if (webhook.url.empty()) return {"The address cannot be decrypted. Enter it again", false};
    const std::string body = body_of(webhook, alert);
    OutgoingPosts::Headers headers;
    if (webhook.format == "json") {
        if (webhook.secret.empty()) return {"The signing secret cannot be decrypted. Create a new one", false};
        const int64_t time = unix_time();
        headers = {{"webhook-id", alert.id}, {"webhook-timestamp", std::to_string(time)},
                   {"webhook-signature", signature(webhook.secret, alert.id, time, body)}};
    }
    const auto reply = posts_.post(webhook.url, headers, body);
    if (reply.status == 0) return {reply.problem, reply.try_again};
    if (reply.status >= 200 && reply.status < 300) return {};
    return {reply.server + " answered with status " + std::to_string(reply.status),
            reply.status == 408 || reply.status == 429 || reply.status >= 500};
}

std::string Alerts::test(const Webhook& webhook) {
    const std::string problem = send(webhook, test_alert(unix_time())).problem;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto queue = queues_.find(webhook.id);
    if (queue != queues_.end()) {
        queue->second.delivery.problem = problem;
        if (problem.empty()) {
            queue->second.delivery.last_success = unix_time();
            queue->second.failures = 0;
            queue->second.next = {};
            sending_.notify_all();
        }
    }
    return problem;
}

void Alerts::send_loop() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        // The one that has waited longest since its last try, so that nobody holds up the others
        const Webhook* chosen = nullptr;
        auto wake = Clock::time_point::max();
        for (const auto& webhook : settings_.webhooks) {
            const auto queue = queues_.find(webhook.id);
            if (queue == queues_.end() || queue->second.alerts.empty()) continue;
            wake = std::min(wake, queue->second.next);
            if (queue->second.next > Clock::now()) continue;
            if (!chosen || queue->second.tried < queues_[chosen->id].tried) chosen = &webhook;
        }
        if (!chosen) {
            if (wake == Clock::time_point::max()) sending_.wait(lock);
            else sending_.wait_until(lock, wake);
            continue;
        }
        const Webhook webhook = *chosen;
        const Alert alert = queues_[webhook.id].alerts.front();
        queues_[webhook.id].tried = Clock::now();
        lock.unlock();
        Outcome outcome;
        try {
            outcome = send(webhook, alert);
        } catch (const std::exception& problem) {
            outcome = {problem.what(), true};
        }
        lock.lock();
        const auto found = queues_.find(webhook.id);
        if (stopping_ || found == queues_.end()) continue;  // Deleted in the meantime
        Queue& queue = found->second;
        queue.delivery.problem = outcome.problem;
        if (outcome.problem.empty()) {
            queue.delivery.last_success = unix_time();
            queue.failures = 0;
        } else {
            LogLine(std::cerr) << "[Alerts] The webhook '" << webhook.name << "' did not get an alert: "
                               << outcome.problem << std::endl;
        }
        const bool keep = outcome.try_again && unix_time() - alert.time < kForgetAfter;
        if (outcome.try_again) queue.next = Clock::now() + pause_after(++queue.failures);
        // It may be gone already: the queue was full, or the webhook was switched off
        if (!keep && !queue.alerts.empty() && queue.alerts.front().id == alert.id) queue.alerts.pop_front();
    }
}

}  // namespace snapllm::alerts
