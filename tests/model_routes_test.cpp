#include "snapllm/model_routes.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>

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
    std::map<std::string, size_t> busy;
};

ModelChoice choose(const Setup& setup, const std::string& requested, std::optional<ModelRoute> route) {
    return choose_models({requested, setup.loaded,
        [&](const std::string& name) {
            return setup.allowed.empty() ||
                   std::find(setup.allowed.begin(), setup.allowed.end(), name) != setup.allowed.end();
        },
        [&](const std::string& name) {
            const auto it = setup.busy.find(name);
            return it == setup.busy.end() ? size_t{0} : it->second;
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
        check(store.save({"fast", {"small", "large"}, false}, "", error), "add");
        check(store.save({"claude-*", {"large"}, true}, "", error), "add pattern");
        check(store.save({"claude-haiku*", {"small"}, false}, "", error), "add longer pattern");
        for (const ModelRoute& bad : std::vector<ModelRoute>{
                 {"", {"a"}, false}, {"x", {}, false}, {"a*b", {"a"}, false}, {" x", {"a"}, false},
                 {"x", {""}, false}, {"x", {"a", "b", "a"}, false}, {"x\n", {"a"}, false}}) {
            check(!store.save(bad, "", error) && !error.empty(), "bad route");
        }
        check(store.match("fast")->models == Models{"small", "large"}, "match name");
        check(!store.match("fast2") && !store.match(""), "no match");
        check(store.match("claude-opus")->name == "claude-*", "match pattern");
        check(store.match("claude-haiku-4")->name == "claude-haiku*", "longest pattern");
        check(store.match("claude-*")->name == "claude-*", "a pattern is also a name");

        check(!store.save({"claude-*", {"a"}, false}, "fast", error), "rename to a used name");
        check(!store.save({"new", {"a"}, false}, "none", error), "rename unknown");
        check(store.save({"quick", {"small"}, false}, "fast", error), "rename");
        check(!store.match("fast") && store.list().front().name == "quick", "rename keeps the place");
        check(store.save({"quick", {"large"}, false}, "", error) && store.list().size() == 3, "replace");
        check(!store.remove("fast", error) && error.empty(), "remove unknown");
        check(store.remove("claude-haiku*", error), "remove");
    }
    {
        ModelRouteStore store(file);
        check(store.list().size() == 2 && store.match("claude-x")->prefer_idle, "kept after restart");
    }
    std::ofstream(file) << "{ damaged";
    {
        ModelRouteStore store(file);
        check(store.list().empty() && !store.save({"a", {"b"}, false}, "", error), "damaged file is kept");
    }
    std::filesystem::remove_all(folder);

    const ModelRoute fast{"fast", {"small", "large", "absent"}, false};
    check(choose({{"small", "large"}, {}, {}}, "large", std::nullopt).models == Models{"large"}, "plain model");
    check(choose({{"small"}, {}, {}}, "other", std::nullopt).problem == Problem::NotLoaded, "not loaded");
    check(choose({{"small"}, {"large"}, {}}, "small", std::nullopt).problem == Problem::NotAllowed, "not allowed");
    check(choose({{"small"}, {"large"}, {}}, "other", std::nullopt).problem == Problem::NotAllowed,
          "a key does not learn which models are loaded");
    check(choose({{"large", "small"}, {}, {}}, "fast", fast).models == Models{"small", "large"}, "route order");
    check(choose({{"large"}, {}, {}}, "fast", fast).models == Models{"large"}, "fallback");
    const auto none = choose({{"x"}, {}, {}}, "fast", fast);
    check(none.problem == Problem::NotLoaded && none.error.find("small, large, absent") != std::string::npos, "none loaded");
    check(choose({{"small", "large"}, {"large"}, {}}, "fast", fast).models == Models{"large"}, "only allowed models");
    check(choose({{"small", "large"}, {"fast"}, {}}, "fast", fast).models == Models{"small", "large"}, "route allowed");
    check(choose({{"small", "large"}, {"fast"}, {}}, "small", std::nullopt).problem == Problem::NotAllowed,
          "route allowed, model alone not");
    check(choose({{"small"}, {"x"}, {}}, "fast", fast).problem == Problem::NotAllowed, "route not allowed");

    const ModelRoute named_like_model{"small", {"large"}, false};
    check(choose({{"small", "large"}, {}, {}}, "small", named_like_model).models == Models{"small"}, "model before route");
    check(choose({{"large"}, {}, {}}, "small", named_like_model).models == Models{"large"}, "stand-in for a missing model");

    const ModelRoute idle{"fast", {"small", "large"}, true};
    check(choose({{"small", "large"}, {}, {}}, "fast", idle).models == Models{"small", "large"}, "idle: in order");
    check(choose({{"small", "large"}, {}, {{"small", 1}}}, "fast", idle).models == Models{"large", "small"}, "idle: skip busy");
    check(choose({{"small", "large"}, {}, {{"small", 1}}}, "fast", fast).models.front() == "small", "in order although busy");

    std::cout << (failures ? "Model route tests failed" : "All model route tests passed") << std::endl;
    return failures ? 1 : 0;
}
