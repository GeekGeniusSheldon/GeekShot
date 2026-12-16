#pragma once
// (longshot) A host-memory import that failed is not tried again for a short while: otherwise the same range is imported
// again on every use after vkAllocateMemory failed, each attempt 7-130 ms, about 40 times a second.
#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace mkwvk {

struct ImportHolds {
    static constexpr int64_t kGapMs = 2000;
    static constexpr size_t kMax = 256;
    struct Row {
        uint64_t lo, hi;
        int64_t until_ms;
    };
    std::vector<Row> rows;

    void drop_expired(int64_t now_ms) {
        rows.erase(std::remove_if(rows.begin(), rows.end(), [&](const Row& r) { return r.until_ms <= now_ms; }), rows.end());
    }
    // true: try the import. false: this range failed recently.
    bool allow(uint64_t lo, uint64_t hi, int64_t now_ms) {
        drop_expired(now_ms);
        for (const Row& r : rows)
            if (r.lo == lo && r.hi == hi) return false;
        return true;
    }
    void deny_for(uint64_t lo, uint64_t hi, int64_t now_ms) {
        drop_expired(now_ms);
        for (Row& r : rows)
            if (r.lo == lo && r.hi == hi) {
                r.until_ms = now_ms + kGapMs;
                return;
            }
        if (rows.size() >= kMax) rows.erase(rows.begin());
        rows.push_back(Row{lo, hi, now_ms + kGapMs});
    }
};

// (longshot, macOS) A host-memory import that was refused is remembered with why (its VkResult and the call that refused
// it), and asked again only when what the answer depends on has changed: the host's pages under it (the backing generation,
// host/posix/darwin_guest_mem.c: a page replaced or reprotected), or, for a refusal for lack of memory, imported memory
// given back to the driver since. No time-out: under Rosetta every draw over a refused range asked again, about 22 million
// times in run #29's play, and the 2 s holds above still let the driver refuse each range again every 2 s (4,648 times).
// What it holds back is counted once a frame: each range asked in a frame counts once, however many bindings asked.
struct ImportRefusals {
    struct Row {
        uint64_t backing = 0, given_back = 0;   // (the backing generation and the imports given back, when it was refused)
        int32_t result = 0;                     // (the VkResult)
        const char* step = "";                  // (the call that refused it)
        uint64_t frame = UINT64_MAX;            // (the last frame it was asked in)
    };
    std::map<std::pair<uint64_t, uint64_t>, Row> rows;   // (by [lo, hi): one a refused range, gone once it is asked again)
    int64_t refused = 0;       // (refusals remembered)
    int64_t retried = 0;       // (ranges asked again after what they depend on changed)
    int64_t held = 0;          // (asks answered from memory)
    int64_t held_frames = 0;   // (ranges held, once each a frame)

    // VK_ERROR_OUT_OF_HOST_MEMORY (-1), VK_ERROR_OUT_OF_DEVICE_MEMORY (-2): memory given back may change the answer
    static bool lack_of_memory(int32_t result) { return result == -1 || result == -2; }
    // true: ask (never refused, or refused over what has changed since: forgotten). false: refused over the same backing
    bool allow(uint64_t lo, uint64_t hi, uint64_t backing, uint64_t given_back, uint64_t frame) {
        const auto it = rows.find({lo, hi});
        if (it == rows.end()) return true;
        Row& r = it->second;
        if (r.backing != backing || (lack_of_memory(r.result) && r.given_back != given_back)) {
            rows.erase(it);
            retried++;
            return true;
        }
        held++;
        if (r.frame != frame) r.frame = frame, held_frames++;
        return false;
    }
    void refuse(uint64_t lo, uint64_t hi, uint64_t backing, uint64_t given_back, int32_t result, const char* step) {
        Row& r = rows[{lo, hi}];
        r = Row{backing, given_back, result, step, UINT64_MAX};
        refused++;
    }
};

} // namespace mkwvk
