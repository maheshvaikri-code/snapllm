#include "snapllm/sign_on_rules.h"

#include "limits_json.h"

#include "snapllm/json_input.h"
#include "snapllm/remote_address.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

extern "C" {
#include "sha256.h"
}

#include <algorithm>
#include <stdexcept>

namespace snapllm::sign_on {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxTokenBytes = 256 * 1024;
constexpr size_t kMaxEntries = 200;
constexpr int64_t kClockDifference = 120;    // Clocks are never exactly the same
constexpr const char* kGoogle = "https://accounts.google.com";

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

bool is_line(const std::string& text, size_t maximum) {
    return !text.empty() && text.size() <= maximum &&
           std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool is_visible_ascii(const std::string& text) {
    return std::all_of(text.begin(), text.end(), [](char c) { return c > 0x20 && c < 0x7f; });
}

/// https, or http on this computer, where nobody can listen.
bool is_safe(const ServerUrl& url) { return url.https || security::is_loopback_host(url.host); }

std::string text_of(const json& object, const char* field) {
    const auto it = object.find(field);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

/// A name to show, without line breaks and not too long.
std::string shown(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(),
                              [](unsigned char c) { return c < 0x20 || c == 0x7f; }), text.end());
    if (text.size() > 200) {
        size_t end = 200;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        text.resize(end);
    }
    return text;
}

std::optional<std::string> from_base64url(std::string text) {
    if (text.find_first_of("+/=") != std::string::npos) return std::nullopt;
    std::replace(text.begin(), text.end(), '-', '+');
    std::replace(text.begin(), text.end(), '_', '/');
    while (text.size() % 4 != 0) text += '=';
    return encryption::from_base64(text);
}

/// The claims of a token of three parts.
json claims_of(const std::string& token) {
    if (token.size() > kMaxTokenBytes) return {};
    const size_t first = token.find('.');
    const size_t second = first == std::string::npos ? first : token.find('.', first + 1);
    if (second == std::string::npos || token.find('.', second + 1) != std::string::npos) return {};
    const auto payload = from_base64url(token.substr(first + 1, second - first - 1));
    return payload ? parse_json_input(*payload) : json();
}

std::string secret_context(const Settings& settings) {
    return "sign-on-secret\n" + settings.issuer + "\n" + settings.client_id;
}

/// Of files without teams. Earlier programs would ignore the limits of a team.
constexpr int kWithoutTeams = 1;
/// Without accounts. Earlier programs would let in people whose account is deactivated.
constexpr int kWithTeams = 2;

json to_json(const Content& content) {
    const Settings& from = content.settings;
    json rules = json::array();
    bool teams = !from.limits.team.empty();
    for (const auto& rule : from.rules) {
        rules.push_back({{"match", rule.match}, {"role", role_name(rule.role)}});
        if (rule.team.empty()) continue;
        rules.back()["team"] = rule.team;
        teams = true;
    }
    json people = json::array();
    for (const auto& person : content.people) {
        people.push_back({{"id", person.id}, {"name", person.name}, {"email", person.email},
                          {"role", role_name(person.role)}, {"last_sign_in", person.last_sign_in},
                          {"blocked", person.blocked}});
        if (!person.team.empty()) people.back()["team"] = person.team;
        if (person.confirmed) people.back()["confirmed"] = true;
        if (!person.provider_ids.empty()) people.back()["provider_ids"] = person.provider_ids;
        if (!person.provider_names.empty()) people.back()["provider_names"] = person.provider_names;
        if (!person.account.empty()) people.back()["account"] = person.account;
        if (person.deactivated) people.back()["deactivated"] = true;
    }
    json file = {{"version", !content.scim_token.empty() ? kVersion : teams ? kWithTeams : kWithoutTeams},
            {"settings", {{"enabled", from.enabled}, {"name", from.name}, {"issuer", from.issuer},
                          {"client_id", from.client_id}, {"public_url", from.public_url},
                          {"scopes", from.scopes}, {"groups_claim", from.groups_claim},
                          {"allowed", from.allowed}, {"rules", std::move(rules)},
                          {"role", role_name(from.limits.role)},
                          {"allowed_models", from.limits.allowed_models},
                          {"requests_per_minute", from.limits.requests_per_minute},
                          {"tokens_per_day", from.limits.tokens_per_day},
                          {"tokens_per_month", from.limits.tokens_per_month},
                          {"allow_cloud", from.limits.allow_cloud},
                          {"cost_per_month", from.limits.cost_per_month},
                          {"tool_servers", from.limits.tool_servers},
                          {"session_hours", from.session_hours}}},
            {"people", std::move(people)}};
    if (!from.limits.team.empty()) file["settings"]["team"] = from.limits.team;
    if (!content.scim_token.empty()) {
        file["scim_token"] = content.scim_token;
        file["accounts"] = json::array();
        for (const auto& account : content.accounts) file["accounts"].push_back(scim::stored(account));
    }
    if (from.personal_key_days != 0) file["settings"]["personal_key_days"] = from.personal_key_days;
    return file;
}

std::string dump(const json& content) {
    return content.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

Role role_from(const json& item) {
    const auto role = parse_role(item.at("role").get<std::string>());
    if (!role) throw std::runtime_error("");
    return *role;
}

}  // namespace

std::string check(Settings& settings) {
    if (!is_line(settings.name, 40)) return "The name must have 1 to 40 characters";

    std::string problem;
    const auto issuer = parse_server_url(settings.issuer, problem);
    if (!issuer) return "The provider address must look like https://login.example.com";
    if (!is_safe(*issuer)) return "The provider address must start with https://";
    if (!is_line(settings.client_id, 500) || !is_visible_ascii(settings.client_id)) {
        return "The client ID is missing, or has spaces or special characters";
    }
    if (settings.client_secret.size() > security::kMaximumApiKeyBytes ||
        !is_visible_ascii(settings.client_secret)) {
        return "The client secret must not contain spaces or special characters";
    }

    const auto here = parse_server_url(settings.public_url, problem);
    if (!here || !here->path.empty()) {
        return "The address of SnapLLM must look like https://snapllm.example.com, without a path";
    }
    if (!is_safe(*here)) {
        return "The address of SnapLLM must start with https://, except on this computer. Others "
               "could otherwise read the sign-in on the way.";
    }
    // As browsers write it: lower case, and without the usual port
    const bool usual_port = here->port == (here->https ? 443 : 80);
    const std::string host = lower(here->host);
    settings.public_url = (here->https ? "https://" : "http://") +
        (host.find(':') == std::string::npos ? host : "[" + host + "]") +
        (usual_port ? "" : ":" + std::to_string(here->port));

    const std::string scopes = " " + settings.scopes + " ";
    if (!is_line(settings.scopes, 500) || scopes.find(" openid ") == std::string::npos) {
        return "The scopes must include openid";
    }
    if (!is_line(settings.groups_claim, 200)) return "The name of the groups field is missing";
    if (settings.personal_key_days < 0 || settings.personal_key_days > kMaxPersonalKeyDays) {
        return "Personal keys can work for up to " + std::to_string(kMaxPersonalKeyDays) + " days after signing in";
    }
    if (settings.session_hours < 1 || settings.session_hours > kMaxSessionHours) {
        return "People can stay signed in for 1 to " + std::to_string(kMaxSessionHours) + " hours";
    }
    if (settings.allowed.size() > kMaxEntries || settings.rules.size() > kMaxEntries) {
        return "There can be at most " + std::to_string(kMaxEntries) + " entries in a list";
    }
    for (auto& entry : settings.allowed) {
        entry = lower(entry);
        if (entry == "*") continue;
        const size_t at = entry.find('@');
        const std::string domain = at == std::string::npos ? entry : entry.substr(at + 1);
        if (at == 0 || !is_line(entry, 320) || !is_visible_ascii(entry) ||
            domain.find('.') == std::string::npos || !security::is_valid_bind_host(domain)) {
            return "'" + entry + "' is not an email domain such as example.com, or an email address";
        }
    }
    for (const auto& rule : settings.rules) {
        if (!is_line(rule.match, 320)) return "A role needs the name of a group or an email address";
        if (rule.role == Role::Rejected) return "A rule needs a role";
    }
    // Nobody should let everyone with a Google account in without noticing it
    if (settings.allowed.empty() && settings.rules.empty()) {
        return "Say who may sign in: an email domain, an email address, or a group";
    }
    const auto everyone = std::find(settings.allowed.begin(), settings.allowed.end(), "*");
    if (everyone != settings.allowed.end() && settings.issuer == kGoogle) {
        return "With Google, '*' would let in everyone who has a Google account. List your email domain.";
    }
    if (settings.limits.role == Role::Admin || settings.limits.role == Role::Rejected) {
        return "Not everyone can be an admin. Give that role to a group or an email address.";
    }
    return {};
}

std::optional<Identity> read_identity(const std::string& id_token, const std::string& userinfo,
                                      const Settings& settings, const std::string& nonce,
                                      int64_t now, std::string& error) {
    json claims = claims_of(id_token);
    if (!claims.is_object()) {
        error = "The provider sent no valid ID token";
        return std::nullopt;
    }
    if (text_of(claims, "iss") != settings.issuer) {
        error = "The ID token is from another provider";
        return std::nullopt;
    }
    const json audience = claims.value("aud", json());
    const bool for_us = audience == json(settings.client_id) ||
        (audience.is_array() && std::find(audience.begin(), audience.end(), json(settings.client_id)) != audience.end());
    const bool shared = audience.is_array() && audience.size() > 1;
    if (!for_us || (shared || claims.contains("azp") ? text_of(claims, "azp") != settings.client_id : false)) {
        error = "The ID token is for another program";
        return std::nullopt;
    }
    const json expires = claims.value("exp", json());
    if (!expires.is_number() || !(expires.get<double>() > static_cast<double>(now - kClockDifference))) {
        error = "The ID token has expired. Is the clock of this computer right?";
        return std::nullopt;
    }
    if (nonce.empty() || text_of(claims, "nonce") != nonce) {
        error = "The ID token belongs to another sign-in";
        return std::nullopt;
    }
    Identity identity;
    identity.subject = text_of(claims, "sub");
    if (identity.subject.empty() || identity.subject.size() > 1000) {
        error = "The ID token does not say who signed in";
        return std::nullopt;
    }
    if (!userinfo.empty()) {
        const json more = parse_json_input(userinfo);
        if (!more.is_object() || text_of(more, "sub") != identity.subject) {
            error = "The provider described another person than the one who signed in";
            return std::nullopt;
        }
        // The address and whether it is verified belong together
        const bool has_email = claims.contains("email");
        for (const auto& [name, value] : more.items()) {
            if (claims.contains(name) || (has_email && name == "email_verified")) continue;
            claims[name] = value;
        }
    }
    identity.name = shown(text_of(claims, "name"));
    if (identity.name.empty()) identity.name = shown(text_of(claims, "preferred_username"));
    identity.user_name = lower(text_of(claims, "preferred_username"));
    if (!is_line(identity.user_name, 320)) identity.user_name.clear();
    identity.object_id = text_of(claims, "oid");
    if (!is_line(identity.object_id, 320)) identity.object_id.clear();
    identity.email = lower(text_of(claims, "email"));
    if (!is_line(identity.email, 320)) identity.email.clear();
    const json verified = claims.value("email_verified", json());
    identity.email_verified = !identity.email.empty() && (verified == json(true) || verified == json("true"));
    identity.google_domain = lower(text_of(claims, "hd"));
    const json groups = claims.value(settings.groups_claim, json());
    if (groups.is_string()) identity.groups.push_back(groups.get<std::string>());
    if (groups.is_array()) {
        for (const auto& group : groups) {
            if (group.is_string()) identity.groups.push_back(group.get<std::string>());
        }
    }
    return identity;
}

static bool matches_rule(const RoleRule& rule, const Identity& identity) {
    // An address that is not verified could be made up
    return (identity.email_verified && !identity.email.empty() && lower(rule.match) == identity.email) ||
           std::find(identity.groups.begin(), identity.groups.end(), rule.match) != identity.groups.end();
}

std::string team_for(const Settings& settings, const Identity& identity) {
    for (const auto& rule : settings.rules) {
        if (!rule.team.empty() && matches_rule(rule, identity)) return rule.team;
    }
    return settings.limits.team;
}

std::optional<Role> role_for(const Settings& settings, const Identity& identity) {
    const std::string email = identity.email_verified ? identity.email : std::string();
    std::optional<Role> role;
    for (const auto& rule : settings.rules) {
        if (matches_rule(rule, identity) && (!role || rule.role > *role)) role = rule.role;
    }
    if (role) return role;

    const std::string domain = email.empty() ? std::string() : email.substr(email.rfind('@') + 1);
    for (const auto& entry : settings.allowed) {
        const bool address = entry.find('@') != std::string::npos;
        // Anyone can open a private Google account with a company address. Only accounts
        // that the company runs, and that end with the job, have this field.
        const bool google_agrees = settings.issuer != kGoogle || identity.google_domain == entry;
        if (entry == "*" || (address && entry == email) ||
            (!address && !domain.empty() && entry == domain && google_agrees)) {
            return settings.limits.role;
        }
    }
    return std::nullopt;
}

std::string sha256(std::string_view data) {
    unsigned char digest[SHA256_DIGEST_SIZE]{};
    sha256_hash(digest, reinterpret_cast<const unsigned char*>(data.data()), data.size());
    return std::string(reinterpret_cast<const char*>(digest), sizeof(digest));
}

std::string to_base64url(std::string_view data) {
    std::string text = encryption::to_base64(data);
    std::replace(text.begin(), text.end(), '+', '-');
    std::replace(text.begin(), text.end(), '/', '_');
    while (!text.empty() && text.back() == '=') text.pop_back();
    return text;
}

std::string person_id(const std::string& issuer, const std::string& subject) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string id = "person_";
    for (const unsigned char byte : sha256(issuer + "\n" + subject).substr(0, 12)) {
        id += kHex[byte >> 4];
        id += kHex[byte & 15];
    }
    return id;
}

