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
constexpr const char* kState = ".state";
constexpr const char* kNext = ".next";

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

bool has_checksum(const encryption::Key& key, std::string_view line) {
    const auto text = before_checksum(line);
    if (!text) return false;
    const std::string_view check = line.substr(text->size() + kCheckField.size(), kCheckBytes);
    const std::string right = encryption::to_base64(encryption::checksum(key, *text));
    unsigned difference = 0;  // Always looks at all of it, so that the time says nothing
    for (size_t i = 0; i < kCheckBytes; ++i) difference |= static_cast<unsigned>(check[i] ^ right[i]);
    return difference == 0;
}

/// Written by a version of SnapLLM without checksums, or by another program.
bool is_unprotected(std::string_view line) {
    const json item = json::parse(line, nullptr, false);
    return item.is_object() && !item.contains("check") && !item.contains("number");
}

/// Nothing if the line is not as it was written.
std::optional<Numbered> read_checked(const encryption::Key& key, std::string_view line) {
    if (!has_checksum(key, line)) return std::nullopt;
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

AuditLog::~AuditLog() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (started_) save_state();
}

std::filesystem::path AuditLog::beside(const std::string& ending) const {
    auto name = path_;
    name += ending;
    return name;
}

std::vector<std::filesystem::path> AuditLog::files() const {
    std::vector<std::filesystem::path> result{path_, beside(kNext)};
    for (int age = 1; age <= kOldFiles; ++age) result.push_back(file(age));
    return result;
}

bool AuditLog::load_key(bool create) const {
    if (secret_ || !key_) return secret_.has_value();
    std::string error;
    secret_ = key_(create, error);
    if (!secret_ && !error.empty() && !key_problem_reported_) {
        key_problem_reported_ = true;
        std::cerr << "[Audit] Entries have no checksums: " << error << std::endl;
    }
    return secret_.has_value();
}

