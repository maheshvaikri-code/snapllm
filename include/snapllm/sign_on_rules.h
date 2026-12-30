/**
 * @file sign_on_rules.h
 * @brief Single sign-on: settings, who may sign in, and how it is stored
 *
 * Nothing here uses the network.
 */

#pragma once

#include "snapllm/access_control.h"
#include "snapllm/encryption.h"
#include "snapllm/scim.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::sign_on {

constexpr size_t kMaxPeople = 10000;
constexpr size_t kMaxAccountBytes = 8 * 1024 * 1024;  ///< Of all accounts. Each change writes the whole file
constexpr int kMaxSessionHours = 24 * 30;
constexpr int kMaxPersonalKeyDays = 365;

/// Gives a role to a group of the login provider, or to one email address.
struct RoleRule {
    std::string match;
    Role role = Role::User;
    std::string team{};                 ///< Id of a team, or empty for the one of everybody
};

/// The connection to a login provider with OpenID Connect.
struct Settings {
    bool enabled = false;
    std::string name;                   ///< Shown on the button, for example "Google"
    std::string issuer;                 ///< Address of the provider, exactly as it names itself
    std::string client_id;
    std::string client_secret;          ///< Never sent to clients or logged
    std::string unreadable_secret;      ///< The stored secret, if it could not be decrypted
    std::string public_url;             ///< How browsers reach SnapLLM, without a path
    std::string scopes = "openid email profile";
    std::string groups_claim = "groups";
    /// Email domains or addresses that may sign in; "*" is everyone the provider lets in.
    std::vector<std::string> allowed;
    std::vector<RoleRule> rules;        ///< Whoever matches one may sign in as well
    ApiKeyLimits limits;                ///< For each person. The role is for those without a rule
    int session_hours = 8;
    int personal_key_days = 0;          ///< Personal keys work so long after the last sign-in. 0: there are none

    bool has_secret() const { return !client_secret.empty() || !unreadable_secret.empty(); }
    bool https() const { return public_url.rfind("https://", 0) == 0; }
    std::string callback_url() const { return public_url + "/api/v1/auth/callback"; }
};

/// Brings addresses into the form that browsers use, and explains what is wrong.
/// Returns an empty text if the settings can be used.
std::string check(Settings& settings);

/// Somebody who has signed in at least once.
struct Person {
    std::string id;                     ///< Made from the provider and its id of the person
    std::string name;
    std::string email;
    Role role = Role::User;             ///< At the last sign-in
    int64_t last_sign_in = 0;           ///< Unix time
    bool blocked = false;
    std::string team{};                 ///< At the last sign-in, or empty
    bool confirmed = false;             ///< Signed in under today's rules. Personal keys need it
    /// How the provider names the person, to find the account that it sends with SCIM
    std::vector<std::string> provider_ids{};
    std::vector<std::string> provider_names{};
    std::string account{};              ///< Id of that account, once it was found
    bool deactivated = false;           ///< That account is not active

    const std::string& label() const { return !email.empty() ? email : !name.empty() ? name : id; }
};

/// What the provider says about a person.
struct Identity {
    std::string subject;                ///< Its own id; the only thing that never changes
    std::string name;
    std::string email;
    bool email_verified = false;
    std::string google_domain;          ///< Google says here which company runs the account
    std::vector<std::string> groups;
    std::string user_name{};
    std::string object_id{};            ///< Microsoft Entra: the same in all programs, unlike `subject`
};

/// Reads the ID token, and fills gaps from the reply of the userinfo endpoint, which may
/// be empty. The signature is not checked: the token must come directly from the
/// provider over a connection that proves who it is (OpenID Connect Core, 3.1.3.7).
std::optional<Identity> read_identity(const std::string& id_token, const std::string& userinfo,
                                      const Settings& settings, const std::string& nonce,
                                      int64_t now, std::string& error);

/// The role of a person, or nothing if they may not sign in. The highest rule counts.
std::optional<Role> role_for(const Settings& settings, const Identity& identity);
/// The team of a person: that of the first rule that matches and names one, else that of everybody.
std::string team_for(const Settings& settings, const Identity& identity);

/// Whether different people could sign in, or get another role or team.
bool same_rules(const Settings& a, const Settings& b);

std::string person_id(const std::string& issuer, const std::string& subject);

/// SHA-256 as raw bytes.
std::string sha256(std::string_view data);
std::string to_base64url(std::string_view data);
std::string url_encode(std::string_view text);
/// The value of a cookie, or empty.
std::string cookie(std::string_view header, std::string_view name);

struct Content {
    Settings settings;
    std::vector<Person> people;
    std::string scim_token{};           ///< Its hash; empty if the provider sends no accounts
    std::vector<scim::User> accounts{};
};
/// For settings from a backup: nobody knows who has left since then, so everybody has to sign in again.
void forget_sign_ins(Content& content);
/// Throws if the text is not valid. The error does not quote it.
Content read(const std::string& text, encryption::SecretBox& secrets);
constexpr int kVersion = 3;                 ///< Of a file with accounts of the provider, see saved_file.h
/// The client secret is encrypted for this computer and for its provider.
std::optional<std::string> write(const Content& content, encryption::SecretBox& secrets, std::string& error);
/// With a readable secret. Only for the inside of an encrypted backup.
std::string write_plain(const Content& content);

}  // namespace snapllm::sign_on
