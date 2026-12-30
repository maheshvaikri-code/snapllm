/**
 * @file encryption.h
 * @brief Encrypts API keys of other servers and backups
 *
 * XChaCha20-Poly1305 and Argon2id, both from the bundled Monocypher library.
 */

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace snapllm::encryption {

/// 32 secret bytes that are wiped from memory at the end.
class Key {
public:
    Key() = default;
    ~Key();
    Key(const Key&) = default;
    Key& operator=(const Key&) = default;

    std::array<uint8_t, 32> bytes{};
};

std::string random_bytes(size_t count);
/// Overwrites a secret before its memory is released.
void wipe(std::string& secret);

std::string to_base64(std::string_view data);
std::optional<std::string> from_base64(std::string_view text);

/// Encrypts `plain`. The result can only be opened with the same key and `context`,
/// and not after a change.
std::string seal(const Key& key, std::string_view plain, std::string_view context);
std::optional<std::string> open(const Key& key, std::string_view sealed, std::string_view context);

/// 32 bytes that only somebody with the key can compute (BLAKE2b).
std::string checksum(const Key& key, std::string_view text);

/// How hard it is to guess a passphrase.
struct PassphraseCost {
    uint32_t memory_kib = 64 * 1024;
    uint32_t passes = 3;
};
/// Argon2id. Returns nothing if the values are out of range or memory is short.
std::optional<Key> key_from_passphrase(std::string_view passphrase, std::string_view salt,
                                       PassphraseCost cost);

/// Encrypts texts for this computer, with a key in a private file.
class SecretBox {
public:
    /// The key in `encryption_key` in this folder is created when it is first needed.
    /// SNAPLLM_ENCRYPTION_KEY_FILE names another file, which must exist.
    explicit SecretBox(const std::filesystem::path& folder);

    /// Text that can be stored. On failure returns nothing and explains why.
    std::optional<std::string> seal(std::string_view plain, std::string_view context, std::string& error);
    std::optional<std::string> open(std::string_view sealed, std::string_view context);
    /// Another key for one purpose, made from the key of this computer. Says nothing about that key.
    std::optional<Key> derive(std::string_view purpose, bool create, std::string& error);

private:
    bool load(bool create, std::string& error);

    std::filesystem::path file_;
    bool may_create_ = true;
    std::mutex mutex_;
    std::optional<Key> key_;
};

}  // namespace snapllm::encryption
