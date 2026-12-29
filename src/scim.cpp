#include "snapllm/scim.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <initializer_list>
#include <utility>

namespace snapllm::scim {
namespace {

using json = nlohmann::json;

constexpr size_t kMaxText = 1000;
constexpr size_t kMaxEmails = 20;
constexpr size_t kMaxOperations = 100;
constexpr size_t kMaxConditions = 10;
constexpr const char* kUserSchema = "urn:ietf:params:scim:schemas:core:2.0:User";

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string_view text) {
    std::string result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](char c) { return lower(c); });
    return result;
}

bool is_text(const json& value) {
    if (!value.is_string()) return false;
    const auto& text = value.get_ref<const std::string&>();
    return text.size() <= kMaxText && std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

/// Microsoft Entra sends "False" as text.
std::optional<bool> read_flag(const json& value) {
    if (value.is_boolean()) return value.get<bool>();
    if (!value.is_string()) return std::nullopt;
    const std::string text = lower(value.get_ref<const std::string&>());
    return text == "true" ? std::optional(true) : text == "false" ? std::optional(false) : std::nullopt;
}

bool read_emails(const json& value, std::vector<std::string>& emails) {
    if (!value.is_array() || value.size() > kMaxEmails) return false;
    std::vector<std::string> found;
    for (const auto& item : value) {
        const json address = item.is_object() ? item.value("value", json()) : item;
        if (!is_text(address)) return false;
        const auto primary = item.is_object() ? read_flag(item.value("primary", json(false))) : std::optional(false);
        found.insert(primary.value_or(false) ? found.begin() : found.end(), address.get<std::string>());
    }
    emails = std::move(found);
    return true;
}

/// The part of a user that an attribute names, in lower case. Nothing for those that SnapLLM does not need.
std::string* text_field(User& user, const std::string& name) {
    if (name == "username") return &user.user_name;
    if (name == "externalid") return &user.external_id;
    if (name == "displayname") return &user.display_name;
    if (name == "name.formatted") return &user.full_name;
    if (name == "name.givenname") return &user.given_name;
    if (name == "name.familyname") return &user.family_name;
    return nullptr;
}

std::string without_schema(std::string name) {
    const std::string schema = lower(kUserSchema) + ":";
    return name.rfind(schema, 0) == 0 ? name.substr(schema.size()) : name;
}

/// Sets one attribute; null clears it.
std::string set(User& user, const std::string& name, const json& value) {
    if (name == "active") {
        const auto active = read_flag(value);
        if (!active) return "'active' must be true or false";
        user.active = *active;
        return {};
    }
    if (std::string* field = text_field(user, name)) {
        if (!value.is_null() && !is_text(value)) return "'" + name + "' must be a text of up to 1000 bytes without line breaks";
        *field = value.is_null() ? std::string() : value.get<std::string>();
        return {};
    }
    if (name == "name" && value.is_object()) {
        for (const auto& [part, content] : value.items()) {
            if (auto problem = set(user, "name." + lower(part), content); !problem.empty()) return problem;
        }
        return {};
    }
    if (name == "emails") {
        if (value.is_null()) user.emails.clear();
        else if (!read_emails(value, user.emails)) return "'emails' must be a list of up to 20 addresses";
        return {};
    }
    // Only the main address matters, so changes of a private one are left out
    if (name.find("type eq \"") != std::string::npos && name.find("type eq \"work\"") == std::string::npos) return {};
    if (name.rfind("emails[", 0) == 0 && name.size() > 7 && name.substr(name.size() - 7) == "].value") {
        if (value.is_null()) {
            if (!user.emails.empty()) user.emails.erase(user.emails.begin());
            return {};
        }
        if (!is_text(value)) return "An email address must be a text";
        if (user.emails.empty()) user.emails.emplace_back();
        user.emails.front() = value.get<std::string>();
    }
    return {};  // Providers send much more, such as phone numbers. SnapLLM neither needs nor keeps it
}

std::string check(const User& user) { return user.user_name.empty() ? "'userName' is missing" : ""; }

std::string time_text(int64_t seconds) {
    const auto time = static_cast<std::time_t>(seconds);
    std::tm parts{};
#ifdef _WIN32
    const bool valid = gmtime_s(&parts, &time) == 0;
#else
    const bool valid = gmtime_r(&time, &parts) != nullptr;
#endif
    char text[40]{};
    return valid && std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts) > 0 ? text : "1970-01-01T00:00:00Z";
}

