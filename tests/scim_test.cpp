#undef NDEBUG
#include "snapllm/scim.h"

#include <cassert>
#include <iostream>

using namespace snapllm::scim;
using json = nlohmann::json;

namespace {

json patch(json operations) {
    return {{"schemas", json::array({"urn:ietf:params:scim:api:messages:2.0:PatchOp"})}, {"Operations", std::move(operations)}};
}

User ana() {
    User user;
    const json body = json::parse(
        "{\"schemas\": [\"urn:ietf:params:scim:schemas:core:2.0:User\"], \"userName\": \"Ana@Example.com\", \"externalId\": \"oid-1\","
        " \"name\": {\"givenName\": \"Ana\", \"familyName\": \"Berg\"}, \"displayName\": \"Ana Berg\", \"active\": true, \"groups\": [],"
        " \"password\": \"made-up\", \"emails\": [{\"value\": \"old@example.com\", \"type\": \"home\"},"
        " {\"value\": \"ana@example.com\", \"type\": \"work\", \"primary\": true}], \"phoneNumbers\": [{\"value\": \"1\"}]}");
    assert(read_user(body, user).empty());
    user.id = "account_1";
    return user;
}

void check_reading() {
    User user = ana();
    assert(user.user_name == "Ana@Example.com" && user.external_id == "oid-1" && user.given_name == "Ana" && user.active);
    assert((user.emails == std::vector<std::string>{"ana@example.com", "old@example.com"}));
    const json shown = user_json(user, "https://ai.example.com/scim/v2");
    assert(shown["schemas"].is_array() && shown["schemas"].size() == 1 && shown["emails"].size() == 2);
    assert(shown["meta"]["location"] == "https://ai.example.com/scim/v2/Users/account_1" && !shown.contains("password"));
    assert(shown.dump().find("made-up") == std::string::npos && stored(user).dump().find("made-up") == std::string::npos);
    const User again = from_stored(stored(user));
    assert(stored(again) == stored(user));

    // Leaving out "active" must not give access back
    user.active = false;
    assert(read_user({{"userName", "ana"}}, user).empty() && !user.active && user.id == "account_1" && user.external_id.empty());
    assert(read_user({{"USERNAME", "ana"}, {"active", "True"}}, user).empty() && user.active);

    const User before = user;
    for (const json& bad : {json::object(), json::array(), json{{"userName", ""}}, json{{"userName", 5}}, json{{"userName", "a\nb"}},
                            json{{"userName", std::string(1001, 'x')}}, json{{"userName", "a"}, {"active", nullptr}},
                            json{{"userName", "a"}, {"active", "perhaps"}}, json{{"userName", "a"}, {"active", 0}},
                            json{{"userName", "a"}, {"emails", "x"}}, json{{"userName", "a"}, {"emails", json::array({json{{"value", 5}}})}},
                            json{{"userName", "a"}, {"emails", json::array({nullptr})}},
                            json{{"userName", "a"}, {"name", {{"givenName", 5}}}}}) {
        assert(!read_user(bad, user).empty());
        assert(stored(user) == stored(before));
    }
}

void check_patches() {
    // Microsoft Entra, in its old and its new form, and Okta
    for (const json& change : {json{{"op", "Replace"}, {"path", "active"}, {"value", "False"}}, json{{"op", "replace"}, {"path", "active"}, {"value", false}},
                               json{{"op", "replace"}, {"value", {{"active", false}}}},
                               json{{"op", "Add"}, {"path", "urn:ietf:params:scim:schemas:core:2.0:User:active"}, {"value", false}}}) {
        User user = ana();
        assert(patch_user(patch(json::array({change})), user).empty() && !user.active);
    }
    User user = ana();
    assert(patch_user(patch(json::array({json{{"op", "Replace"}, {"path", "name.familyName"}, {"value", "Holm"}},
                                         json{{"op", "Replace"}, {"path", "emails[type eq \"work\"].value"}, {"value", "ana@example.org"}},
                                         json{{"op", "Add"}, {"path", "title"}, {"value", "Boss"}},
                                         json{{"op", "Remove"}, {"path", "displayName"}},
                                         json{{"op", "Add"}, {"value", {{"name.givenName", "Anna"}, {"userName", "anna"}}}}})), user).empty());
    assert(user.family_name == "Holm" && user.emails.front() == "ana@example.org" && user.display_name.empty() &&
           user.given_name == "Anna" && user.user_name == "anna" && user.active);

    assert(patch_user(patch(json::array({json{{"op", "Remove"}, {"path", "emails[type eq \"other\"].value"}},
                                         json{{"op", "Add"}, {"path", "emails[type eq \"home\"].value"}, {"value", "private@example.com"}}})), user).empty());
    assert(user.emails.front() == "ana@example.org");

    // All or nothing
    const User before = user;
    for (const json& bad : {json::array(), json::array({5}), json::array({json{{"op", "move"}, {"path", "active"}}}),
                            json::array({json{{"op", "remove"}}}), json::array({json{{"op", "replace"}, {"value", false}}}),
                            json::array({json{{"op", "remove"}, {"path", "active"}}}), json::array({json{{"op", "remove"}, {"path", "userName"}}}),
                            json::array({json{{"op", "replace"}, {"path", 5}, {"value", 1}}}),
                            json::array({json{{"op", "replace"}, {"path", "active"}, {"value", false}}, json{{"op", "replace"}, {"path", "active"}, {"value", "x"}}})}) {
        assert(!patch_user(patch(bad), user).empty());
        assert(stored(user) == stored(before));
    }
    assert(!patch_user(json(5), user).empty() && !patch_user(json::object(), user).empty());
}

void check_filters() {
    const User user = ana();
    const auto finds = [&](const char* text) {
        const auto filter = read_filter(text);
        assert(filter);
        return (*filter)(user);
    };
    assert(finds("userName eq \"ana@example.com\"") && finds("USERNAME EQ \"ANA@example.com\"") && !finds("userName eq \"ben\""));
    assert(finds("externalId eq \"oid-1\"") && !finds("externalId eq \"OID-1\"") && finds("id eq \"account_1\""));
    assert(finds("emails[type eq \"work\"].value eq \"old@example.com\"") && finds("emails.value eq \"ana@example.com\""));
    assert(finds("active eq true") && !finds("active eq false") && finds("active eq \"True\" and userName eq \"ana@example.com\""));
    assert(!finds("userName eq \"a\\\"b\"") && !finds("userName eq \"ana@example.com\" and externalId eq \"x\""));
    for (const char* bad : {"", "userName", "userName eq", "userName eq ana", "userName co \"a\"", "title eq \"x\"", "userName eq \"a",
                            "userName eq \"a\\", "userName eq \"a\" or id eq \"b\"", "userName eq \"a\" and", "\"userName\" eq \"a\"",
                            "emails[type eq \"work\" eq \"a\"", "active eq 5"}) {
        assert(!read_filter(bad));
    }
}

void check_people() {
    User one = ana();
    User two = ana();
    two.id = "account_2";
    two.user_name = "ben@example.com";
    two.external_id = "oid-2";
    two.emails.clear();
    std::vector<User> users{one, two};
    const auto id_of = [&](const Identifiers& person, const std::string& linked = "") {
        const User* found = find_account(users, person, linked);
        return found ? found->id : "";
    };
    assert(id_of({{"sub", "oid-2"}, {"other", ""}}) == "account_2" && id_of({{"OID-2"}, {""}}).empty());
    assert(id_of({{"sub"}, {"ANA@example.com"}}) == "account_1" && id_of({{}, {"old@example.com"}}) == "account_1");
    assert(id_of({{"oid-2"}, {"ana@example.com"}}) == "account_2");  // Ids before names

    // Renaming a deactivated account gives nothing back, but a permanent id leads to a new account
    users[0].active = false;
    users[0].user_name = "deleted-1";
    users[0].emails.clear();
    assert(id_of({{"sub"}, {"ana@example.com"}}).empty() && id_of({{"sub"}, {"ana@example.com"}}, "account_1") == "account_1");
    assert(id_of({{"oid-2"}, {"ana@example.com"}}, "account_1") == "account_2" && id_of({{}, {""}}, "account_9").empty());

    // User names count before email addresses, whatever comes first
    users[0] = one;
    users[0].emails = {"ben@example.com"};
    assert(id_of({{"sub"}, {"ben@example.com"}}) == "account_2");

    // The address of somebody who left can go to a new account
    users[0] = one;
    users[0].active = false;
    users[1].emails = {"ana@example.com"};
    assert(id_of({{"sub"}, {"ana@example.com"}}) == "account_1");  // Not while it is still the user name of the old one
    users[0].user_name = "ana.old";
    users[0].emails = {"ana@example.com"};
    assert(id_of({{"sub"}, {"ana@example.com"}}) == "account_2" && id_of({{"sub"}, {"ana@example.com"}}, "account_1") == "account_1");
}

void check_descriptions() {
    const json config = about_json("ServiceProviderConfig", "https://x/scim/v2");
    assert(config["patch"]["supported"] == true && config["authenticationSchemes"].is_array() && config["authenticationSchemes"][0].is_object());
    for (const char* what : {"ResourceTypes", "Schemas"}) {
        const json list = about_json(what, "https://x/scim/v2");
        assert(list["totalResults"] == 1 && list["Resources"].is_array() && list["Resources"][0]["schemas"].is_array());
    }
    const json error = error_json(409, "taken", "uniqueness");
    assert(error["status"] == "409" && error["schemas"].is_array() && error["scimType"] == "uniqueness");
}

}  // namespace

int main() {
    check_reading();
    check_patches();
    check_filters();
    check_people();
    check_descriptions();
    std::cout << "scim_test passed\n";
}
