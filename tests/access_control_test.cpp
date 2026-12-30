// Named API keys, their limits, and the usage that is stored for them.
#include "snapllm/access_control.h"

#include <algorithm>
#include <atomic>
#include <memory>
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

Caller caller(const std::string& id, const ApiKeyLimits& limits, const std::optional<Team>& team = {}) {
    Caller result{Role::User, id, limits, team};
    if (team) result.limits.team = team->id;
    return result;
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
        expect(!usage.admit(caller("a", limits)), "below the limit, requests are accepted");
        usage.record("a", "large", tokens(5, 5));
        const auto refusal = usage.admit(caller("a", limits));
        expect(refusal && refusal->message.find("today") != std::string::npos &&
                   refusal->retry_after == 60,
               "the daily limit ends at midnight");
        expect(!usage.admit(caller("a", {})), "a key without limits is accepted");
        expect(usage.today("a").tokens() == 100 && usage.today("a").cached_tokens == 20 &&
                   usage.today("a").requests == 2,
               "similar key IDs are counted separately");

        now = at(2026, 2, 1, 0, 1);
        expect(!usage.admit(caller("a", limits)), "limits start again on a new day and month");
        usage.record("a", "small", tokens(60, 30));
        now = at(2026, 2, 2, 12);
        usage.record("a", "small", tokens(30, 30));
        const auto month = usage.admit(caller("a", limits));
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
        expect(!usage.admit(caller("r", rate)) && !usage.admit(caller("r", rate)), "two requests fit");
        now += 20;
        const auto refusal = usage.admit(caller("r", rate));
        expect(refusal && refusal->retry_after == 40, "the third has to wait");
        now += 40;
        expect(!usage.admit(caller("r", rate)), "and fits a minute after the first");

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
            auto first = usage.reserve({"a", 10.0, "", 0.0}, "cloud", 0.0, 4.0, error);
            expect(first && !usage.reserve({"a", 10.0, "", 0.0}, "cloud", 0.0, 4.0, error) && !error.empty(),
                   "running chats count against the budget of a key");
            expect(!usage.reserve({"b", 0.0, "", 0.0}, "cloud", 9.0, 2.0, error), "and against that of a provider");
            expect(usage.reserve({"b", 1.0, "", 0.0}, "other", 9.0, 1.0, error) != nullptr, "others have their own budget");
            first.reset();
            expect(usage.reserve({"a", 10.0, "", 0.0}, "cloud", 10.0, 6.0, error) != nullptr, "free again afterwards");
            expect(usage.reserve({"a", 0.0, "", 0.0}, "cloud", 0.0, 1e6, error) != nullptr, "no limits");
        }
        now += 40 * 86400;
        UsageStore usage(file, clock);
        expect(usage.server_cost("cloud") == 0.0 && usage.reserve({"a", 4.0, "", 0.0}, "cloud", 4.0, 4.0, error) != nullptr,
               "a new month");
        expect(usage.rows("2000-01-01", "2100-01-01", "a").at(0).amount.cost == 4.0, "the cost is stored");
    }

    expect(UsageStore::is_date("2026-02-28") && !UsageStore::is_date("2026-2-28") &&
               !UsageStore::is_date("2026-13-01") && !UsageStore::is_date("2026-02-2x") &&
               !UsageStore::is_date(""),
           "dates are checked");
    const auto csv = usage_csv({{"2026-01-31", "a", "small", tokens(3, 4, 1)}},
                               [](const std::string&) { return "=SUM(1), \"x\""; }, [](const std::string& id) { return "-" + id; });
    expect(csv.find("2026-01-31,\"'=SUM(1), \"\"x\"\"\",a,small,1,3,1,4,7,0.000000,,\r\n") != std::string::npos,
           "CSV text cannot run as a formula: " + csv);
}

}  // namespace

