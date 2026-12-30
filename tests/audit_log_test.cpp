#include "snapllm/audit_log.h"

#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <utility>
#include <vector>

using namespace snapllm;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << "\n";
}
AuditEntry entry(const std::string& target) {
    return {{}, "key.create", target, "admin", "127.0.0.1", "req_1", 201};
}

std::vector<std::string> read_lines(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<std::string> lines;
    for (std::string line; std::getline(input, line);) lines.push_back(line);
    return lines;
}

void write_lines(const fs::path& path, const std::vector<std::string>& lines) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    for (const auto& line : lines) output << line << "\n";
}

/// Copies the log elsewhere as the forwarder does.
void check_following(const fs::path& folder) {
    encryption::Key secret;
    secret.bytes.fill(9);
    const AuditLog::KeySource key = [&](bool, std::string&) { return std::optional<encryption::Key>(secret); };
    const fs::path path = folder / "followed.log";
    const auto targets = [](const AuditLog::Following& found) {
        std::string text;
        for (const auto& kept : found.entries) text += kept.entry.target;
        return text;
    };
    AuditLog::Position middle;
    {
        AuditLog log(path, key);
        check(log.end() == AuditLog::Position{} && log.after({}, 10).entries.empty() && !log.after({}, 10).no_key, "nothing to copy");
        check(log.check().problem_count == 0, "asking for the end does not begin the log");
        int calls = 0;
        log.on_add([&] { ++calls; });
        for (const char* name : {"a", "b", "c", "d", "e"}) log.add(entry(name));
        check(calls == 5, "tells about new entries");
        const auto first = log.after({}, 2);
        check(targets(first) == "ab" && first.missing == 0 && first.end.number == 2 && first.entries[0].entry.status == 201, "the oldest first");
        middle = first.end;
        check(targets(log.after(middle, 10)) == "cde" && log.after(middle, 10).end == log.end(), "goes on");
        check(log.after(log.end(), 10).entries.empty(), "all copied");
        check(targets(log.after({log.end().series, 99}, 10)) == "abcde", "a number that is too high begins again");
        check(targets(log.after({"other", 3}, 10)) == "abcde", "an unknown log begins again");
        // What is in memory cannot be changed by others
        auto lines = read_lines(path);
        const auto good = lines;
        lines[3].replace(lines[3].find("\"d\""), 3, "\"x\"");
        write_lines(path, lines);
        check(targets(log.after(middle, 10)) == "cde", "from memory");
        write_lines(path, good);
    }
    const auto good = read_lines(path);
    {
        AuditLog log(path, key);
        check(log.end().number == 5 && targets(log.after(middle, 10)) == "cde" && targets(log.after(middle, 2)) == "cd", "after a restart");
        log.add(entry("f"));
        check(targets(log.after(middle, 10)) == "cde", "from the file up to the restart");
        check(targets(log.after(log.after(middle, 10).end, 10)) == "f", "and then from memory");
    }
    auto lines = read_lines(path);
    lines[2].replace(lines[2].find("\"c\""), 3, "\"x\"");
    lines.push_back(good[0]);  // A copy of an old one
    write_lines(path, lines);
    {
        const auto found = AuditLog(path, key).after(middle, 10);
        check(targets(found) == "def" && found.missing == 1, "a changed entry is missing, a copied one is not new");
    }
    lines.erase(lines.begin() + 2, lines.end());
    write_lines(path, lines);
    {
        const AuditLog log(path, key);
        const auto found = log.after(middle, 10);
        check(found.entries.empty() && found.missing == 4 && found.end == log.end(), "the end was removed");
        check(log.after(found.end, 10).missing == 0, "tells it once");
    }
    {
        std::ofstream(path, std::ios::trunc);
        AuditLog log(path, key);
        log.add(entry("new"));
        check(targets(log.after(middle, 10)) == "new" && log.after(middle, 10).entries[0].series != middle.series, "another log");
    }
    const fs::path copied = folder / "copied.log";
    {
        AuditLog log(copied, key);
        for (int i = 0; i < 50; ++i) log.add(entry("many"));
    }
    auto all = read_lines(copied);
    all.push_back(all.front());  // Copied to the end, and the file that says where it ended is gone
    write_lines(copied, all);
    fs::remove(fs::path(copied) += ".state");
    {
        AuditLog log(copied, key);
        AuditLog::Position position;
        size_t sent = 0;
        for (int i = 0; i < 20; ++i) {
            const auto found = log.after(position, 20);
            sent += found.entries.size();
            position = found.end;
        }
        check(sent == 50 && position == log.end() && position.number == 50, "a copy at the end does not begin all over again");
        log.add(entry("next"));
        check(log.end().number == 51, "numbers are not used twice");
    }
    const fs::path small = folder / "small.log";  // Files are full at once, and memory too
    AuditLog log(small, key, 20000);
    log.add(entry("first"));
    const auto begin = log.end();
    for (int i = 0; i < 1500; ++i) log.add(entry("many"));
    const auto rest = log.after(begin, 5000);
    check(rest.missing > 0 && rest.missing + rest.entries.size() == 1500 && rest.end == log.end(), "counts what is gone");

    AuditLog locked(small, [](bool, std::string&) { return std::optional<encryption::Key>(); });
    check(locked.after({}, 10).no_key && locked.end() == AuditLog::Position{}, "without the key");
}

