#include "snapllm/backup.h"

#include "snapllm/access_control.h"
#include "snapllm/alert_rules.h"
#include "snapllm/document_keys.h"
#include "snapllm/guardrails.h"
#include "snapllm/audit_format.h"
#include "snapllm/trace_format.h"
#include "snapllm/model_routes.h"
#include "snapllm/server_security.h"
#include "snapllm/servers_file.h"
#include "snapllm/tool_servers_file.h"
#include "snapllm/sign_on_rules.h"
#include "snapllm/version.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace snapllm::backup {
namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kFormat = "snapllm-backup";
constexpr int kVersion = 1;
constexpr size_t kSaltBytes = 16;
constexpr const char* kPendingFolder = "restore-pending";
constexpr const char* kVersionFile = "last_version.json";
constexpr size_t kKeepCopies = 5;
constexpr const char* kPlanFile = "plan.json";      // Written last: without it there is nothing to restore

struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string file_name(const std::string& part, const fs::path& config_file) {
    return part == "settings" ? config_file.filename().string() : part + ".json";
}

bool is_part(const std::string& name) {
    return std::find(std::begin(kParts), std::end(kParts), name) != std::end(kParts);
}

std::string read_file(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(input), {}};
    if (!input.is_open() || input.bad() || !fs::is_regular_file(path)) throw Failure(path.filename().string() + " could not be read");
    return text;
}

void write_file(const fs::path& path, const std::string& text) {
    if (!security::write_private_file(path, text)) {
        throw Failure(path.filename().string() + " could not be written in " + path.parent_path().string());
    }
}

/// Everything that is needed to find the key, so that it cannot be changed unnoticed.
std::string header_context(const json& header) { return header.dump(); }

/// Settings that belong to a computer and not to its user.
constexpr std::pair<const char*, const char*> kLocalSettings[] = {
    {"server", "host"}, {"server", "port"}, {"workspace", nullptr}};

/// The same without a section, as SnapLLM reads them too.
constexpr const char* kLocalNames[] = {"host", "port", "root", "default_models_path", "deployment_root", "deployment_models_path"};

json without_local_settings(json settings, const json& current) {
    for (const char* name : kLocalNames) {
        settings.erase(name);
        if (current.contains(name)) settings[name] = current[name];
    }
    for (const auto& [section, field] : kLocalSettings) {
        if (!field) {
            settings.erase(section);
            if (current.contains(section)) settings[section] = current[section];
            continue;
        }
        const bool here = current.contains(section) && current[section].is_object() &&
                          current[section].contains(field);
        if (settings.contains(section) && settings[section].is_object()) settings[section].erase(field);
        if (here) settings[section][field] = current[section][field];
    }
    return settings;
}

std::string timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &now);
#else
    localtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &parts);
    return text;
}

/// Checks a part with the code that will read it, and returns what to store.
std::string checked(const std::string& part, const std::string& content, const fs::path& folder,
                    const fs::path& config_file, encryption::SecretBox& secrets) {
    const fs::path file = folder / file_name(part, config_file);
    const Failure invalid("The backup has " + part + " that this version of SnapLLM cannot read");
    if (part == "settings") {
        json settings = json::parse(content, nullptr, false);
        if (!settings.is_object()) throw invalid;
        std::error_code error;
        json current = fs::exists(config_file, error)
            ? json::parse(read_file(config_file), nullptr, false) : json::object();
        if (!current.is_object()) current = json::object();
        for (const char* section : {"server", "workspace", "runtime"}) {
            if (settings.contains(section) && !settings[section].is_object()) throw invalid;
        }
        return without_local_settings(std::move(settings), current).dump(2) + "\n";
    }
    if (part == "servers") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = servers_file::write(servers_file::read(content, secrets).servers, secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "sign_on") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            auto sign_on = sign_on::read(content, secrets);
            sign_on::forget_sign_ins(sign_on);
            stored = sign_on::write(sign_on, secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "alerts") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = alerts::write(alerts::read(content, secrets), secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "traces") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = traces::write(traces::read(content, secrets), secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "audit_forwarding") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = audit_forward::write(audit_forward::read(content, secrets), secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "tool_servers") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = tool_servers_file::write(tool_servers_file::read(content, secrets), secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    if (part == "guardrails") {
        try {
            return guardrails::write(guardrails::read(content));
        } catch (const std::exception&) {
            throw invalid;
        }
    }
    if (part == "document_keys") {
        std::string problem;
        std::optional<std::string> stored;
        try {
            stored = DocumentKeys::from_backup(content, secrets, problem);
        } catch (const std::exception&) {
            throw invalid;
        }
        if (!stored) throw Failure(problem);
        return *stored;
    }
    write_file(file, content);
    const bool valid = part == "keys" ? !ApiKeyStore(file).damaged()
                     : part == "routes" ? !ModelRouteStore(file).damaged()
                                        : UsageStore::is_valid(content);
    if (!valid) throw invalid;
    return content;
}

}  // namespace

