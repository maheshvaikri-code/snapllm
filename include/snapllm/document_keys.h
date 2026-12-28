/**
 * @file document_keys.h
 * @brief Encrypts saved documents and contexts, with keys that a backup can contain
 *
 * They have keys of their own, so that a backup only needs these few bytes. The
 * folders with them can then be copied by any other means. There can be several
 * keys: restoring a backup adds its keys and never replaces the ones that are in use.
 */

#pragma once

#include "snapllm/encryption.h"

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace snapllm {

class DocumentKeys {
public:
    /// How much longer sealed content is: the start with the ID of the key, a nonce and a code.
    static constexpr size_t kAddedBytes = 34 + 24 + 16;

    /// The file is created with the first key. `secrets` encrypts the keys in it.
    DocumentKeys(std::filesystem::path file, encryption::SecretBox& secrets);

    /// Content for a file, which can only be opened with the same `context`. On failure
    /// returns nothing and explains why.
    std::optional<std::string> seal(std::string_view plain, std::string_view context, std::string& error);
    /// Nothing if the content was changed, is not sealed, or its key is not here.
    std::optional<std::string> open(std::string_view sealed, std::string_view context);

    /// The keys readable, for a backup. Leaves out what cannot be decrypted. Throws if the text
    /// is damaged, like the next two.
    static std::string to_backup(const std::string& file_text, encryption::SecretBox& secrets);
    /// The keys of a backup, encrypted for this computer. On failure returns nothing and explains why.
    static std::optional<std::string> from_backup(const std::string& backup_text, encryption::SecretBox& secrets,
                                                  std::string& error);
    /// The keys of two files. New documents use the first key of `current`.
    static std::string combine(const std::string& current, const std::string& added);

private:
    const std::pair<std::string, encryption::Key>* find(std::string_view id) const;
    bool load(std::string& error);

    const std::filesystem::path file_;
    encryption::SecretBox& secrets_;
    std::mutex mutex_;
    bool loaded_ = false;
    std::vector<std::pair<std::string, encryption::Key>> keys_;
};

}  // namespace snapllm
