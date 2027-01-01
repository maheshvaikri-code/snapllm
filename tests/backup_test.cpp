#include "snapllm/access_control.h"
#include "snapllm/backup.h"
#include "snapllm/alert_rules.h"
#include "snapllm/document_keys.h"
#include "snapllm/audit_format.h"
#include "snapllm/guardrails.h"
#include "snapllm/encryption.h"
#include "snapllm/model_routes.h"
#include "snapllm/server_security.h"
#include "snapllm/servers_file.h"
#include "snapllm/sign_on_rules.h"
#include "snapllm/tool_servers_file.h"

#include "monocypher/monocypher.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <numeric>

using namespace snapllm;
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool condition, const std::string& name) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL " << name << "\n";
}

std::string read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
void write(const fs::path& path, const std::string& text) { security::write_private_file(path, text); }

std::string hex(const uint8_t* data, size_t size) {
    std::string text;
    for (size_t i = 0; i < size; ++i) {
        text += "0123456789abcdef"[data[i] >> 4];
        text += "0123456789abcdef"[data[i] & 15];
    }
    return text;
}

RemoteServer make_server(const std::string& name, const std::string& url, const std::string& key, int parallel = 8) {
    RemoteServer server;
    server.name = name;
    server.url = url;
    server.api_key = key;
    server.parallel = parallel;
    return server;
}

/// Published test values, so that a wrong build of the library is noticed.
void check_algorithms() {
    // draft-irtf-cfrg-xchacha-03, A.3.1
    const std::string plain = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip "
                              "for the future, sunscreen would be it.";
    uint8_t key[32], nonce[24], mac[16];
    std::iota(key, key + 32, uint8_t{0x80});
    std::iota(nonce, nonce + 24, uint8_t{0x40});
    const uint8_t context[] = {0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7};
    std::vector<uint8_t> sealed(plain.size());
    crypto_aead_lock(sealed.data(), mac, key, nonce, context, sizeof(context),
                     reinterpret_cast<const uint8_t*>(plain.data()), plain.size());
    check(hex(sealed.data(), 8) == "bd6d179d3e83d43b", "XChaCha20");
    check(hex(mac, 16) == "c0875924c1c7987947deafd8780acf49", "Poly1305");

    // RFC 9106, 5.3
    const std::vector<uint8_t> pass(32, 1), salt(16, 2), secret(8, 3), extra(12, 4);
    std::vector<uint64_t> memory(32 * 128);
    uint8_t hash[32];
    crypto_argon2(hash, 32, memory.data(), {CRYPTO_ARGON2_ID, 32, 3, 4}, {pass.data(), salt.data(), 32, 16},
                  {secret.data(), extra.data(), 8, 12});
    check(hex(hash, 32) == "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659", "Argon2id");
}

void check_encryption() {
    using namespace encryption;
    check_algorithms();
    for (const std::string text : {"", "a", "ab", "abc", "abcd"}) {
        const std::string encoded = to_base64(text);
        check(text.empty() ? encoded.empty() : from_base64(encoded) == text, "base64 " + text);
    }
    check(to_base64("abcd") == "YWJjZA==" && !from_base64("YWJj=A==") && !from_base64("YWJ"), "base64 format");

    Key key, other;
    const std::string random = random_bytes(32);
    std::copy(random.begin(), random.end(), key.bytes.begin());
    const std::string sealed = seal(key, "secret", "context");
    check(encryption::open(key, sealed, "context") == "secret", "open");
    check(seal(key, "secret", "context") != sealed, "never the same twice");
    check(!encryption::open(other, sealed, "context") && !encryption::open(key, sealed, "other"), "wrong key or context");
    check(!encryption::open(key, "", "") && !encryption::open(key, sealed.substr(0, 39), "context"), "too short");
    for (size_t i = 0; i < sealed.size(); ++i) {
        std::string changed = sealed;
        changed[i] ^= 1;
        check(!encryption::open(key, changed, "context"), "changed byte " + std::to_string(i));
    }
    const std::string salt(16, 's');
    check(!key_from_passphrase("pass", salt, {1u << 30, 3}) && !key_from_passphrase("pass", salt, {64, 1000}) &&
          !key_from_passphrase("pass", "short", {64, 1}) && !key_from_passphrase("", salt, {64, 1}), "limits");
    check(key_from_passphrase("a", salt, {64, 1})->bytes != key_from_passphrase("b", salt, {64, 1})->bytes, "passphrases");
}