void check_roles(const fs::path& root) {
    const auto everyone = {Role::User, Role::Viewer, Role::Operator, Role::Admin};
    for (const Role role : everyone) {
        expect(parse_role(role_name(role)) == role, "role names");
        expect(role_allows(role, "GET", "/v1/models") && role_allows(role, "GET", "/api/v1/me"), "for everyone");
        expect(!role_allows(Role::Rejected, "GET", "/api/v1/me"), "nothing without a role");
    }
    expect(!parse_role("rejected") && !parse_role("") && !parse_role("Admin"), "wrong role names");

    const auto only = [&](const std::string& method, const std::string& path, std::vector<Role> allowed) {
        for (const Role role : everyone) {
            const bool expected = std::find(allowed.begin(), allowed.end(), role) != allowed.end();
            expect(role_allows(role, method, path) == expected, method + " " + path + " as " + role_name(role));
        }
    };
    only("POST", "/v1/chat/completions", {Role::User, Role::Operator, Role::Admin});
    only("GET", "/api/v1/images/a.png", {Role::User, Role::Operator, Role::Admin});
    for (const char* path : {"/api/v1/audit", "/api/v1/metrics", "/api/v1/server/metrics", "/api/v1/servers", "/api/v1/routes"}) {
        only("GET", path, {Role::Viewer, Role::Operator, Role::Admin});
    }
    for (const char* path : {"/api/v1/models/load", "/api/v1/models/unload", "/api/v1/routes", "/api/v1/servers/box/check"}) {
        only("POST", path, {Role::Operator, Role::Admin});
    }
    only("DELETE", "/api/v1/routes/fast", {Role::Operator, Role::Admin});
    only("DELETE", "/api/v1/models/m", {Role::Operator, Role::Admin});
    only("GET", "/api/v1/config", {Role::Operator, Role::Admin});
    // These could be used to get more rights, to send chats elsewhere, or to lose data
    for (const char* path : {"/api/v1/keys", "/api/v1/keys/key_1", "/api/v1/config", "/api/v1/auth/key", "/api/v1/servers",
                             "/api/v1/servers/check", "/api/v1/backup", "/api/v1/backup/restore",
                             "/api/v1/server/restart", "/api/v1/contexts/ingest", "/api/v1/new"}) {
        only("POST", path, {Role::Admin});
    }
    for (const char* path : {"/api/v1/keys", "/api/v1/contexts", "/api/v1/new", "/api/v1/audit/", "/ws/stream"}) {
        only("GET", path, {Role::Admin});
    }
    for (const char* path : {"/api/v1/keys/key_1", "/api/v1/servers/box", "/api/v1/contexts/c"}) {
        only("DELETE", path, {Role::Admin});
    }
    only("PUT", "/api/v1/routes", {Role::Admin});

    const auto path = root / "roles.json";
    std::string error;
    ApiKeyLimits limits;
    std::string id;
    {
        ApiKeyStore store(path);
        store.create("Ana", limits, error);
        expect(read(path).find("\"version\": 1") != std::string::npos, "earlier programs can read plain keys");
        limits.role = Role::Viewer;
        id = store.create("Vic", limits, error).first.id;
        expect(read(path).find("\"version\": 2") != std::string::npos, "earlier programs must not read roles");
    }
    ApiKeyStore again(path);
    expect(!again.damaged() && again.get(id)->limits.role == Role::Viewer, "roles are kept");
    std::string text = read(path);
    text.replace(text.find("\"viewer\""), 8, "\"owner\"");
    std::ofstream(path, std::ios::binary) << text;
    expect(ApiKeyStore(path).damaged(), "unknown roles are not guessed");
}

