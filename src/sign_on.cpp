#include "http_library.h"  // First: it sets up the Windows socket headers

#include "snapllm/sign_on.h"
#include "snapllm/json_input.h"
#include "snapllm/log_line.h"

#include "snapllm/remote_address.h"
#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"
#include "trusted_certificates.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>

namespace snapllm::sign_on {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxReplyBytes = 1024 * 1024;
constexpr int kSecondsForSignIn = 600;
constexpr int kMaxAtOnce = 8;               // Each one keeps a worker of the server waiting
constexpr size_t kMaxSessions = 20000;
constexpr size_t kMaxSessionsPerPerson = 20;
constexpr auto kProviderAge = std::chrono::hours(1);
constexpr const char* kStateContext = "sign-on-state";

int64_t unix_time() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

struct Reply {
    int status = 0;
    std::string body;
    std::string problem;                    ///< Why there was no answer
};

/// Asks the login provider. Only over https, except on this computer.
Reply ask(const std::string& address, const httplib::Headers& headers, const std::string& form = {}) {
    Reply reply;
    const size_t question = std::min(address.find('?'), address.size());
    const auto url = parse_server_url(address.substr(0, question), reply.problem);
    if (!url) {
        reply.problem = "The provider gave an address that is not valid";
        return reply;
    }
    if (!url->https && !security::is_loopback_host(url->host)) {
        reply.problem = "The provider must use https://";
        return reply;
    }
#ifndef SNAPLLM_HAS_HTTPS
    if (url->https) {
        reply.problem = "This build of SnapLLM cannot use https:// addresses";
        return reply;
    }
#endif
    const auto ip = resolve_allowed(*url, true, reply.problem);
    if (!ip) return reply;

    httplib::Client client(url->origin());
    trust_like_this_computer(client);
    client.set_direct_hostname_addr_map({{url->host, *ip}});
    client.set_follow_location(false);
    client.set_connection_timeout(5);
    client.set_read_timeout(10);
    client.set_write_timeout(10);

    httplib::Request request;
    request.method = form.empty() ? "GET" : "POST";
    // Unlike parse_server_url, keep the path exactly as it is
    const size_t path = address.find('/', address.find("://") + 3);
    request.path = path == std::string::npos ? "/" : address.substr(path);
    request.headers = headers;
    request.set_header("Accept", "application/json");
    request.set_header("User-Agent", "SnapLLM");
    if (!form.empty()) {
        request.body = form;
        request.set_header("Content-Type", "application/x-www-form-urlencoded");
    }
    request.response_handler = [&](const httplib::Response& response) {
        reply.status = response.status;
        return true;
    };
    request.content_receiver = [&](const char* data, size_t length, size_t, size_t) {
        if (reply.body.size() + length > kMaxReplyBytes) return false;
        reply.body.append(data, length);
        return true;
    };
    const auto result = client.send(request);
    if (!result) {
        reply.problem = "No connection to " + url->host + ": " + httplib::to_string(result.error());
        reply.status = 0;
    }
    return reply;
}

std::string text_of(const json& object, const char* field) {
    if (!object.is_object()) return {};
    const auto it = object.find(field);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// The provider's own reason, short and without anything that could confuse a terminal.
std::string reason_of(const Reply& reply) {
    if (reply.status == 0) return reply.problem;
    const json body = parse_json_input(reply.body);
    std::string text = text_of(body, "error") + " " + text_of(body, "error_description");
    for (char& c : text) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    }
    return "status " + std::to_string(reply.status) + " " + text.substr(0, 300);
}

/// Whether a browser can be sent there safely.
bool is_web_address(const std::string& address) {
    std::string ignored;
    const auto url = parse_server_url(address.substr(0, address.find('?')), ignored);
    return url && (url->https || security::is_loopback_host(url->host)) &&
           std::all_of(address.begin(), address.end(), [](char c) { return c > 0x20 && c < 0x7f && c != '#'; });
}

}  // namespace

