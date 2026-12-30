#include "snapllm/load_balancing.h"

#include <algorithm>
#include <tuple>

namespace snapllm {
namespace {

/// One hash for each beginning of the conversation: the first message, the first two, ...
std::vector<uint64_t> beginnings(const std::vector<ChatMessageData>& messages) {
    uint64_t hash = 14695981039346656037ULL;  // FNV-1a
    const auto add = [&hash](const std::string& text) {
        for (const char character : text) {
            hash = (hash ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
        }
        hash = (hash ^ 0xFFU) * 1099511628211ULL;  // Separator; never valid UTF-8
    };
    std::vector<uint64_t> hashes;
    hashes.reserve(messages.size());
    for (const auto& message : messages) {
        add(message.role);
        add(message.content);
        for (const auto& picture : message.pictures) {  // Enough to tell them apart, and fast
            add(std::to_string(picture->bytes.size()));
            add(picture->bytes.substr(picture->bytes.size() - std::min<size_t>(picture->bytes.size(), 16384)));
        }
        hashes.push_back(hash);
    }
    return hashes;
}

}  // namespace

const char* route_mode_name(RouteMode mode) {
    switch (mode) {
        case RouteMode::Order: break;
        case RouteMode::Overflow: return "overflow";
        case RouteMode::Share: return "share";
        case RouteMode::Cheapest: return "cheapest";
        case RouteMode::Fastest: return "fastest";
    }
    return "order";
}

std::optional<RouteMode> parse_route_mode(const std::string& name) {
    for (const RouteMode mode : kRouteModes) {
        if (name == route_mode_name(mode)) return mode;
    }
    return std::nullopt;
}

void ModelSpeeds::add(const std::string& model, double first, double total, size_t tokens, Clock::time_point now) {
    constexpr double kWeight = 0.3;      // Of the newest reply
    constexpr size_t kEnoughTokens = 8;  // Fewer say nothing about the writing speed
    if (tokens == 0 || first < 0.0 || total < first) return;
    double per_token = (total - first) / static_cast<double>(tokens);
    if (tokens >= kEnoughTokens && total - first < 0.001) {  // It came in one piece
        first = 0.0;
        per_token = total / static_cast<double>(tokens);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto known = entries_.find(model);
    if (known == entries_.end() && entries_.size() >= kMaxModels) entries_.clear();
    Entry& entry = entries_[model];
    const bool is_new = entry.measured == Clock::time_point{};
    entry.first = is_new ? first : entry.first + kWeight * (first - entry.first);
    if (tokens >= kEnoughTokens) {
        entry.per_token = !entry.has_rate ? per_token : entry.per_token + kWeight * (per_token - entry.per_token);
        entry.has_rate = true;
    }
    entry.measured = now;
}

std::optional<ModelSpeeds::Speed> ModelSpeeds::find(const std::string& model) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto known = entries_.find(model);
    if (known == entries_.end() || !known->second.has_rate) return std::nullopt;
    return Speed{known->second.first + kUsualTokens * known->second.per_token, known->second.measured};
}

std::vector<std::string> arrange_models(
    std::vector<std::string> models, RouteMode mode,
    const std::function<ModelState(const std::string&)>& state_of,
    const std::string& preferred, uint64_t turn) {
    constexpr double kOldMeasurement = 600.0;  // Seconds
    constexpr double kWorthStaying = 1.5;      // Reading a conversation again takes time, too
    constexpr double kUnknown = 1e9;
    if (models.size() < 2) return models;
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
        if (!state.paused && !full && state.seconds > 0.0) best_time = std::min(best_time, state.seconds);
        ranked.push_back({{}, std::move(model), state, full});
    }
    // The one whose measurement is the oldest gets another chance now and then
    const Ranked* another = nullptr;
    if (mode == RouteMode::Fastest && preferred.empty() && turn % kTryOthers == kTryOthers - 1) {
        for (const auto& entry : ranked) {
            if (entry.state.paused || entry.full || entry.state.seconds <= best_time || entry.state.measured_ago < kOldMeasurement) continue;
            if (!another || entry.state.measured_ago > another->state.measured_ago) another = &entry;
        }
    }
    for (auto& entry : ranked) {
        const auto& [chats, parallel, paused, price, seconds, measured_ago] = entry.state;
        // With this chat, so that a large server gets more than a small one
        const double load = static_cast<double>(chats + 1) / static_cast<double>(std::max<size_t>(parallel, 1));
        const bool stays = entry.model == preferred && !entry.full;
        entry.rank = {paused, 0.0, false, 0.0};
        if (mode == RouteMode::Overflow) {
            entry.rank = {paused, 0.0, entry.full, entry.full ? load : 0.0};
        } else if (mode == RouteMode::Share || mode == RouteMode::Cheapest) {
            entry.rank = {paused, mode == RouteMode::Cheapest ? price : 0.0, entry.full, stays ? 0.0 : load};
        } else if (mode == RouteMode::Fastest) {
            // Each is measured once, by one chat. The others do not wait for the result
            double time = seconds > 0.0 ? seconds : chats == 0 ? 0.0 : kUnknown + load;
            if ((stays && seconds <= best_time * kWorthStaying) || &entry == another) time = -1.0;
            entry.rank = {paused, 0.0, entry.full, time};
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
    if (messages.empty()) return;
    const uint64_t key = beginnings(messages).back();
    std::lock_guard<std::mutex> lock(mutex_);
    if (const auto known = by_key_.find(key); known != by_key_.end()) {
        entries_.erase(known->second);
        by_key_.erase(known);
    }
    entries_.push_front({key, model, now});
    by_key_[key] = entries_.begin();
    while (entries_.size() > kMaxChats || now - entries_.back().used > kKeep) {
        by_key_.erase(entries_.back().key);
        entries_.pop_back();
    }
}

std::string ChatPlacement::find(const std::vector<ChatMessageData>& messages, Clock::time_point now) const {
    const auto hashes = beginnings(messages);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto hash = hashes.rbegin(); hash != hashes.rend(); ++hash) {
        const auto known = by_key_.find(*hash);
        if (known != by_key_.end() && now - known->second->used <= kKeep) return known->second->model;
    }
    return {};
}

}  // namespace snapllm
