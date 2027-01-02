/**
 * @file hub_account.h
 * @brief The token of a Hugging Face account, for models whose makers want people to accept conditions
 */

#pragma once

#include "encryption.h"

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

namespace snapllm::hub {

/// Letters, digits and signs that are safe in a header, as in "hf_..."
bool is_token(const std::string& text);
/// Whether a token may be sent there: with encryption, or without leaving this computer.
bool is_safe_for_tokens(const std::string& address);

class Account {
public:
    struct Shown {
        std::string name;              ///< Empty if the server did not tell
        bool can_write = false;        ///< The token allows more than SnapLLM needs
    };

    /// `address` belongs to the token. With another one later, the token is not used.
    Account(std::filesystem::path file, std::string address, encryption::SecretBox& secrets);

    std::optional<Shown> shown() const;
    /// Empty without one.
    std::string token() const;
    /// Returns what went wrong, or an empty text.
    std::string save(const std::string& token, const Shown& shown);
    std::string remove();

private:
    std::string context() const { return "Hugging Face token for " + address_; }

    const std::filesystem::path file_;
    const std::string address_;
    encryption::SecretBox& secrets_;
    mutable std::mutex mutex_;
    std::string token_;
    Shown shown_;
};

}  // namespace snapllm::hub