Backup::~Backup() {
    for (auto& [part, content] : parts) encryption::wipe(content);
}

std::optional<size_t> Backup::count(const std::string& part) const {
    const auto found = parts.find(part);
    if (found == parts.end() || part == "settings" || part == "traces" || part == "audit_forwarding") return std::nullopt;
    const json content = json::parse(found->second, nullptr, false);
    const char* list = part == "usage" ? "rows" : part == "sign_on" ? "people" : part == "document_keys" ? "keys"
                     : part == "alerts" ? "webhooks" : part == "guardrails" ? "words" : part.c_str();
    if (!content.is_object() || !content.contains(list) || !content[list].is_array()) return std::nullopt;
    if (part != "keys") return content[list].size();
    return static_cast<size_t>(std::count_if(content[list].begin(), content[list].end(), [](const json& key) {
        return !(key.is_object() && key.contains("deleted") && key["deleted"] == json(true));
    }));
}

std::optional<std::string> create(const fs::path& config_file, encryption::SecretBox& secrets,
                                  const std::string& passphrase, std::string& error) {
    if (passphrase.size() < kMinPassphraseBytes || passphrase.size() > kMaxPassphraseBytes) {
        error = "The passphrase must have at least " + std::to_string(kMinPassphraseBytes) + " characters";
        return std::nullopt;
    }
    try {
        json parts = json::object();
        for (const auto& name : kParts) {
            const std::string part(name);
            const fs::path file = config_file.parent_path() / file_name(part, config_file);
            std::error_code problem;
            if (!fs::exists(file, problem) && !problem) continue;
            std::string content = read_file(file);
            if (part == "servers") {
                auto servers = servers_file::read(content, secrets).servers;
                for (const auto& server : servers) {
                    if (server.unreadable_key.empty()) continue;
                    throw Failure("The API key of the server '" + server.name + "' cannot be decrypted. "
                                  "Enter it again or delete the server first.");
                }
                content = servers_file::write_plain(servers);
            }
            if (part == "sign_on") {
                const auto sign_on = sign_on::read(content, secrets);
                if (!sign_on.settings.unreadable_secret.empty()) {
                    throw Failure("The client secret of single sign-on cannot be decrypted. Enter it again first.");
                }
                content = sign_on::write_plain(sign_on);
            }
            if (part == "alerts") {
                const auto settings = alerts::read(content, secrets);
                for (const auto& webhook : settings.webhooks) {
                    if (webhook.unreadable_url.empty() && webhook.unreadable_secret.empty()) continue;
                    throw Failure("The webhook '" + webhook.name + "' cannot be decrypted. Enter its address "
                                  "again and create a new signing secret, or delete it first.");
                }
                content = alerts::write_plain(settings);
            }
            if (part == "traces") {
                const auto settings = traces::read(content, secrets);
                if (!settings.unreadable_headers.empty()) {
                    throw Failure("The headers for traces cannot be decrypted. Enter them again first.");
                }
                content = traces::write_plain(settings);
            }
            if (part == "audit_forwarding") {
                const auto settings = audit_forward::read(content, secrets);
                if (!settings.unreadable_headers.empty()) {
                    throw Failure("The headers for the audit log cannot be decrypted. Enter them again first.");
                }
                content = audit_forward::write_plain(settings);
            }
            if (part == "tool_servers") {
                const auto servers = tool_servers_file::read(content, secrets);
                for (const auto& server : servers) {
                    if (server.unreadable_key.empty()) continue;
                    throw Failure("The API key of the tool server '" + server.name + "' cannot be decrypted. "
                                  "Enter it again or delete the tool server first.");
                }
                content = tool_servers_file::write_plain(servers);
            }
            if (part == "document_keys") content = DocumentKeys::to_backup(content, secrets);
            const json parsed = json::parse(content, nullptr, false);
            if (!parsed.is_object()) throw Failure(file.filename().string() + " is damaged");
            parts[part] = parsed;
        }
        std::string plain = json{{"created_at", static_cast<int64_t>(std::time(nullptr))},
                                 {"snapllm_version", SNAPLLM_VERSION},
                                 {"parts", std::move(parts)}}
                                .dump(-1, ' ', false, json::error_handler_t::replace);
        const encryption::PassphraseCost cost;
        const std::string salt = encryption::random_bytes(kSaltBytes);
        json file = {{"format", kFormat}, {"version", kVersion},
                     {"key", {{"algorithm", "argon2id"}, {"memory_kib", cost.memory_kib},
                              {"passes", cost.passes}, {"salt", encryption::to_base64(salt)}}}};
        const auto key = encryption::key_from_passphrase(passphrase, salt, cost);
        if (!key) throw Failure("There is not enough memory to encrypt the backup");
        file["data"] = encryption::to_base64(encryption::seal(*key, plain, header_context(file)));
        encryption::wipe(plain);
        return file.dump() + "\n";
    } catch (const Failure& failure) {
        error = failure.what();
    } catch (const std::exception&) {
        error = "servers.json, tool_servers.json, sign_on.json, alerts.json, traces.json, audit_forwarding.json or document_keys.json is damaged";  // Only reading them throws something else
    }
    return std::nullopt;
}

