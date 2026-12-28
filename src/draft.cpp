#include "snapllm/draft.h"

#include <algorithm>

namespace snapllm {

std::vector<int32_t> Drafter::propose(const std::vector<int32_t>& text, int32_t latest, size_t most) {
    if (pause_ > 0) {
        --pause_;
        return {};
    }
    most = std::min(most, size_);
    if (most == 0 || text.size() < kShortestMatch) return {};
    // The longest match counts, and the latest of those that are as long. A match ends with
    // `latest`, and at least one token has to follow it.
    size_t best = 0;               // Where the guess starts
    size_t longest = kShortestMatch - 1;
    for (size_t next = text.size(); next >= kShortestMatch; --next) {
        if (text[next - 1] != latest) continue;
        size_t match = 1;
        while (match < kLongestMatch && match < next && text[next - 1 - match] == text[text.size() - match]) ++match;
        if (match <= longest) continue;
        best = next;
        longest = match;
        if (match == kLongestMatch) break;
    }
    if (best == 0) return {};
    const auto begin = text.begin() + static_cast<std::ptrdiff_t>(best);
    std::vector<int32_t> guess(begin, begin + static_cast<std::ptrdiff_t>(std::min(most, text.size() - best)));
    if (guess.size() < most) guess.push_back(latest);
    return guess;
}

void Drafter::learn(size_t proposed, size_t right) {
    if (proposed == 0) return;
    if (right == 0) {
        ++misses_;
        pause_ = std::min<size_t>(size_t{1} << std::min<size_t>(misses_, 10), kLongestPause);
        size_ = 4;
        return;
    }
    misses_ = 0;
    size_ = right == proposed ? std::min(size_ * 2, kLongest) : std::max<size_t>(right + 1, 4);
}

}  // namespace snapllm