/// The next word or quoted text of a filter.
std::optional<std::string> next_part(std::string_view& text, bool& quoted) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    quoted = !text.empty() && text.front() == '"';
    if (text.empty()) return std::nullopt;
    size_t end = 0;
    if (quoted) {
        for (end = 1; end < text.size() && text[end] != '"'; ++end) {
            if (text[end] == '\\') ++end;
        }
        if (end >= text.size()) return std::nullopt;
        const json value = json::parse(text.substr(0, end + 1), nullptr, false);
        text.remove_prefix(end + 1);
        return value.is_string() ? std::optional(value.get<std::string>()) : std::nullopt;
    }
    // emails[type eq "work"].value has spaces inside
    bool inside = false;
    while (end < text.size() && (inside || text[end] != ' ')) {
        if (text[end] == '[') inside = true;
        if (text[end] == ']') inside = false;
        ++end;
    }
    std::string word(text.substr(0, end));
    text.remove_prefix(end);
    return word;
}

}  // namespace

bool same_name(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return lower(x) == lower(y); });
}

const User* find_account(const std::vector<User>& users, const Identifiers& person, const std::string& linked) {
    const auto has_id = [&](const User& user) {
        return !user.external_id.empty() &&
               std::find(person.permanent.begin(), person.permanent.end(), user.external_id) != person.permanent.end();
    };
    const auto is_name = [&](const std::string& text) {
        return !text.empty() && std::any_of(person.names.begin(), person.names.end(), [&](const auto& name) { return same_name(name, text); });
    };
    const User* by_id = nullptr;
    const User* by_link = nullptr;
    const User* by_name = nullptr;
    const User* by_email = nullptr;
    for (const auto& user : users) {
        // Of several, one that is active: an address can go to a new account when somebody leaves
        if (has_id(user) && (!by_id || (user.active && !by_id->active))) by_id = &user;
        if (!linked.empty() && user.id == linked) by_link = &user;
        if (is_name(user.user_name) && (!by_name || (user.active && !by_name->active))) by_name = &user;
        if (std::any_of(user.emails.begin(), user.emails.end(), is_name) && (!by_email || (user.active && !by_email->active))) by_email = &user;
    }
    return by_id ? by_id : by_link ? by_link : by_name ? by_name : by_email;
}

size_t size_of(const User& user) {
    size_t bytes = 500;  // Names of the fields, and the times
    for (const auto* text : {&user.user_name, &user.external_id, &user.display_name, &user.full_name, &user.given_name, &user.family_name}) bytes += text->size();
    for (const auto& email : user.emails) bytes += email.size() + 10;
    return bytes;
}

std::string read_user(const json& body, User& user) {
    if (!body.is_object()) return "The request must be a JSON object";
    User result;
    result.id = user.id;
    result.active = user.active;
    result.created_at = user.created_at;
    result.changed_at = user.changed_at;
    for (const auto& [name, value] : body.items()) {
        if (auto problem = set(result, without_schema(lower(name)), value); !problem.empty()) return problem;
    }
    if (auto problem = check(result); !problem.empty()) return problem;
    user = std::move(result);
    return {};
}