void check_teams(const fs::path& root) {
    const auto path = root / "teams.json";
    std::string error;
    ApiKeyLimits limits;
    std::string team;
    std::string key;
    {
        ApiKeyStore store(path);
        limits.team = "team_none";
        expect(store.create("Ana", limits, error).second.empty() && !error.empty(), "a key needs a team that exists");
        ApiKeyLimits shared;
        shared.allowed_models = {"small", "route"};
        shared.tokens_per_month = 100;
        const auto made = store.create_team("Support", true, shared, error);
        expect(made && error.empty() && made->id.rfind("team_", 0) == 0, "a team is created");
        team = made->id;
        expect(!store.create_team("support", true, {}, error) && !store.create_team("", true, {}, error) &&
                   !store.create_team("a\nb", true, {}, error), "names of teams are checked");
        limits.team = team;
        key = store.create("Ana", limits, error).first.id;
        expect(!store.remove_team(team, error) && store.team(team), "a team with keys cannot be deleted");
        expect(read(path).find("\"version\": 3") != std::string::npos, "earlier programs must not read teams");
        expect(!store.update(key, "Ana", true, [] { ApiKeyLimits l; l.team = "team_x"; return l; }(), error),
               "a key cannot move to an unknown team");
    }
    {
        ApiKeyStore store(path);
        expect(!store.damaged() && store.get(key)->limits.team == team &&
                   store.team(team)->limits.tokens_per_month == 100 && store.teams().size() == 1, "teams are kept");
        expect(store.update_team(team, "Help desk", false, {}, error) && !store.team(team)->enabled &&
                   store.team_name_of(team) == "Help desk", "a team is changed");
        expect(!store.update_team("team_x", "X", true, {}, error), "unknown teams are not changed");
        expect(store.remove(key, error) && store.remove_team(team, error) && !store.team(team) &&
                   store.teams().empty() && !store.remove_team(team, error), "a team is deleted once");
        expect(store.team_name_of(team) == "Help desk (deleted)", "its past usage keeps the name");
        expect(read(path).find("\"version\": 1") != std::string::npos &&
                   ApiKeyStore(path).team_name_of(team) == "Help desk (deleted)", "without teams, earlier programs can read keys again");
    }
    for (const std::string wrong : {"\"tokens_per_month\": -5", "\"cost_per_month\": -5", "\"tokens_per_day\": 1.5"}) {
        const std::string field = wrong.substr(0, wrong.find(':'));
        ApiKeyStore(root / "wrong.json").create_team("T", true, {}, error);
        std::string text = read(root / "wrong.json");
        const auto place = text.find(field);
        text.replace(place, text.find_first_of(",\n", place) - place, wrong);
        std::ofstream(root / "wrong.json", std::ios::binary) << text;
        expect(place != std::string::npos && ApiKeyStore(root / "wrong.json").damaged(), "a wrong limit is not no limit: " + wrong);
        fs::remove(root / "wrong.json");
    }
    {
        std::ofstream(path, std::ios::binary | std::ios::trunc) << "{\"version\": 3, \"keys\": []}";
        ApiKeyStore store(path);
        expect(store.damaged() && !store.create_team("New", true, {}, error), "a file without its teams is not used");
    }

    Caller member;
    member.role = Role::User;
    member.limits.team = "team_1";
    expect(!member.may_use("small") && !member.may_use_cloud() && !member.team_problem().empty(),
           "without its team a key may use nothing");
    Team shared;
    shared.id = "team_2";
    shared.name = "T";
    member.team = shared;
    expect(!member.may_use("small"), "another team does not count");
    member.team->id = "team_1";
    expect(member.may_use("small") && !member.may_use_cloud(), "a team without limits");
    member.team->limits.allow_cloud = true;
    expect(!member.may_use_cloud(), "the key needs permission for the cloud");
    member.limits.allow_cloud = true;
    expect(member.may_use_cloud(), "both allow the cloud");
    member.team->limits.allow_cloud = false;
    expect(!member.may_use_cloud(), "the team needs permission for the cloud");
    member.team->limits.allowed_models = {"small", "route"};
    member.limits.allowed_models = {"large", "small"};
    expect(member.may_use("small") && !member.may_use("large") && !member.may_use("route"), "both lists count");
    expect(member.may_use("large", "route") && !member.may_use("tiny", "route"), "a route counts for each list");
    member.team->enabled = false;
    expect(!member.may_use("small") && !member.may_use("large", "route"), "a paused team");
    member.role = Role::Admin;
    expect(member.may_use("tiny") && member.may_use_cloud() && member.team_problem().empty(), "admins have no limits");

    std::time_t now = at(2026, 3, 10, 12);
    const auto file = root / "team_usage.json";
    shared.id = "team_1";
    shared.limits = {};
    shared.limits.tokens_per_day = 100;
    shared.limits.tokens_per_month = 150;
    {
        UsageStore usage(file, [&] { return now; });
        usage.record("a", "small", tokens(40, 10), "team_1");
        usage.record("b", "small", tokens(40, 9), "team_1");
        usage.record("a", "small", tokens(500, 0));
        expect(!usage.admit(caller("a", {}, shared)), "the team has one token left");
        usage.record("deleted", "small", tokens(1, 0), "team_1");
        const auto refusal = usage.admit(caller("new", {}, shared));
        expect(refusal && refusal->message.find("team") != std::string::npos && refusal->retry_after == 12 * 3600,
               "all keys share the tokens, also new ones and after one is deleted");
        expect(!usage.admit(caller("new", {})), "others are not affected");
        expect(usage.team_today("team_1").tokens() == 100 && usage.today("a").tokens() == 550 &&
                   usage.team_today("").tokens() == 0, "usage per team and per key");
        now += 86400;
        usage.record("a", "small", tokens(50, 0), "team_1");
        expect(usage.admit(caller("b", {}, shared)).has_value(), "tokens per month");
    }
    expect(read(file).find("\"version\":2") != std::string::npos, "earlier programs must not write usage without its teams");
    {
        UsageStore usage(file, [&] { return now; });
        expect(usage.team_this_month("team_1").tokens() == 150 && usage.team_today("team_1").tokens() == 50 &&
                   usage.rows("2026-03-01", "2026-03-31", {}, "team_1").size() == 4 &&
                   usage.rows("2026-03-10", "2026-03-10", "a", "team_1").size() == 1, "usage of a team is saved");

        shared.limits = {};
        shared.limits.requests_per_minute = 2;
        ApiKeyLimits one;
        one.requests_per_minute = 2;
        expect(!usage.admit(caller("b", {}, shared)) && !usage.admit(caller("c", one, shared)), "two requests of the team");
        expect(usage.admit(caller("c", one, shared)).has_value() && usage.admit(caller("c", one, shared)).has_value(),
               "a third one of any key does not fit");
        expect(!usage.admit(caller("c", one, shared), false), "a running request does not count again");
        expect(!usage.admit(caller("c", one)) && usage.admit(caller("c", one)).has_value(),
               "a request that the team refused does not count for the key");

        const UsageStore::Payer a{"a", 0.0, "team_1", 10.0};
        const UsageStore::Payer b{"b", 5.0, "team_1", 10.0};
        const auto first = usage.reserve(a, "cloud", 0.0, 7.0, error);
        expect(first && !usage.reserve(b, "cloud", 0.0, 4.0, error) && error.find("team") != std::string::npos,
               "keys that chat at the same time share the budget");
        using Budget = UsageStore::Budget;
        expect(usage.budget_refused(Budget::Team, a.team, 10.0) && !usage.budget_refused(Budget::Key, a.team, 10.0) &&
               !usage.budget_refused(Budget::Server, "cloud", 10.0), "whose budget was too small");
        expect(!usage.budget_refused(Budget::Team, a.team, 20.0), "a new budget starts without refusals");
        expect(usage.reserve(b, "cloud", 0.0, 3.0, error) && !usage.reserve(b, "cloud", 0.0, 6.0, error),
               "the budget of the key counts too");
    }
    {
        std::atomic<int> accepted{0};
        UsageStore usage(root / "team_threads.json", [&] { return now; });
        shared.limits.requests_per_minute = 50;
        std::vector<std::shared_ptr<void>> kept[8];
        std::vector<std::thread> threads;
        for (int t = 0; t < 8; ++t) {
            threads.emplace_back([&, t] {
                const std::string id = "key" + std::to_string(t);
                std::string ignored;
                for (int n = 0; n < 50; ++n) {
                    if (!usage.admit(caller(id, {}, shared))) ++accepted;
                    if (auto part = usage.reserve({id, 0.0, "team_1", 20.0}, "cloud", 0.0, 1.0, ignored)) kept[t].push_back(part);
                }
            });
        }
        for (auto& thread : threads) thread.join();
        size_t reserved = 0;
        for (const auto& part : kept) reserved += part.size();
        expect(accepted == 50 && reserved == 20, "limits of a team hold for many requests at once");
    }
}

