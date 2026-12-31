#include "snapllm/inference_gate.h"

#include <algorithm>

namespace snapllm {

void InferenceGate::set_limit(size_t slots) {
    std::lock_guard<std::mutex> lock(mutex_);
    limit_ = std::max<size_t>(slots, 1);
    admit();
}

void InferenceGate::set_group_limit(size_t requests) {
    std::lock_guard<std::mutex> lock(mutex_);
    group_limit_ = std::max<size_t>(requests, 1);
    admit();
}

void InferenceGate::admit() {
    bool any = false;
    for (auto& waiter : waiters_) {
        if (waiter.admitted) continue;
        const auto group = groups_.find(waiter.group);
        if (group != groups_.end()) {
            if (group->second >= group_limit_) continue;  // Others may still fit
            ++group->second;
        } else {
            if (active_ >= limit_) break;
            ++active_;
            if (!waiter.group.empty()) groups_[waiter.group] = 1;
        }
        waiter.admitted = any = true;
    }
    if (any) changed_.notify_all();
}

bool InferenceGate::acquire(const std::string& group, std::optional<std::chrono::milliseconds> timeout,
                            const std::function<bool()>& wanted) {
    std::unique_lock<std::mutex> lock(mutex_);
    const auto self = waiters_.insert(waiters_.end(), {group});
    admit();
    const auto ready = [&] { return self->admitted; };
    if (wanted) {
        constexpr std::chrono::milliseconds kLook{250};
        const auto start = std::chrono::steady_clock::now();
        while (!changed_.wait_for(lock, kLook, ready)) {
            if (timeout && std::chrono::steady_clock::now() - start >= *timeout) break;
            lock.unlock();
            const bool go_on = wanted();
            lock.lock();
            if (!go_on) break;
        }
    } else if (timeout) {
        changed_.wait_for(lock, *timeout, ready);
    } else {
        changed_.wait(lock, ready);
    }
    const bool admitted = self->admitted;
    waiters_.erase(self);
    if (!admitted) admit();  // It may have held others back
    return admitted;
}

void InferenceGate::release(const std::string& group) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = groups_.find(group);
    if (found != groups_.end()) {
        if (--found->second > 0) {
            admit();
            return;
        }
        groups_.erase(found);
    }
    if (active_ > 0) --active_;
    admit();
}

InferenceGate::State InferenceGate::state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    State state{active_, limit_, 0, 0};
    for (const auto& [name, count] : groups_) state.grouped += count;
    for (const auto& waiter : waiters_) state.waiting += waiter.admitted ? 0 : 1;
    return state;
}

}  // namespace snapllm
