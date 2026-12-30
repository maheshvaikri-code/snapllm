#include "snapllm/load_balancing.h"

#include <algorithm>
#include <tuple>

namespace snapllm {
namespace {

/// One hash for each beginning of the conversation: the first message, the first two, ...
std::vector<uint64_t> beginnings(const std::vector<ChatMessageData>& messages) {
    TextHash hash;
    std::vector<uint64_t> hashes;
    hashes.reserve(messages.size());
    for (const auto& message : messages) {
        hash.add(message.role);
        hash.add(message.content);
        hash.add_pictures(message);
        hashes.push_back(hash.value);
    }
    return hashes;
}

}  // namespace

void TextHash::add(const std::string& text) {
    for (const char character : text) {
        value = (value ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
    }
    value = (value ^ 0xFFU) * 1099511628211ULL;  // Separator; never valid UTF-8
}

void TextHash::add_pictures(const ChatMessageData& message) {
    for (const auto& picture : message.pictures) {  // Enough to tell them apart, and fast
        add(std::to_string(picture->bytes.size()));
        add(picture->bytes.substr(picture->bytes.size() - std::min<size_t>(picture->bytes.size(), 16384)));
    }
}

const char* route_mode_name(RouteMode mode) {
    switch (mode) {
        case RouteMode::Order: break;
        case RouteMode::Overflow: return "overflow";
        case RouteMode::Share: return "share";
        case RouteMode::Cheapest: return "cheapest";
        case RouteMode::Fastest: return "fastest";
        case RouteMode::Split: return "split";
    }
    return "order";
}

std::optional<RouteMode> parse_route_mode(const std::string& name) {
    for (const RouteMode mode : kRouteModes) {
        if (name == route_mode_name(mode)) return mode;
    }
    return std::nullopt;
}

ModelSpeeds::Entry& ModelSpeeds::entry_of(const std::string& model) {
    if (entries_.size() >= kMaxModels && entries_.count(model) == 0) entries_.clear();
    return entries_[model];
}

void ModelSpeeds::add(const std::string& model, double first, double last, size_t tokens, Clock::time_point now) {
    constexpr double kWeight = 0.3;        // Of the newest reply
    constexpr size_t kEnoughTokens = 8;    // Fewer say nothing about the writing speed
    constexpr double kNoModelWrites = 1e-4;  // Seconds for a token. So it came all at once, for example from a proxy
    if (tokens == 0 || first < 0.0 || last < first) return add_failure(model, false, now);
    std::lock_guard<std::mutex> lock(mutex_);
    Entry& entry = entry_of(model);
    entry.tried = now;
    entry.failures = 0;
    if (tokens < kEnoughTokens) {
        entry.short_reply = last;
        return;
    }
    double per_token = (last - first) / static_cast<double>(tokens);
    if (per_token < kNoModelWrites) {
        first = 0.0;
        per_token = last / static_cast<double>(tokens);
    }
    // An old time says little, for example if the model was being loaded then
    const bool replace = !entry.measured || std::chrono::duration<double>(now - *entry.measured).count() >= kOldSeconds;
    const double weight = replace ? 1.0 : kWeight;
    entry.first += weight * (first - entry.first);
    entry.per_token += weight * (per_token - entry.per_token);
    entry.measured = now;
}

void ModelSpeeds::add_failure(const std::string& model, bool error, Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    Entry& entry = entry_of(model);
    entry.tried = now;
    if (error && entry.failures < kFailures) ++entry.failures;
}

std::optional<ModelSpeeds::Speed> ModelSpeeds::find(const std::string& model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto known = entries_.find(model);
    if (known == entries_.end()) return std::nullopt;
    const Entry& entry = known->second;
    const double seconds = entry.measured ? entry.first + kUsualTokens * entry.per_token : entry.short_reply;
    return Speed{seconds, entry.measured.has_value(), entry.failures >= kFailures, entry.tried};
}

namespace {

/// Each model gets its share of the turns, spread evenly: after ten turns a share of 10% had about one.
/// Shares of models that are paused go to the others in proportion.
std::vector<std::string> split_models(std::vector<std::string> models,
                                      const std::function<ModelState(const std::string&)>& state_of,
                                      const std::string& preferred, uint64_t turn) {
    struct Part {
        std::string model;
        bool paused;
        int share;
    };
    std::vector<Part> parts;
    uint64_t total = 0;
    bool stays = false;
    for (auto& model : models) {
        const ModelState state = state_of(model);
        const int share = std::max(state.share, 0);
        if (!state.paused) total += static_cast<uint64_t>(share);
        stays = stays || (model == preferred && !state.paused && share > 0);
        parts.push_back({std::move(model), state.paused, share});
    }
    std::string first = stays ? preferred : std::string();
    if (!stays && total > 0) {
        // Multiples of the golden ratio fill a range evenly, however few turns there are
        uint64_t place = (((turn * 0x9E3779B97F4A7C15ULL) >> 32) * total) >> 32;
        for (const auto& part : parts) {
            if (part.paused) continue;
            if (place < static_cast<uint64_t>(part.share)) {
                first = part.model;
                break;
            }
            place -= static_cast<uint64_t>(part.share);
        }
    }
    std::stable_sort(parts.begin(), parts.end(), [&](const Part& a, const Part& b) {
        return std::make_tuple(a.paused, a.model != first, -a.share) < std::make_tuple(b.paused, b.model != first, -b.share);
    });
    models.clear();
    for (auto& part : parts) models.push_back(std::move(part.model));
    return models;
}

}  // namespace

std::vector<std::string> arrange_models(
    std::vector<std::string> models, RouteMode mode,
    const std::function<ModelState(const std::string&)>& state_of,
    const std::string& preferred, uint64_t turn, bool explore) {
    constexpr double kWorthStaying = 1.5;  // Reading a conversation again takes time, too
    constexpr double kUnknown = 1e9;
    if (models.size() < 2) return models;
    if (mode == RouteMode::Split) return split_models(std::move(models), state_of, preferred, turn);
    if (keeps_conversations(mode)) {
        std::rotate(models.begin(), models.begin() + static_cast<std::ptrdiff_t>(turn % models.size()),
                    models.end());
    }
    struct Ranked {
        std::tuple<bool, double, bool, double> rank;  ///< Lowest first
        std::string model;
        ModelState state;
        bool full;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(models.size());
    double best_time = kUnknown;
    for (auto& model : models) {
        const ModelState state = state_of(model);
        const bool full = state.chats >= std::max<size_t>(state.parallel, 1);
        if (!state.paused && !state.failing && !full && state.seconds > 0.0) best_time = std::min(best_time, state.seconds);
        ranked.push_back({{}, std::move(model), state, full});
    }
    const Ranked* another = nullptr;  // The one without a try for the longest time
    // Mixed, so that no regular pattern of requests always misses it or always hits it
    const uint64_t mixed = (turn + 1) * 0x9E3779B97F4A7C15ULL;
    if (mode == RouteMode::Fastest && explore && preferred.empty() && (mixed >> 32) % kTryOthers == 0) {
        for (const auto& entry : ranked) {
            const auto& state = entry.state;
            const bool best = state.seconds > 0.0 && state.seconds <= best_time && !state.failing;
            if (state.paused || entry.full || state.being_tried || best || state.tried_ago < kOldSeconds) continue;
            if (!another || state.tried_ago > another->state.tried_ago) another = &entry;
        }
    }
    for (auto& entry : ranked) {
        const auto& state = entry.state;
        // With this chat, so that a large server gets more than a small one
        const double load = static_cast<double>(state.chats + 1) / static_cast<double>(std::max<size_t>(state.parallel, 1));
        const bool stays = entry.model == preferred && !entry.full;
        entry.rank = {state.paused, 0.0, false, 0.0};
        if (mode == RouteMode::Overflow) {
            entry.rank = {state.paused, 0.0, entry.full, entry.full ? load : 0.0};
        } else if (mode == RouteMode::Share || mode == RouteMode::Cheapest) {
            entry.rank = {state.paused, mode == RouteMode::Cheapest ? state.price : 0.0, entry.full, stays ? 0.0 : load};
        } else if (mode == RouteMode::Fastest) {
            // A new model gets one try. The other chats do not wait for the result
            const bool is_new = explore && !state.being_tried && state.tried_ago >= kOldSeconds;
            double time = state.seconds > 0.0 ? state.seconds : is_new ? 0.0 : kUnknown + load;
            if (state.failing) time = 2 * kUnknown;
            else if (stays && state.seconds <= best_time * kWorthStaying) time = -2.0;
            if (&entry == another) time = -1.0;
            entry.rank = {state.paused, 0.0, entry.full, time};
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const Ranked& a, const Ranked& b) { return a.rank < b.rank; });
    models.clear();
    for (auto& entry : ranked) models.push_back(std::move(entry.model));
    return models;
}

std::vector<ChatMessageData> pieces_of_text(const std::string& owner, const std::string& text) {
    constexpr size_t kFirst = 64;
    if (text.size() < kFirst) return {};
    // Many files begin alike, and not everybody should end up on the same server
    std::vector<ChatMessageData> pieces{{owner, text.substr(0, kFirst), {}}};
    for (size_t size = kFirst; size <= text.size() / 2; size *= 2) pieces.push_back({"", text.substr(size, size)});
    return pieces;
}

void ChatPlacement::remember(const std::vector<ChatMessageData>& messages, const std::string& model,
                             Clock::time_point now) {
    if (!messages.empty()) remember_key(beginnings(messages).back(), model, now);
}

std::string ChatPlacement::find(const std::vector<ChatMessageData>& messages, Clock::time_point now) const {
    return find_keys(beginnings(messages), now);
}

void ChatPlacement::remember_key(uint64_t key, const std::string& model, Clock::time_point now) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto known = by_key_.find(key); known != by_key_.end()) {
        entries_.erase(known->second);
        by_key_.erase(known);
    }
    entries_.push_front({key, model, now});
    by_key_[key] = entries_.begin();
    while (entries_.size() > most_ || now - entries_.back().used > kKeep) {
        by_key_.erase(entries_.back().key);
        entries_.pop_back();
    }
}

std::string ChatPlacement::find_keys(const std::vector<uint64_t>& hashes, Clock::time_point now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto hash = hashes.rbegin(); hash != hashes.rend(); ++hash) {
        const auto known = by_key_.find(*hash);
        if (known != by_key_.end() && now - known->second->used <= kKeep) return known->second->model;
    }
    return {};
}

}  // namespace snapllm
