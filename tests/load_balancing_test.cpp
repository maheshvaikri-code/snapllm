#include "snapllm/load_balancing.h"

#include <iostream>
#include <map>

using namespace snapllm;
using Models = std::vector<std::string>;
using States = std::map<std::string, ModelState>;

namespace {
int failures = 0;
void check(bool condition, const char* name) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL " << name << "\n";
}

Models arrange(const States& states, RouteMode mode, const std::string& preferred = {}, uint64_t turn = 0) {
    return arrange_models({"a", "b", "c"}, mode,
                          [&](const std::string& name) { return states.at(name); }, preferred, turn);
}
}  // namespace

int main() {
    const States free{{"a", {0, 1, false}}, {"b", {0, 1, false}}, {"c", {0, 1, false}}};
    const States a_full{{"a", {1, 1, false}}, {"b", {0, 1, false}}, {"c", {0, 1, false}}};
    const States a_paused{{"a", {0, 1, true}}, {"b", {5, 1, false}}, {"c", {0, 1, false}}};

    check(arrange(free, RouteMode::Order, "c", 1) == Models{"a", "b", "c"}, "order: as listed");
    check(arrange(a_full, RouteMode::Order) == Models{"a", "b", "c"}, "order: although full");
    check(arrange(a_paused, RouteMode::Order) == Models{"b", "c", "a"}, "order: paused last");

    check(arrange(a_full, RouteMode::Overflow) == Models{"b", "c", "a"}, "overflow: full last");
    check(arrange({{"a", {7, 8, false}}, {"b", {0, 8, false}}, {"c", {0, 8, false}}}, RouteMode::Overflow).front() == "a",
          "overflow: first one until it is full");
    check(arrange({{"a", {9, 2, false}}, {"b", {3, 2, false}}, {"c", {4, 2, false}}}, RouteMode::Overflow) ==
              Models{"b", "c", "a"}, "overflow: all full, least busy first");
    check(arrange(a_paused, RouteMode::Overflow) == Models{"c", "b", "a"}, "overflow: full before paused");

    check(arrange(free, RouteMode::Share, "", 0).front() == "a" && arrange(free, RouteMode::Share, "", 1).front() == "b" &&
              arrange(free, RouteMode::Share, "", 2).front() == "c", "share: take turns");
    check(arrange(a_full, RouteMode::Share, "a").front() != "a", "share: do not wait for the known server");
    check(arrange({{"a", {3, 4, false}}, {"b", {0, 4, false}}, {"c", {0, 4, false}}}, RouteMode::Share, "a", 1).front() == "a",
          "share: conversation stays while there is room");
    check(arrange(a_paused, RouteMode::Share, "a") == Models{"c", "b", "a"}, "share: paused last");
    check(arrange_models({}, RouteMode::Share, [](const std::string&) { return ModelState{}; }).empty(), "no models");

    // A server for 6 chats and one for 2 get their share
    States uneven{{"a", {0, 6, false}}, {"b", {0, 2, false}}, {"c", {0, 1, true}}};
    for (uint64_t i = 0; i < 8; ++i) ++uneven[arrange(uneven, RouteMode::Share, "", i).front()].chats;
    check(uneven["a"].chats == 6 && uneven["b"].chats == 2 && uneven["c"].chats == 0, "share: by size");

    ChatPlacement placement;
    const auto now = ChatPlacement::Clock::now();
    const std::vector<ChatMessageData> first{{"system", "Be kind."}, {"user", "Hi"}};
    auto next = first;
    next.push_back({"assistant", "Hello"});
    next.push_back({"user", "How are you?"});
    check(placement.find(first, now).empty(), "nothing known");
    placement.remember(first, "a", now);
    check(placement.find(next, now) == "a", "next message");
    placement.remember(next, "b", now);
    auto later = next;
    later.push_back({"assistant", "Fine"});
    check(placement.find(later, now) == "b", "longest beginning");
    check(placement.find(first, now) == "a", "same message again");
    check(placement.find({{"system", "Be kind."}, {"user", "Hello"}}, now).empty(), "another chat");
    check(placement.find({{"system", "Be kind.user"}, {"", "Hi"}}, now).empty(), "borders between fields count");
    check(placement.find(later, now + ChatPlacement::kKeep + std::chrono::seconds(1)).empty(), "forgotten after a while");
    for (size_t i = 0; i < ChatPlacement::kMaxChats; ++i) placement.remember({{"user", std::to_string(i)}}, "c", now);
    check(placement.find(first, now).empty() && placement.find({{"user", "0"}}, now) == "c", "oldest leaves first");

    // While typing, the text stays on its server
    ChatPlacement typing;
    std::string code(100, 'a');
    check(pieces_of_text("ann", "short").empty() && typing.find({}, now).empty(), "a short text has no place");
    typing.remember(pieces_of_text("ann", code), "a", now);
    bool stays = true;
    for (int i = 0; i < 1000; ++i) {
        code += static_cast<char>('a' + i % 26);
        stays = stays && typing.find(pieces_of_text("ann", code), now) == "a";
        typing.remember(pieces_of_text("ann", code), "a", now);
    }
    check(stays, "typing stays on the server");
    check(typing.find(pieces_of_text("bob", code), now).empty(), "the same text of another key");
    check(typing.find(pieces_of_text("ann", "b" + code), now).empty(), "another text");

    for (const auto mode : {RouteMode::Order, RouteMode::Overflow, RouteMode::Share}) {
        check(parse_route_mode(route_mode_name(mode)) == mode, "mode names");
    }
    check(!parse_route_mode("fastest"), "unknown mode");

    std::cout << (failures ? "Load balancing tests failed" : "All load balancing tests passed") << std::endl;
    return failures ? 1 : 0;
}