std::string url_encode(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~') {
            encoded += c;
        } else {
            encoded += '%';
            encoded += kHex[byte >> 4];
            encoded += kHex[byte & 15];
        }
    }
    return encoded;
}

std::string cookie(std::string_view header, std::string_view name) {
    while (!header.empty()) {
        const size_t end = std::min(header.find(';'), header.size());
        std::string_view item = header.substr(0, end);
        header.remove_prefix(std::min(end + 1, header.size()));
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        if (item.size() > name.size() && item.substr(0, name.size()) == name && item[name.size()] == '=') {
            return std::string(item.substr(name.size() + 1));
        }
    }
    return {};
}

bool same_rules(const Settings& a, const Settings& b) {
    return a.issuer == b.issuer && a.client_id == b.client_id && a.scopes == b.scopes && a.groups_claim == b.groups_claim &&
           a.allowed == b.allowed && a.limits.role == b.limits.role && a.limits.team == b.limits.team &&
           std::equal(a.rules.begin(), a.rules.end(), b.rules.begin(), b.rules.end(), [](const RoleRule& x, const RoleRule& y) {
               return x.match == y.match && x.role == y.role && x.team == y.team;
           });
}

void forget_sign_ins(Content& content) {
    for (auto& person : content.people) person.confirmed = false;
}

