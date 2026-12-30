#include "snapllm/conversation.h"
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

ModelState with_price(double price, size_t chats = 0) {
    ModelState state;
    state.chats = chats;
    state.parallel = 4;
    state.price = price;
    return state;
}

void check_cheapest() {
    const auto mode = RouteMode::Cheapest;
    States states{{"a", with_price(0.3)}, {"b", with_price(0.1)}, {"c", with_price(0.2)}};
    for (uint64_t turn = 0; turn < 3; ++turn) check(arrange(states, mode, "", turn) == Models{"b", "c", "a"}, "cheapest: by price");
    check(arrange(states, mode, "a") == Models{"b", "c", "a"}, "cheapest: a conversation moves to a lower price");
    states["b"].chats = 9;
    check(arrange(states, mode).front() == "b", "cheapest: also when it is full");
    states["b"].paused = true;
    check(arrange(states, mode) == Models{"c", "a", "b"}, "cheapest: paused last");
    states = {{"a", with_price(0, 2)}, {"b", with_price(0)}, {"c", with_price(0.1)}};
    check(arrange(states, mode) == Models{"b", "a", "c"}, "cheapest: of equal ones the least busy");
    check(arrange(states, mode, "a") == Models{"a", "b", "c"}, "cheapest: of equal ones the one that knows the conversation");
    states["a"].chats = 4;
    check(arrange(states, mode, "a") == Models{"b", "a", "c"}, "cheapest: unless it is full");
}

ModelState with_speed(double seconds, size_t chats = 0, double ago = 1.0) {
    ModelState state;
    state.chats = chats;
    state.parallel = 4;
    state.seconds = seconds;
    state.tried_ago = ago;
    return state;
}

/// How often each model comes first in many new conversations.
std::map<std::string, int> firsts(const States& states, uint64_t step = 1, bool explore = true) {
    std::map<std::string, int> count;
    for (uint64_t i = 0; i < 2000; ++i) {
        ++count[arrange_models({"a", "b", "c"}, RouteMode::Fastest, [&](const std::string& name) { return states.at(name); }, "", i * step, explore).front()];
    }
    return count;
}

void check_fastest() {
    const auto mode = RouteMode::Fastest;
    constexpr double kNever = 1e9;
    States states{{"a", with_speed(5)}, {"b", with_speed(2)}, {"c", with_speed(2.5)}};
    check(arrange(states, mode) == Models{"b", "c", "a"} && firsts(states)["b"] == 2000, "fastest: by time");
    check(arrange(states, mode, "c") == Models{"c", "b", "a"}, "fastest: a conversation stays if that is nearly as fast");
    check(arrange(states, mode, "a") == Models{"b", "c", "a"}, "fastest: but not on a slow one");
    states["b"].chats = 4;
    check(arrange(states, mode) == Models{"c", "a", "b"}, "fastest: full ones later");
    states["c"].paused = true;
    check(arrange(states, mode) == Models{"a", "b", "c"}, "fastest: paused last");

    // A new model gets one try, also on a computer that does something else
    states = {{"a", with_speed(5)}, {"b", with_speed(0, 1, kNever)}, {"c", with_speed(2)}};
    check(arrange(states, mode) == Models{"b", "c", "a"}, "fastest: try a new one");
    check(arrange(states, mode, "c").front() == "c", "fastest: not with a conversation that is somewhere");
    check(firsts(states, 1, false)["c"] == 2000, "fastest: not if nobody measures it");
    states["b"].being_tried = true;
    check(firsts(states)["c"] == 2000, "fastest: do not wait for the result");
    states["b"] = with_speed(0, 0, 5);
    check(firsts(states)["c"] == 2000, "fastest: once, also if the try gave no time");

    // Others get a chance now and then, whatever the pattern of the turns
    states = {{"a", with_speed(5, 0, 5000)}, {"b", with_speed(2)}, {"c", with_speed(3, 0, 700)}};
    for (uint64_t step = 1; step <= 5; ++step) {
        auto count = firsts(states, step);
        check(count["a"] > 50 && count["a"] < 150 && count["c"] == 0, "fastest: about one of twenty tries another");
    }
    check(firsts(states, 1, false)["b"] == 2000, "fastest: only if somebody measures it");
    states["b"].failing = true;
    check(arrange(states, mode) == Models{"c", "a", "b"} && firsts(states)["b"] == 0, "fastest: failing last");
    states["b"].tried_ago = 9000;
    check(firsts(states)["b"] > 50, "fastest: but they get another chance too");
}

