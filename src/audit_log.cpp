#include "snapllm/audit_log.h"

#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string_view>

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

// The checksum is the last field, and covers everything before it byte for byte
constexpr std::string_view kCheckField = ",\"check\":\"";
constexpr size_t kCheckBytes = 44;  // 32 bytes as base64

std::string with_checksum(const encryption::Key& key, std::string text) {
    text.pop_back();  // The closing bracket
    const std::string check = encryption::to_base64(encryption::checksum(key, text));
    return text.append(kCheckField).append(check).append("\"}");
}

/// The part before the checksum, or nothing if there is no such field at the end.
std::optional<std::string_view> before_checksum(std::string_view line) {
    constexpr size_t kTail = kCheckField.size() + kCheckBytes + 2;
    if (line.size() <= kTail || line.substr(line.size() - kTail, kCheckField.size()) != kCheckField) return std::nullopt;
    return line.substr(0, line.size() - kTail);
}

struct Numbered {
    std::string series;
    uint64_t number = 0;
    std::string time;
};

/// Nothing if the line is not as it was written.
std::optional<Numbered> read_checked(const encryption::Key& key, std::string_view line) {
    const auto text = before_checksum(line);
    if (!text) return std::nullopt;
    const std::string_view check = line.substr(text->size() + kCheckField.size(), kCheckBytes);
    const std::string right = encryption::to_base64(encryption::checksum(key, *text));
    unsigned difference = 0;  // Always looks at all of it, so that the time says nothing
    for (size_t i = 0; i < kCheckBytes; ++i) difference |= static_cast<unsigned>(check[i] ^ right[i]);
    if (difference) return std::nullopt;
    const json item = json::parse(line, nullptr, false);
    if (!item.is_object() || !item.contains("number") || !item["number"].is_number_unsigned() || !item.contains("series") ||
        !item["series"].is_string() || !item.contains("time") || !item["time"].is_string()) return std::nullopt;
    return Numbered{item["series"].get<std::string>(), item["number"].get<uint64_t>(), item["time"].get<std::string>()};
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::vector<std::string_view> lines_of(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const size_t end = (std::min)(text.find('\n'), text.size());
        if (end > 0) lines.push_back(text.substr(0, end));
        text.remove_prefix((std::min)(end + 1, text.size()));
    }
    return lines;
}

}  // namespace

AuditLog::AuditLog(std::filesystem::path path, KeySource key, uintmax_t max_file_bytes)
    : path_(std::move(path)), key_(std::move(key)), max_file_bytes_(max_file_bytes) {}

void AuditLog::find_end(const encryption::Key& key) {
    started_ = true;
    for (int age = 0; age <= kOldFiles; ++age) {
        const std::string text = read_file(file(age));
        const auto lines = lines_of(text);
        for (auto line = lines.rbegin(); line != lines.rend(); ++line) {
            if (const auto entry = read_checked(key, *line)) {
                series_ = entry->series;
                last_number_ = entry->number;
                return;
            }
        }
    }
    series_ = encryption::to_base64(encryption::random_bytes(9));
}

std::filesystem::path AuditLog::file(int age) const {
    auto name = path_;
    if (age > 0) name += "." + std::to_string(age);
    return name;
}

