#include "snapllm/draft.h"

#include <iostream>
#include <numeric>
#include <string>

using snapllm::Drafter;
using Tokens = std::vector<int32_t>;

namespace {
int failures = 0;

void check(bool ok, const std::string& what, const Tokens& got = {}) {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL " << what << ":";
    for (const int32_t token : got) std::cerr << ' ' << token;
    std::cerr << "\n";
}

void expect(const Tokens& text, int32_t latest, size_t most, const Tokens& wanted, const std::string& what) {
    const Tokens got = Drafter().propose(text, latest, most);
    check(got == wanted, what, got);
}
}  // namespace

int main() {
    expect({1, 2, 3, 4, 5, 6, 9, 1, 2}, 3, 3, {4, 5, 6}, "what came last time");
    expect({1, 2, 3, 4, 9, 1, 2, 3, 5, 8, 1, 2}, 3, 1, {5}, "the latest of two");
    expect({0, 1, 2, 3, 4, 9, 7, 1, 2, 3, 5, 8, 0, 1, 2}, 3, 1, {4}, "the longer match");
    expect({1, 2, 4, 9, 1}, 2, 4, {}, "too short a match");
    expect({7, 7, 7}, 7, 8, {7}, "up to the end");
    expect({1, 2, 3, 1, 2}, 3, 8, {1, 2, 3}, "with the latest token");
    expect({1, 2, 3, 4, 1, 2}, 3, 0, {}, "no room");
    for (const Tokens& text : {Tokens{}, Tokens{1}, Tokens{1, 1}}) expect(text, 1, 8, {}, "too little text");

    Tokens text(200);
    std::iota(text.begin(), text.end(), 0);
    text.insert(text.end(), {0, 1, 2});
    Drafter lucky;
    for (const size_t size : {8U, 16U, 32U, 32U}) {
        const auto guess = lucky.propose(text, 3, 100);
        check(guess.size() == size && guess.front() == 4, "longer while it is right", guess);
        lucky.learn(guess.size(), guess.size());
    }
    lucky.learn(32, 5);
    check(lucky.propose(text, 3, 100).size() == 6, "shorter after a mistake");

    Drafter unlucky;
    const auto tokens_until_next = [&] {
        size_t count = 0;
        while (unlucky.propose(text, 3, 100).empty()) ++count;
        return count;
    };
    size_t before = 0;
    for (int i = 0; i < 100; ++i) {
        unlucky.learn(4, 0);
        const size_t now = tokens_until_next();
        check(now >= before && now >= 2 && now <= 64, "pauses get longer, with an end");
        before = now;
    }
    check(before == 64, "the longest pause");
    unlucky.learn(4, 1);
    check(tokens_until_next() == 0, "no pause after a right guess");
    unlucky.learn(0, 0);
    check(tokens_until_next() == 0, "nothing to learn without a guess");
    std::cout << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