SignOn::SignOn(std::filesystem::path path, encryption::SecretBox& secrets)
    : path_(std::move(path)), secrets_(secrets) {
    const std::string bytes = encryption::random_bytes(state_key_.bytes.size());
    std::copy(bytes.begin(), bytes.end(), state_key_.bytes.begin());
    bool damaged = false;
    std::ifstream input(path_, std::ios::binary);
    if (!input) {
        std::error_code problem;
        damaged = std::filesystem::exists(path_, problem);
    } else {
        const std::string text{std::istreambuf_iterator<char>(input), {}};
        input.close();
        try {
            content_ = read(text, secrets_);
        } catch (const std::exception&) {
            damaged = true;
        }
    }
    if (damaged) {
        problem_ = saved_file::problem(path_, kVersion);
        LogLine(std::cerr) << "[SnapLLM Server] " << path_.string()
                  << " could not be read. Single sign-on is off. " << problem_ << std::endl;
    }
}

Settings SignOn::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return content_.settings;
}

bool SignOn::enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return content_.settings.enabled;
}

bool SignOn::store(const Content& content, std::string& error) {
    if (!problem_.empty()) {
        error = problem_;
        return false;
    }
    const auto text = write(content, secrets_, error);
    if (!text) return false;
    if (security::write_private_file(path_, *text)) return true;
    error = "The settings could not be saved in " + path_.string();
    return false;
}

bool SignOn::save(Settings settings, const std::optional<std::string>& secret, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    const Settings& old = content_.settings;
    // The caller may have started from the old settings, with a secret for another client
    settings.client_secret.clear();
    settings.unreadable_secret.clear();
    if (secret) {
        settings.client_secret = *secret;
    } else if (old.issuer == settings.issuer && old.client_id == settings.client_id) {
        settings.client_secret = old.client_secret;
        settings.unreadable_secret = old.unreadable_secret;
    }
    error = check(settings);
    if (!error.empty()) return false;
    Content content = content_;
    content.settings = std::move(settings);
    // Nobody knows whether the new rules still let them in, so personal keys wait for the next sign-in
    if (!same_rules(content.settings, content_.settings)) {
        forget_sign_ins(content);
    }
    if (content.settings.issuer != content_.settings.issuer) {
        // Its accounts say nothing about the people of another provider
        content.scim_token.clear();
        content.accounts.clear();
        for (auto& person : content.people) {
            person.account.clear();
            person.deactivated = false;
        }
    }
    if (!store(content, error)) return false;
    content_ = std::move(content);
    ++revision_;
    provider_.reset();
    sessions_.clear();
    return true;
}

static constexpr const char* kTooMuch = "The accounts take too much space. Send only the people who use SnapLLM";

static size_t bytes_of(const std::vector<scim::User>& accounts) {
    size_t bytes = 0;
    for (const auto& account : accounts) bytes += scim::size_of(account);
    return bytes;
}

static scim::Identifiers identifiers(const Person& person) {
    return {person.provider_ids, person.provider_names};
}

std::string SignOn::start_scim(std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (content_.settings.issuer.empty()) {
        error = "Set up single sign-on first";
        return {};
    }
    const std::string token = scim::kTokenPrefix + security::generate_api_key();
    Content content = content_;
    content.scim_token = to_base64url(sha256(token));
    if (!store(content, error)) return {};
    content_ = std::move(content);
    return token;
}

bool SignOn::stop_scim(std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    Content content = content_;
    content.scim_token.clear();
    content.accounts.clear();
    for (auto& person : content.people) {
        person.account.clear();
        person.deactivated = false;  // They have to sign in again, since `confirmed` is not set
    }
    if (!store(content, error)) return false;
    content_ = std::move(content);
    return true;
}

bool SignOn::scim_enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return !content_.scim_token.empty();
}