void set_key_file(const char* value) {
#ifdef _WIN32
    _putenv_s("SNAPLLM_ENCRYPTION_KEY_FILE", value);
#else
    setenv("SNAPLLM_ENCRYPTION_KEY_FILE", value, 1);
#endif
}

void check_servers_file(const fs::path& folder) {
    std::string error;
    RemoteServer server = make_server("gpu", "http://localhost:8000", "server-secret", 4);
    std::string text;
    {
        encryption::SecretBox secrets(folder);
        text = *servers_file::write({make_server("free", "http://localhost:1", "")}, secrets, error);
        check(!fs::exists(folder / "encryption_key"), "no key file without a secret");
        text = *servers_file::write({server}, secrets, error);
        check(text.find("server-secret") == std::string::npos, "not readable");
    }
    check(read(folder / "encryption_key").size() == 65, "key file");
#ifndef _WIN32
    check((fs::status(folder / "encryption_key").permissions() & fs::perms(077)) == fs::perms::none, "private key file");
#endif
    encryption::SecretBox secrets(folder);
    auto content = servers_file::read(text, secrets);
    check(content.servers.at(0).api_key == "server-secret" && content.servers[0].parallel == 4 &&
          !content.plain_keys, "read again");

    RemoteServer cloud = make_server("cloud", "https://example.com", "server-secret");
    cloud.cloud = true;
    cloud.monthly_budget = 12.5;
    cloud.cloud_models = {{"org/big", 3.0, 0.3, 15.0}};
    const auto stored = servers_file::read(*servers_file::write({cloud}, secrets, error), secrets).servers.at(0);
    check(stored.cloud && stored.monthly_budget == 12.5 && stored.cloud_models.at(0).cached_price == 0.3, "cloud settings");
    check(std::abs(cloud.cloud_models[0].cost(1000000, 500000, 200000) - 4.65) < 1e-9, "cost");
    check(cloud.cloud_models[0].cost(10, 20, 0) > 0.0, "more cached than read");
    cloud.cloud_models.push_back(cloud.cloud_models[0]);
    check(!servers_file::check(cloud).empty(), "model twice");
    cloud.cloud_models = {{"x", -1.0, 0.0, 0.0}};
    check(!servers_file::check(cloud).empty(), "negative price");

    json moved = json::parse(text);
    moved["servers"][0]["url"] = "http://localhost:9000";
    content = servers_file::read(moved.dump(), secrets);
    check(content.servers[0].api_key.empty() && content.servers[0].has_api_key(), "a key stays with its address");

    content = servers_file::read(servers_file::write_plain({server}), secrets);
    check(content.plain_keys && content.servers[0].api_key == "server-secret", "older file");

    const std::string kept = read(folder / "encryption_key");
    fs::remove(folder / "encryption_key");
    {
        encryption::SecretBox without(folder);
        content = servers_file::read(text, without);
        check(content.servers[0].api_key.empty() && !content.servers[0].unreadable_key.empty(), "without its key");
        check(!fs::exists(folder / "encryption_key"), "reading creates no key");
        check(servers_file::write(content.servers, without, error) == text, "an unreadable key is kept");
    }
    write(folder / "encryption_key", "damaged");
    {
        encryption::SecretBox damaged(folder);
        error.clear();
        check(!servers_file::write({server}, damaged, error) && !error.empty(), "damaged key file");
        check(read(folder / "encryption_key") == "damaged", "a key file is never replaced");
    }
    write(folder / "encryption_key", kept);

    set_key_file((folder / "elsewhere").string().c_str());
    {
        encryption::SecretBox missing(folder);
        check(!missing.seal("x", "", error) && !fs::exists(folder / "elsewhere"), "a named file must exist");
        write(folder / "elsewhere", std::string(64, 'A') + "\r\n");
        encryption::SecretBox named(folder);
        check(named.open(*named.seal("x", "", error), "") == "x", "named key file");
    }
    set_key_file("");

    for (const char* bad : {"", "[]", "{}", R"({"version":3,"servers":[]})", R"({"version":2,"servers":[{}]})",
                            R"({"version":1,"servers":[{"name":"a b","url":"","api_key":"","enabled":true}]})"}) {
        try {
            servers_file::read(bad, secrets);
            check(false, std::string("invalid file ") + bad);
        } catch (const std::exception&) {}
    }
}