void check_conversations() {
    using Chat = std::vector<ChatMessageData>;
    const Chat asked{{"system", "Be kind."}, {"user", "Hi"}};
    const uint64_t begun = conversation_beginnings("ann", asked).back();
    /// Whether the app that sends `sent` back goes on with the conversation in which the model wrote `raw`.
    const auto same = [&](const std::string& raw, const std::string& sent, const std::vector<std::string>& stops = {}) {
        const auto hashes = conversation_beginnings("ann", {{"system", "Other tools."}, {"user", "Hi"}, {"assistant", sent}, {"user", "Go on"}});
        return hashes.size() == 3 && hashes[0] == begun && hashes[1] == conversation_with_reply(begun, raw, stops);
    };
    check(same("Hello", "Hello") && !same("Hello", "Hallo") && same("", ""), "the reply counts");
    check(same("\n Hello \n you\n", "Hello\nyou"), "blank space does not");
    check(same("<think>Hm, hi.</think>\n\nHello", "Hello") && same("<think>\n\n</think>\n\nHello", "Hello") &&
              same("<thinking>Hm</thinking>Hello", "<thinking>Hm</thinking>\nHello"), "nor does reasoning");
    check(same("Hello you. STOP and more", "Hello you.", {"STOP"}) && !same("Hello you. STOP", "Hello you."), "stop sequences");
    const std::string call = "\n```tool_call\n{\"name\": \"look\", \"input\": {\"a\":1,\"b\":\"x y\"}}\n```\n";
    check(same("I look.\n<tool_call>{\"name\": \"look\", \"arguments\": {\"b\": \"x y\", \"a\": 1}}</tool_call> Done", "I look." + call), "tool calls");
    check(!same("I look.", "I look." + call) && same(call + call, call), "only the first one, since apps may get no other");
    check(conversation_beginnings("bob", asked).back() != begun, "each key has its own");
    check(conversation_beginnings("ann", {{"system", "Be kind."}}).empty() && conversation_beginnings("ann", {}).empty(), "nothing asked");
    check(conversation_beginnings("ann", {{"user", "Hi"}, {"assistant", "{"}}) == std::vector<uint64_t>{begun}, "the start of a reply");
}

void check_split() {
    const auto mode = RouteMode::Split;
    const auto state = [](int share, bool paused = false, size_t chats = 0) {
        ModelState result;
        result.share = share;
        result.paused = paused;
        result.chats = chats;
        return result;
    };
    const auto near = [](int count, int wanted) { return count >= wanted - 4 && count <= wanted + 4; };
    const auto counts = [&](const States& states, uint64_t step) {
        std::map<std::string, int> count;
        for (uint64_t i = 0; i < 1000; ++i) ++count[arrange(states, mode, "", 7 + i * step).front()];
        return count;
    };
    States states{{"a", state(90)}, {"b", state(10)}, {"c", state(0)}};
    for (const uint64_t step : {1, 2, 3, 10, 100}) {
        auto count = counts(states, step);
        check(near(count["a"], 900) && near(count["b"], 100) && count["c"] == 0, "split: each its share");
    }
    int early = 0;
    for (uint64_t i = 0; i < 20; ++i) early += arrange(states, mode, "", i).front() == "b";
    check(early >= 1 && early <= 3, "split: a small share comes soon, but not all at once");
    for (uint64_t i = 0; i < 50; ++i) {
        check(arrange(states, mode, "b", i) == Models{"b", "a", "c"}, "split: a conversation stays");
        check(arrange(states, mode, "c", i).front() != "c", "split: but not without a share");
        check(arrange(states, mode, "", i).back() == "c", "split: no share comes last");
    }
    states = {{"a", state(60, false, 5)}, {"b", state(20)}, {"c", state(20)}};
    check(near(counts(states, 1)["a"], 600), "split: also if it is full");
    states["a"].paused = true;
    auto count = counts(states, 1);
    check(count["a"] == 0 && near(count["b"], 500) && near(count["c"], 500), "split: the share of a paused one goes to the others");
    check(arrange(states, mode, "a").back() == "a", "split: paused last");
    states = {{"a", state(100, true)}, {"b", state(0)}, {"c", state(0)}};
    check(arrange(states, mode, "", 3) == Models{"b", "c", "a"}, "split: the ones without a share step in");
}

