// (longshot, the map-change proposal 04's B2) One driver import at a time (vk_memory.cpp import_pool, RX_VK_IMPORT_GATE). An
// import commits the guest pages, asks the driver what the pointer can be imported as and allocates over it: 5-45 ms alone, and
// 80-127 ms in the prefetch's notes when the background thread's import ran beside the replay's own (guess: the two contending
// in the driver). With the gate a synchronous import (the replay waits on it) waits at most for the one import in progress:
// - a synchronous import asks first: from the moment it asks until its import is over, the background thread takes no turn;
// - the background thread takes the gate only when no synchronous import is asking, one chunk at a time.
// A synchronous import that asks while the background's is under way waits for that one alone.
//
// Pure: no Vulkan. Tests: tests/test_import_gate.py (tests/import_gate_test.cpp).
#pragma once
#include <condition_variable>
#include <mutex>

namespace import_gate {

struct Gate {
    // (one lock for the ask and the turn: a background turn is reserved under the same lock that saw nobody asking, so a
    // synchronous import that asks after that look waits for that one import, and one that asked before it is never passed.
    // Two locks, one for the asks and one for the turn, left a gap between the look and the turn where a replay import could
    // ask and still lose the turn: BeanBot's L3 on #3412)
    std::mutex mu;
    std::condition_variable turn_free;   // (a turn given back: the waiting synchronous imports and the background thread look again)
    int asking = 0;                      // (synchronous imports waiting for the turn; under mu)
    bool held = false;                   // (a turn held, by either; under mu)
    // (tests only, tests/import_gate_test.cpp: called with mu held, between the background thread's look and its turn)
    void (*after_background_look)(Gate&) = nullptr;
};

/// One import's turn, for its scope. `on` false (RX_VK_IMPORT_GATE=0): none taken, as before
class Turn {
public:
    Turn(Gate& g, bool background, bool on) : g_(on ? &g : nullptr) {
        if (!g_) return;
        std::unique_lock lk(g_->mu);
        if (background) {
            g_->turn_free.wait(lk, [this] { return g_->asking == 0 && !g_->held; });
            if (g_->after_background_look) g_->after_background_look(*g_);
        } else {
            g_->asking++;
            g_->turn_free.wait(lk, [this] { return !g_->held; });
            g_->asking--;
        }
        g_->held = true;
    }
    ~Turn() {
        if (!g_) return;
        {
            std::lock_guard lk(g_->mu);
            g_->held = false;
        }
        g_->turn_free.notify_all();
    }
    Turn(const Turn&) = delete;
    Turn& operator=(const Turn&) = delete;

private:
    Gate* g_;
};

}  // namespace import_gate
