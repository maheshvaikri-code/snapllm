/**
 * @file model_routes.h
 * @brief Names such as "fast" that stand for a list of models
 */

#pragma once

#include "snapllm/load_balancing.h"

#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct ModelRoute {
    std::string name;                  ///< May end in "*" to match any ending
    std::vector<std::string> models;   ///< Best first
    RouteMode mode = RouteMode::Order;
    std::vector<int> shares = {};      ///< With Split: percent of the new conversations for each model
};

/// Routes, stored in a file.
class ModelRouteStore {
public:
    static constexpr size_t kMaxRoutes = 200;
    static constexpr size_t kMaxModels = 50;

    explicit ModelRouteStore(std::filesystem::path path);

    /// Adds a route, or replaces the one called `previous_name`, or else the one
    /// with the same name. On failure returns false and explains why.
    bool save(ModelRoute route, const std::string& previous_name, std::string& error);
    /// Returns false and sets no error if there is no such route.
    bool remove(const std::string& name, std::string& error);

    std::vector<ModelRoute> list() const;
    /// The route with this name, or else the longest matching pattern.
    std::optional<ModelRoute> match(const std::string& model) const;
    bool damaged() const { return !problem_.empty(); }   ///< The file could not be read

private:
    bool write(std::vector<ModelRoute> routes, std::string& error);

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::vector<ModelRoute> routes_;
    std::string problem_;              ///< Why the file could not be read. It is then not overwritten
};

/// The models that a request may use, in the order of the route.
struct ModelChoice {
    enum class Problem { None, NotAllowed, NotLoaded };
    std::vector<std::string> models;
    Problem problem = Problem::None;
    std::string error;
    RouteMode mode = RouteMode::Order;
    std::map<std::string, int> shares = {};  ///< With Split
    std::string route = {};            ///< Name of the route that was used, or empty
};

struct ModelChoiceInput {
    std::string requested;
    std::vector<std::string> loaded;
    /// Whether a model may be used: by its own name, or as part of a route, if one is given.
    std::function<bool(const std::string& model, const std::string& route)> may_use;
};

/// Resolves a requested name. A loaded model with that name comes before a route.
ModelChoice choose_models(const ModelChoiceInput& input, const std::optional<ModelRoute>& route);

}  // namespace snapllm
