// (longshot, the render thread) The last submission of each of the game's queues, for its fences: NVN's fences are per queue, so
// a fence taken on one is that queue's last submission, not the newest one of any queue. On the submitting thread's replay
// vk_replay.cpp keeps this under sync_order_mu (q_last, value_queue); the render thread's queues are its own, so the game's threads
// keep this one, written as a submission is handed over. Apart so it is checked without the renderer
// (gpu/vk/tests/replay/queue_fences.cpp).
//
// What went wrong without it: the game's main thread waits once a frame for the frame before (nvnSyncWait), then writes the
// frame's data and signals the event its presentation queue's submission waits for. That submission, stopped, was older than
// the fence, which was the newest value of any queue and passed only once everything older was done: the main thread waited
// for the work that waited for the main thread, until queue_hold_ms (50) made the frame's work go past its waits.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <unordered_map>

namespace mkwvk {
class QueueFences {
public:
    static constexpr size_t kKept = 8192;   // (as value_rec keeps)
    /// A submission of queue handed over with this value (values only rise). done(): the value everything up to is finished; past
    /// kKept the values up to it are dropped, never one that is not finished, which a thread may wait for
    template <class Done>
    void submitted(uint64_t queue, uint64_t value, Done done) {
        if (!queue) return;
        std::lock_guard lk(mu);
        last_[queue] = value;
        values.emplace_hint(values.end(), value, queue);
        if (values.size() > kKept) values.erase(values.begin(), values.upper_bound(done()));
    }
    /// The queue's last submission; 0: none handed over
    uint64_t last(uint64_t queue) {
        std::lock_guard lk(mu);
        const auto it = last_.find(queue);
        return it == last_.end() ? 0 : it->second;
    }
    /// Whether the value is a submission of a queue's (else a present's, one of no queue, or one finished long ago)
    bool known(uint64_t value) {
        std::lock_guard lk(mu);
        return values.count(value) != 0;
    }

private:
    std::mutex mu;   // (taken last, held for nothing else)
    std::unordered_map<uint64_t, uint64_t> last_;
    std::map<uint64_t, uint64_t> values;
};
}   // namespace mkwvk
