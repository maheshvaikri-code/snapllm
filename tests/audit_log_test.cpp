#include "snapllm/audit_log.h"

#include <fstream>
#include <iostream>
#include <random>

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
}  // namespace

int main() {
    const fs::path folder = fs::temp_directory_path() / ("snapllm-audit-" + std::to_string(std::random_device{}()));
    const fs::path path = folder / "deep" / "audit.log";
    {
        AuditLog log(path, 1000);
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
        check(AuditLog(path, 1000).latest(1).at(0).target == "99", "kept after a restart");
        log.add(entry(std::string(5000, 'x')));
        check(log.latest(1).at(0).target.size() == 300, "long targets are cut");
    }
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
