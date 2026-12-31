/**
 * @file sign_on.h
 * @brief Signing in to the web UI with a company account (OpenID Connect)
 *
 * Works with Google, Microsoft Entra, Okta, Keycloak and others. The browser is sent to
 * the provider and comes back with a code; SnapLLM exchanges it for the identity of the
 * person and gives the browser a session cookie. Sessions are kept in memory only.
 */

#pragma once

#include "snapllm/outgoing_posts.h"
#include "snapllm/sign_on_rules.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace snapllm::sign_on {

class SignOn {
public:
    /// `secrets` encrypts the client secret in the file and must outlive this object.
    SignOn(std::filesystem::path path, encryption::SecretBox& secrets);

    /// Ends the questions to the provider, for the end of the program.
    void cancel() { posts_.cancel(); }

    Settings settings() const;
    bool enabled() const;
    /// Replaces the settings and signs everyone out. Without `secret` the saved one stays,
    /// but only for the same provider and client.
    bool save(Settings settings, const std::optional<std::string>& secret, std::string& error);
    /// Asks the provider for its addresses. Returns what is wrong, or an empty text.
    std::string check_provider();

    std::vector<Person> people() const;
    std::optional<Person> person(const std::string& id) const;
    /// Blocking ends the sessions of the person at once.
    bool set_blocked(const std::string& id, bool blocked, std::string& error);

    /// The login provider can send its accounts (SCIM), so that people lose access at once.
    /// Returns a new token for it, which is not stored. The one before ends.
    std::string start_scim(std::string& error);
    /// Forgets the accounts. Whoever was deactivated has to sign in again.
    bool stop_scim(std::string& error);
    bool scim_enabled() const;
    bool is_scim_token(const std::string& token) const;
    std::vector<scim::User> accounts() const;
    struct AccountChange {
        int status = 200;               ///< For the reply
        std::string error;
        std::string error_type;
        scim::User account;
        std::vector<std::string> stopped;   ///< People who lost their access by it
        std::vector<std::string> restored;
    };
    AccountChange add_account(scim::User account);
    /// `change` returns what is wrong, or an empty text.
    AccountChange change_account(const std::string& id, const std::function<std::string(scim::User&)>& change);
    AccountChange remove_account(const std::string& id);

    struct Start {
        std::string location;           ///< Where to send the browser; empty on failure
        std::string state;              ///< For a cookie, until it comes back
        std::string error;
    };
    Start start();

    enum class Outcome { SignedIn, NotAllowed, Blocked, Expired, Failed };
    struct Result {
        Outcome outcome = Outcome::Failed;
        std::string session;            ///< For the cookie
        Person person;                  ///< Also of someone who may not sign in
        std::string error;              ///< For the log of the server
    };
    /// `state` and `issuer` are from the address that the browser came back with,
    /// `saved_state` from its cookie.
    Result finish(const std::string& code, const std::string& state, const std::string& issuer,
                  const std::string& saved_state);

    /// Who a session belongs to, with the limits of today's settings.
    std::optional<Caller> find(const std::string& session) const;
    void sign_out(const std::string& session);
    /// Who a personal key belongs to. It only uses models, with the limits of everybody, also for
    /// admins. Otherwise returns nothing, and why.
    std::optional<Caller> find_owner(const std::string& person, int64_t now, std::string& problem) const;

private:
    using Clock = std::chrono::steady_clock;
    struct Session {
        std::string person;
        Role role = Role::User;
        std::string team;
        Clock::time_point created;
        Clock::time_point expires;
    };
    struct Provider {
        std::string issuer;
        std::string authorize;
        std::string token;
        std::string userinfo;           ///< Can be empty
        bool secret_in_body = false;
        Clock::time_point fetched;
    };

    std::optional<Provider> provider(const Settings& settings, bool fresh, std::string& error);
    bool store(const Content& content, std::string& error);
    void end_sessions(const std::string& person);
    /// After `result.account` was changed. `removed` if it is no longer in the list.
    void apply_account(Content content, AccountChange& result, bool removed);

    std::filesystem::path path_;
    encryption::SecretBox& secrets_;
    encryption::Key state_key_;         ///< New at each start
    mutable std::mutex mutex_;
    Content content_;
    uint64_t revision_ = 0;             ///< Changes with the settings
    uint64_t account_changes_ = 0;
    std::unordered_map<std::string, uint64_t> access_ended_;  ///< At which change of an account, per person
    std::string problem_;               ///< Why the file could not be read. It is then not overwritten
    std::optional<Provider> provider_;
    std::unordered_map<std::string, Session> sessions_;  ///< By the hash of the cookie
    std::atomic<int> busy_{0};
    OutgoingPosts posts_;
};

}  // namespace snapllm::sign_on