void check_protection(const fs::path& folder) {
    using Kind = AuditProblem::Kind;
    encryption::Key secret;
    secret.bytes.fill(7);
    const AuditLog::KeySource key = [&](bool, std::string&) { return std::optional<encryption::Key>(secret); };
    const fs::path path = folder / "signed.log";
    const auto has = [](const AuditCheck& result, const std::vector<std::pair<Kind, uint64_t>>& wanted) {
        if (result.problems.size() != wanted.size() || result.problem_count != wanted.size()) return false;
        for (size_t i = 0; i < wanted.size(); ++i) {
            if (result.problems[i].kind != wanted[i].first || result.problems[i].count != wanted[i].second) return false;
        }
        return true;
    };
    const fs::path state = fs::path(path) += ".state";
    AuditLog(path).add(entry("from an earlier version"));
    AuditLog(path).add(entry("and another"));
    {
        AuditLog log(path, key);
        check(log.check().earlier == 2 && log.check().since.empty() && has(log.check(), {}), "only old entries");
        for (int i = 1; i <= 5; ++i) log.add(entry(std::to_string(i)));
    }
    AuditLog(path, key).add(entry("6"));  // Goes on after a restart
    const auto lines = read_lines(path);
    const auto saved = read_lines(state);
    // What the check finds after the lines were replaced, as by somebody while the server is off
    const auto found = [&](const std::vector<std::string>& changed) {
        write_lines(path, changed);
        write_lines(state, saved);
        return AuditLog(path, key).check();
    };
    auto result = found(lines);
    check(result.good == 6 && result.earlier == 2 && result.last_number == 6 && result.last_time.size() == 20 && result.since.size() == 20 &&
          has(result, {}), "intact");
    check(AuditLog(path, key).latest(1).at(0).target == "6" && AuditLog(path).latest(10).size() == 8, "still readable");

    auto changed = lines;
    changed[4].replace(changed[4].find("admin"), 5, "other");
    check(has(found(changed), {{Kind::Changed, 1}}), "a changed entry");
    changed[5] = "{}";
    check(has(found(changed), {{Kind::Changed, 1}, {Kind::Unprotected, 1}, {Kind::Missing, 1}}), "changed and replaced");
    changed = lines;
    changed.erase(changed.begin() + 4, changed.begin() + 6);
    result = found(changed);
    check(has(result, {{Kind::Missing, 2}}) && !result.problems[0].after.empty(), "removed entries");
    changed = lines;
    changed.push_back(lines[3]);
    check(has(found(changed), {{Kind::Order, 1}}), "a copied entry");
    changed = lines;
    changed.insert(changed.begin() + 5, lines[0]);
    check(has(found(changed), {{Kind::Unprotected, 1}}), "an entry without a checksum");
    changed = lines;
    changed.back().insert(changed.back().size() - 1, ",\"target\":\"x\"");
    check(has(found(changed), {{Kind::Changed, 1}}), "a field after the checksum");
    changed = lines;
    changed.pop_back();
    check(has(found(changed), {{Kind::Missing, 1}}), "the end cut off after an orderly stop");

    // The beginning
    changed = lines;
    changed.erase(changed.begin() + 2);
    check(has(found(changed), {{Kind::Missing, 1}}), "the first one removed");
    changed.insert(changed.begin(), lines[0]);
    check(has(found(changed), {{Kind::Unprotected, 1}, {Kind::Missing, 1}}), "and replaced by one without a checksum");
    changed = lines;
    changed.erase(changed.begin());
    check(has(found(changed), {{Kind::Missing, 1}}), "an old one removed");
    changed.assign(lines.begin() + 5, lines.end());
    write_lines(fs::path(path) += ".4", {"{}"});
    check(has(found(changed), {{Kind::Missing, 1}, {Kind::Missing, 3}}), "with a made-up oldest file");
    fs::remove(fs::path(path) += ".4");

    // Without all checksums the log is not an old one
    changed = lines;
    for (size_t i = 2; i < changed.size(); ++i) changed[i] = lines[0];
    check(has(found(changed), {{Kind::Unprotected, 6}, {Kind::Missing, 6}}), "without checksums");
    AuditLog(path, key).add(entry("later"));
    check(has(AuditLog(path, key).check(), {{Kind::Restarted, 1}}), "and this stays visible");

    // Without the state, or with a wrong one
    for (const bool made_up : {false, true}) {
        found(lines);
        if (made_up) write_lines(state, {lines.back()});
        else fs::remove(state);
        check(has(AuditLog(path, key).check(), {{Kind::Start, 1}}), "without the state");
        AuditLog(path, key).add(entry("7"));
        check(has(AuditLog(path, key).check(), {{Kind::Start, 1}}), "and later");
    }

    // The server goes on after a change of the end, and the change stays visible
    changed = lines;
    changed.back()[20] ^= 1;
    found(changed);
    AuditLog(path, key).add(entry("later"));
    check(!has(AuditLog(path, key).check(), {}), "a changed end");

    // While the server runs, it knows how many there are
    found(lines);
    {
        AuditLog running(path, key);
        running.add(entry("7"));
        write_lines(path, lines);
        fs::remove(state);
        check(has(running.check(), {{Kind::Missing, 1}}), "the end cut off");
        running.add(entry("8"));
        check(has(running.check(), {{Kind::Missing, 1}}), "and the gap stays");
        write_lines(path, {});
        check(has(running.check(), {{Kind::Missing, 2}, {Kind::Missing, 8}}), "all removed");
    }
    check(has(AuditLog(path, key).check(), {{Kind::Missing, 2}, {Kind::Missing, 8}}), "also after a stop");
    AuditLog(path, key).add(entry("again"));
    check(has(AuditLog(path, key).check(), {{Kind::Restarted, 1}}), "a new series");
    const auto other = read_lines(path);
    write_lines(path, lines);
    std::ofstream(path, std::ios::app) << other.at(0) << "\n";
    check(!has(AuditLog(path, key).check(), {}), "entries of two series");

    // A line that a crash cut off does not take the next one with it
    found(lines);
    std::ofstream(path, std::ios::app) << "{\"time\": \"cut of";
    AuditLog(path, key).add(entry("after a crash"));
    check(AuditLog(path).latest(1).at(0).target == "after a crash" && has(AuditLog(path, key).check(), {{Kind::Changed, 1}}), "cut off by a crash");

    // Another key, or none
    found(lines);
    const AuditLog::KeySource none = [](bool, std::string& error) { error = "expected in this test"; return std::optional<encryption::Key>(); };
    check(AuditLog(path, none).check().no_key && AuditLog(path, none).add(entry("7")), "without a key");
    check(has(AuditLog(path, key).check(), {{Kind::Unprotected, 1}}), "written without a key");
    found(lines);
    secret.bytes.fill(8);
    result = AuditLog(path, key).check();
    check(result.good == 0 && has(result, {{Kind::Changed, 6}}), "another key");
    AuditLog(path, key).add(entry("new"));
    check(has(AuditLog(path, key).check(), {{Kind::Changed, 6}}), "going on with another key");

    // Across files, of which the oldest are removed. The first entries are from an earlier version
    const fs::path many = folder / "many.log";
    for (int i = 0; i < 20; ++i) AuditLog(many, {}, 1500).add(entry("old"));
    AuditLog log(many, key, 1500);
    bool fine = true;
    for (int i = 0; i < 100; ++i) {
        log.add(entry(std::to_string(i)));
        if (i % 7 == 0) fine = fine && has(log.check(), {});
    }
    result = log.check();
    check(fine && has(result, {}) && result.last_number == 100 && result.earlier == 0 && result.good > 15 && result.good < 60, "across files");
    // Searching goes through all files
    const auto some = log.latest(2, [](const AuditEntry& item) { return item.target.back() == '7'; });
    check(some.size() == 2 && some[0].target == "97" && some[1].target == "87", "search");
    const fs::path oldest = fs::path(many) += ".4";
    const auto kept = read_lines(oldest);
    write_lines(oldest, {kept.back()});
    check(has(log.check(), {{Kind::Missing, kept.size() - 1}}), "the beginning of the oldest file");
    write_lines(oldest, kept);
    fs::remove(fs::path(many) += ".2");
    check(log.check().problems.size() == 1 && log.check().problems[0].kind == Kind::Missing, "a file is gone");
    for (int i = 0; i < 100; ++i) log.add(entry("x"));
    check(has(log.check(), {}), "until its neighbours are gone too");

    // If the current file cannot be renamed, the old ones stay
    const auto before = read_lines(oldest);
    const fs::path next = fs::path(many) += ".next";
    fs::create_directories(next / "in the way");
    for (int i = 0; i < 20; ++i) log.add(entry("y"));
    check(log.latest(1).at(0).target == "y" && read_lines(fs::path(many)).size() > 15, "goes on in the same file");
    fs::remove_all(next);
    for (int i = 0; i < 3; ++i) log.add(entry("z"));
    check(has(log.check(), {}) && log.latest(1).at(0).target == "z", "and later in a new one");
}

}  // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / ("snapllm-audit-" + std::to_string(std::random_device{}()));
    const fs::path path = folder / "deep" / "audit.log";
    {
        AuditLog log(path, {}, 1000);
        check(log.latest(10).empty(), "no file yet");
        check(log.add(entry("a \"quoted\"\nline \xff")), "add");
        auto latest = log.latest(10);
        check(latest.size() == 1 && latest[0].target == "a \"quoted\"\nline \xEF\xBF\xBD" &&
              latest[0].actor == "admin" && latest[0].status == 201 && latest[0].request_id == "req_1" &&
              latest[0].time.size() == 20 && latest[0].time.back() == 'Z', "round trip");
#ifndef _WIN32
        check((fs::status(path).permissions() & (fs::perms::group_all | fs::perms::others_all)) == fs::perms::none,
              "only the owner can read it");
#endif
        std::ofstream(path, std::ios::app) << "{\"time\": \"cut of\n";
        check(log.latest(10).size() == 1, "a damaged line is skipped");

        for (int i = 0; i < 100; ++i) log.add(entry(std::to_string(i)));
        latest = log.latest(12);
        bool ordered = latest.size() == 12;
        for (size_t i = 0; ordered && i < latest.size(); ++i) ordered = latest[i].target == std::to_string(99 - i);
        check(ordered, "newest first, across files");
        size_t files = 0;
        for (const auto& item : fs::directory_iterator(path.parent_path())) {
            ++files;
            check(item.file_size() <= 1000, "file size");
        }
        check(files == static_cast<size_t>(AuditLog::kOldFiles) + 1, "old files are removed");
        check(AuditLog(path, {}, 1000).latest(1).at(0).target == "99", "kept after a restart");
        log.add(entry(std::string(5000, 'x')));
        check(log.latest(1).at(0).target.size() == 300, "long targets are cut");
    }
    check_protection(folder);
    check_following(folder);
    std::error_code error;
    fs::remove_all(folder, error);

    std::time_t now = 1000;
    WrongKeyCounter counter([&now] { return now; });
    for (int i = 1; i <= WrongKeyCounter::kPerMinute; ++i) {
        const auto result = counter.add("a");
        check(result.count == i && result.retry_after == 0, "below the limit");
    }
    now += 10;
    check(counter.add("a").retry_after == 50, "over the limit");
    check(counter.add("a").count == WrongKeyCounter::kPerMinute + 1, "the count stays put over the limit");
    check(counter.add("b").retry_after == 0, "other addresses are separate");
    now += 50;
    check(counter.add("a").count == 1, "starts again after a minute");
    for (int i = 0; i < 25000; ++i) counter.add("many" + std::to_string(i));
    check(counter.add("last").count == 1, "many addresses");

    std::cout << (failures ? "failed\n" : "ok\n");
    return failures ? 1 : 0;
}
