#include "snapllm/servers_file.h"

#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace snapllm {

double CloudModel::cost(size_t input, size_t cached, size_t output) const {
    const size_t reused = std::min(cached, input);
    return (static_cast<double>(input - reused) * input_price + static_cast<double>(reused) * cached_price +
            static_cast<double>(output) * output_price) / 1e6;
}

}  // namespace snapllm

namespace snapllm::servers_file {
namespace {

using json = nlohmann::json;

constexpr int kPlainVersion = 1;
constexpr int kVersion = 2;
constexpr size_t kMaxNameBytes = 64;

std::string key_context(const RemoteServer& server) { return "server-api-key\n" + server.url; }

json settings(const RemoteServer& server) {
    json item = {{"name", server.name}, {"url", server.url}, {"enabled", server.enabled},
                 {"parallel", server.parallel}};
    if (!server.cloud) return item;
    json models = json::array();
    for (const auto& model : server.cloud_models) {
        models.push_back({{"name", model.name}, {"input_price", model.input_price},
                          {"cached_price", model.cached_price}, {"output_price", model.output_price}});
    }
    item["cloud"] = true;
    item["cloud_models"] = std::move(models);
    item["monthly_budget"] = server.monthly_budget;
    return item;
}

std::string text_of(int version, json servers) {
    const json content = {{"version", version}, {"servers", std::move(servers)}};
    return content.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

bool is_amount(double value, double maximum) { return std::isfinite(value) && value >= 0.0 && value <= maximum; }

}  // namespace

std::string check(const RemoteServer& server) {
    const bool valid_name = !server.name.empty() && server.name.size() <= kMaxNameBytes &&
        std::all_of(server.name.begin(), server.name.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '-' || c == '_' || c == '.';
        });
    if (!valid_name) {
        return "The name must have 1 to 64 letters, digits, dots, dashes or underscores";
    }
    if (server.api_key.size() > security::kMaximumApiKeyBytes ||
        !std::all_of(server.api_key.begin(), server.api_key.end(),
                     [](char c) { return c > 0x20 && c < 0x7f; })) {
        return "The API key must not contain spaces or special characters";
    }
    if (server.parallel < 1 || server.parallel > kMaxParallel) {
        return "'parallel' must be a whole number from 1 to " + std::to_string(kMaxParallel);
    }
    if (!is_amount(server.monthly_budget, kMaxBudget)) return "The monthly budget is not a valid amount";
    if (server.cloud_models.size() > kMaxCloudModels) {
        return "There can be at most " + std::to_string(kMaxCloudModels) + " models of one provider";
    }
    std::set<std::string> names;
    for (const auto& model : server.cloud_models) {
        if (model.name.empty() || model.name.size() > 300 ||
            std::any_of(model.name.begin(), model.name.end(),
                        [](unsigned char c) { return c < 0x20 || c == 0x7f; })) {
            return "Model names must have 1 to 300 characters";
        }
        if (!names.insert(model.name).second) return "The model '" + model.name + "' is listed twice";
        for (const double price : {model.input_price, model.cached_price, model.output_price}) {
            if (!is_amount(price, kMaxPrice)) return "The prices of '" + model.name + "' are not valid";
        }
    }
    return {};
}

Content read(const std::string& text, encryption::SecretBox& secrets) {
    const json content = json::parse(text, nullptr, false);
    if (!content.is_object()) throw std::runtime_error("The file is not valid");
    try {
        const int version = content.at("version").get<int>();
        if (version != kPlainVersion && version != kVersion) throw std::runtime_error("");
        Content result;
        for (const auto& item : content.at("servers")) {
            RemoteServer server;
            server.name = item.at("name").get<std::string>();
            server.url = item.at("url").get<std::string>();
            server.enabled = item.at("enabled").get<bool>();
            server.parallel = item.value("parallel", server.parallel);
            server.cloud = item.value("cloud", false);
            server.monthly_budget = item.value("monthly_budget", 0.0);
            for (const auto& model : item.value("cloud_models", json::array())) {
                server.cloud_models.push_back({model.at("name").get<std::string>(), model.at("input_price").get<double>(),
                                               model.at("cached_price").get<double>(),
                                               model.at("output_price").get<double>()});
            }
            if (version == kPlainVersion) {
                server.api_key = item.at("api_key").get<std::string>();
                result.plain_keys = result.plain_keys || !server.api_key.empty();
            } else if (item.contains("encrypted_api_key")) {
                const std::string sealed = item["encrypted_api_key"].get<std::string>();
                if (auto key = secrets.open(sealed, key_context(server))) server.api_key = std::move(*key);
                else server.unreadable_key = sealed;
            }
            if (!check(server).empty()) throw std::runtime_error("");
            result.servers.push_back(std::move(server));
        }
        if (result.servers.size() > kMaxServers) throw std::runtime_error("");
        return result;
    } catch (const std::exception&) {
        throw std::runtime_error("The file is not valid");  // The reason could quote a key
    }
}

std::optional<std::string> write(const std::vector<RemoteServer>& servers, encryption::SecretBox& secrets,
                                 std::string& error) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        if (!server.api_key.empty()) {
            const auto sealed = secrets.seal(server.api_key, key_context(server), error);
            if (!sealed) return std::nullopt;
            item["encrypted_api_key"] = *sealed;
        } else if (!server.unreadable_key.empty()) {
            item["encrypted_api_key"] = server.unreadable_key;  // Its encryption key may come back
        }
        items.push_back(std::move(item));
    }
    return text_of(kVersion, std::move(items));
}

std::string write_plain(const std::vector<RemoteServer>& servers) {
    json items = json::array();
    for (const auto& server : servers) {
        json item = settings(server);
        item["api_key"] = server.api_key;
        items.push_back(std::move(item));
    }
    return text_of(kPlainVersion, std::move(items));
}

}  // namespace snapllm::servers_file
