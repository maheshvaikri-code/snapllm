/**
 * @file draft.h
 * @brief Guesses how a reply goes on, from what is already in the conversation
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace snapllm {

/**
 * Replies often repeat a part of the conversation, such as code that is being changed.
 * Checking several guessed tokens takes a model little longer than writing one, so every
 * right guess saves time. A wrong one costs a little; guessing pauses when it does not pay.
 */
class Drafter {
public:
    /// What came the last time after the end of `text` and `latest`, the token after it. At
    /// most `most` tokens, often none.
    std::vector<int32_t> propose(const std::vector<int32_t>& text, int32_t latest, size_t most);
    /// How many of the proposed tokens were right.
    void learn(size_t proposed, size_t right);

private:
    static constexpr size_t kLongest = 32;
    static constexpr size_t kShortestMatch = 3;
    static constexpr size_t kLongestMatch = 16;
    static constexpr size_t kLongestPause = 64;

    size_t size_ = 8;              ///< Tokens to propose; grows while they are right
    size_t pause_ = 0;             ///< Tokens to write before the next guess
    size_t misses_ = 0;            ///< In a row
};

}  // namespace snapllm
