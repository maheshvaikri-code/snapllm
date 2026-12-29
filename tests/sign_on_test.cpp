#include "snapllm/sign_on_rules.h"

#include "nlohmann/json.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace snapllm;
using namespace snapllm::sign_on;
using json = nlohmann::json;

namespace {

constexpr int64_t kNow = 1'800'000'000;

Settings valid() {
    Settings settings;
    settings.enabled = true;
    settings.name = "Company";
    settings.issuer = "https://login.example.com/realm";
    settings.client_id = "snapllm";
    settings.client_secret = "very-secret";
    settings.public_url = "https://snapllm.example.com";
    settings.allowed = {"example.com"};
    return settings;
}

std::string token(const json& claims) {
    return "e30." + to_base64url(claims.dump()) + ".signature";
}

json claims() {
    return {{"iss", "https://login.example.com/realm"}, {"aud", "snapllm"}, {"exp", kNow + 60}, {"nonce", "n"},
            {"sub", "42"}, {"name", "Ana\nSilva"}, {"email", "Ana@Example.com"}, {"email_verified", true},
            {"groups", {"staff", 5, "admins"}}};
}

std::optional<Identity> identify(const json& content, const std::string& userinfo = {}) {
    std::string error;
    const auto identity = read_identity(token(content), userinfo, valid(), "n", kNow, error);
    assert(identity.has_value() == error.empty());
    return identity;
}

void check_settings() {
    Settings settings = valid();
    settings.public_url = "HTTPS://x";
    assert(!check(settings).empty());
    settings.public_url = "https://SnapLLM.Example.com:443/";
    assert(check(settings).empty() && settings.public_url == "https://snapllm.example.com");
    settings.public_url = "http://127.0.0.1:6930";
    assert(check(settings).empty() && settings.public_url == "http://127.0.0.1:6930" && !settings.https());
    settings.public_url = "http://[::1]:80";
    assert(check(settings).empty() && settings.public_url == "http://[::1]");

    const auto refused = [](auto change) {
        Settings changed = valid();
        change(changed);
        return !check(changed).empty();
    };
    assert(refused([](Settings& s) { s.public_url = "http://192.168.1.5:6930"; }));
    assert(refused([](Settings& s) { s.public_url = "https://example.com/snapllm"; }));
    assert(refused([](Settings& s) { s.issuer = "http://login.example.com"; }));
    assert(refused([](Settings& s) { s.issuer = "https://user@login.example.com"; }));
    assert(refused([](Settings& s) { s.client_id = ""; }));
    assert(refused([](Settings& s) { s.client_secret = "a b"; }));
    assert(refused([](Settings& s) { s.scopes = "email"; }));
    assert(refused([](Settings& s) { s.session_hours = 0; }));
    assert(refused([](Settings& s) { s.personal_key_days = 366; }) && refused([](Settings& s) { s.personal_key_days = -1; }));
    const auto same = [](auto change) {
        Settings changed = valid();
        change(changed);
        return same_rules(valid(), changed);
    };
    assert(same([](Settings& s) { s.name = "x"; s.limits.tokens_per_day = 5; s.session_hours = 1; s.client_secret = "y"; s.enabled = false; }));
    assert(!same([](Settings& s) { s.allowed.push_back("example.org"); }) && !same([](Settings& s) { s.issuer += "2"; }) &&
           !same([](Settings& s) { s.rules = {{"staff", Role::User}}; }) && !same([](Settings& s) { s.limits.team = "t"; }) &&
           !same([](Settings& s) { s.limits.role = Role::Viewer; }) && !same([](Settings& s) { s.groups_claim = "g"; }));
    assert(refused([](Settings& s) { s.allowed.clear(); }));
    assert(refused([](Settings& s) { s.allowed = {"example"}; }));
    assert(refused([](Settings& s) { s.allowed = {"@example.com"}; }));
    assert(refused([](Settings& s) { s.limits.role = Role::Admin; }));
    assert(refused([](Settings& s) { s.issuer = "https://accounts.google.com"; s.allowed = {"*"}; }));
    assert(!refused([](Settings& s) { s.allowed = {"*"}; }));
    assert(!refused([](Settings& s) { s.allowed.clear(); s.rules = {{"staff", Role::User}}; }));
}

void check_tokens() {
    const auto ana = identify(claims());
    assert(ana && ana->subject == "42" && ana->name == "AnaSilva" && ana->email == "ana@example.com" &&
           ana->email_verified && ana->groups == std::vector<std::string>({"staff", "admins"}));

    const auto with = [](const char* field, const json& value) {
        json changed = claims();
        changed[field] = value;
        return identify(changed);
    };
    assert(!with("iss", "https://login.example.com/other"));
    assert(!with("iss", nullptr));
    assert(!with("aud", "another"));
    assert(!with("aud", json::array({"another"})));
    assert(with("aud", json::array({"snapllm"})));
    assert(!with("aud", json::array({"snapllm", "another"})));   // Needs azp
    assert(!with("azp", "another"));
    assert(with("azp", "snapllm"));
    assert(!with("exp", kNow - 200));
    assert(with("exp", kNow - 60));                              // Clocks differ a little
    assert(!with("exp", "tomorrow"));
    assert(!with("nonce", "m"));
    assert(!with("sub", ""));
    assert(!with("sub", 42));
    assert(!with("email_verified", false)->email_verified);
    assert(with("email_verified", "true")->email_verified);      // Some providers send text
    assert(with("groups", "one")->groups == std::vector<std::string>({"one"}));
    assert(with("groups", {{"a", 1}})->groups.empty());

    std::string error;
    for (const char* bad : {"", "a.b", "a.b.c.d", "e30.!!.x", "e30.e30.x", "e30.W10.x"}) {
        assert(!read_identity(bad, "", valid(), "n", kNow, error) && !error.empty());
    }
    assert(!read_identity(token(claims()), "", valid(), "", kNow, error));

    // Details from the userinfo endpoint only fill gaps
    json few = claims();
    few.erase("email");
    few.erase("email_verified");
    few.erase("groups");
    assert(identify(few)->email.empty());
    const auto more = identify(few, json{{"sub", "42"}, {"email", "a@example.com"}, {"email_verified", true},
                                         {"groups", {"x"}}, {"iss", "ignored"}}.dump());
    assert(more && more->email == "a@example.com" && more->email_verified && more->groups.size() == 1);
    assert(!identify(few, json{{"sub", "43"}, {"email", "boss@example.com"}}.dump()));
    assert(!identify(few, "[]"));
    // An address is not verified because another one is
    json unverified = claims();
    unverified.erase("email_verified");
    const auto mixed = identify(unverified, json{{"sub", "42"}, {"email", "z@example.com"}, {"email_verified", true}}.dump());
    assert(mixed && mixed->email == "ana@example.com" && !mixed->email_verified);
}

void check_roles() {
    Settings settings = valid();
    Identity ana{"42", "Ana", "ana@example.com", true, "", {"staff"}};
    assert(role_for(settings, ana) == Role::User);
    ana.email_verified = false;
    assert(!role_for(settings, ana));
    ana.email_verified = true;
    for (const char* other : {"ana@evil-example.com", "ana@example.com.evil.org", "ana@sub.example.com", "",
                              "ana@example.com@evil.org"}) {
        Identity stranger = ana;
        stranger.email = other;
        assert(!role_for(settings, stranger));
    }

    settings.rules = {{"staff", Role::Viewer}, {"leads", Role::Operator}, {"Ana@Example.com", Role::Admin}};
    assert(role_for(settings, ana) == Role::Admin);
    ana.email_verified = false;
    assert(role_for(settings, ana) == Role::Viewer);
    ana.groups = {"leads", "staff"};
    assert(role_for(settings, ana) == Role::Operator);
    ana.groups = {"Leads"};
    assert(!role_for(settings, ana));

    settings.rules.clear();
    settings.allowed = {"ben@example.com"};
    assert(!role_for(settings, {"1", "", "ana@example.com", true, "", {}}));
    assert(role_for(settings, {"2", "", "ben@example.com", true, "", {}}));
    settings.allowed = {"*"};
    assert(role_for(settings, {"3", "", "", false, "", {}}));

    // A private Google account can have a company address
    settings.issuer = "https://accounts.google.com";
    settings.allowed = {"example.com"};
    assert(!role_for(settings, {"4", "", "ana@example.com", true, "", {}}));
    assert(role_for(settings, {"4", "", "ana@example.com", true, "example.com", {}}));
    settings.allowed = {"ana@gmail.com"};
    assert(role_for(settings, {"5", "", "ana@gmail.com", true, "", {}}));

    assert(person_id("a", "b") == person_id("a", "b") && person_id("a", "b") != person_id("a", "c"));
}

void check_text() {
    // The example of RFC 7636, appendix B
    assert(to_base64url(sha256("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk")) ==
           "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    assert(url_encode("a b+/~\xc3\xbc") == "a%20b%2B%2F~%C3%BC");
    assert(cookie("a=1; session=x=y; b=2", "session") == "x=y");
    assert(cookie("a=1;session=2", "session") == "2");
    assert(cookie("my_session=1", "session").empty() && cookie("", "a").empty() && cookie("a", "a").empty());
    assert(cookie(";;; a=", "a").empty());
}

void check_file(const std::filesystem::path& folder) {
    encryption::SecretBox secrets(folder);
    Content content;
    content.settings = valid();
    content.settings.rules = {{"admins", Role::Admin}};
    content.settings.limits.tokens_per_day = 5;
    content.settings.limits.allow_cloud = true;
    content.people = {{"person_1", "Ana", "ana@example.com", Role::Admin, 7, true}};
    std::string error;
    const auto text = write(content, secrets, error);
    assert(text && text->find("very-secret") == std::string::npos);
    assert(json::parse(*text)["version"] == 1);  // Earlier programs can read it

    Content teams = content;
    teams.settings.limits.team = "team_all";
    teams.settings.rules = {{"admins", Role::Admin}, {"staff", Role::User, "team_staff"}, {"late", Role::User, "team_late"}};
    teams.people[0].team = "team_staff";
    const auto with_teams = write(teams, secrets, error);
    assert(with_teams && json::parse(*with_teams)["version"] == 2);  // They would ignore its limits
    const Content read_teams = read(*with_teams, secrets);
    assert(read_teams.settings.limits.team == "team_all" && read_teams.settings.rules[1].team == "team_staff" &&
           read_teams.settings.rules[0].team.empty() && read_teams.people[0].team == "team_staff");
    assert(team_for(teams.settings, {"1", "", "", false, "", {"late", "staff"}}) == "team_staff");
    assert(team_for(teams.settings, {"1", "", "", false, "", {"admins", "late"}}) == "team_late");
    assert(team_for(teams.settings, {"1", "", "staff", false, "", {}}) == "team_all");
    const Content again = read(*text, secrets);
    assert(again.settings.client_secret == "very-secret" && again.settings.rules.size() == 1 &&
           again.settings.rules[0].role == Role::Admin && again.settings.limits.tokens_per_day == 5 &&
           again.settings.limits.allow_cloud && again.people.size() == 1 && again.people[0].blocked);
    assert(read(write_plain(content), secrets).settings.client_secret == "very-secret");

    // Earlier programs would let in people whose account is deactivated
    Content accounts = content;
    accounts.scim_token = "hash";
    scim::User account;
    account.id = "account_1";
    account.user_name = "ana@example.com";
    account.active = false;
    accounts.accounts = {account};
    accounts.people[0].provider_ids = {"sub", "oid"};
    accounts.people[0].account = "account_1";
    accounts.people[0].deactivated = true;
    const auto with_accounts = write(accounts, secrets, error);
    assert(with_accounts && json::parse(*with_accounts)["version"] == 3);
    const Content read_accounts = read(*with_accounts, secrets);
    assert(read_accounts.scim_token == "hash" && read_accounts.accounts.size() == 1 && !read_accounts.accounts[0].active &&
           read_accounts.people[0].deactivated && read_accounts.people[0].account == "account_1" && read_accounts.people[0].provider_ids.size() == 2);

    // With another provider in the file, the secret must not be sent there
    json changed = json::parse(*text);
    changed["settings"]["issuer"] = "https://evil.example.org";
    const Content moved = read(changed.dump(), secrets);
    assert(moved.settings.client_secret.empty() && moved.settings.has_secret());

    changed = json::parse(*text);
    changed["settings"]["role"] = "owner";
    for (const std::string& bad : {std::string("{"), std::string("{}"), changed.dump()}) {
        bool refused = false;
        try {
            read(bad, secrets);
        } catch (const std::runtime_error&) {
            refused = true;
        }
        assert(refused);
    }
}

}  // namespace

int main() {
    const auto folder = std::filesystem::temp_directory_path() /
        ("snapllm_sign_on_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder);
    check_settings();
    check_tokens();
    check_roles();
    check_text();
    check_file(folder);
    std::filesystem::remove_all(folder);
    std::cout << "sign_on_test passed\n";
}
