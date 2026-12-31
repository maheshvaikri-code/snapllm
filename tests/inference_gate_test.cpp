#include "snapllm/inference_gate.h"

#include <atomic>
#include <iostream>
#include <thread>
#include <vector>

using snapllm::InferenceGate;
using namespace std::chrono_literals;

namespace {
int failures = 0;
void check(bool condition, const char* name) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL " << name << "\n";
}

bool wait_for_waiting(const InferenceGate& gate, size_t count) {
    for (int i = 0; i < 1000 && gate.state().waiting != count; ++i) std::this_thread::sleep_for(1ms);
    return gate.state().waiting == count;
}
}  // namespace

int main() {
    {
        InferenceGate gate;
        check(gate.acquire() && !gate.acquire({}, 5ms), "one slot by default");
        check(gate.state().waiting == 0, "who gave up does not wait");
        gate.release();
        check(gate.acquire({}, 5ms), "a released slot is free");
        gate.set_limit(2);
        check(gate.acquire({}, 5ms) && !gate.acquire({}, 5ms), "two slots");
    }
    {
        InferenceGate gate;
        gate.set_group_limit(2);
        check(gate.acquire("a", 5ms) && gate.acquire("a", 5ms), "a group shares a slot");
        check(!gate.acquire("a", 5ms), "up to its limit");
        check(!gate.acquire("b", 5ms) && !gate.acquire({}, 5ms), "others need a slot");
        const auto state = gate.state();
        check(state.active == 1 && state.grouped == 2, "state");
        gate.release("a");
        check(!gate.acquire("b", 5ms), "a group keeps its slot until the last one is done");
        gate.release("a");
        check(gate.acquire("b", 5ms), "then others get it");
    }
    {
        // Someone else is waiting: the group must not go on forever
        InferenceGate gate;
        gate.set_group_limit(4);
        check(gate.acquire("a"), "group starts");
        std::atomic<bool> image{false};
        std::thread other([&] {
            gate.acquire();
            image = true;
        });
        check(wait_for_waiting(gate, 1), "another request waits");
        check(!gate.acquire("a", 20ms) && !image, "nobody joins meanwhile");
        gate.release("a");
        other.join();
        check(image, "the other request gets its turn");
        gate.release();
        check(gate.acquire("a", 5ms), "and then the group again");
    }
    {
        // A full group does not keep others from a free slot
        InferenceGate gate;
        gate.set_limit(2);
        check(gate.acquire("a"), "group is full");
        std::thread second([&] { gate.acquire("a"); });
        check(wait_for_waiting(gate, 1), "a second one waits");
        check(gate.acquire({}, 5ms), "another request uses the free slot");
        gate.release("a");
        second.join();
        check(gate.state().waiting == 0, "the second one ran");
    }
    {
        // Who gives up must not hold back those behind
        InferenceGate gate;
        gate.set_group_limit(2);
        check(gate.acquire("a"), "group runs");
        std::thread impatient([&] { check(!gate.acquire({}, 60ms), "gives up"); });
        check(wait_for_waiting(gate, 1), "impatient request waits");
        check(gate.acquire("a", 2000ms), "joins once the other gave up");
        impatient.join();
    }
    {
        // Nobody waits for a client that has left
        InferenceGate gate;
        const auto wanted = [] { return true; };
        check(gate.acquire({}, 60ms, wanted), "a free place");
        check(!gate.acquire({}, 60ms, wanted), "the time is over");
        const auto start = std::chrono::steady_clock::now();
        check(!gate.acquire({}, 20000ms, [] { return false; }), "the client has left");
        check(std::chrono::steady_clock::now() - start < 5000ms, "noticed soon");
        check(gate.state().waiting == 0, "does not wait any more");
        gate.release();
        check(gate.acquire({}, 60ms, wanted), "free again");
    }
    {
        InferenceGate gate;
        gate.set_limit(2);
        gate.set_group_limit(3);
        std::atomic<int> slots{0}, plain{0}, most{0}, most_plain{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 12; ++t) {
            threads.emplace_back([&, t] {
                const std::string group = t % 3 == 0 ? "" : t % 3 == 1 ? "a" : "b";
                for (int i = 0; i < 200; ++i) {
                    gate.acquire(group);
                    const int now = ++slots;
                    if (now > most) most = now;
                    if (group.empty() && ++plain > most_plain) most_plain = plain.load();
                    if (group.empty()) --plain;
                    --slots;
                    gate.release(group);
                }
            });
        }
        for (auto& thread : threads) thread.join();
        const auto state = gate.state();
        check(most <= 6 && most_plain <= 2, "never more than allowed");
        check(state.active == 0 && state.grouped == 0 && state.waiting == 0, "everything was returned");
    }
    if (failures == 0) std::cout << "inference gate: all passed\n";
    return failures == 0 ? 0 : 1;
}