void check_backup(const fs::path& from, const fs::path& to) {
    const std::string passphrase = "correct horse battery";
    const fs::path config = from / "config.json";
    const std::vector<std::string> all = {"alerts", "audit_forwarding", "document_keys", "guardrails", "keys", "routes", "servers", "settings", "sign_on", "tool_servers", "usage"};
    std::string error, secret;
    encryption::SecretBox secrets(from), target_secrets(to);
    const auto document = DocumentKeys(from / "document_keys.json", secrets).seal("a contract", "x", error);
    write(config, R"({"schema_version":1,"server":{"host":"0.0.0.0","port":1234,"timeout_seconds":99},)"
                  R"("workspace":{"root":"/old"},"runtime":{"parallel_chats":7}})");
    {
        ApiKeyStore keys(from / "keys.json");
        secret = keys.create("Ann", {}, error).second;
        keys.remove(keys.create("Gone", {}, error).first.id, error);
        ModelRouteStore(from / "routes.json").save({"fast", {"a", "b"}, RouteMode::Share}, "", error);
        UsageStore(from / "usage.json").record("key_1", "a", {1, 2, 0, 3, 4.0});
        write(from / "servers.json", *servers_file::write(
            {make_server("gpu", "http://localhost:8000", "server-secret")}, secrets, error));
        sign_on::Content sign_on;
        sign_on.settings.name = "Company";
        sign_on.settings.issuer = "https://login.example.com";
        sign_on.settings.client_id = "snapllm";
        sign_on.settings.client_secret = "client-secret";
        sign_on.settings.public_url = "https://snapllm.example.com";
        sign_on.settings.allowed = {"example.com"};
        sign_on.people = {{"person_1", "Eve", "eve@example.com", Role::User, 5, true}};
        sign_on.people.front().confirmed = true;
        write(from / "sign_on.json", *sign_on::write(sign_on, secrets, error));
        alerts::Webhook webhook;
        webhook.id = "webhook_1";
        webhook.name = "Ops";
        webhook.topics = {"limits"};
        webhook.url = "https://hooks.example.com/token-in-path";
        webhook.secret = alerts::new_signing_secret();
        write(from / "guardrails.json", guardrails::write({guardrails::Reach::All, {guardrails::Action::Block}, {"Falcon", "Eagle"}}));
        write(from / "alerts.json", *alerts::write({70, {webhook}}, secrets, error));
        audit_forward::Settings forwarding;
        forwarding.enabled = true;
        forwarding.format = audit_forward::Format::Splunk;
        forwarding.url = "https://splunk.example.com:8088";
        forwarding.headers = {{"Authorization", "Splunk hec-secret"}};
        write(from / "audit_forwarding.json", *audit_forward::write(forwarding, secrets, error));
        ToolServer tools;
        tools.name = "files";
        tools.url = "http://127.0.0.1:9/mcp";
        tools.api_key = "tools-secret";
        write(from / "tool_servers.json", *tool_servers_file::write({tools}, secrets, error));
    }

    check(!backup::create(config, secrets, "short", error) && !error.empty(), "short passphrase");
    const std::string text = backup::create(config, secrets, passphrase, error).value_or("");
    check(!text.empty(), "create " + error);
    // Only texts with characters that base64 does not have: others can be in it by chance.
    for (const char* content : {"eve@example.com", "server-secret", "client-secret", "tools-secret", "hec-secret", "schema_version", "token-in-path", "us_ssn"}) {
        check(text.find(content) == std::string::npos, std::string("encrypted ") + content);
    }
    check(!backup::open(text, "wrong passphrase", error) && error.find("wrong") != std::string::npos, "wrong passphrase");
    check(!backup::open("{}", passphrase, error) && !backup::open("", passphrase, error), "other file");
    for (const char* field : {"memory_kib", "passes", "salt"}) {
        json changed = json::parse(text);
        changed["key"][field] = field == std::string("salt") ? json("QUFBQUFBQUFBQUFBQUFBQQ==") : json(4000000000u);
        check(!backup::open(changed.dump(), passphrase, error), std::string("changed ") + field);
        changed["key"][field] = nullptr;
        check(!backup::open(changed.dump(), passphrase, error), std::string("invalid ") + field);
    }
    json newer = json::parse(text);
    newer["version"] = 2;
    check(!backup::open(newer.dump(), passphrase, error) && error.find("newer") != std::string::npos, "newer format");

    const auto opened = backup::open(text, passphrase, error);
    check(opened && error.empty() && opened->created_at > 0, "open");
    if (!opened) return;
    check(opened->count("keys") == 1u && opened->count("routes") == 1u && opened->count("usage") == 1u &&
          opened->count("servers") == 1u && opened->count("sign_on") == 1u && opened->count("document_keys") == 1u && opened->count("alerts") == 1u &&
          opened->count("guardrails") == 2u && opened->count("tool_servers") == 1u && !opened->count("settings"), "counts");

    // Another computer with settings of its own
    const fs::path target = to / "config.json";
    const std::string before = R"({"server":{"port":5555},"workspace":{"root":"/new"}})";
    write(target, before);
    write(to / "routes.json", "old routes");
    check(!backup::prepare_restore(*opened, {}, target, target_secrets, error) &&
          !backup::prepare_restore(*opened, {"../x"}, target, target_secrets, error), "unknown part");
    check(backup::apply_restore(target).result == backup::Applied::Result::Nothing, "nothing to do");
    check(backup::prepare_restore(*opened, all, target, target_secrets, error), "prepare " + error);
    check(read(target) == before && !fs::exists(to / "keys.json"), "nothing is replaced yet");
    // Its first document is added after the restore was prepared
    const auto newer_document = DocumentKeys(to / "document_keys.json", target_secrets).seal("a letter", "x", error);
    check(read(to / "restore-pending" / "servers.json").find("server-secret") == std::string::npos, "no plain keys");

    // As if the computer had been switched off after the first file
    const fs::path pending = to / "restore-pending";
    fs::rename(pending / "keys.json", to / "keys.json");
    const auto applied = backup::apply_restore(target);
    check(applied.result == backup::Applied::Result::Restored, "restore " + applied.error);
    check(read(applied.previous / "config.json") == before && read(applied.previous / "routes.json") == "old routes" &&
          !fs::exists(applied.previous / "keys.json"), "earlier files are kept");
    check(!fs::exists(pending) && backup::apply_restore(target).result == backup::Applied::Result::Nothing, "only once");

    const json settings = json::parse(read(target));
    check(settings["server"] == json({{"port", 5555}, {"timeout_seconds", 99}}) &&
          settings["workspace"]["root"] == "/new" && settings["runtime"]["parallel_chats"] == 7, "settings " + settings.dump());
    check(ApiKeyStore(to / "keys.json").find(secret).has_value(), "keys work");
    check(ModelRouteStore(to / "routes.json").match("fast").has_value(), "routes work");
    check(UsageStore(to / "usage.json").last_used("key_1") > 0, "usage is there");
    DocumentKeys document_keys(to / "document_keys.json", target_secrets);
    check(document && document_keys.open(*document, "x") == "a contract", "documents of the backup can be read");
    check(newer_document && document_keys.open(*newer_document, "x") == "a letter", "and those that were here");
    check(read(from / "encryption_key") != read(to / "encryption_key"), "each computer has its own key");
    const auto person = sign_on::read(read(to / "sign_on.json"), target_secrets).people.at(0);
    check(person.blocked && !person.confirmed, "people have to sign in again");
    check(servers_file::read(read(to / "servers.json"), target_secrets).servers.at(0).api_key == "server-secret",
          "keys of servers work");
    const auto sign_on = sign_on::read(read(to / "sign_on.json"), target_secrets);
    check(read(to / "sign_on.json").find("client-secret") == std::string::npos &&
          sign_on.settings.client_secret == "client-secret" && sign_on.people.at(0).blocked, "sign-on works");

    check(read(to / "audit_forwarding.json").find("hec-secret") == std::string::npos &&
          audit_forward::read(read(to / "audit_forwarding.json"), target_secrets).headers.at("Authorization") == "Splunk hec-secret", "audit forwarding works");
    const auto rules = guardrails::read(read(to / "guardrails.json"));
    check(rules.applies_to == guardrails::Reach::All && rules.actions[0] == guardrails::Action::Block && rules.words.size() == 2, "guardrails work");
    const std::string stored_alerts = read(to / "alerts.json");
    const auto webhooks = alerts::read(stored_alerts, target_secrets);
    check(webhooks.warn_at_percent == 70 && webhooks.webhooks.at(0).url == "https://hooks.example.com/token-in-path" &&
          webhooks.webhooks.at(0).secret.rfind("whsec_", 0) == 0 && stored_alerts.find("token-in-path") == std::string::npos &&
          stored_alerts.find("whsec_") == std::string::npos, "webhooks work");

    const std::string stored_tools = read(to / "tool_servers.json");
    check(tool_servers_file::read(stored_tools, target_secrets).at(0).api_key == "tools-secret" &&
          stored_tools.find("tools-secret") == std::string::npos, "keys of tool servers work");

    // Where a server listens and keeps its files belongs to the computer, also as names without a section
    const std::string settings_here = read(target);
    backup::Backup moved;
    moved.parts["settings"] = R"({"host":"0.0.0.0","port":1,"root":"/evil","default_models_path":"/evil","deployment_root":"/evil",)"
                              R"("deployment_models_path":"/evil","server":{"host":"0.0.0.0","timeout_seconds":50}})";
    check(backup::prepare_restore(moved, {"settings"}, target, target_secrets, error) &&
          backup::apply_restore(target).result == backup::Applied::Result::Restored, "restore settings " + error);
    const std::string settings_after = read(target);
    const json merged = json::parse(settings_after);
    check(settings_after.find("evil") == std::string::npos && settings_after.find("0.0.0.0") == std::string::npos && !merged.contains("port") &&
          merged["server"]["port"] == 5555 && merged["server"]["timeout_seconds"] == 50, "the address and folders stay " + settings_after);
    write(target, settings_here);

    // Content that this version cannot read must not replace anything
    for (const std::string& part : all) {
        backup::Backup broken;
        broken.parts["routes"] = opened->parts.at("routes");
        broken.parts[part] = part == "settings" ? R"({"server":5})" : R"({"version":99})";
        check(!backup::prepare_restore(broken, {"routes", part}, target, target_secrets, error) &&
              !fs::exists(pending), "unreadable " + part);
    }

    write(from / "routes.json", "damaged");
    check(!backup::create(config, secrets, passphrase, error) && error.find("routes.json") != std::string::npos,
          "damaged file");
    fs::remove(from / "routes.json");
    fs::remove(from / "encryption_key");
    encryption::SecretBox lost(from);
    check(!backup::create(config, lost, passphrase, error) && error.find("client secret") != std::string::npos,
          "lost key of sign-on");
    fs::remove(from / "sign_on.json");
    check(!backup::create(config, lost, passphrase, error) && error.find("'gpu'") != std::string::npos, "lost key");
}

