#include "snapllm/model_routes.h"

#include "snapllm/saved_file.h"
#include "snapllm/server_security.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>

namespace snapllm {
namespace {

using json = nlohmann::json;

constexpr int kFileVersion = 1;
constexpr size_t kMaxNameBytes = 200;

template <typename Items, typename Item>
bool contains(const Items& items, const Item& item) {
    return std::find(items.begin(), items.end(), item) != items.end();
}

bool is_valid_name(const std::string& name) {
    return !name.empty() && name.size() <= kMaxNameBytes &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

bool is_pattern(const std::string& name) { return !name.empty() && name.back() == '*'; }

std::string check_shares(const ModelRoute& route) {
    if (route.mode != RouteMode::Split) return route.shares.empty() ? "" : "Only a route with the mode split has 'shares'";
    if (route.shares.size() != route.models.size()) return "'shares' needs one number for each model";
    int total = 0;
    for (const int share : route.shares) {
        if (share < 0 || share > 100) return "Shares must be whole numbers from 0 to 100";
        total += share;
    }
    return total == 100 ? "" : "The shares must add up to 100, not " + std::to_string(total);
}

std::string check(const ModelRoute& route) {
    if (!is_valid_name(route.name)) return "The name must have 1 to 200 characters";
    if (route.name.front() == ' ' || route.name.back() == ' ') {
        return "The name must not start or end with a space";
    }
    const size_t star = route.name.find('*');
    if (star != std::string::npos && star + 1 != route.name.size()) {
        return "'*' can only be the last character of the name";
    }
    if (route.models.empty() || route.models.size() > ModelRouteStore::kMaxModels) {
        return "A route needs 1 to " + std::to_string(ModelRouteStore::kMaxModels) + " models";
    }
    for (size_t i = 0; i < route.models.size(); ++i) {
        if (!is_valid_name(route.models[i])) return "Model names must have 1 to 200 characters";
        if (std::find(route.models.begin(), route.models.begin() + static_cast<std::ptrdiff_t>(i),
                      route.models[i]) != route.models.begin() + static_cast<std::ptrdiff_t>(i)) {
            return "The model '" + route.models[i] + "' is listed twice";
        }
    }
    return check_shares(route);
}

}  // namespace

ModelRouteStore::ModelRouteStore(std::filesystem::path path) : path_(std::move(path)) {
    std::error_code error;
    if (!std::filesystem::exists(path_, error) && !error) return;
    try {
        std::ifstream input(path_, std::ios::binary);
        const json content = json::parse(input);
        if (content.at("version").get<int>() != kFileVersion) throw std::runtime_error("unknown version");
        for (const auto& item : content.at("routes")) {
            RouteMode mode = RouteMode::Order;
            if (item.contains("mode")) {
                const auto known = parse_route_mode(item["mode"].get<std::string>());
                if (!known) throw std::runtime_error("unknown mode");
                mode = *known;
            } else if (item.value("prefer_idle", false)) {  // Before there were modes
                mode = RouteMode::Overflow;
            }
            ModelRoute route{item.at("name").get<std::string>(), item.at("models").get<std::vector<std::string>>(), mode,
                             item.value("shares", std::vector<int>())};
            if (const auto problem = check_shares(route); !problem.empty()) throw std::runtime_error(problem);
            routes_.push_back(std::move(route));
        }
    } catch (const std::exception& e) {
        routes_.clear();
        problem_ = saved_file::problem(path_, kFileVersion);
        std::cerr << "[Routes] " << path_ << " could not be read, so routes do not work: "
                  << e.what() << ". " << problem_ << std::endl;
    }
}

bool ModelRouteStore::write(std::vector<ModelRoute> routes, std::string& error) {
    if (damaged()) {
        error = problem_;
        return false;
    }
    json items = json::array();
    for (const auto& route : routes) {
        items.push_back({{"name", route.name}, {"models", route.models},
                         {"mode", route_mode_name(route.mode)}});
        if (!route.shares.empty()) items.back()["shares"] = route.shares;
    }
    const json content = {{"version", kFileVersion}, {"routes", std::move(items)}};
    if (!security::write_private_file(
            path_, content.dump(2, ' ', false, json::error_handler_t::replace) + "\n")) {
        error = "The routes could not be saved";
        return false;
    }
    routes_ = std::move(routes);
    return true;
}

bool ModelRouteStore::save(ModelRoute route, const std::string& previous_name, std::string& error) {
    error = check(route);
    if (!error.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    auto routes = routes_;
    const auto find = [&](const std::string& name) {
        return std::find_if(routes.begin(), routes.end(),
                            [&](const ModelRoute& other) { return other.name == name; });
    };
    if (!previous_name.empty() && previous_name != route.name) {
        const auto previous = find(previous_name);
        if (previous == routes.end()) {
            error = "There is no route called '" + previous_name + "'";
            return false;
        }
        if (find(route.name) != routes.end()) {
            error = "Another route already has this name";
            return false;
        }
        *previous = std::move(route);
    } else if (const auto same = find(route.name); same != routes.end()) {
        *same = std::move(route);
    } else if (routes.size() >= kMaxRoutes) {
        error = "There can be at most " + std::to_string(kMaxRoutes) + " routes";
        return false;
    } else {
        routes.push_back(std::move(route));
    }
    return write(std::move(routes), error);
}

bool ModelRouteStore::remove(const std::string& name, std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    auto routes = routes_;
    const auto found = std::find_if(routes.begin(), routes.end(),
                                    [&](const ModelRoute& route) { return route.name == name; });
    if (found == routes.end()) return false;
    routes.erase(found);
    return write(std::move(routes), error);
}

std::vector<ModelRoute> ModelRouteStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return routes_;
}

std::optional<ModelRoute> ModelRouteStore::match(const std::string& model) const {
    if (model.empty()) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    const ModelRoute* best = nullptr;
    for (const auto& route : routes_) {
        if (route.name == model) return route;
        const size_t length = route.name.size() - 1;
        if (is_pattern(route.name) && model.compare(0, length, route.name, 0, length) == 0 &&
            (!best || route.name.size() > best->name.size())) {
            best = &route;
        }
    }
    return best ? std::optional<ModelRoute>(*best) : std::nullopt;
}

ModelChoice choose_models(const ModelChoiceInput& input, const std::optional<ModelRoute>& route) {
    using Problem = ModelChoice::Problem;
    const std::string not_allowed = "This API key may not use the model '" + input.requested + "'";
    if (contains(input.loaded, input.requested) && (!route || input.may_use(input.requested, ""))) {
        if (!input.may_use(input.requested, "")) return {{}, Problem::NotAllowed, not_allowed, {}};
        return {{input.requested}, Problem::None, {}, {}};
    }
    if (!route) {
        if (!input.may_use(input.requested, "")) return {{}, Problem::NotAllowed, not_allowed, {}};
        return {{}, Problem::NotLoaded, "Requested model is not loaded: " + input.requested, {}};
    }

    // A key that may use the route may use its models through it
    ModelChoice choice;
    choice.mode = route->mode;
    choice.route = route->name;
    bool any_allowed = false;
    std::string names;
    for (size_t i = 0; i < route->models.size(); ++i) {
        const std::string& model = route->models[i];
        if (!input.may_use(model, route->name)) continue;
        any_allowed = true;
        names += (names.empty() ? "" : ", ") + model;
        if (!contains(input.loaded, model)) continue;
        choice.models.push_back(model);
        if (i < route->shares.size()) choice.shares[model] = route->shares[i];
    }
    if (!any_allowed) return {{}, Problem::NotAllowed, not_allowed, {}};
    if (choice.models.empty()) {
        return {{}, Problem::NotLoaded,
                "No model of the route '" + route->name + "' is loaded. Load one of: " + names, {}};
    }
    return choice;
}

}  // namespace snapllm
