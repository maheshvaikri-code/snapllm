#include "snapllm/encryption.h"

#include "snapllm/server_limits.h"
#include "snapllm/server_security.h"

#include "monocypher/monocypher.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <new>
#include <random>

namespace snapllm::encryption {
namespace {

constexpr size_t kNonceBytes = 24;
constexpr size_t kMacBytes = 16;
constexpr size_t kMaxKeyFileBytes = 1024;
constexpr std::string_view kSealedPrefix = "v1:";
constexpr std::string_view kDigits =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

const uint8_t* bytes(std::string_view text) {
    return reinterpret_cast<const uint8_t*>(text.data());
}

std::optional<Key> key_from_hex(std::string_view text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.remove_suffix(1);
    }
    Key key;
    if (text.size() != key.bytes.size() * 2) return std::nullopt;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        int digit = 0;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
        else return std::nullopt;
        key.bytes[i / 2] = static_cast<uint8_t>(key.bytes[i / 2] * 16 + digit);
    }
    return key;
}

}  // namespace

Key::~Key() { crypto_wipe(bytes.data(), bytes.size()); }

std::string random_bytes(size_t count) {
    std::random_device random;  // The generator of the operating system
    std::uniform_int_distribution<int> byte(0, 255);
    std::string result(count, '\0');
    for (char& c : result) c = static_cast<char>(byte(random));
    return result;
}

void wipe(std::string& secret) {
    if (!secret.empty()) crypto_wipe(secret.data(), secret.size());
    secret.clear();
}

std::string to_base64(std::string_view data) {
    std::string text;
    text.reserve((data.size() + 2) / 3 * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        const size_t count = std::min<size_t>(3, data.size() - i);
        uint32_t group = 0;
        for (size_t j = 0; j < 3; ++j) group = group << 8 | (j < count ? bytes(data)[i + j] : 0u);
        for (size_t j = 0; j < 4; ++j) {
            text += j <= count ? kDigits[group >> (18 - 6 * j) & 63] : '=';
        }
    }
    return text;
}

std::optional<std::string> from_base64(std::string_view text) {
    const auto data = limits::decode_base64_strict(text);
    if (!data) return std::nullopt;
    return std::string(data->begin(), data->end());
}

std::string seal(const Key& key, std::string_view plain, std::string_view context) {
    std::string sealed = random_bytes(kNonceBytes);  // 24 random bytes do not repeat
    sealed.resize(kNonceBytes + kMacBytes + plain.size());
    auto* out = reinterpret_cast<uint8_t*>(sealed.data());
    crypto_aead_lock(out + kNonceBytes + kMacBytes, out + kNonceBytes, key.bytes.data(), out,
                     bytes(context), context.size(), bytes(plain), plain.size());
    return sealed;
}

std::optional<std::string> open(const Key& key, std::string_view sealed, std::string_view context) {
    if (sealed.size() < kNonceBytes + kMacBytes) return std::nullopt;
    const uint8_t* in = bytes(sealed);
    std::string plain(sealed.size() - kNonceBytes - kMacBytes, '\0');
    if (crypto_aead_unlock(reinterpret_cast<uint8_t*>(plain.data()), in + kNonceBytes, key.bytes.data(), in,
                           bytes(context), context.size(), in + kNonceBytes + kMacBytes, plain.size()) != 0) {
        return std::nullopt;
    }
    return plain;
}

std::string checksum(const Key& key, std::string_view text) {
    std::string result(32, '\0');
    crypto_blake2b_keyed(reinterpret_cast<uint8_t*>(result.data()), result.size(), key.bytes.data(), key.bytes.size(), bytes(text), text.size());
    return result;
}

std::optional<Key> key_from_passphrase(std::string_view passphrase, std::string_view salt,
                                       PassphraseCost cost) {
    // The cost can come from a file, which must not use up the memory or time
    if (passphrase.empty() || passphrase.size() > 4096 || salt.size() < 16 || salt.size() > 64 ||
        cost.memory_kib < 8 || cost.memory_kib > 256 * 1024 || cost.passes < 1 || cost.passes > 10) {
        return std::nullopt;
    }
    const std::unique_ptr<uint64_t[]> memory(new (std::nothrow) uint64_t[size_t{cost.memory_kib} * 128]);
    if (!memory) return std::nullopt;
    Key key;
    crypto_argon2(key.bytes.data(), static_cast<uint32_t>(key.bytes.size()), memory.get(),
                  {CRYPTO_ARGON2_ID, cost.memory_kib, cost.passes, 1},
                  {bytes(passphrase), bytes(salt), static_cast<uint32_t>(passphrase.size()),
                   static_cast<uint32_t>(salt.size())},
                  crypto_argon2_no_extras);
    return key;
}

// =============================================================================
// Key of this computer
// =============================================================================

SecretBox::SecretBox(const std::filesystem::path& folder) : file_(folder / "encryption_key") {
    if (const char* configured = std::getenv("SNAPLLM_ENCRYPTION_KEY_FILE"); configured && *configured) {
        file_ = configured;
        may_create_ = false;  // A key in the wrong place could be lost with its container
    }
}

bool SecretBox::load(bool create, std::string& error) {
    if (key_) return true;
    std::error_code problem;
    const bool exists = std::filesystem::exists(file_, problem);
    if (exists || problem) {
        std::ifstream input(file_, std::ios::binary);
        std::string text(kMaxKeyFileBytes, '\0');
        input.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<size_t>(std::max<std::streamsize>(0, input.gcount())));
        key_ = key_from_hex(text);
        wipe(text);
        // Never replaced: other secrets may still need it
        if (!key_) error = "The encryption key in " + file_.string() + " cannot be read. It must have 64 hex digits.";
        return key_.has_value();
    }
    if (!create) return false;
    if (!may_create_) {
        error = "The encryption key file " + file_.string() + " does not exist";
        return false;
    }
    std::string text = security::generate_api_key();
    if (security::write_private_file(file_, text + "\n")) key_ = key_from_hex(text);
    else error = "The encryption key could not be saved in " + file_.string();
    wipe(text);
    return key_.has_value();
}

std::optional<std::string> SecretBox::seal(std::string_view plain, std::string_view context,
                                           std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!load(true, error)) return std::nullopt;
    return std::string(kSealedPrefix) + to_base64(encryption::seal(*key_, plain, context));
}

std::optional<std::string> SecretBox::open(std::string_view sealed, std::string_view context) {
    if (sealed.substr(0, kSealedPrefix.size()) != kSealedPrefix) return std::nullopt;
    const auto data = from_base64(sealed.substr(kSealedPrefix.size()));
    std::string error;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!data || !load(false, error)) return std::nullopt;
    return encryption::open(*key_, *data, context);
}

std::optional<Key> SecretBox::derive(std::string_view purpose, bool create) {
    std::string error;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!load(create, error)) return std::nullopt;
    Key key;
    crypto_blake2b_keyed(key.bytes.data(), key.bytes.size(), key_->bytes.data(), key_->bytes.size(), bytes(purpose), purpose.size());
    return key;
}

}  // namespace snapllm::encryption