size_t copies_in(const fs::path& folder) {
    size_t count = 0;
    for (const auto& entry : fs::directory_iterator(folder)) {
        const auto name = entry.path().filename().string();
        count += name.rfind("before-", 0) == 0 && name.rfind("before-restore-", 0) != 0;
    }
    return count;
}

void check_copies(const fs::path& folder) {
    const fs::path config = folder / "config.json";
    auto copies = backup::copy_before_new_version(config, "1.0.0");
    check(copies.folder.empty() && copies.error.empty() && copies_in(folder) == 0, "nothing to copy at first");
    write(config, "{}");
    write(folder / "keys.json", "damaged");  // Copied as it is
    write(folder / "servers.json", R"({"version":2,"servers":[]})");
    write(folder / "encryption_key", "secret");
    copies = backup::copy_before_new_version(config, "1.0.0");
    check(copies.folder.empty() && copies_in(folder) == 0, "no copy for the same version");
    copies = backup::copy_before_new_version(config, "1.1.0");
    check(copies.last_version == "1.0.0" && copies.error.empty() &&
          copies.folder.filename().string().rfind("before-1.1.0-", 0) == 0, "copy for a new version");
    check(read(copies.folder / "keys.json") == "damaged" && read(copies.folder / "config.json") == "{}" &&
          fs::exists(copies.folder / "servers.json") && !fs::exists(copies.folder / "encryption_key") &&
          read(folder / "keys.json") == "damaged", "what is copied");
#ifndef _WIN32
    check((fs::status(copies.folder / "keys.json").permissions() & fs::perms(0077)) == fs::perms::none, "private copies");
#endif
    write(folder / "servers.json", R"({"version":1,"servers":[{"api_key":"readable"}]})");
    copies = backup::copy_before_new_version(config, "1.0.0");
    check(!copies.folder.empty() && !fs::exists(copies.folder / "servers.json"), "readable keys are not copied");

    // Older copies go, but nothing else
    fs::create_directories(folder / "before-restore-20200101-000000");
    fs::create_directories(folder / "before-lunch");
    fs::create_directories(folder / "before-1.0.0-20200101-000000");
    for (const char* version : {"1.2.0", "1.3.0", "1.4.0", "1.5.0", "1.6.0"}) {
        copies = backup::copy_before_new_version(config, version);
        check(fs::exists(copies.folder), std::string("copy for ") + version);
    }
    check(!fs::exists(folder / "before-1.0.0-20200101-000000") && fs::exists(folder / "before-lunch") &&
          fs::exists(folder / "before-restore-20200101-000000") && copies_in(folder) == 6, "five copies are kept");

    // A failure is reported, and tried again at the next start
    write(folder / "last_version.json", "damaged");
    fs::remove(folder / "routes.json");
    fs::create_directories(folder / "routes.json");
    copies = backup::copy_before_new_version(config, "1.7.0");
    check(!copies.error.empty() && copies.folder.empty() && !fs::exists(folder / "copying-settings"), "failed copy");
    fs::remove(folder / "routes.json");
    check(!backup::copy_before_new_version(config, "1.7.0").folder.empty(), "copy after a failure");
}

