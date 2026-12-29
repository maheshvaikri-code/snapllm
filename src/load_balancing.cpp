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
    return mode == RouteMode::Share ? "share" : mode == RouteMode::Overflow ? "overflow" : "order";
}

std::optional<RouteMode> parse_route_mode(const std::string& name) {
    for (const RouteMode mode : {RouteMode::Order, RouteMode::Overflow, RouteMode::Share}) {
        if (name == route_mode_name(mode)) return mode;
    }
    return std::nullopt;
}

std::vector<std::string> arrange_models(
    std::vector<std::string> models, RouteMode mode,
    const std::function<ModelState(const std::string&)>& state_of,
    const std::string& preferred, uint64_t turn) {
    if (models.size() < 2) return models;
    if (mode == RouteMode::Share) {
        std::rotate(models.begin(), models.begin() + static_cast<std::ptrdiff_t>(turn % models.size()),
                    models.end());
    }
    struct Ranked {
        std::tuple<bool, bool, double> rank;  ///< Lowest first
        std::string model;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(models.size());
    for (auto& model : models) {
        const ModelState state = state_of(model);
        const size_t parallel = std::max<size_t>(state.parallel, 1);
        const bool full = state.chats >= parallel;
        // With this chat, so that a large server gets more than a small one
        const double load = static_cast<double>(state.chats + 1) / static_cast<double>(parallel);
        std::tuple<bool, bool, double> rank{state.paused, false, 0.0};
        if (mode == RouteMode::Overflow) {
            rank = {state.paused, full, full ? load : 0.0};
        } else if (mode == RouteMode::Share) {
            rank = {state.paused, full, model == preferred && !full ? 0.0 : load};
        }
        ranked.push_back({rank, std::move(model)});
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