std::string patch_user(const json& body, User& user) {
    const json operations = body.is_object() ? body.value("Operations", body.value("operations", json())) : json();
    if (!operations.is_array() || operations.empty() || operations.size() > kMaxOperations) {
        return "'Operations' must be a list of 1 to 100 changes";
    }
    User result = user;
    for (const auto& operation : operations) {
        const json op = operation.is_object() ? operation.value("op", json()) : json();
        const std::string what = op.is_string() ? lower(op.get_ref<const std::string&>()) : "";
        if (what != "add" && what != "replace" && what != "remove") return "'op' must be add, replace or remove";
        const json path = operation.value("path", json());
        if (!path.is_null() && !is_text(path)) return "'path' must be a text";
        const std::string name = path.is_null() ? "" : without_schema(lower(path.get_ref<const std::string&>()));
        const json value = what == "remove" ? json() : operation.value("value", json());
        if (name.empty()) {
            if (what == "remove") return "'remove' needs a 'path'";
            if (!value.is_object()) return "Without a 'path', 'value' must be an object";
            for (const auto& [field, content] : value.items()) {
                if (auto problem = set(result, without_schema(lower(field)), content); !problem.empty()) return problem;
            }
        } else if (auto problem = set(result, name, value); !problem.empty()) {
            return problem;
        }
    }
    if (auto problem = check(result); !problem.empty()) return problem;
    user = std::move(result);
    return {};
}

std::optional<std::function<bool(const User&)>> read_filter(std::string_view text) {
    std::vector<std::pair<std::string, std::string>> conditions;
    while (true) {
        bool quoted = false;
        const auto name = next_part(text, quoted);
        if (!name || quoted) return std::nullopt;
        const auto op = next_part(text, quoted);
        if (!op || quoted || lower(*op) != "eq") return std::nullopt;
        const auto value = next_part(text, quoted);
        std::string field = without_schema(lower(*name));
        if (field == "emails" || field.rfind("emails[", 0) == 0) field = "emails.value";
        const bool flag = field == "active";
        static constexpr std::string_view kKnown[] = {"id", "active", "username", "externalid", "displayname", "emails.value"};
        if (!value || (!quoted && !(flag && read_flag(json(*value)))) ||
            std::find(std::begin(kKnown), std::end(kKnown), field) == std::end(kKnown)) return std::nullopt;
        conditions.emplace_back(std::move(field), flag ? lower(*value) : *value);
        const auto more = next_part(text, quoted);
        if (!more) break;
        if (quoted || lower(*more) != "and" || conditions.size() >= kMaxConditions) return std::nullopt;
    }
    return [conditions = std::move(conditions)](const User& user) {
        return std::all_of(conditions.begin(), conditions.end(), [&](const auto& condition) {
            const std::string& name = condition.first;
            const std::string& value = condition.second;
            if (name == "id") return user.id == value;
            if (name == "externalid") return user.external_id == value;
            if (name == "active") return user.active == (value == "true");
            if (name == "username") return same_name(user.user_name, value);
            if (name == "displayname") return same_name(user.display_name, value);
            return std::any_of(user.emails.begin(), user.emails.end(), [&](const auto& email) { return same_name(email, value); });
        });
    };
}

json user_json(const User& user, const std::string& base) {
    json result = {{"schemas", json::array({kUserSchema})},
                   {"id", user.id},
                   {"userName", user.user_name},
                   {"active", user.active},
                   {"meta", {{"resourceType", "User"}, {"created", time_text(user.created_at)},
                             {"lastModified", time_text(user.changed_at)}, {"location", base + "/Users/" + user.id}}}};
    if (!user.external_id.empty()) result["externalId"] = user.external_id;
    if (!user.display_name.empty()) result["displayName"] = user.display_name;
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, const std::string&>>{
             {"formatted", user.full_name}, {"givenName", user.given_name}, {"familyName", user.family_name}}) {
        if (!value.empty()) result["name"][name] = value;
    }
    for (size_t i = 0; i < user.emails.size(); ++i) {
        result["emails"].push_back({{"value", user.emails[i]}, {"type", i == 0 ? "work" : "other"}, {"primary", i == 0}});
    }
    return result;
}

