#include "snapllm/reply_cache.h"

extern "C" {
#include "sha256.h"
}

#include <algorithm>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>

namespace snapllm {
namespace {

/// Each part has its length in front, so that no two requests look the same.
class Parts {
public:
    void add(std::string_view text) {
        add(static_cast<uint64_t>(text.size()));
        data_.append(text);
    }
    template <typename Number, typename = std::enable_if_t<std::is_arithmetic_v<Number>>>
    void add(Number number) {
        data_.append(reinterpret_cast<const char*>(&number), sizeof(number));
    }
    ReplyCache::Key hash() const {
        static_assert(std::tuple_size_v<ReplyCache::Key> == SHA256_DIGEST_SIZE);
        ReplyCache::Key key{};
        sha256_hash(key.data(), reinterpret_cast<const unsigned char*>(data_.data()), data_.size());
        return key;
    }

private:
    std::string data_;
};

/// What an entry needs besides the texts, roughly.
constexpr size_t kEntryBytes = 300;

/// One reply must not push out most of the others, or be too long for one line of a stream.
size_t largest(const ReplyCache::Settings& settings) { return std::min(settings.max_bytes / 8, size_t{1024 * 1024}); }

}  // namespace

ReplyCache::Key ReplyCache::key(const std::string& model, const std::vector<ChatMessageData>& messages,
                                const ChatOptions& options) {
    Parts parts;
    parts.add(options.owner);
    parts.add(model);
    parts.add(static_cast<uint64_t>(messages.size()));
    for (const auto& message : messages) {
        parts.add(message.role);
        parts.add(message.content);
        for (const auto& picture : message.pictures) parts.add(picture->bytes);
    }
    parts.add(options.max_tokens);
    parts.add(options.temperature);
    parts.add(options.top_p);
    parts.add(options.top_k);
    parts.add(options.repeat_penalty);
    parts.add(options.no_think);
    parts.add(options.context_size);
    parts.add(options.compaction);
    parts.add(options.compaction_percent);
    parts.add(options.grammar);
    parts.add(options.response_format);
    parts.add(options.ends_at);
    parts.add(options.plain);
    parts.add(options.allow_cloud);
    parts.add(static_cast<uint64_t>(options.sampling.size()));
    for (const auto& [name, value] : options.sampling) {
        parts.add(name);
        parts.add(value);
    }
    return parts.hash();
}

void ReplyCache::configure(const Settings& settings) {
    std::lock_guard<std::mutex> lock(mutex_);
    settings_ = settings;
    on_ = settings.on;
    if (settings.on) {
        make_room(0);
        return;
    }
    ++version_;
    entries_.clear();
    by_key_.clear();
    bytes_ = 0;
}

size_t ReplyCache::max_reply_bytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return largest(settings_);
}

std::shared_ptr<const SavedReply> ReplyCache::find(const Key& key, Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = by_key_.find(key);
    if (found == by_key_.end()) return nullptr;
    const auto entry = found->second;
    if (now - entry->saved >= settings_.keep) {
        remove(entry);
        return nullptr;
    }
    entries_.splice(entries_.begin(), entries_, entry);
    ++hits_;
    saved_tokens_ += entry->reply->prompt_tokens + entry->reply->generated_tokens;
    saved_cost_ += entry->reply->cost;
    return entry->reply;
}

void ReplyCache::put(const Key& key, SavedReply reply, uint64_t version, Clock::time_point now) {
    reply.text.shrink_to_fit();    // It has grown piece by piece
    const size_t bytes = reply.text.size() + reply.model.size() + kEntryBytes;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!settings_.on || version != version_ || bytes > largest(settings_)) return;
    if (now - cleaned_ >= std::chrono::seconds(1)) remove_old(now);  // Not each time, there can be many
    if (const auto known = by_key_.find(key); known != by_key_.end()) remove(known->second);
    make_room(bytes);
    entries_.push_front({key, std::make_shared<const SavedReply>(std::move(reply)), bytes, now});
    by_key_[key] = entries_.begin();
    bytes_ += bytes;
}

void ReplyCache::forget(const std::string& model) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++version_;
    for (auto entry = entries_.begin(); entry != entries_.end();) {
        const auto next = std::next(entry);
        if (entry->reply->model == model) remove(entry);
        entry = next;
    }
}

void ReplyCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++version_;
    entries_.clear();
    by_key_.clear();
    bytes_ = 0;
}

ReplyCache::Numbers ReplyCache::numbers(Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    remove_old(now);
    return {entries_.size(), bytes_, hits_, misses_, saved_tokens_, saved_cost_};
}

void ReplyCache::remove(Entries::iterator entry) {
    bytes_ -= entry->bytes;
    by_key_.erase(entry->key);
    entries_.erase(entry);
}

void ReplyCache::remove_old(Clock::time_point now) {
    cleaned_ = now;
    for (auto entry = entries_.begin(); entry != entries_.end();) {
        const auto next = std::next(entry);
        if (now - entry->saved >= settings_.keep) remove(entry);
        entry = next;
    }
}

void ReplyCache::make_room(size_t bytes) {
    while (!entries_.empty() && bytes_ + bytes > settings_.max_bytes) remove(std::prev(entries_.end()));
}

}  // namespace snapllm