void check_key_access(const fs::path& root) {
    const auto path = root / "config" / "access.json";
    std::time_t now = 1'800'000'000;
    const auto clock = [&now] { return now; };
    const auto version = [&] { const auto text = read(path); return text.substr(text.find("\"version\":") + 10, 2); };
    using State = FoundKey::State;
    std::string error;

    ApiKeyStore store(path, clock);
    const auto [plain, plain_secret] = store.create("Plain", {}, error);
    expect(version() == " 1" && plain.created_at == now && !plain.expired(now + 1'000'000'000), "a key without an end");

    // Expiry
    for (const int64_t wrong : {int64_t{1}, static_cast<int64_t>(now), int64_t{-1}, ApiKeyStore::kLatestExpiry + 1}) {
        expect(store.create("Wrong", {}, error, {wrong, {}, 0}).second.empty() && !error.empty(), "a wrong end is refused");
    }
    const auto [key, secret] = store.create("Bot", {}, error, {now + 100, {}, 0});
    expect(!secret.empty() && version() == " 4", "earlier programs must not ignore the end");
    now += 99;
    expect(store.find(secret).has_value(), "it works until the end");
    now += 1;
    expect(!store.find(secret) && store.look_up(secret).state == State::Expired && store.look_up(secret).key.id == key.id,
           "it has expired");
    expect(ApiKeyStore(path, clock).look_up(secret).state == State::Expired, "also after a restart");
    expect(store.update(key.id, "Robot", true, {}, error) && store.get(key.id)->access.expires_at == now &&
               store.look_up(secret).state == State::Expired, "a new name does not revive it");
    expect(store.update(key.id, "Robot", true, {}, error, ApiKeyAccess{now, {}, 0}) &&
               !store.update(key.id, "Robot", true, {}, error, ApiKeyAccess{now - 1, {}, 0}), "another end must be in the future");
    expect(store.update(key.id, "Robot", false, {}, error) && store.look_up(secret).state == State::Unknown,
           "a key that is off tells nothing");
    expect(store.update(key.id, "Robot", true, {}, error), "on again");

    // Renewal of an expired key
    expect(store.renew(key.id, 1000, std::nullopt, error).second.empty() && error.find("expired") != std::string::npos,
           "an expired key needs a new end");
    const auto [renewed, second] = store.renew(key.id, 1000, now + 5000, error);
    expect(!second.empty() && second != secret && renewed.id == key.id && renewed.name == "Robot" && renewed.renewed_at == now &&
               renewed.hint == second.substr(second.size() - 4) && renewed.old_hint == secret.substr(secret.size() - 4),
           "a renewed key");
    expect(store.find(second) && store.look_up(secret).state == State::Replaced, "the expired secret stays unusable");

    // Renewal with a time for both
    const auto third = store.renew(key.id, 1000, std::nullopt, error).second;
    expect(store.find(third) && store.find(second) && store.get(key.id)->old_works(now) &&
               store.get(key.id)->access.expires_at == now + 5000, "both work, and the end stays");
    expect(read(path).find(second.substr(8)) == std::string::npos && read(path).find(third.substr(8)) == std::string::npos,
           "secrets are not stored");
    now += 999;
    expect(ApiKeyStore(path, clock).find(second).has_value(), "the old one works for the chosen time, also after a restart");
    now += 1;
    expect(store.find(third) && store.look_up(second).state == State::Replaced, "then it ends");
    const auto fourth = store.renew(key.id, 0, std::nullopt, error).second;
    expect(store.find(fourth) && !store.find(third), "without more time it ends at once");
    const auto fifth = store.renew(key.id, 1000, std::nullopt, error).second;
    const auto sixth = store.renew(key.id, 1000, std::nullopt, error).second;
    expect(store.find(sixth) && store.find(fifth) && store.look_up(fourth).state == State::Unknown, "only one old secret");
    ApiKeyAccess access = store.get(key.id)->access;
    access.old_until += 9999;
    expect(store.update(key.id, "Robot", true, {}, error, access) && store.get(key.id)->access.old_until == now + 1000,
           "the old secret cannot get more time");
    access.old_until = 0;
    expect(store.update(key.id, "Robot", true, {}, error, access) && !store.find(fifth) && store.find(sixth), "but less");
    expect(store.renew(key.id, -1, std::nullopt, error).second.empty() &&
               store.renew(key.id, ApiKeyStore::kMaxOldSeconds + 1, std::nullopt, error).second.empty() &&
               store.renew("key_none", 0, std::nullopt, error).second.empty() && store.find(sixth), "wrong renewals change nothing");

    // The old secret does not outlive its own end
    expect(store.update(key.id, "Robot", true, {}, error, ApiKeyAccess{now + 10, {}, 0}), "a near end");
    const auto last = store.renew(key.id, 1000, 0, error).second;
    expect(store.find(sixth) && store.get(key.id)->access.expires_at == 0, "no end any more");
    now += 10;
    expect(store.find(last) && !store.find(sixth), "the old secret ends when it would have expired");

    // More time for an expired key does not revive its old secret
    const auto newest = store.renew(key.id, 1000, now + 10, error).second;
    expect(store.find(last) && store.get(key.id)->end_chosen_at == now, "both work again");
    now += 10;
    expect(!store.find(last) && !store.find(newest) &&
               store.update(key.id, "Robot", true, {}, error, ApiKeyAccess{now + 500, {}, store.get(key.id)->access.old_until}) &&
               store.find(newest) && !store.find(last), "only the present one gets more time");
    const auto chosen = now;
    now += 5;
    const auto after = store.renew(key.id, 0, std::nullopt, error).second;
    expect(ApiKeyStore(path, clock).get(key.id)->end_chosen_at == chosen, "the same end was not chosen again");
    now -= 100;
    expect(store.find(after) && !store.find(newest), "a clock that is set back does not revive the old secret");
    now += 100;
    expect(store.update(key.id, "Robot", true, {}, error, ApiKeyAccess{}) && version() == " 1", "without limits, earlier programs can read it");

    // Networks
    expect(store.update(plain.id, "Plain", true, {}, error, ApiKeyAccess{0, {"10.1.2.3/8", " 10.0.0.0/8", "::1"}, 0}) && version() == " 4" &&
               store.get(plain.id)->access.networks == std::vector<std::string>{"10.0.0.0/8", "::1"}, "networks in their usual form");
    expect(store.update(plain.id, "Plain", true, {}, error) && store.get(plain.id)->access.networks.size() == 2, "other changes keep them");
    for (const char* wrong : {"", "example.com", "10.0.0.0/40"}) {
        expect(!store.update(plain.id, "Plain", true, {}, error, ApiKeyAccess{0, {"::1", wrong}, 0}), "a wrong network is refused");
    }
    expect(!store.update(plain.id, "Plain", true, {}, error, ApiKeyAccess{0, std::vector<std::string>(101, "::1"), 0}), "too many");
    expect(store.renew(plain.id, 60, std::nullopt, error).first.access.networks.size() == 2, "a renewal keeps the networks");
    expect(ApiKeyStore(path, clock).get(plain.id)->access.networks.size() == 2, "they are saved");
    expect(store.remove(plain.id, error) && !store.find(plain_secret) && store.look_up(plain_secret).state == State::Unknown,
           "deleting ends the old secret as well");

    // A file that cannot be understood must not lift a limit
    expect(store.create("Tied", {}, error, {now + 100, {"10.0.0.0/8"}, 0}).second.size() > 0, "a key with both");
    const std::string good = read(path);
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"\"10.0.0.0/8\"", "\"everywhere\""}, {"\"10.0.0.0/8\"", ""}, {"\"expires_at\": ", "\"expires_at\": -"},
             {"\"version\": 4", "\"version\": 6"}}) {
        std::string text = good;
        const size_t place = text.find(from);
        expect(place != std::string::npos, "the file has " + from);
        if (place != std::string::npos) text.replace(place, from.size(), to);
        std::ofstream(root / "wrong_access.json", std::ios::trunc) << text;
        expect(ApiKeyStore(root / "wrong_access.json", clock).damaged(), "not guessed: " + to);
    }
}