bool SignOn::is_scim_token(const std::string& token) const {
    if (token.rfind(scim::kTokenPrefix, 0) != 0) return false;
    const std::string hash = to_base64url(sha256(token));
    std::lock_guard<std::mutex> lock(mutex_);
    return !content_.scim_token.empty() && security::constant_time_equal(hash, content_.scim_token);
}

std::vector<scim::User> SignOn::accounts() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return content_.accounts;
}

void SignOn::apply_account(Content content, AccountChange& result, bool removed) {
    std::vector<std::string> ended;
    for (auto& person : content.people) {
        const auto ids = identifiers(person);
        // Only this account has changed, so most people need no search through all of them
        if (person.account != result.account.id && (removed || !scim::find_account({result.account}, ids, {}))) continue;
        const bool lost = removed && person.account == result.account.id;
        if (lost) person.account.clear();
        // After a deletion the names can belong to somebody else already
        const auto* account = scim::find_account(content.accounts, lost ? scim::Identifiers{ids.permanent, {}} : ids, person.account);
        const bool was_stopped = person.deactivated;
        person.account = account ? account->id : std::string();
        person.deactivated = account && !account->active;
        const bool stops = person.deactivated || lost;
        if (stops) {
            // Only a sign-in gives access back, and not a later message
            person.confirmed = false;
            ended.push_back(person.id);
        }
        if (stops && !was_stopped) result.stopped.push_back(person.label());
        if (!stops && was_stopped) result.restored.push_back(person.label());
    }
    ++account_changes_;
    for (const auto& id : ended) {  // Also if it cannot be saved
        end_sessions(id);
        access_ended_[id] = account_changes_;
    }
    std::string error;
    if (store(content, error)) {
        content_ = std::move(content);
        return;
    }
    // Whoever loses access loses it now, and the provider tries again after an error
    for (auto& person : content_.people) {
        if (std::find(ended.begin(), ended.end(), person.id) != ended.end()) person.confirmed = false;
    }
    LogLine(std::cerr) << "[Sign-on] An account of the login provider could not be saved: " << error << std::endl;
    result = {};
    result.status = 500;
    result.error = "It could not be saved";
}

SignOn::AccountChange SignOn::add_account(scim::User account) {
    std::lock_guard<std::mutex> lock(mutex_);
    AccountChange result;
    for (const auto& other : content_.accounts) {
        if (!scim::same_name(other.user_name, account.user_name)) continue;
        result.status = 409;
        result.error = "There is already a user with this 'userName'";
        result.error_type = "uniqueness";
        return result;
    }
    if (content_.accounts.size() >= kMaxPeople) {
        result.status = 507;
        result.error = "There can be at most " + std::to_string(kMaxPeople) + " users";
        return result;
    }
    if (bytes_of(content_.accounts) + scim::size_of(account) > kMaxAccountBytes) {
        result.status = 507;
        result.error = kTooMuch;
        return result;
    }
    account.id = "account_" + security::generate_api_key().substr(0, 24);
    account.created_at = account.changed_at = unix_time();
    Content content = content_;
    content.accounts.push_back(account);
    result.account = std::move(account);
    result.status = 201;
    apply_account(std::move(content), result, false);
    return result;
}

SignOn::AccountChange SignOn::change_account(const std::string& id, const std::function<std::string(scim::User&)>& change) {
    std::lock_guard<std::mutex> lock(mutex_);
    AccountChange result;
    Content content = content_;
    const auto found = std::find_if(content.accounts.begin(), content.accounts.end(), [&](const auto& one) { return one.id == id; });
    if (found == content.accounts.end()) {
        result.status = 404;
        result.error = "User not found";
        return result;
    }
    const size_t before = scim::size_of(*found);
    result.error = change(*found);
    if (!result.error.empty()) {
        result.status = 400;
        result.error_type = "invalidValue";
        return result;
    }
    for (const auto& other : content.accounts) {
        if (other.id == id || !scim::same_name(other.user_name, found->user_name)) continue;
        result.status = 409;
        result.error = "There is already a user with this 'userName'";
        result.error_type = "uniqueness";
        return result;
    }
    // Ending access must always be possible
    if (scim::size_of(*found) > before && bytes_of(content.accounts) > kMaxAccountBytes) {
        result.status = 507;
        result.error = kTooMuch;
        return result;
    }
    found->changed_at = unix_time();
    result.account = *found;
    apply_account(std::move(content), result, false);
    return result;
}