bool AuditLog::add(AuditEntry entry) {
    if (entry.target.size() > kMaximumTargetBytes) entry.target.resize(kMaximumTargetBytes);
    json item = {
        {"action", entry.action}, {"target", entry.target},
        {"actor", entry.actor}, {"address", entry.address}, {"request_id", entry.request_id},
        {"status", entry.status}};
    const auto key = key_ ? key_(true) : std::nullopt;

    std::lock_guard<std::mutex> lock(mutex_);
    item["time"] = utc_time();
    if (key) {
        if (!started_) find_end(*key);
        item["series"] = series_;
        // Counted even if it cannot be written, so that a check notices the gap
        item["number"] = ++last_number_;
    }
    std::string line = item.dump(-1, ' ', false, json::error_handler_t::replace);
    if (key) line = with_checksum(*key, std::move(line));
    line += "\n";
    if (torn_) {
        std::ifstream input(path_, std::ios::binary | std::ios::ate);
        if (input && input.tellg() > 0 && input.seekg(-1, std::ios::end) && input.get() != '\n') line.insert(0, "\n");
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(path_, error);
    if (!error && size + line.size() > max_file_bytes_) {
        std::filesystem::remove(file(kOldFiles), error);
        for (int age = kOldFiles; age > 0; --age) {
            std::filesystem::rename(file(age - 1), file(age), error);
        }
    }
    torn_ = !security::append_private_file(path_, line);
    if (!torn_) return true;
    std::cerr << "[Audit] Could not write to " << path_ << ": " << line << std::flush;
    return false;
}

std::vector<AuditEntry> AuditLog::latest(size_t count, const Filter& fits) const {
    std::vector<std::string> files;  // Read at once, since a new file can begin at any time
    {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t lines = 0;
        for (int age = 0; age <= kOldFiles && (fits || lines < count); ++age) {
            files.push_back(read_file(file(age)));
            lines += static_cast<size_t>(std::count(files.back().begin(), files.back().end(), '\n'));
        }
    }
    std::vector<AuditEntry> result;
    for (const auto& content : files) {
        const auto lines = lines_of(content);
        for (auto line = lines.rbegin(); line != lines.rend() && result.size() < count; ++line) {
            const json item = json::parse(*line, nullptr, false);
            if (!item.is_object()) continue;  // Cut off by a crash
            const auto text = [&item](const char* field) {
                return item.contains(field) && item[field].is_string() ? item[field].get<std::string>()
                                                                       : std::string();
            };
            const int status = item.contains("status") && item["status"].is_number_integer()
                ? item["status"].get<int>() : 0;
            AuditEntry entry{text("time"), text("action"), text("target"), text("actor"),
                             text("address"), text("request_id"), status};
            if (!fits || fits(entry)) result.push_back(std::move(entry));
        }
    }
    return result;
}

std::vector<AuditEntry> AuditLog::latest_of(const AuditLog& a, const AuditLog& b, size_t count, const Filter& fits) {
    const auto first = a.latest(count, fits);
    const auto second = b.latest(count, fits);
    std::vector<AuditEntry> result;
    std::merge(first.begin(), first.end(), second.begin(), second.end(), std::back_inserter(result),
               [](const AuditEntry& x, const AuditEntry& y) { return x.time > y.time; });
    if (result.size() > count) result.resize(count);
    return result;
}

AuditCheck AuditLog::check() const {
    constexpr size_t kMaximumProblems = 100;
    using Kind = AuditProblem::Kind;
    AuditCheck result;
    const auto key = key_ ? key_(false) : std::nullopt;
    std::vector<std::string> files;  // The oldest first
    std::string series;
    uint64_t expected = 0;
    bool all_files = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int age = kOldFiles; age >= 0; --age) files.push_back(read_file(file(age)));
        all_files = !files.front().empty();
        if (started_) {
            series = series_;
            expected = last_number_;
        }
    }
    bool extends = false;  // Whether the last line had the same problem
    const auto report = [&](Kind kind, uint64_t count) {
        if (extends && !result.problems.empty() && result.problems.back().kind == kind) {
            result.problems.back().count += count;
            return;
        }
        ++result.problem_count;
        extends = result.problems.size() < kMaximumProblems;
        if (extends) result.problems.push_back({kind, count, result.last_time});
    };
    std::string current;
    uint64_t changed = 0;  // Since the last good entry; they are not missing as well
    const auto gap = [&](uint64_t missing) {
        extends = false;
        if (missing > changed) report(Kind::Missing, missing - changed);
    };
    for (const auto& content : files) {
        for (const auto line : lines_of(content)) {
            const auto entry = key ? read_checked(*key, line) : std::nullopt;
            if (!entry) {
                const json item = json::parse(line, nullptr, false);
                if (item.is_object() && !item.contains("check") && !item.contains("number")) {
                    if (current.empty() && !changed) ++result.earlier;
                    else report(Kind::Unprotected, 1);
                } else {
                    report(Kind::Changed, 1);
                    ++changed;
                }
                continue;
            }
            if (current.empty()) {
                // The oldest entries are removed only when there are enough files
                if (!all_files) gap(entry->number - 1);
            } else if (entry->series != current) {
                extends = false;
                report(Kind::Restarted, 1);
                gap(entry->number - 1);
            } else if (entry->number <= result.last_number) {
                report(Kind::Order, 1);
                continue;
            } else {
                gap(entry->number - result.last_number - 1);
            }
            extends = false;
            changed = 0;
            current = entry->series;
            result.last_number = entry->number;
            result.last_time = entry->time;
            ++result.good;
        }
    }
    // The end, as far as this program knows it
    if (expected && (series != current || expected > result.last_number)) gap(series == current ? expected - result.last_number : expected);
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
