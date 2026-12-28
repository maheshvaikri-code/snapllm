#include "snapllm/document_keys.h"

#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace snapllm {
namespace {

using json = nlohmann::json;
using encryption::Key;

constexpr int kFileVersion = 1;
constexpr size_t kIdLength = 16;
/// Sealed files start with this, the id of the key and a new line.
constexpr std::string_view kSealedStart = "snapllm-sealed:1:";
constexpr size_t kHeaderLength = kSealedStart.size() + kIdLength + 1;
static_assert(kHeaderLength + 24 + 16 == DocumentKeys::kAddedBytes);

bool is_id(std::string_view text) {
    return text.size() == kIdLength && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string context_of(const std::string& id) { return "document key " + id; }

/// The list of keys in a file or a backup, after checking its form.
json entries(const std::string& text) {
    const json content = json::parse(text);
    if (content.at("version").get<int>() != kFileVersion) throw std::runtime_error("unknown version");
    json keys = content.at("keys");
    if (!keys.is_array()) throw std::runtime_error("no list of keys");
    for (const auto& entry : keys) {
        if (!is_id(entry.at("id").get_ref<const std::string&>()) || !entry.at("key").is_string()) {
            throw std::runtime_error("wrong key");
        }
    }
    return keys;
}

std::string to_file(json keys) { return json{{"version", kFileVersion}, {"keys", std::move(keys)}}.dump(2) + "\n"; }

std::optional<Key> to_key(std::string bytes) {
    std::optional<Key> key;
    if (bytes.size() == Key{}.bytes.size()) {
        key.emplace();
        std::memcpy(key->bytes.data(), bytes.data(), bytes.size());
    }
    encryption::wipe(bytes);
    return key;
}

std::string_view bytes_of(const Key& key) {
    return {reinterpret_cast<const char*>(key.bytes.data()), key.bytes.size()};
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

}  // namespace

DocumentKeys::DocumentKeys(std::filesystem::path file, encryption::SecretBox& secrets)
    : file_(std::move(file)), secrets_(secrets) {}

const std::pair<std::string, Key>* DocumentKeys::find(std::string_view id) const {
    const auto found = std::find_if(keys_.begin(), keys_.end(), [&](const auto& entry) { return entry.first == id; });
    return found == keys_.end() ? nullptr : &*found;
}

bool DocumentKeys::load(std::string& error) {
    if (loaded_) return true;
    std::error_code problem;
    if (!std::filesystem::exists(file_, problem) && !problem) return loaded_ = true;
    try {
        std::vector<std::pair<std::string, Key>> keys;
        for (const auto& entry : entries(read_file(file_))) {
            const auto id = entry["id"].get<std::string>();
            auto plain = secrets_.open(entry["key"].get_ref<const std::string&>(), context_of(id));
            auto key = plain ? to_key(std::move(*plain)) : std::nullopt;
            if (key) keys.emplace_back(id, *key);
        }
        // A new key would hide that documents cannot be read any more
        if (keys.empty()) {
            error = "The key of the documents and contexts cannot be decrypted, because the encryption key of this computer "
                    "is missing or has changed. Restore it, or a backup";
            return false;
        }
        keys_ = std::move(keys);
        return loaded_ = true;
    } catch (const std::exception&) {
        error = file_.string() + " could not be read. " + saved_file::problem(file_, kFileVersion);
        return false;
    }
}

std::optional<std::string> DocumentKeys::seal(std::string_view plain, std::string_view context, std::string& error) {
    std::optional<std::pair<std::string, Key>> key;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!load(error)) return std::nullopt;
        if (keys_.empty()) {
            auto made = to_key(encryption::random_bytes(Key{}.bytes.size()));
            const std::string id = security::generate_api_key().substr(0, kIdLength);
            const auto sealed = secrets_.seal(bytes_of(*made), context_of(id), error);
            if (!sealed) return std::nullopt;
            if (!security::write_private_file(file_, to_file(json::array({{{"id", id}, {"key", *sealed}}})))) {
                error = "The key of the documents and contexts could not be saved. Is the disk full?";
                return std::nullopt;
            }
            keys_.emplace_back(id, *made);
        }
        key = keys_.front();
    }
    std::string result(kSealedStart);
    result += key->first + "\n";
    return result + encryption::seal(key->second, plain, context);
}

std::optional<std::string> DocumentKeys::open(std::string_view sealed, std::string_view context) {
    if (sealed.size() < kHeaderLength || sealed.substr(0, kSealedStart.size()) != kSealedStart) return std::nullopt;
    std::optional<Key> key;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string ignored;
        if (!load(ignored)) return std::nullopt;
        const auto* found = find(sealed.substr(kSealedStart.size(), kIdLength));
        if (!found) return std::nullopt;
        key = found->second;
    }
    return encryption::open(*key, sealed.substr(kHeaderLength), context);
}

std::string DocumentKeys::to_backup(const std::string& file_text, encryption::SecretBox& secrets) {
    json keys = json::array();
    for (const auto& entry : entries(file_text)) {
        const auto id = entry["id"].get<std::string>();
        auto plain = secrets.open(entry["key"].get_ref<const std::string&>(), context_of(id));
        if (!plain) continue;
        keys.push_back({{"id", id}, {"key", encryption::to_base64(*plain)}});
        encryption::wipe(*plain);
    }
    return to_file(std::move(keys));
}

std::optional<std::string> DocumentKeys::from_backup(const std::string& backup_text, encryption::SecretBox& secrets,
                                                     std::string& error) {
    json keys = json::array();
    for (const auto& entry : entries(backup_text)) {
        const auto id = entry["id"].get<std::string>();
        auto plain = encryption::from_base64(entry["key"].get_ref<const std::string&>());
        const auto key = plain ? to_key(std::move(*plain)) : std::nullopt;
        if (!key) throw std::runtime_error("wrong key");
        const auto sealed = secrets.seal(bytes_of(*key), context_of(id), error);
        if (!sealed) return std::nullopt;
        keys.push_back({{"id", id}, {"key", *sealed}});
    }
    return to_file(std::move(keys));
}

std::string DocumentKeys::combine(const std::string& current, const std::string& added) {
    json keys = entries(current);
    for (const auto& entry : entries(added)) {
        const auto same = std::find_if(keys.begin(), keys.end(), [&](const json& other) { return other["id"] == entry["id"]; });
        if (same == keys.end()) keys.push_back(entry);
        else *same = entry;            // The one here may be encrypted with a key that was lost
    }
    return to_file(std::move(keys));
}

}  // namespace snapllm