SignOn::AccountChange SignOn::remove_account(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    AccountChange result;
    Content content = content_;
    const auto found = std::find_if(content.accounts.begin(), content.accounts.end(), [&](const auto& one) { return one.id == id; });
    if (found == content.accounts.end()) {
        result.status = 404;
        result.error = "User not found";
        return result;
    }
    result.account = *found;
    result.status = 204;
    content.accounts.erase(found);
    apply_account(std::move(content), result, true);
    return result;
}

std::optional<SignOn::Provider> SignOn::provider(const Settings& settings, bool fresh, std::string& error) {
    std::optional<Provider> known;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (provider_ && provider_->issuer == settings.issuer) known = provider_;
    }
    if (known && !fresh && Clock::now() - known->fetched < kProviderAge) return known;

    std::string address = settings.issuer;
    while (!address.empty() && address.back() == '/') address.pop_back();
    const Reply reply = ask(address + "/.well-known/openid-configuration", {});
    const json found = parse_json_input(reply.body);
    if (reply.status != 200 || !found.is_object()) {
        if (known && !fresh) return known;      // Its addresses rarely change
        error = reply.status == 0 ? reply.problem
            : "There is no login provider at this address (" + reason_of(reply) + ")";
        return std::nullopt;
    }
    Provider result;
    result.issuer = text_of(found, "issuer");
    if (result.issuer != settings.issuer) {
        std::string name = result.issuer.substr(0, 300);
        std::replace_if(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c >= 0x7f; }, '?');
        error = "The provider calls itself " + (name.empty() ? "nothing" : name) + ". Enter exactly that address.";
        return std::nullopt;
    }
    result.authorize = text_of(found, "authorization_endpoint");
    result.token = text_of(found, "token_endpoint");
    result.userinfo = text_of(found, "userinfo_endpoint");
    if (!is_web_address(result.authorize) || !is_web_address(result.token) ||
        (!result.userinfo.empty() && !is_web_address(result.userinfo))) {
        error = "The provider's description of itself is not complete";
        return std::nullopt;
    }
    // Without the field only the header is sure to work
    const json methods = found.value("token_endpoint_auth_methods_supported", json::array());
    result.secret_in_body = methods.is_array() &&
        std::find(methods.begin(), methods.end(), json("client_secret_basic")) == methods.end() &&
        std::find(methods.begin(), methods.end(), json("client_secret_post")) != methods.end();
    result.fetched = Clock::now();
    std::lock_guard<std::mutex> lock(mutex_);
    if (content_.settings.issuer == result.issuer) provider_ = result;
    return result;
}

std::string SignOn::check_provider() {
    std::string error;
    const Settings current = settings();
    if (!current.unreadable_secret.empty()) return "The saved client secret cannot be decrypted. Enter it again.";
    provider(current, true, error);
    return error;
}

std::vector<Person> SignOn::people() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return content_.people;
}

std::optional<Person> SignOn::person(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& person : content_.people) {
        if (person.id == id) return person;
    }
    return std::nullopt;
}

bool SignOn::set_blocked(const std::string& id, bool blocked, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    Content content = content_;
    const auto found = std::find_if(content.people.begin(), content.people.end(),
                                    [&](const Person& person) { return person.id == id; });
    if (found == content.people.end()) {
        error = "Nobody with this id has signed in";
        return false;
    }
    found->blocked = blocked;
    if (blocked) end_sessions(id);  // Also if it cannot be saved
    if (!store(content, error)) return false;
    content_ = std::move(content);
    return true;
}