void check_speeds() {
    const auto near = [](double a, double b) { return a > b - 0.001 && a < b + 0.001; };
    using Clock = ModelSpeeds::Clock;
    const Clock::time_point now{std::chrono::hours(1)};
    ModelSpeeds speeds;
    const auto seconds = [&](const char* model) { return speeds.find(model) ? speeds.find(model)->seconds : -1.0; };
    speeds.add("a", 0.5, 2.5, 100, now);  // 20 ms per token
    check(near(seconds("a"), 4.5) && speeds.find("a")->exact && speeds.find("a")->tried == now, "speed");
    speeds.add("one", 5.0, 5.0, 100, now);
    speeds.add("pieces", 5.0, 5.002, 100, now);
    check(near(seconds("one"), 10.0) && near(seconds("pieces"), 10.004), "a reply that came all at once");
    speeds.add("short", 0.5, 0.6, 3, now);
    check(near(seconds("short"), 0.6) && !speeds.find("short")->exact && !speeds.find("none"), "only a short reply");
    speeds.add("short", 0.5, 2.5, 100, now);
    speeds.add("short", 0.1, 0.1, 1, now);
    check(near(seconds("short"), 4.5) && speeds.find("short")->exact, "a longer one says more");
    for (int i = 0; i < 30; ++i) speeds.add("a", 0.1, 1.1, 100, now);
    check(near(seconds("a"), 2.1), "follows changes");
    speeds.add("a", 30.0, 32.0, 100, now + std::chrono::seconds(1));
    check(seconds("a") > 10.0, "one bad time");
    speeds.add("a", 0.1, 1.1, 100, now + std::chrono::minutes(11));
    check(near(seconds("a"), 2.1), "is replaced later");

    speeds.add_failure("bad", false, now);
    check(seconds("bad") == 0.0 && speeds.find("bad")->tried == now, "a try without a time");
    for (int i = 0; i < 9; ++i) speeds.add_failure("bad", false, now);
    check(!speeds.find("bad")->failing, "clients that leave are no errors");
    for (int i = 0; i < ModelSpeeds::kFailures; ++i) speeds.add_failure("bad", true, now);
    check(speeds.find("bad")->failing, "failing");
    speeds.add("bad", 0.1, 0.1, 2, now);
    check(!speeds.find("bad")->failing, "until it works");
    for (size_t i = 0; i < 3 * ModelSpeeds::kMaxModels; ++i) speeds.add("m" + std::to_string(i), 0.1, 1.0, 10, now);
    check(speeds.find("m" + std::to_string(3 * ModelSpeeds::kMaxModels - 1)).has_value(), "many models");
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

    check_split();
    check_conversations();
    for (const auto mode : kRouteModes) {
        check(parse_route_mode(route_mode_name(mode)) == mode, "mode names");
    }
    check(!parse_route_mode("quickest"), "unknown mode");
    check_cheapest();
    check_fastest();
    check_speeds();

    std::cout << (failures ? "Load balancing tests failed" : "All load balancing tests passed") << std::endl;
    return failures ? 1 : 0;
}