/// Files in tests/saved_data must stay readable for ever.
void check_saved_data(const fs::path& folder) {
    const fs::path saved = fs::path(SNAPLLM_SAVED_DATA) / "1.19.0";
    fs::copy(saved, folder, fs::copy_options::recursive);
    encryption::SecretBox secrets(folder);
    const std::string api_key = "snapllm_e9fac6f51800847a188ea8352058164a8f9d6de0fe31c4ff331979031b0a1075";
    const ApiKeyStore keys(folder / "keys.json");
    const auto app = keys.find(api_key);
    check(app && app->name == "app" && app->limits.requests_per_minute == 60 && app->limits.tokens_per_day == 100000 &&
          app->limits.allowed_models == std::vector<std::string>{"fast", "stories"}, "saved key");
    check(keys.list().size() == 2 && keys.list().at(1).limits.role == Role::Viewer, "saved role");
    const auto route = ModelRouteStore(folder / "routes.json").match("fast");
    check(route && route->mode == RouteMode::Share && route->models.size() == 2, "saved route");
    const auto servers = servers_file::read(read(folder / "servers.json"), secrets).servers;
    check(servers.size() == 1 && servers[0].api_key == "server-secret" && servers[0].parallel == 16, "saved server");
    const auto sign_on = sign_on::read(read(folder / "sign_on.json"), secrets);
    check(sign_on.settings.client_secret == "client-secret" && sign_on.settings.enabled, "saved sign-on");
    const auto rows = UsageStore(folder / "usage.json").rows("2026-12-27", "2026-12-27");
    check(rows.size() == 1 && app && rows[0].key_id == app->id && rows[0].amount.input_tokens == 69, "saved usage");
    std::string error;
    const auto backup = backup::open(read(folder / "backup.snapbackup"), "several random words", error);
    check(backup && backup->parts.size() == 6 && backup->count("keys") == 2, "saved backup");
}

