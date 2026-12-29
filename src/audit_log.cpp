#include "snapllm/audit_log.h"

#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr size_t kMaximumTargetBytes = 300;

std::string utc_time() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

}  // namespace

AuditLog::AuditLog(std::filesystem::path path, uintmax_t max_file_bytes)
    : path_(std::move(path)), max_file_bytes_(max_file_bytes) {}

std::filesystem::path AuditLog::file(int age) const {
    auto name = path_;
    if (age > 0) name += "." + std::to_string(age);
    return name;
}

bool AuditLog::add(AuditEntry entry) {
    if (entry.target.size() > kMaximumTargetBytes) entry.target.resize(kMaximumTargetBytes);
    const std::string line = json{
        {"time", utc_time()}, {"action", entry.action}, {"target", entry.target},
        {"actor", entry.actor}, {"address", entry.address}, {"request_id", entry.request_id},
        {"status", entry.status}}.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";

    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code error;
    const auto size = std::filesystem::file_size(path_, error);
    if (!error && size + line.size() > max_file_bytes_) {
        std::filesystem::remove(file(kOldFiles), error);
        for (int age = kOldFiles; age > 0; --age) {
            std::filesystem::rename(file(age - 1), file(age), error);
        }
    }
    if (security::append_private_file(path_, line)) return true;
    std::cerr << "[Audit] Could not write to " << path_ << ": " << line << std::flush;
    return false;
}

std::vector<AuditEntry> AuditLog::latest(size_t count) const {
    std::vector<AuditEntry> result;
    std::lock_guard<std::mutex> lock(mutex_);
    for (int age = 0; age <= kOldFiles && result.size() < count; ++age) {
        std::ifstream input(file(age), std::ios::binary);
        std::vector<std::string> lines;
        for (std::string line; std::getline(input, line);) lines.push_back(std::move(line));
        for (auto line = lines.rbegin(); line != lines.rend() && result.size() < count; ++line) {
            const json item = json::parse(*line, nullptr, false);
            if (!item.is_object()) continue;  // Cut off by a crash
            const auto text = [&item](const char* field) {
                return item.contains(field) && item[field].is_string() ? item[field].get<std::string>()
                                                                       : std::string();
            };
            const int status = item.contains("status") && item["status"].is_number_integer()
                ? item["status"].get<int>() : 0;
            result.push_back({text("time"), text("action"), text("target"), text("actor"),
                              text("address"), text("request_id"), status});
        }
    }
    return result;
}

std::vector<AuditEntry> AuditLog::latest_of(const AuditLog& a, const AuditLog& b, size_t count) {
    const auto first = a.latest(count);
    const auto second = b.latest(count);
    std::vector<AuditEntry> result;
    std::merge(first.begin(), first.end(), second.begin(), second.end(), std::back_inserter(result),
               [](const AuditEntry& x, const AuditEntry& y) { return x.time > y.time; });
    if (result.size() > count) result.resize(count);
    return result;
}

WrongKeyCounter::Result WrongKeyCounter::add(const std::string& address) {
    const std::time_t now = clock_();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto expired = [now](const Window& window) {
        return now >= window.start + 60 || now < window.start;
    };
    if (windows_.size() >= kMaximumAddresses && windows_.count(address) == 0) {
        for (auto it = windows_.begin(); it != windows_.end();) {
            it = expired(it->second) ? windows_.erase(it) : std::next(it);
        }
        if (windows_.size() >= kMaximumAddresses) windows_.erase(windows_.begin());
    }
    Window& window = windows_[address];
    if (window.count == 0 || expired(window)) window = {now, 0};
    const bool blocked = window.count > kPerMinute;
    if (!blocked) ++window.count;
    const bool over = window.count > kPerMinute;
    return {window.count, over ? static_cast<int64_t>(window.start + 60 - now) : 0,
            !blocked && (window.count == 1 || over)};
}

}  // namespace snapllm
