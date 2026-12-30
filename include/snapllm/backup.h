/**
 * @file backup.h
 * @brief Backup and restore of settings, API keys, sign-on, routes, servers, guardrails, alerts, traces and usage
 *
 * A backup is one file, encrypted with a passphrase. Models, contexts, the audit log
 * and the admin API key are not part of it.
 */

#pragma once

#include "snapllm/encryption.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace snapllm::backup {

constexpr size_t kMinPassphraseBytes = 12;
constexpr size_t kMaxPassphraseBytes = 1024;

/// What a backup can contain, in this order.
inline constexpr std::string_view kParts[] = {"settings", "keys", "sign_on", "routes", "servers", "usage",
                                              "document_keys", "alerts", "guardrails", "traces", "audit_forwarding", "tool_servers"};

struct Backup {
    int64_t created_at = 0;                     ///< Unix time
    std::string version;                        ///< Of the SnapLLM that made it
    std::map<std::string, std::string> parts;   ///< Content of the files; has readable API keys

    Backup() = default;
    ~Backup();
    Backup(const Backup&) = delete;
    Backup& operator=(const Backup&) = delete;
    Backup(Backup&&) = default;
    Backup& operator=(Backup&&) = default;

    /// Number of keys, people, routes, servers, webhooks or usage rows. Nothing for the settings.
    std::optional<size_t> count(const std::string& part) const;
};

/// Reads the files next to the config file. On failure returns nothing and explains why.
std::optional<std::string> create(const std::filesystem::path& config_file, encryption::SecretBox& secrets,
                                  const std::string& passphrase, std::string& error);
std::optional<Backup> open(const std::string& text, const std::string& passphrase, std::string& error);

/// Checks the parts and puts them aside for the next start. Nothing is replaced yet.
/// The address, port and folders of this computer are kept.
bool prepare_restore(const Backup& backup, const std::vector<std::string>& parts,
                     const std::filesystem::path& config_file, encryption::SecretBox& secrets,
                     std::string& error);

struct Applied {
    enum class Result { Nothing, Restored, Failed };
    Result result = Result::Nothing;
    std::filesystem::path previous;             ///< Folder with the files that were replaced
    std::string error;
};
/// Carries out a prepared restore. Call it before anything reads the files. If it is
/// interrupted, the next call continues it.
Applied apply_restore(const std::filesystem::path& config_file);

struct Copies {
    std::filesystem::path folder;               ///< Empty if there was nothing to copy
    std::string last_version;                   ///< Empty if an earlier version did not write it down
    std::string error;                          ///< Not empty if the files could not be copied
};
/// Copies the settings aside when another version of SnapLLM starts than the last time, so
/// that the user can go back. Keeps the newest five copies. Call it before anything reads or
/// restores the files.
Copies copy_before_new_version(const std::filesystem::path& config_file, const std::string& version);

}  // namespace snapllm::backup
