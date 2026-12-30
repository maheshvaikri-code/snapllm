#include "snapllm/model_routes.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace snapllm;
using Problem = ModelChoice::Problem;

namespace {
int failures = 0;
void check(bool condition, const char* name) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL " << name << "\n";
}

struct Setup {
    std::vector<std::string> loaded;
    std::vector<std::string> allowed;  ///< Empty: all
};

ModelChoice choose(const Setup& setup, const std::string& requested, std::optional<ModelRoute> route) {
    return choose_models({requested, setup.loaded,
        [&](const std::string& name, const std::string& through) {
            const auto listed = [&](const std::string& entry) {
                return std::find(setup.allowed.begin(), setup.allowed.end(), entry) != setup.allowed.end();
            };
            return setup.allowed.empty() || listed(name) || (!through.empty() && listed(through));
        }}, route);
}
using Models = std::vector<std::string>;
}  // namespace

int main() {
    const auto folder = std::filesystem::temp_directory_path() / ("snapllm-routes-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto file = folder / "routes.json";
    std::string error;
    {
        ModelRouteStore store(file);
        check(!store.match("fast"), "no routes at first");
        check(store.save({"fast", {"small", "large"}, RouteMode::Order}, "", error), "add");
        check(store.save({"claude-*", {"large"}, RouteMode::Overflow}, "", error), "add pattern");
        check(store.save({"claude-haiku*", {"small"}, RouteMode::Order}, "", error), "add longer pattern");
        for (const ModelRoute& bad : std::vector<ModelRoute>{
                 {"", {"a"}, RouteMode::Order}, {"x", {}, RouteMode::Order}, {"a*b", {"a"}, RouteMode::Order}, {" x", {"a"}, RouteMode::Order},
                 {"x", {""}, RouteMode::Order}, {"x", {"a", "b", "a"}, RouteMode::Order}, {"x\n", {"a"}, RouteMode::Order}}) {
            check(!store.save(bad, "", error) && !error.empty(), "bad route");
        }
        check(store.match("fast")->models == Models{"small", "large"}, "match name");
        check(!store.match("fast2") && !store.match(""), "no match");
        check(store.match("claude-opus")->name == "claude-*", "match pattern");
        check(store.match("claude-haiku-4")->name == "claude-haiku*", "longest pattern");
        check(store.match("claude-*")->name == "claude-*", "a pattern is also a name");

        check(!store.save({"claude-*", {"a"}, RouteMode::Order}, "fast", error), "rename to a used name");
        check(!store.save({"new", {"a"}, RouteMode::Order}, "none", error), "rename unknown");
        check(store.save({"quick", {"small"}, RouteMode::Order}, "fast", error), "rename");
        check(!store.match("fast") && store.list().front().name == "quick", "rename keeps the place");
        check(store.save({"quick", {"large"}, RouteMode::Order}, "", error) && store.list().size() == 3, "replace");
        check(!store.remove("fast", error) && error.empty(), "remove unknown");
        const auto split = [&](std::vector<int> shares, RouteMode mode = RouteMode::Split) {
            return store.save({"trial", {"large", "small"}, mode, std::move(shares)}, "", error);
        };
        check(!split({}) && !split({100}) && !split({50, 40, 10}) && !split({90, 20}) && !split({110, -10}) && !split({0, 0}),
              "shares that do not fit");
        check(!split({50, 50}, RouteMode::Share), "shares without split");
        check(split({90, 10}), "split");
        check(store.remove("claude-haiku*", error), "remove");
    }
    {
        ModelRouteStore store(file);
        check(store.list().size() == 3 && store.match("claude-x")->mode == RouteMode::Overflow, "kept after restart");
        check(store.match("trial")->mode == RouteMode::Split && store.match("trial")->shares == std::vector<int>{90, 10} &&
              store.match("claude-x")->shares.empty(), "shares kept after restart");
    }
    std::ofstream(file) << R"({"version": 1, "routes": [
        {"name": "a", "models": ["m"], "prefer_idle": true}, {"name": "b", "models": ["m"], "prefer_idle": false}]})";
    {
        ModelRouteStore store(file);
        check(store.list().size() == 2 && store.match("a")->mode == RouteMode::Overflow &&
              store.match("b")->mode == RouteMode::Order, "file from before there were modes");
    }
    std::ofstream(file) << R"({"version": 1, "routes": [{"name": "a", "models": ["m", "n"], "mode": "split", "shares": [90]}]})";
    check(ModelRouteStore(file).damaged(), "a file with wrong shares");
    std::ofstream(file) << "{ damaged";
    {
        ModelRouteStore store(file);
        check(store.list().empty() && !store.save({"a", {"b"}, RouteMode::Order}, "", error), "damaged file is kept");
    }
    std::filesystem::remove_all(folder);

    const ModelRoute fast{"fast", {"small", "large", "absent"}, RouteMode::Order};
    check(choose({{"small", "large"}, {}}, "large", std::nullopt).models == Models{"large"}, "plain model");
    check(choose({{"small"}, {}}, "other", std::nullopt).problem == Problem::NotLoaded, "not loaded");
    check(choose({{"small"}, {"large"}}, "small", std::nullopt).problem == Problem::NotAllowed, "not allowed");
    check(choose({{"small"}, {"large"}}, "other", std::nullopt).problem == Problem::NotAllowed,
          "a key does not learn which models are loaded");
    check(choose({{"large", "small"}, {}}, "fast", fast).models == Models{"small", "large"}, "route order");
    check(choose({{"large"}, {}}, "fast", fast).models == Models{"large"}, "fallback");
    const auto none = choose({{"x"}, {}}, "fast", fast);
    check(none.problem == Problem::NotLoaded && none.error.find("small, large, absent") != std::string::npos, "none loaded");
    check(choose({{"small", "large"}, {"large"}}, "fast", fast).models == Models{"large"}, "only allowed models");
    check(choose({{"small", "large"}, {"fast"}}, "fast", fast).models == Models{"small", "large"}, "route allowed");
    check(choose({{"small", "large"}, {"fast"}}, "small", std::nullopt).problem == Problem::NotAllowed,
          "route allowed, model alone not");
    check(choose({{"small"}, {"x"}}, "fast", fast).problem == Problem::NotAllowed, "route not allowed");

    const ModelRoute named_like_model{"small", {"large"}, RouteMode::Order};
    check(choose({{"small", "large"}, {}}, "small", named_like_model).models == Models{"small"}, "model before route");
    check(choose({{"large"}, {}}, "small", named_like_model).models == Models{"large"}, "stand-in for a missing model");

    const ModelRoute shared{"fast", {"small", "large"}, RouteMode::Share};
    check(choose({{"small", "large"}, {}}, "fast", shared).mode == RouteMode::Share, "mode of the route");
    check(choose({{"small", "large"}, {}}, "small", shared).mode == RouteMode::Order, "a plain model has no mode");

    const ModelRoute trial{"trial", {"large", "absent", "small"}, RouteMode::Split, {70, 20, 10}};
    const auto some = choose({{"small", "large"}, {}}, "trial", trial);
    check(some.models == Models{"large", "small"} && some.shares == std::map<std::string, int>{{"large", 70}, {"small", 10}},
          "shares stay with their models");

    std::cout << (failures ? "Model route tests failed" : "All model route tests passed") << std::endl;
    return failures ? 1 : 0;
}