std::optional<AuditLog::State> AuditLog::read_state() const {
    std::string line = read_file(beside(kState));
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    if (!has_checksum(*secret_, line)) return std::nullopt;
    const json item = json::parse(line, nullptr, false);
    if (!item.is_object() || !item.contains("first")) return std::nullopt;  // An entry of the log
    try {
        State state;
        state.series = item.at("series").get<std::string>();
        state.since = item.at("since").get<std::string>();
        state.first = item.at("first").get<uint64_t>();
        state.last = item.at("last").get<uint64_t>();
        state.earlier = item.at("earlier").get<uint64_t>();
        state.start_unknown = item.at("start_unknown").get<bool>();
        state.restarted = item.at("restarted").get<bool>();
        return state;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

void AuditLog::save_state() {
    const json item = {{"series", state_.series}, {"since", state_.since}, {"first", state_.first}, {"last", state_.last},
                       {"earlier", state_.earlier}, {"start_unknown", state_.start_unknown}, {"restarted", state_.restarted}};
    state_saved_ = security::write_private_file(beside(kState), with_checksum(*secret_, item.dump()) + "\n");
}

void AuditLog::begin() {
    started_ = true;
    const auto saved = read_state();
    auto paths = files();
    std::optional<Numbered> latest;
    for (const auto& path : paths) {
        const std::string text = read_file(path);
        const auto lines = lines_of(text);
        for (auto line = lines.rbegin(); line != lines.rend() && !latest; ++line) latest = read_checked(*secret_, *line);
        if (latest) break;
    }
    if (saved && latest && latest->series == saved->series) {
        state_ = *saved;
        state_.last = (std::max)(state_.last, latest->number);
        state_saved_ = true;
        return;
    }
    // The beginning, as it is now
    std::optional<Numbered> first;
    state_ = {};
    std::reverse(paths.begin(), paths.end());
    for (const auto& path : paths) {
        const std::string text = read_file(path);
        for (const auto line : lines_of(text)) {
            if (latest && (first = read_checked(*secret_, line))) break;
            if (is_unprotected(line)) ++state_.earlier;
        }
        if (first) break;
    }
    if (latest && !saved) {
        state_.series = latest->series;
        state_.last = latest->number;
        state_.first = first->number;
        state_.since = first->time;
        state_.start_unknown = true;
    } else {
        state_.series = encryption::to_base64(encryption::random_bytes(9));
        state_.since = utc_time();
        state_.restarted = saved.has_value();
    }
    save_state();
}

void AuditLog::start_new_file() {
    std::error_code error;
    const auto next = beside(kNext);
    // First of all the current file: if another program holds it, nothing may be removed for it
    if (!std::filesystem::is_regular_file(next, error)) std::filesystem::rename(path_, next, error);
    if (error) return;

    int free = 1;
    while (free <= kOldFiles && std::filesystem::exists(file(free), error)) ++free;
    if (free > kOldFiles) {
        free = kOldFiles;
        const std::string oldest = read_file(file(free));
        if (!std::filesystem::remove(file(free), error) || error) return;
        if (started_) {
            // From what was removed, and not from what is left: that could have been changed
            uint64_t earlier = 0;
            bool found = false;
            for (const auto line : lines_of(oldest)) {
                if (const auto entry = read_checked(*secret_, line)) {
                    found = true;
                    if (entry->series == state_.series) state_.first = (std::max)(state_.first, entry->number + 1);
                } else if (!found && is_unprotected(line)) {
                    ++earlier;
                }
            }
            state_.earlier = found ? 0 : state_.earlier - (std::min)(state_.earlier, earlier);
            if (found) state_.start_unknown = state_.restarted = false;
        }
    }
    for (; free > 1; --free) {
        std::filesystem::rename(file(free - 1), file(free), error);
        if (error) return;
    }
    std::filesystem::rename(next, file(1), error);
    if (started_) save_state();
}

bool AuditLog::add(AuditEntry entry) {
    if (entry.target.size() > kMaximumTargetBytes) entry.target.resize(kMaximumTargetBytes);
    json item = {
        {"action", entry.action}, {"target", entry.target},
        {"actor", entry.actor}, {"address", entry.address}, {"request_id", entry.request_id},
        {"status", entry.status}};

    std::lock_guard<std::mutex> lock(mutex_);
    item["time"] = utc_time();
    const bool with_key = load_key(true);
    if (with_key) {
        if (!started_) begin();
        else if (!state_saved_) save_state();
        item["series"] = state_.series;
        // Counted even if it cannot be written, so that a check notices the gap
        item["number"] = ++state_.last;
    }
    std::string line = item.dump(-1, ' ', false, json::error_handler_t::replace);
    if (with_key) line = with_checksum(*secret_, std::move(line));
    line += "\n";
    if (torn_) {
        std::ifstream input(path_, std::ios::binary | std::ios::ate);
        if (input && input.tellg() > 0 && input.seekg(-1, std::ios::end) && input.get() != '\n') line.insert(0, "\n");
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(path_, error);
    if (!error && size + line.size() > max_file_bytes_) start_new_file();
    torn_ = !security::append_private_file(path_, line);
    if (!torn_) return true;
    std::cerr << "[Audit] Could not write to " << path_ << ": " << line << std::flush;
    return false;
}

std::vector<AuditEntry> AuditLog::latest(size_t count, const Filter& fits) const {
    std::vector<std::string> contents;  // Read at once, since a new file can begin at any time
    {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t lines = 0;
        for (const auto& path : files()) {
            if (!fits && lines >= count) break;
            contents.push_back(read_file(path));
            lines += static_cast<size_t>(std::count(contents.back().begin(), contents.back().end(), '\n'));
        }
    }
    std::vector<AuditEntry> result;
    for (const auto& content : contents) {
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
    std::vector<std::string> contents;  // The oldest first
    std::optional<State> state;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& path : files()) contents.push_back(read_file(path));
        if (load_key(false)) state = started_ ? std::optional<State>(state_) : read_state();
        else result.no_key = true;
    }
    std::reverse(contents.begin(), contents.end());
    if (result.no_key) return result;
    const encryption::Key& key = *secret_;  // Never changes once it is there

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
    uint64_t changed = 0;  // Since the last good entry; they are not missing as well
    const auto gap = [&](uint64_t missing) {
        extends = false;
        if (missing > changed) report(Kind::Missing, missing - changed);
    };

    std::string current = state ? state->series : "";
    uint64_t last = state ? state->first - 1 : 0;
    uint64_t end = last;  // The last number of the series that the state describes
    if (state) {
        result.since = state->since;
        if (state->start_unknown) report(Kind::Start, 1);
        if (state->restarted) report(Kind::Restarted, 1);
        extends = false;
    }
    for (const auto& content : contents) {
        for (const auto line : lines_of(content)) {
            const auto entry = read_checked(key, line);
            if (!entry) {
                if (!is_unprotected(line)) {
                    report(Kind::Changed, 1);
                    ++changed;
                } else if (result.good == 0 && (!state || result.earlier < state->earlier)) {
                    ++result.earlier;
                } else {
                    report(Kind::Unprotected, 1);
                }
                continue;
            }
            if (result.good == 0 && !state) {
                extends = false;
                report(Kind::Start, 1);
            } else if (entry->series != current) {
                extends = false;
                report(Kind::Restarted, 1);
                gap(entry->number - 1);
            } else if (entry->number > last) {
                gap(entry->number - last - 1);
            } else if (result.good > 0) {
                report(Kind::Order, 1);
                continue;
            }  // Otherwise an old file that could not be removed yet
            extends = false;
            changed = 0;
            current = entry->series;
            last = entry->number;
            if (state && current == state->series) end = last;
            result.last_number = entry->number;
            result.last_time = entry->time;
            ++result.good;
        }
    }
    if (state) {
        if (state->last > end) {
            gap(state->last - end);
        } else if (result.good == 0) {
            extends = false;
            report(Kind::Restarted, 1);
        }
        if (result.earlier < state->earlier) {
            extends = false;
            result.problems.insert(result.problems.begin(), {Kind::Missing, state->earlier - result.earlier, ""});
            ++result.problem_count;
        }
    }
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
