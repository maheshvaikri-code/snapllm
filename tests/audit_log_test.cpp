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

void check_protection(const fs::path& folder) {
    using Kind = AuditProblem::Kind;
    encryption::Key secret;
    secret.bytes.fill(7);
    const AuditLog::KeySource key = [&](bool) { return std::optional<encryption::Key>(secret); };
    const fs::path path = folder / "signed.log";
    const auto has = [](const AuditCheck& result, const std::vector<std::pair<Kind, uint64_t>>& wanted) {
        if (result.problems.size() != wanted.size() || result.problem_count != wanted.size()) return false;
        for (size_t i = 0; i < wanted.size(); ++i) {
            if (result.problems[i].kind != wanted[i].first || result.problems[i].count != wanted[i].second) return false;
        }
        return true;
    };
    // What the check finds after the lines were replaced, as by somebody while the server is off
    const auto found = [&](const std::vector<std::string>& lines) {
        write_lines(path, lines);
        return AuditLog(path, key).check();
    };

    AuditLog(path).add(entry("from an earlier version"));
    {
        AuditLog log(path, key);
        check(log.check().earlier == 1 && log.check().last_number == 0 && has(log.check(), {}), "only old entries");
        for (int i = 1; i <= 5; ++i) log.add(entry(std::to_string(i)));
    }
    AuditLog(path, key).add(entry("6"));  // Goes on after a restart
    const auto lines = read_lines(path);
    auto result = found(lines);
    check(result.good == 6 && result.earlier == 1 && result.last_number == 6 && result.last_time.size() == 20 && has(result, {}), "intact");
    check(AuditLog(path, key).latest(1).at(0).target == "6" && AuditLog(path).latest(10).size() == 7, "still readable");

    auto changed = lines;
    changed[3].replace(changed[3].find("admin"), 5, "other");
    check(has(found(changed), {{Kind::Changed, 1}}), "a changed entry");
    changed[4] = "{}";
    check(has(found(changed), {{Kind::Changed, 1}, {Kind::Unprotected, 1}, {Kind::Missing, 1}}) , "changed and replaced");
    changed = lines;
    changed.erase(changed.begin() + 3, changed.begin() + 5);
    result = found(changed);
    check(has(result, {{Kind::Missing, 2}}) && !result.problems[0].after.empty(), "removed entries");
    changed = lines;
    changed.erase(changed.begin() + 1);
    check(has(found(changed), {{Kind::Missing, 1}}), "the first ones removed");
    changed = lines;
    changed.push_back(lines[2]);
    check(has(found(changed), {{Kind::Order, 1}}), "a copied entry");
    changed = lines;
    changed.insert(changed.begin() + 4, lines[0]);
    check(has(found(changed), {{Kind::Unprotected, 1}}), "an entry without a checksum");
    // The checksum only counts at the end, and two fields of the same name do not help
    changed = lines;
    changed[6].insert(changed[6].size() - 1, ",\"target\":\"x\"");
    check(has(found(changed), {{Kind::Changed, 1}}), "a field after the checksum");

    // The server goes on after a change of the end, and the change stays visible
    changed = lines;
    changed.back()[20] ^= 1;
    write_lines(path, changed);
    AuditLog(path, key).add(entry("later"));
    check(!has(AuditLog(path, key).check(), {}), "a changed end");

    // While the server runs, it knows how many there are
    write_lines(path, lines);
    AuditLog running(path, key);
    running.add(entry("7"));
    write_lines(path, lines);
    check(has(running.check(), {{Kind::Missing, 1}}) && has(AuditLog(path, key).check(), {}), "the end cut off");
    running.add(entry("8"));
    check(has(AuditLog(path, key).check(), {{Kind::Missing, 1}}), "and the gap stays");
    write_lines(path, {});
    check(has(running.check(), {{Kind::Missing, 8}}), "all removed");
    AuditLog(path, key).add(entry("again"));
    auto both = lines;
    both.push_back(read_lines(path).at(0));
    check(has(found(both), {{Kind::Restarted, 1}}), "another series");

    // A line that a crash cut off does not take the next one with it
    write_lines(path, lines);
    std::ofstream(path, std::ios::app) << "{\"time\": \"cut of";
    AuditLog(path, key).add(entry("after a crash"));
    check(AuditLog(path).latest(1).at(0).target == "after a crash" && has(AuditLog(path, key).check(), {{Kind::Changed, 1}}), "cut off by a crash");

    // Another key, or none
    write_lines(path, lines);
    check(AuditLog(path).check().problem_count == 1, "without a key");
    secret.bytes.fill(8);
    result = AuditLog(path, key).check();
    check(result.good == 0 && has(result, {{Kind::Changed, 6}}), "another key");

    // Across files, of which the oldest are removed
    const fs::path many = folder / "many.log";
    AuditLog log(many, key, 1500);
    for (int i = 0; i < 100; ++i) log.add(entry(std::to_string(i)));
    result = log.check();
    check(has(result, {}) && result.last_number == 100 && result.good > 10 && result.good < 60, "across files");
    // Searching goes through all files
    const auto some = log.latest(2, [](const AuditEntry& item) { return item.target.back() == '7'; });
    check(some.size() == 2 && some[0].target == "97" && some[1].target == "87", "search");
    fs::remove(fs::path(many) += ".2");
    check(log.check().problems.size() == 1 && log.check().problems[0].kind == Kind::Missing, "a file is gone");
    fs::remove(fs::path(many) += ".4");
    check(log.check().problems.size() == 2, "and the oldest");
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
