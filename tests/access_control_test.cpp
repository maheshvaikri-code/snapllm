// Named API keys, their limits, and the usage that is stored for them.
#include "snapllm/access_control.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace snapllm;

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

std::time_t at(int year, int month, int day, int hour, int minute = 0) {
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = day;
    parts.tm_hour = hour;
    parts.tm_min = minute;
    parts.tm_isdst = -1;
    return std::mktime(&parts);
}

UsageAmount tokens(uint64_t input, uint64_t output, uint64_t cached = 0) {
    UsageAmount amount;
    amount.requests = 1;
    amount.input_tokens = input;
    amount.output_tokens = output;
    amount.cached_tokens = cached;
    amount.latency_ms = 10.0;
    return amount;
}

void check_keys(const fs::path& root) {
    const auto path = root / "config" / "keys.json";
    std::string error;
    ApiKeyLimits limits;
    limits.allowed_models = {"small"};
    limits.tokens_per_day = 100;
    std::string secret;
    std::string id;
    {
        ApiKeyStore keys(path);
        const auto created = keys.create("Zo\xC3\xAB's laptop", limits, error);
        id = created.first.id;
        secret = created.second;
        expect(error.empty() && secret.size() == 72 && secret.rfind("snapllm_", 0) == 0,
               "a key is created");
        expect(keys.create("Zo\xC3\xAB's laptop", limits, error).second.empty() && !error.empty(),
               "names are unique");
        expect(keys.create("", limits, error).second.empty() &&
                   keys.create("a\nb", limits, error).second.empty() &&
                   keys.create(std::string(101, 'x'), limits, error).second.empty(),
               "unusable names are rejected");
        expect(read(path).find(secret) == std::string::npos &&
                   read(path).find(secret.substr(8)) == std::string::npos,
               "the key itself is not stored");
#ifndef _WIN32
        expect((fs::status(path).permissions() & (fs::perms::group_all | fs::perms::others_all)) ==
                   fs::perms::none,
               "only the owner can read the key file");
#endif
    }
    {
        ApiKeyStore keys(path);
        const auto found = keys.find(secret);
        expect(found && found->id == id && found->limits.tokens_per_day == 100 &&
                   found->limits.allowed_models == std::vector<std::string>{"small"},
               "a key still works after a restart");
        std::string wrong = secret;
        wrong.back() = wrong.back() == '0' ? '1' : '0';
        expect(!keys.find(wrong) && !keys.find("") && !keys.find("snapllm_") && !keys.find(secret.substr(8)),
               "other values are not accepted");

        expect(keys.update(id, "Laptop", false, {}, error) && !keys.find(secret),
               "a disabled key does not work");
        expect(keys.update(id, "Laptop", true, {}, error) && keys.find(secret)->name == "Laptop",
               "a key can be enabled and renamed");
        expect(!keys.update("key_none", "x", true, {}, error), "an unknown key cannot be changed");
        expect(keys.remove(id, error) && !keys.find(secret) && keys.list().empty() && !keys.get(id),
               "a deleted key does not work");
        expect(!keys.remove(id, error), "a key is deleted once");
        expect(keys.name_of(id) == "Laptop (deleted)", "past usage keeps its name");
        expect(!keys.create("Laptop", {}, error).second.empty(), "a deleted name can be used again");
    }
    {
        std::ofstream(path, std::ios::trunc) << "{ damaged";
        ApiKeyStore keys(path);
        expect(!keys.find(secret) && keys.create("New", {}, error).second.empty() &&
                   read(path) == "{ damaged",
               "a damaged key file is not used or overwritten");
    }

    Caller caller;
    expect(!caller.may_use("small"), "a rejected caller may use nothing");
    caller.role = Caller::Role::User;
    expect(caller.may_use("small"), "without a list, every model is allowed");
    caller.limits.allowed_models = {"small"};
    expect(caller.may_use("small") && !caller.may_use("large"), "only listed models are allowed");
    caller.role = Caller::Role::Admin;
    expect(caller.may_use("large"), "the admin may use every model");
}

