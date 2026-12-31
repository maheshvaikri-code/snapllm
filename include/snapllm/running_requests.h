/**
 * @file running_requests.h
 * @brief Limits how many requests of one key are worked on at the same time
 */

#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace snapllm {

class RunningRequests {
public:
    /// Three quarters of the threads that the server has at most.
    static constexpr int kMost = 48;

    /// A place until the result is destroyed, or nothing if the key has too many.
    std::shared_ptr<void> begin(const std::string& key) {
        const std::lock_guard<std::mutex> lock(state_->mutex);
        int& count = state_->counts[key];
        if (count >= kMost) return nullptr;
        ++count;
        return std::shared_ptr<void>(state_.get(), [state = state_, key](void*) {
            const std::lock_guard<std::mutex> again(state->mutex);
            const auto found = state->counts.find(key);
            if (--found->second == 0) state->counts.erase(found);
        });
    }

private:
    struct State {
        std::mutex mutex;
        std::map<std::string, int> counts;
    };
    const std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace snapllm
