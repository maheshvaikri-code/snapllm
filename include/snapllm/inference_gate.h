/**
 * @file inference_gate.h
 * @brief Limits how much work runs on the GPU at the same time
 */

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace snapllm {

/**
 * Work normally takes a slot of its own. Work of the same group, such as chats with
 * the same model, is computed together and shares one slot. Whoever waits for a slot
 * stops later requests from joining, so a busy model cannot block the others forever.
 */
class InferenceGate {
public:
    struct State {
        size_t active = 0;         ///< Slots in use
        size_t limit = 1;
        size_t grouped = 0;        ///< Requests that run in groups
        size_t waiting = 0;
    };

    void set_limit(size_t slots);
    void set_group_limit(size_t requests);

    /// Waits for a place, without a timeout forever. Returns false if there was none, or if
    /// `wanted` says that nobody waits for it any more.
    bool acquire(const std::string& group = {},
                 std::optional<std::chrono::milliseconds> timeout = std::nullopt,
                 const std::function<bool()>& wanted = {});
    /// `group` must be the one that was acquired.
    void release(const std::string& group = {});
    State state() const;

private:
    struct Waiter {
        const std::string& group;
        bool admitted = false;
    };
    void admit();

    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::list<Waiter> waiters_;    ///< Oldest first
    std::map<std::string, size_t> groups_;
    size_t active_ = 0;
    size_t limit_ = 1;
    size_t group_limit_ = 1;
};

}  // namespace snapllm