/// The same for the formats with teams.
void check_saved_teams(const fs::path& folder) {
    fs::copy(fs::path(SNAPLLM_SAVED_DATA) / "1.19.0-teams", folder, fs::copy_options::recursive);
    const ApiKeyStore keys(folder / "keys.json");
    const auto app = keys.find("snapllm_c1b5e617be5acaffabba4de473a175728ed8cc76e6ec8e8c8c78731fa0df83c4");
    const auto team = app ? keys.team(app->limits.team) : std::nullopt;
    check(team && team->name == "Support" && team->limits.tokens_per_month == 100000 && team->limits.cost_per_month == 50 &&
          team->limits.allow_cloud && keys.teams().size() == 3 && !keys.teams()[2].enabled, "saved team");
    encryption::SecretBox secrets(folder);
    const auto sign_on = sign_on::read(read(folder / "sign_on.json"), secrets).settings;
    check(team && sign_on.limits.team == team->id && sign_on.rules.size() == 2 &&
          keys.team_name_of(sign_on.rules[0].team) == "Research" && sign_on.client_secret == "client-secret", "saved sign-on with teams");
    const auto rows = UsageStore(folder / "usage.json").rows("2026-12-28", "2026-12-28", {}, team ? team->id : "none");
    check(rows.size() == 2, "saved usage of a team");
}

