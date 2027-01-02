#include "snapllm/hub_account.h"

#include "snapllm/log_line.h"
#include "snapllm/remote_address.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>

namespace snapllm::hub {
namespace {

using json = nlohmann::json;

constexpr int kVersion = 1;

}  // namespace

bool is_token(const std::string& text) {
    return text.size() >= 8 && text.size() <= 500 && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || std::string("-._~+/=").find(c) != std::string::npos;
    });
}

bool is_safe_for_tokens(const std::string& address) {
    std::string ignored;
    const auto url = parse_server_url(address, ignored);
    return url && (url->https || url->host == "localhost" || url->host == "127.0.0.1" || url->host == "::1");
}

Account::Account(std::filesystem::path file, std::string address, encryption::SecretBox& secrets)
    : file_(std::move(file)), address_(std::move(address)), secrets_(secrets) {
    std::ifstream input(file_, std::ios::binary);
    if (!input) return;
    try {
        const json content = json::parse(input);
        if (content.at("version") != kVersion) throw std::runtime_error("");
        auto token = secrets_.open(content.at("encrypted_token").get<std::string>(), context());
        if (!token || !is_token(*token)) throw std::runtime_error("");
        shown_ = {content.at("name").get<std::string>(), content.at("can_write").get<bool>()};
        token_ = std::move(*token);
    } catch (const std::exception&) {
        LogLine(std::cerr) << "[Downloads] The Hugging Face token is not used, because it cannot be decrypted or belongs to another address. "
                              "Save it again" << std::endl;
    }
}

std::optional<Account::Shown> Account::shown() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return token_.empty() ? std::nullopt : std::optional(shown_);
}

std::string Account::token() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return token_;
}

std::string Account::save(const std::string& token, const Shown& shown) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string error;
    const auto sealed = secrets_.seal(token, context(), error);
    if (!sealed) return error;
    const json content = {{"version", kVersion}, {"encrypted_token", *sealed}, {"name", shown.name}, {"can_write", shown.can_write}};
    if (!security::write_private_file(file_, content.dump(2, ' ', false, json::error_handler_t::replace) + "\n")) {
        return "The token could not be saved. Is the disk full, or the folder read-only?";
    }
    encryption::wipe(token_);
    token_ = token;
    shown_ = shown;
    return {};
}

std::string Account::remove() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code error;
    std::filesystem::remove(file_, error);
    if (error) return "The token could not be deleted: " + error.message();
    encryption::wipe(token_);
    token_.clear();
    return {};
}

}  // namespace snapllm::hub