void check_usage(const fs::path& root) {
    const auto path = root / "usage.json";
    std::time_t now = at(2026, 1, 31, 23, 59);
    const auto clock = [&now] { return now; };
    ApiKeyLimits limits;
    limits.tokens_per_day = 100;
    limits.tokens_per_month = 150;
    {
        UsageStore usage(path, clock);
        expect(usage.date() == "2026-01-31" && usage.date(1) == "2026-02-01" &&
                   usage.date(-31) == "2025-12-31",
               "dates cross months and years");
        usage.record("a", "small", tokens(60, 30, 20));
        usage.record("ab", "small", tokens(500, 500));
        expect(!usage.admit("a", limits), "below the limit, requests are accepted");
        usage.record("a", "large", tokens(5, 5));
        const auto refusal = usage.admit("a", limits);
        expect(refusal && refusal->message.find("today") != std::string::npos &&
                   refusal->retry_after == 60,
               "the daily limit ends at midnight");
        expect(!usage.admit("a", {}), "a key without limits is accepted");
        expect(usage.today("a").tokens() == 100 && usage.today("a").cached_tokens == 20 &&
                   usage.today("a").requests == 2,
               "similar key IDs are counted separately");

        now = at(2026, 2, 1, 0, 1);
        expect(!usage.admit("a", limits), "limits start again on a new day and month");
        usage.record("a", "small", tokens(60, 30));
        now = at(2026, 2, 2, 12);
        usage.record("a", "small", tokens(30, 30));
        const auto month = usage.admit("a", limits);
        expect(month && month->message.find("month") != std::string::npos &&
                   month->retry_after == static_cast<int64_t>(at(2026, 3, 1, 0) - now),
               "the monthly limit ends with the month");
        expect(usage.this_month("a").tokens() == 150, "a month adds up its days");
    }
    {
        UsageStore usage(path, clock);
        expect(usage.this_month("a").tokens() == 150 && usage.last_used("a") == now &&
                   usage.last_used("none") == 0,
               "usage survives a restart");
        expect(usage.rows("2026-01-31", "2026-02-01").size() == 4 &&
                   usage.rows("2026-01-31", "2026-02-28", "a").size() == 4 &&
                   usage.rows("2026-03-01", "2026-03-31").empty(),
               "rows are selected by date and key");

        ApiKeyLimits rate;
        rate.requests_per_minute = 2;
        expect(!usage.admit("r", rate) && !usage.admit("r", rate), "two requests fit");
        now += 20;
        const auto refusal = usage.admit("r", rate);
        expect(refusal && refusal->retry_after == 40, "the third has to wait");
        now += 40;
        expect(!usage.admit("r", rate), "and fits a minute after the first");

        now = at(2027, 6, 1, 12);
        usage.record("a", "small", tokens(1, 1));
        expect(usage.flush() && usage.rows("2000-01-01", "2100-01-01").size() == 1,
               "old days are removed");

        std::vector<std::thread> threads;
        for (int i = 0; i < 4; ++i) {
            threads.emplace_back([&usage] {
                for (int n = 0; n < 500; ++n) usage.record("t", "small", tokens(2, 1));
            });
        }
        for (auto& thread : threads) thread.join();
        expect(usage.today("t").tokens() == 6000 && usage.today("t").requests == 2000,
               "simultaneous requests are all counted");
    }
    {
        std::ofstream(path, std::ios::trunc) << "{ damaged";
        UsageStore usage(path, clock);
        expect(usage.today("a").requests == 0 && !fs::exists(path) &&
                   std::distance(fs::directory_iterator(root), fs::directory_iterator{}) >= 2,
               "a damaged usage file is kept aside");
    }

    {
        const auto file = root / "budget.json";
        std::string error;
        {
            UsageStore usage(file, clock);
            UsageAmount spent = tokens(10, 10);
            spent.cost = 4.0;
            usage.record("a", "cloud/big", spent);
            expect(usage.server_cost("cloud") == 4.0 && usage.server_cost("clou") == 0.0, "cost per provider");
            auto first = usage.reserve("a", 10.0, "cloud", 0.0, 4.0, error);
            expect(first && !usage.reserve("a", 10.0, "cloud", 0.0, 4.0, error) && !error.empty(),
                   "running chats count against the budget of a key");
            expect(!usage.reserve("b", 0.0, "cloud", 9.0, 2.0, error), "and against that of a provider");
            expect(usage.reserve("b", 1.0, "other", 9.0, 1.0, error) != nullptr, "others have their own budget");
            first.reset();
            expect(usage.reserve("a", 10.0, "cloud", 10.0, 6.0, error) != nullptr, "free again afterwards");
            expect(usage.reserve("a", 0.0, "cloud", 0.0, 1e6, error) != nullptr, "no limits");
        }
        now += 40 * 86400;
        UsageStore usage(file, clock);
        expect(usage.server_cost("cloud") == 0.0 && usage.reserve("a", 4.0, "cloud", 4.0, 4.0, error) != nullptr,
               "a new month");
        expect(usage.rows("2000-01-01", "2100-01-01", "a").at(0).amount.cost == 4.0, "the cost is stored");
    }

    expect(UsageStore::is_date("2026-02-28") && !UsageStore::is_date("2026-2-28") &&
               !UsageStore::is_date("2026-13-01") && !UsageStore::is_date("2026-02-2x") &&
               !UsageStore::is_date(""),
           "dates are checked");
    const auto csv = usage_csv({{"2026-01-31", "a", "small", tokens(3, 4, 1)}},
                               [](const std::string&) { return "=SUM(1), \"x\""; });
    expect(csv.find("2026-01-31,\"'=SUM(1), \"\"x\"\"\",a,small,1,3,1,4,7,0.000000\r\n") != std::string::npos,
           "CSV text cannot run as a formula: " + csv);
}

}  // namespace

int main() {
    const auto root = fs::temp_directory_path() / ("snapllm-access-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    check_keys(root);
    check_usage(root);
    std::error_code error;
    fs::remove_all(root, error);
    if (failures != 0) {
        std::cerr << failures << " access control test(s) failed\n";
        return 1;
    }
    std::cout << "All access control tests passed\n";
    return 0;
}