json list_json(json resources, size_t total, size_t start) {
    const size_t here = resources.size();
    return {{"schemas", json::array({"urn:ietf:params:scim:api:messages:2.0:ListResponse"})}, {"totalResults", total},
            {"startIndex", start}, {"itemsPerPage", here}, {"Resources", std::move(resources)}};
}

json error_json(int status, const std::string& detail, const std::string& type) {
    json result = {{"schemas", json::array({"urn:ietf:params:scim:api:messages:2.0:Error"})}, {"status", std::to_string(status)}, {"detail", detail}};
    if (!type.empty()) result["scimType"] = type;
    return result;
}

json about_json(std::string_view what, const std::string& base) {
    const auto location = [&](const std::string& type, const std::string& path) {
        return json{{"resourceType", type}, {"location", base + path}};
    };
    if (what == "ServiceProviderConfig") {
        return {{"schemas", json::array({"urn:ietf:params:scim:schemas:core:2.0:ServiceProviderConfig"})},
                {"patch", {{"supported", true}}},
                {"bulk", {{"supported", false}, {"maxOperations", 0}, {"maxPayloadSize", 0}}},
                {"filter", {{"supported", true}, {"maxResults", 200}}},
                {"changePassword", {{"supported", false}}},
                {"sort", {{"supported", false}}},
                {"etag", {{"supported", false}}},
                {"authenticationSchemes", json::array({{{"type", "oauthbearertoken"}, {"name", "Token"}, {"description", "The token from the Single Sign-On page"}}})},
                {"meta", location("ServiceProviderConfig", "/ServiceProviderConfig")}};
    }
    if (what == "ResourceTypes") {
        return list_json(json::array({{{"schemas", json::array({"urn:ietf:params:scim:schemas:core:2.0:ResourceType"})}, {"id", "User"}, {"name", "User"},
                           {"endpoint", "/Users"}, {"schema", kUserSchema}, {"meta", location("ResourceType", "/ResourceTypes/User")}}}), 1, 1);
    }
    const auto field = [](const char* name, const char* type, bool required, const char* unique) {
        return json{{"name", name}, {"type", type}, {"multiValued", false}, {"required", required}, {"caseExact", false},
                    {"mutability", "readWrite"}, {"returned", "default"}, {"uniqueness", unique}};
    };
    json name = field("name", "complex", false, "none");
    name["subAttributes"] = {field("formatted", "string", false, "none"), field("givenName", "string", false, "none"),
                             field("familyName", "string", false, "none")};
    json emails = field("emails", "complex", false, "none");
    emails["multiValued"] = true;
    emails["subAttributes"] = {field("value", "string", false, "none"), field("type", "string", false, "none"),
                               field("primary", "boolean", false, "none")};
    return list_json(json::array({{{"schemas", json::array({"urn:ietf:params:scim:schemas:core:2.0:Schema"})}, {"id", kUserSchema}, {"name", "User"},
                       {"attributes", {field("userName", "string", true, "server"), field("displayName", "string", false, "none"),
                                       field("active", "boolean", false, "none"), name, emails}},
                       {"meta", location("Schema", std::string("/Schemas/") + kUserSchema)}}}), 1, 1);
}

json stored(const User& user) {
    return {{"id", user.id}, {"user_name", user.user_name}, {"external_id", user.external_id}, {"display_name", user.display_name},
            {"full_name", user.full_name}, {"given_name", user.given_name}, {"family_name", user.family_name}, {"emails", user.emails},
            {"active", user.active}, {"created_at", user.created_at}, {"changed_at", user.changed_at}};
}

User from_stored(const json& item) {
    return {item.at("id").get<std::string>(), item.at("user_name").get<std::string>(), item.at("external_id").get<std::string>(),
            item.at("display_name").get<std::string>(), item.at("full_name").get<std::string>(), item.at("given_name").get<std::string>(),
            item.at("family_name").get<std::string>(), item.at("emails").get<std::vector<std::string>>(), item.at("active").get<bool>(),
            item.at("created_at").get<int64_t>(), item.at("changed_at").get<int64_t>()};
}

}  // namespace snapllm::scim
