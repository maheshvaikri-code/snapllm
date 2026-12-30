/**
 * @file scim.h
 * @brief What the login provider tells about its accounts (SCIM 2.0, RFC 7643 and 7644)
 *
 * It only takes access away: who may sign in, and with which role, is decided by the
 * settings of single sign-on. Nothing here uses the network or files.
 */

#pragma once

#include "nlohmann/json.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::scim {

constexpr const char* kTokenPrefix = "scim_";   ///< Not that of API keys, so neither works as the other
constexpr const char* kContentType = "application/scim+json";

/// An account at the login provider.
struct User {
    std::string id;                     ///< Given by SnapLLM
    std::string user_name;
    std::string external_id;            ///< Given by the provider
    std::string display_name;
    std::string full_name;
    std::string given_name;
    std::string family_name;
    std::vector<std::string> emails;    ///< The main one first
    bool active = true;
    int64_t created_at = 0;             ///< Unix time
    int64_t changed_at = 0;
};

/// How somebody who has signed in can be found among the accounts.
struct Identifiers {
    std::vector<std::string> permanent; ///< Ids that never belong to somebody else
    std::vector<std::string> names;     ///< User name and confirmed email address. They can change
};

/// Case does not count in names.
bool same_name(std::string_view a, std::string_view b);

/// The account of a person, or nothing. `linked` is the one from before: a deactivated account is often
/// renamed, and the person must not get access again because of that. Only a permanent id leads away from it.
/// User names count before email addresses.
const User* find_account(const std::vector<User>& users, const Identifiers& person, const std::string& linked);

/// How much of the settings file an account takes, about.
size_t size_of(const User& user);

/// Reads a complete user. Without "active", `user.active` stays as it is. Returns what is wrong, or an empty text.
std::string read_user(const nlohmann::json& body, User& user);
/// Applies the operations of a PATCH request, all or none.
std::string patch_user(const nlohmann::json& body, User& user);

/// A filter such as: userName eq "ana@example.com". Several can be joined with "and".
/// Returns nothing if it cannot be understood.
std::optional<std::function<bool(const User&)>> read_filter(std::string_view text);

/// `base` is the address of the endpoints, such as https://ai.example.com/scim/v2
nlohmann::json user_json(const User& user, const std::string& base);
nlohmann::json list_json(nlohmann::json resources, size_t total, size_t start);
nlohmann::json error_json(int status, const std::string& detail, const std::string& type = {});
/// What the endpoints can do: "ServiceProviderConfig", "ResourceTypes" or "Schemas".
nlohmann::json about_json(std::string_view what, const std::string& base);

/// For the settings file.
nlohmann::json stored(const User& user);
User from_stored(const nlohmann::json& item);

}  // namespace snapllm::scim