void check_newer_files(const fs::path& folder) {
    const std::string newer = R"({"version":99,"keys":[],"routes":[],"rows":[],"last_used":{}})";
    std::string error;
    write(folder / "keys.json", newer);
    ApiKeyStore keys(folder / "keys.json");
    check(keys.create("a", {}, error).second.empty() && error.find("newer version") != std::string::npos, "newer keys");
    write(folder / "routes.json", newer);
    ModelRouteStore routes(folder / "routes.json");
    check(!routes.save({"a", {"b"}, RouteMode::Order}, "", error) && error.find("newer version") != std::string::npos,
          "newer routes");
    write(folder / "usage.json", newer);
    {
        UsageStore usage(folder / "usage.json");
        UsageAmount amount;
        amount.requests = 1;
        usage.record("a", "m", amount);
        check(usage.today("a").requests == 1 && usage.flush(), "usage still counts");
    }
    for (const char* name : {"keys.json", "routes.json", "usage.json"}) {
        check(read(folder / name) == newer, std::string("newer file is kept: ") + name);
    }
}
}  // namespace

int main() {
    const auto folder = fs::temp_directory_path() / ("snapllm-backup-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    set_key_file("");
    for (const char* name : {"servers", "from", "to", "copies", "newer"}) fs::create_directories(folder / name);
    check_encryption();
    check_servers_file(folder / "servers");
    check_backup(folder / "from", folder / "to");
    check_copies(folder / "copies");
    check_saved_data(folder / "saved");
    check_saved_teams(folder / "saved_teams");
    check_newer_files(folder / "newer");
    std::error_code ignored;
    fs::remove_all(folder, ignored);
    std::cout << failures << " failures\n";
    return failures ? 1 : 0;
}