SignOn::Start SignOn::start() {
    Start start;
    Settings current;
    uint64_t revision = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current = content_.settings;
        revision = revision_;
    }
    if (!current.enabled) {
        start.error = "Single sign-on is off";
        return start;
    }
    if (busy_.fetch_add(1) >= kMaxAtOnce) {
        --busy_;
        start.error = "Too many people are signing in at this moment";
        return start;
    }
    const auto found = provider(current, false, start.error);
    --busy_;
    if (!found) return start;

    const std::string state = to_base64url(encryption::random_bytes(32));
    const std::string nonce = to_base64url(encryption::random_bytes(32));
    const std::string verifier = to_base64url(encryption::random_bytes(32));
    const json saved = {{"state", state}, {"nonce", nonce}, {"verifier", verifier}, {"revision", revision},
                        {"expires", unix_time() + kSecondsForSignIn}};
    // The browser keeps it, so that unfinished sign-ins use no memory here
    start.state = to_base64url(encryption::seal(state_key_, saved.dump(), kStateContext));
    start.location = found->authorize + (found->authorize.find('?') == std::string::npos ? "?" : "&") +
        "response_type=code&client_id=" + url_encode(current.client_id) +
        "&redirect_uri=" + url_encode(current.callback_url()) + "&scope=" + url_encode(current.scopes) +
        "&state=" + state + "&nonce=" + nonce +
        "&code_challenge=" + to_base64url(sha256(verifier)) + "&code_challenge_method=S256";
    return start;
}