void check_personal_keys(const fs::path& root) {
    const auto path = root / "config" / "personal.json";
    std::string error;
    ApiKeyStore store(path);
    const auto [key, secret] = store.create("Laptop", {}, error, {}, "person_1");
    expect(store.find(secret)->owner == "person_1" && read(path).find("\"version\": 5") != std::string::npos, "a key of a person");
    expect(!store.create("Laptop", {}, error, {}, "person_2").second.empty() && !store.create("Laptop", {}, error).second.empty() &&
               store.create("laptop", {}, error, {}, "person_1").second.empty(), "names are unique for each owner");
    for (int i = 1; i < 10; ++i) expect(!store.create("K" + std::to_string(i), {}, error, {}, "person_1").second.empty(), "ten keys");
    expect(store.create("K10", {}, error, {}, "person_1").second.empty() && !store.create("K10", {}, error, {}, "person_2").second.empty(),
           "not more than ten for one person");
    const auto renewed = store.renew(key.id, 0, std::nullopt, error);
    expect(renewed.first.owner == "person_1" && ApiKeyStore(path).find(renewed.second)->owner == "person_1", "it stays theirs");
    expect(store.remove(key.id, error) && store.name_of(key.id) == key.id && read(path).find(key.id) == std::string::npos, "nothing is kept");
    std::string text = read(path);
    const size_t place = text.find("\"person_1\"");
    text.replace(place, 10, "\"\"");
    std::ofstream(root / "no_owner.json", std::ios::trunc) << text;
    expect(ApiKeyStore(root / "no_owner.json").damaged(), "a key without its owner would have no limits");

    UsageStore usage(root / "marks.json");
    usage.mark_used("key_a");
    expect(usage.last_used("key_a") > 0, "marked");
    usage.forget("key_a");
    expect(usage.last_used("key_a") == 0, "forgotten");

    for (const char* method : {"GET", "POST"}) {
        expect(role_allows(Role::User, method, "/api/v1/me/keys") && !role_allows(Role::Viewer, method, "/api/v1/me/keys"), "who has them");
    }
    expect(role_allows(Role::User, "DELETE", "/api/v1/me/keys/x") && !role_allows(Role::User, "DELETE", "/api/v1/keys/x"), "only own ones");
}

int main() {
    const auto root = fs::temp_directory_path() / ("snapllm-access-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    check_keys(root);
    check_key_access(root);
    check_personal_keys(root);
    check_usage(root);
    check_roles(root);
    check_teams(root);
    std::error_code error;
    fs::remove_all(root, error);
    if (failures != 0) {
        std::cerr << failures << " access control test(s) failed\n";
        return 1;
    }
    std::cout << "All access control tests passed\n";
    return 0;
}
