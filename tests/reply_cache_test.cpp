#include "snapllm/reply_cache.h"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <functional>
#include <iostream>
#include <set>
#include <thread>

using namespace snapllm;
using namespace std::chrono_literals;

namespace {

const std::vector<ChatMessageData> kHello = {{"system", "Be brief"}, {"user", "Hello"}};
const ReplyCache::Clock::time_point kStart{};

ReplyCache::Key key_of(const std::string& text) { return ReplyCache::key("m", {{"user", text}}, {}); }

SavedReply reply(const std::string& text, const std::string& model = "m") { return {model, text, 10, 5, false, 0.25}; }

/// Whatever changes the reply has to change the key, and nothing else.
void test_keys() {
    std::set<ReplyCache::Key> keys;
    const auto differs = [&](const std::string& model, const std::vector<ChatMessageData>& messages, const ChatOptions& options) {
        assert(keys.insert(ReplyCache::key(model, messages, options)).second);
    };
    differs("m", kHello, {});
    differs("n", kHello, {});
    differs("m", {{"system", "Be brief"}}, {});
    differs("m", {{"user", "Be brief"}, {"system", "Hello"}}, {});
    // The same letters, divided in another way
    differs("m", {{"system", "Be briefu"}, {"ser", "Hello"}}, {});
    differs("mm", {{"system", "Be brief"}, {"user", "Hell"}, {"", "o"}}, {});
    const std::vector<std::function<void(ChatOptions&)>> changes = {
        [](auto& o) { o.owner = "k1"; }, [](auto& o) { o.owner = "k2"; }, [](auto& o) { o.max_tokens = 7; },
        [](auto& o) { o.temperature = 0.0f; }, [](auto& o) { o.top_p = 0.5f; }, [](auto& o) { o.top_k = 7; },
        [](auto& o) { o.repeat_penalty = 1.0f; }, [](auto& o) { o.no_think = true; }, [](auto& o) { o.context_size = 4096; },
        [](auto& o) { o.compaction = false; }, [](auto& o) { o.compaction_percent = 60; }, [](auto& o) { o.grammar = "x"; },
        [](auto& o) { o.response_format = "x"; }, [](auto& o) { o.ends_at = "x"; }, [](auto& o) { o.plain = true; }, [](auto& o) { o.allow_cloud = true; },
        [](auto& o) { o.sampling["top_p"] = 0.5; }, [](auto& o) { o.sampling["top_p"] = 0.6; },
        [](auto& o) { o.sampling["temperature"] = 0.5; }};
    for (const auto& change : changes) {
        ChatOptions options;
        change(options);
        differs("m", kHello, options);
    }
    ChatOptions same;
    same.use_saved_reply = false;
    same.guess_ahead = false;
    same.team = "t";
    same.via = "x";
    assert(ReplyCache::key("m", kHello, same) == ReplyCache::key("m", kHello, {}));
}

void test_keeping() {
    ReplyCache cache;
    cache.put(key_of("a"), reply("A"), cache.version(), kStart);
    assert(!cache.on() && !cache.find(key_of("a"), kStart));  // Off at first

    cache.configure({true, 10min, 80'000});
    assert(cache.on() && cache.max_reply_bytes() == 10'000);
    cache.put(key_of("a"), reply("A"), cache.version(), kStart);
    const auto found = cache.find(key_of("a"), kStart + 9min);
    assert(found && found->text == "A" && !cache.find(key_of("b"), kStart));
    assert(!cache.find(key_of("a"), kStart + 10min));  // Being used does not make it younger
    auto numbers = cache.numbers(kStart);
    assert(numbers.replies == 0 && numbers.bytes == 0 && numbers.hits == 1 && numbers.saved_tokens == 15);
    assert(numbers.saved_cost == 0.25);

    // The newest reply counts
    cache.put(key_of("a"), reply("A"), cache.version(), kStart);
    cache.put(key_of("a"), reply("B"), cache.version(), kStart);
    assert(cache.find(key_of("a"), kStart)->text == "B" && cache.numbers(kStart).replies == 1);
    // Old ones do not stay in memory until somebody asks for them
    assert(cache.numbers(kStart + 10min).replies == 0);

    // A shorter time counts at once
    cache.put(key_of("a"), reply("A"), cache.version(), kStart);
    cache.configure({true, 1min, 80'000});
    assert(!cache.find(key_of("a"), kStart + 2min));
}

void test_memory() {
    ReplyCache cache;
    cache.configure({true, 10min, 80'000});
    cache.put(key_of("large"), reply(std::string(10'000, 'x')), cache.version(), kStart);
    assert(cache.numbers(kStart).replies == 0);
    for (int i = 0; i < 100; ++i) {
        cache.put(key_of(std::to_string(i)), reply(std::string(7'000, 'x')), cache.version(), kStart);
        assert(cache.numbers(kStart).bytes <= 80'000);
        assert(cache.find(key_of("0"), kStart));       // Used all the time, so it stays
    }
    const auto many = cache.numbers(kStart);
    assert(many.replies == 10 && !cache.find(key_of("50"), kStart) && cache.find(key_of("99"), kStart));
    // Somebody may still read a reply that is removed
    const auto held = cache.find(key_of("99"), kStart);
    cache.configure({true, 10min, 16'000});
    assert(cache.numbers(kStart).replies == 2);
    cache.configure({false, 10min, 80'000});
    assert(cache.numbers(kStart).replies == 0 && cache.numbers(kStart).bytes == 0 && held->text.size() == 7'000);
}

void test_forgetting() {
    ReplyCache cache;
    cache.configure({true, 10min, 80'000});
    cache.put(key_of("a"), reply("A", "one"), cache.version(), kStart);
    cache.put(key_of("b"), reply("B", "two"), cache.version(), kStart);
    const auto before = cache.version();
    cache.forget("one");
    assert(!cache.find(key_of("a"), kStart) && cache.find(key_of("b"), kStart));
    cache.put(key_of("a"), reply("A", "one"), before, kStart);  // The old model was still writing it
    assert(!cache.find(key_of("a"), kStart));
    cache.put(key_of("a"), reply("A", "one"), cache.version(), kStart);
    assert(cache.find(key_of("a"), kStart));
    cache.clear();
    assert(cache.numbers(kStart).replies == 0 && cache.version() != before);
}

void test_threads() {
    ReplyCache cache;
    cache.configure({true, 10min, 20'000});
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&cache, t] {
            for (int i = 0; i < 2'000; ++i) {
                const std::string text = std::to_string(i % 97);
                if (const auto found = cache.find(key_of(text))) assert(found->text == text);
                cache.put(key_of(text), reply(text), cache.version());
                if (i % 500 == t) cache.forget("m");
                if (i % 700 == t) cache.configure({true, 10min, static_cast<size_t>(10'000 + t)});
                cache.count_miss();
            }
        });
    }
    for (auto& thread : threads) thread.join();
    assert(cache.numbers().bytes <= 20'000 && cache.numbers().misses == 16'000);
}

}  // namespace

int main() {
    test_keys();
    test_keeping();
    test_memory();
    test_forgetting();
    test_threads();
    std::cout << "Reply cache tests passed" << std::endl;
}