SignOn::Result SignOn::finish(const std::string& code, const std::string& state, const std::string& issuer,
                              const std::string& saved_state) {
    Result result;
    Settings current;
    uint64_t revision = 0;
    uint64_t account_changes = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        current = content_.settings;
        revision = revision_;
        account_changes = account_changes_;
    }
    if (!current.enabled) {
        result.error = "Single sign-on is off";
        return result;
    }

    std::string sealed = saved_state;
    std::replace(sealed.begin(), sealed.end(), '-', '+');
    std::replace(sealed.begin(), sealed.end(), '_', '/');
    while (sealed.size() % 4 != 0) sealed += '=';
    const auto bytes = encryption::from_base64(sealed);
    const auto plain = bytes ? encryption::open(state_key_, *bytes, kStateContext) : std::nullopt;
    const json saved = plain ? json::parse(*plain, nullptr, false) : json();
    if (!saved.is_object() || saved["revision"] != json(revision) || saved["expires"].get<int64_t>() < unix_time() ||
        !security::constant_time_equal(state, saved["state"].get<std::string>())) {
        result.outcome = Outcome::Expired;
        result.error = "The browser came back without a matching sign-in";
        return result;
    }
    if (code.empty() || code.size() > 8192) {
        result.error = "The provider sent no code";
        return result;
    }
    if (!issuer.empty() && issuer != current.issuer) {
        result.error = "The answer is from another provider";
        return result;
    }

    if (busy_.fetch_add(1) >= kMaxAtOnce) {
        --busy_;
        result.error = "Too many people are signing in at this moment";
        return result;
    }
    const struct Release {
        std::atomic<int>& busy;
        ~Release() { --busy; }
    } release{busy_};

    const auto found = provider(current, false, result.error);
    if (!found) return result;
    std::string form = "grant_type=authorization_code&code=" + url_encode(code) +
        "&redirect_uri=" + url_encode(current.callback_url()) +
        "&code_verifier=" + url_encode(saved["verifier"].get<std::string>());
    httplib::Headers headers;
    if (current.client_secret.empty() || found->secret_in_body) {
        form += "&client_id=" + url_encode(current.client_id);
        if (!current.client_secret.empty()) form += "&client_secret=" + url_encode(current.client_secret);
    } else {
        headers.emplace("Authorization", "Basic " + encryption::to_base64(
            url_encode(current.client_id) + ":" + url_encode(current.client_secret)));
    }
    const Reply tokens = ask(found->token, headers, form);
    encryption::wipe(form);
    const json received = parse_json_input(tokens.body);
    if (tokens.status != 200 || !received.is_object()) {
        result.error = "The provider did not accept the sign-in: " + reason_of(tokens);
        return result;
    }

    // Some providers put the email address and groups only here
    std::string userinfo;
    const std::string access_token = text_of(received, "access_token");
    if (!found->userinfo.empty() && !access_token.empty() &&
        std::all_of(access_token.begin(), access_token.end(), [](char c) { return c > 0x20 && c < 0x7f; })) {
        const Reply reply = ask(found->userinfo, {{"Authorization", "Bearer " + access_token}});
        // A signed reply is not JSON. The ID token has to be enough then.
        if (reply.status == 200 && json::accept(reply.body)) {
            userinfo = reply.body;
        } else {
            LogLine(std::cerr) << "[Sign-on] The provider gave no details about the person: " << reason_of(reply) << std::endl;
        }
    }
    const auto identity = read_identity(text_of(received, "id_token"), userinfo, current,
                                        saved["nonce"].get<std::string>(), unix_time(), result.error);
    if (!identity) return result;

    Person person;
    person.id = person_id(current.issuer, identity->subject);
    person.name = identity->name;
    person.email = identity->email;
    const auto role = role_for(current, *identity);
    result.person = person;
    if (!role) {
        result.outcome = Outcome::NotAllowed;
        result.error = "They match none of the domains, addresses and groups that may sign in";
        // Somebody who was let in before has lost their access, so it ends now and not with the session or the last day
        std::lock_guard<std::mutex> lock(mutex_);
        if (revision != revision_) return result;
        const auto known = std::find_if(content_.people.begin(), content_.people.end(),
                                        [&](const Person& other) { return other.id == person.id; });
        if (known == content_.people.end()) return result;
        end_sessions(person.id);
        if (known->confirmed) {
            known->confirmed = false;  // Also if it cannot be saved
            std::string problem;
            if (!store(content_, problem)) {
                LogLine(std::cerr) << "[Sign-on] After a restart, the personal keys of somebody without access may work again: " << problem << std::endl;
            }
        }
        return result;
    }
    person.role = *role;
    person.team = team_for(current, *identity);
    person.last_sign_in = unix_time();
    person.confirmed = true;
    if (!identity->user_name.empty()) person.provider_names.push_back(identity->user_name);
    // An address that is not confirmed could be that of somebody else, whose account would then count
    if (identity->email_verified) person.provider_names.push_back(identity->email);
    person.provider_ids = {identity->subject};
    if (!identity->object_id.empty() && identity->object_id != identity->subject) person.provider_ids.push_back(identity->object_id);

    std::lock_guard<std::mutex> lock(mutex_);
    if (revision != revision_) {
        result.outcome = Outcome::Expired;
        result.error = "The settings were changed in the meantime";
        return result;
    }
    if (const auto ended = access_ended_.find(person.id); ended != access_ended_.end() && ended->second > account_changes) {
        result.outcome = Outcome::Expired;
        result.error = "The provider ended their access in the meantime";
        return result;
    }
    Content content = content_;
    const auto known = std::find_if(content.people.begin(), content.people.end(),
                                    [&](const Person& other) { return other.id == person.id; });
    if (known != content.people.end()) {
        person.blocked = known->blocked;
        if (person.blocked) {
            result.outcome = Outcome::Blocked;
            result.error = "They are blocked";
            return result;
        }
        person.account = known->account;
    }
    if (const auto* account = scim::find_account(content.accounts, identifiers(person), person.account)) {
        person.account = account->id;
        person.deactivated = !account->active;
    }
    if (person.deactivated) {
        result.outcome = Outcome::Blocked;
        result.error = "Their account is deactivated at the login provider";
        if (known == content.people.end()) return result;
        // Perhaps the account was only found now, by an id that was not known before
        end_sessions(person.id);
        known->account = person.account;
        known->deactivated = true;
        known->confirmed = false;
        std::string problem;
        if (!store(content, problem)) LogLine(std::cerr) << "[Sign-on] " << problem << std::endl;
        content_ = std::move(content);
        return result;
    }
    if (known != content.people.end()) {
        *known = person;
    } else if (content.people.size() >= kMaxPeople) {
        result.error = "The list of people is full";
        return result;
    } else {
        content.people.push_back(person);
    }
    if (!store(content, result.error)) return result;
    content_ = std::move(content);

    const auto now = Clock::now();
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        it = it->second.expires <= now ? sessions_.erase(it) : std::next(it);
    }
    const auto oldest_of = [&](bool everyone) {
        auto oldest = sessions_.end();
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
            if (!everyone && it->second.person != person.id) continue;
            if (oldest == sessions_.end() || it->second.created < oldest->second.created) oldest = it;
        }
        return oldest;
    };
    const auto own = std::count_if(sessions_.begin(), sessions_.end(),
                                   [&](const auto& item) { return item.second.person == person.id; });
    if (static_cast<size_t>(own) >= kMaxSessionsPerPerson) sessions_.erase(oldest_of(false));
    if (sessions_.size() >= kMaxSessions) sessions_.erase(oldest_of(true));

    result.session = to_base64url(encryption::random_bytes(32));
    sessions_[sha256(result.session)] = {person.id, person.role, person.team, now,
                                         now + std::chrono::hours(current.session_hours)};
    result.person = person;
    result.outcome = Outcome::SignedIn;
    result.error.clear();
    return result;
}