Content read(const std::string& text, encryption::SecretBox& secrets) {
    const json file = json::parse(text, nullptr, false);
    try {
        const int version = file.is_object() ? file.at("version").get<int>() : 0;
        if (version != kWithoutTeams && version != kWithTeams && version != kVersion) throw std::runtime_error("");
        Content content;
        const json& from = file.at("settings");
        Settings& settings = content.settings;
        settings.enabled = from.at("enabled").get<bool>();
        settings.name = from.at("name").get<std::string>();
        settings.issuer = from.at("issuer").get<std::string>();
        settings.client_id = from.at("client_id").get<std::string>();
        settings.public_url = from.at("public_url").get<std::string>();
        settings.scopes = from.at("scopes").get<std::string>();
        settings.groups_claim = from.at("groups_claim").get<std::string>();
        settings.allowed = from.at("allowed").get<std::vector<std::string>>();
        for (const auto& rule : from.at("rules")) {
            settings.rules.push_back({rule.at("match").get<std::string>(), role_from(rule), rule.value("team", "")});
        }
        settings.limits = limits_from_file(from);
        settings.limits.role = role_from(from);
        settings.session_hours = from.at("session_hours").get<int>();
        settings.personal_key_days = from.value("personal_key_days", 0);
        if (from.contains("client_secret")) {
            settings.client_secret = from["client_secret"].get<std::string>();
        } else if (from.contains("encrypted_client_secret")) {
            const std::string sealed = from["encrypted_client_secret"].get<std::string>();
            if (auto secret = secrets.open(sealed, secret_context(settings))) settings.client_secret = std::move(*secret);
            else settings.unreadable_secret = sealed;
        }
        if (!check(settings).empty()) throw std::runtime_error("");
        for (const auto& item : file.at("people")) {
            content.people.push_back({item.at("id").get<std::string>(), item.at("name").get<std::string>(),
                                      item.at("email").get<std::string>(), role_from(item),
                                      item.at("last_sign_in").get<int64_t>(), item.at("blocked").get<bool>(),
                                      item.value("team", ""), item.value("confirmed", false),
                                      item.value("provider_ids", std::vector<std::string>()),
                                      item.value("provider_names", std::vector<std::string>()),
                                      item.value("account", ""), item.value("deactivated", false)});
        }
        if (version == kVersion) {
            content.scim_token = file.at("scim_token").get<std::string>();
            for (const auto& item : file.at("accounts")) content.accounts.push_back(scim::from_stored(item));
            if (content.scim_token.empty()) throw std::runtime_error("");
        }
        if (content.people.size() > kMaxPeople || content.accounts.size() > kMaxPeople) throw std::runtime_error("");
        return content;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote the secret
    }
}

std::optional<std::string> write(const Content& content, encryption::SecretBox& secrets, std::string& error) {
    json file = to_json(content);
    const Settings& settings = content.settings;
    if (!settings.client_secret.empty()) {
        const auto sealed = secrets.seal(settings.client_secret, secret_context(settings), error);
        if (!sealed) return std::nullopt;
        file["settings"]["encrypted_client_secret"] = *sealed;
    } else if (!settings.unreadable_secret.empty()) {
        file["settings"]["encrypted_client_secret"] = settings.unreadable_secret;  // Its key may come back
    }
    return dump(file);
}

std::string write_plain(const Content& content) {
    json file = to_json(content);
    if (!content.settings.client_secret.empty()) file["settings"]["client_secret"] = content.settings.client_secret;
    return dump(file);
}

}  // namespace snapllm::sign_on