std::optional<Backup> open(const std::string& text, const std::string& passphrase, std::string& error) {
    error = "This is not a SnapLLM backup";
    json file = json::parse(text, nullptr, false);
    if (!file.is_object() || file.value("format", json()) != json(kFormat)) return std::nullopt;
    if (file.value("version", json()) != json(kVersion)) {
        error = "This backup was made by a newer version of SnapLLM";
        return std::nullopt;
    }
    try {
        error = "The backup is damaged";
        const auto data = encryption::from_base64(file.at("data").get_ref<const std::string&>());
        file.erase("data");
        const json& settings = file.at("key");
        const auto salt = encryption::from_base64(settings.at("salt").get_ref<const std::string&>());
        const auto number = [&](const char* field) {
            const auto value = settings.at(field).get<uint64_t>();
            return value > UINT32_MAX ? 0u : static_cast<uint32_t>(value);
        };
        if (!data || !salt || passphrase.size() > kMaxPassphraseBytes) return std::nullopt;
        const auto key = encryption::key_from_passphrase(
            passphrase, *salt, {number("memory_kib"), number("passes")});
        if (!key) {
            if (passphrase.empty()) error = "The passphrase is missing";
            return std::nullopt;
        }
        auto plain = encryption::open(*key, *data, header_context(file));
        if (!plain) {
            error = "The passphrase is wrong, or the backup is damaged";
            return std::nullopt;
        }
        const json content = json::parse(*plain, nullptr, false);
        encryption::wipe(*plain);
        Backup backup;
        backup.created_at = content.at("created_at").get<int64_t>();
        backup.version = content.at("snapllm_version").get<std::string>();
        for (const auto& [part, value] : content.at("parts").items()) {
            if (is_part(part)) backup.parts[part] = value.dump() + "\n";
        }
        error.clear();
        return backup;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool prepare_restore(const Backup& backup, const std::vector<std::string>& parts, const fs::path& config_file,
                     encryption::SecretBox& secrets, std::string& error) {
    const fs::path pending = config_file.parent_path() / kPendingFolder;
    std::error_code ignored;
    try {
        if (parts.empty()) throw Failure("Choose what to restore");
        for (const auto& part : parts) {
            if (!is_part(part) || !backup.parts.count(part)) throw Failure("The backup has no '" + part + "'");
        }
        fs::remove(pending / kPlanFile, ignored);
        fs::remove_all(pending, ignored);
        json names = json::array();
        for (const auto& name : kParts) {
            const std::string part(name);
            if (std::find(parts.begin(), parts.end(), part) == parts.end()) continue;
            write_file(pending / file_name(part, config_file),
                       checked(part, backup.parts.at(part), pending, config_file, secrets));
            names.push_back(part);
        }
        write_file(pending / kPlanFile,
                   json{{"parts", names}, {"previous", "before-restore-" + timestamp()}}.dump() + "\n");
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        fs::remove_all(pending, ignored);
        return false;
    }
}

Applied apply_restore(const fs::path& config_file) {
    Applied applied;
    const fs::path folder = config_file.parent_path();
    const fs::path pending = folder / kPendingFolder;
    std::error_code problem;
    if (!fs::exists(pending / kPlanFile, problem)) return applied;
    try {
        const json plan = json::parse(read_file(pending / kPlanFile));
        const auto parts = plan.at("parts").get<std::vector<std::string>>();
        applied.previous = folder / fs::path(plan.at("previous").get<std::string>()).filename();
        // First copy everything, so that a full disk is noticed before a file is replaced
        for (const auto& part : parts) {
            if (!is_part(part)) throw Failure("The plan is damaged");
            const std::string name = file_name(part, config_file);
            // Without the new file it is already in place, and the copy was made before
            if (fs::exists(pending / name) && fs::exists(folder / name)) {
                write_file(applied.previous / name, read_file(folder / name));
            }
        }
        for (const auto& part : parts) {
            const std::string name = file_name(part, config_file);
            if (!fs::exists(pending / name)) continue;
            // Documents that are here already still need their key
            if (part == "document_keys" && fs::exists(folder / name)) {
                std::string both;
                try {
                    both = DocumentKeys::combine(read_file(folder / name), read_file(pending / name));
                } catch (const std::exception&) {
                    // The file here is damaged, and a copy of it was made
                }
                if (!both.empty()) write_file(pending / name, both);
            }
            fs::rename(pending / name, folder / name);
        }
        fs::remove(pending / kPlanFile);
        fs::remove_all(pending, problem);
        applied.result = Applied::Result::Restored;
    } catch (const std::exception& failure) {
        applied.result = Applied::Result::Failed;
        applied.error = failure.what();
    }
    return applied;
}

namespace {

/// The time in the name "before-<version>-<date>-<time>", or nothing for other folders.
std::string time_of_copy(const std::string& name) {
    const std::string start = "before-";
    if (name.compare(0, start.size(), start) != 0 || name.size() <= start.size() ||
        name[start.size()] < '0' || name[start.size()] > '9') {
        return {};
    }
    const auto end = name.find('-', start.size());
    return end == std::string::npos ? std::string() : name.substr(end + 1);
}

void remove_old_copies(const fs::path& folder) {
    std::vector<std::pair<std::string, fs::path>> copies;
    for (const auto& entry : fs::directory_iterator(folder)) {
        const std::string time = time_of_copy(entry.path().filename().string());
        if (!time.empty() && entry.is_directory() && !entry.is_symlink()) copies.emplace_back(time, entry.path());
    }
    std::sort(copies.rbegin(), copies.rend());
    for (size_t i = kKeepCopies; i < copies.size(); ++i) fs::remove_all(copies[i].second);
}

}  // namespace

Copies copy_before_new_version(const fs::path& config_file, const std::string& version) {
    Copies copies;
    const fs::path folder = config_file.parent_path();
    const fs::path version_file = folder / kVersionFile;
    std::error_code ignored;
    try {
        if (fs::exists(version_file)) {
            const json last = json::parse(read_file(version_file), nullptr, false);
            if (last.is_object() && last.contains("last_started") && last["last_started"].is_string()) {
                copies.last_version = last["last_started"].get<std::string>();
            }
        }
        if (copies.last_version == version) return copies;
        const fs::path partial = folder / "copying-settings";
        fs::remove_all(partial);
        bool any = false;
        for (const auto& name : kParts) {
            const std::string file = file_name(std::string(name), config_file);
            if (!fs::exists(folder / file)) continue;
            const std::string text = read_file(folder / file);
            // Development versions stored these keys readable. A copy would outlive the encryption.
            const json content = json::parse(text, nullptr, false);
            if (name == "servers" && content.is_object() && content.value("version", json()) == json(1)) continue;
            write_file(partial / file, text);
            any = true;
        }
        if (any) {
            const std::string name = "before-" + version + "-" + timestamp();
            fs::path target = folder / name;
            for (int i = 2; fs::exists(target); ++i) target = folder / (name + "-" + std::to_string(i));
            fs::rename(partial, target);
            copies.folder = target;
        }
        write_file(version_file, json{{"last_started", version}}.dump() + "\n");
        remove_old_copies(folder);
    } catch (const std::exception& failure) {
        copies.error = failure.what();
        fs::remove_all(folder / "copying-settings", ignored);
    }
    return copies;
}

}  // namespace snapllm::backup