std::optional<Caller> SignOn::find(const std::string& session) const {
    if (session.empty() || session.size() > 200) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = sessions_.find(sha256(session));
    if (found == sessions_.end() || found->second.expires <= Clock::now()) return std::nullopt;
    Caller caller;
    caller.role = found->second.role;
    caller.key_id = found->second.person;
    if (caller.role != Role::Admin) caller.limits = content_.settings.limits;  // Admins have none
    caller.limits.role = caller.role;
    caller.limits.team = found->second.team;  // Saving other settings ends all sessions
    return caller;
}

std::optional<Caller> SignOn::find_owner(const std::string& id, int64_t now, std::string& problem) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const Settings& settings = content_.settings;
    const auto person = std::find_if(content_.people.begin(), content_.people.end(), [&](const Person& one) { return one.id == id; });
    if (person == content_.people.end()) problem = "The owner of this personal key is not known here";
    else if (!settings.enabled) problem = "Single sign-on is switched off, and personal keys with it";
    else if (settings.personal_key_days == 0) problem = "Personal keys are switched off";
    else if (person->blocked) problem = "The owner of this personal key is blocked";
    else if (person->deactivated) problem = "The account of the owner is deactivated at the login provider";
    else if (person->role == Role::Viewer) problem = "Your role (viewer) does not use models";
    else if (!person->confirmed || now >= person->last_sign_in + int64_t{86400} * settings.personal_key_days) {
        problem = "Sign in to the web UI of SnapLLM again, then this personal key works again. If it is not on the page My API Keys, make a new one";
    }
    if (!problem.empty()) return std::nullopt;
    Caller caller;
    caller.role = Role::User;
    caller.key_id = id;
    caller.limits = settings.limits;
    caller.limits.role = Role::User;
    caller.limits.team = person->team;
    return caller;
}

void SignOn::sign_out(const std::string& session) {
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_.erase(sha256(session));
}

void SignOn::end_sessions(const std::string& person) {
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        it = it->second.person == person ? sessions_.erase(it) : std::next(it);
    }
}

}  // namespace snapllm::sign_on
