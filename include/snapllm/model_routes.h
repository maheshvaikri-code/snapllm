/**
 * @file model_routes.h
 * @brief Names such as "fast" that stand for a list of models
 */

#pragma once

#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace snapllm {

struct ModelRoute {
    std::string name;                  ///< May end in "*" to match any ending
    std::vector<std::string> models;   ///< Best first; the others are fallbacks
    bool prefer_idle = false;          ///< Use a later model while an earlier one is busy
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

private:
    bool write(std::vector<ModelRoute> routes, std::string& error);

    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::vector<ModelRoute> routes_;
    bool damaged_ = false;             ///< Do not overwrite a file that could not be read
};

/// The models to try for a request, best first.
struct ModelChoice {
    enum class Problem { None, NotAllowed, NotLoaded };
    std::vector<std::string> models;
    Problem problem = Problem::None;
    std::string error;
};

struct ModelChoiceInput {
    std::string requested;
    std::vector<std::string> loaded;
    std::function<bool(const std::string&)> may_use;    ///< Models and route names
    std::function<size_t(const std::string&)> busy;     ///< Requests in progress
};

/// Resolves a requested name. A loaded model with that name comes before a route.
ModelChoice choose_models(const ModelChoiceInput& input, const std::optional<ModelRoute>& route);

}  // namespace snapllm
