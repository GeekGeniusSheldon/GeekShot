#pragma once
#include <algorithm>
#include <set>
#include <vector>
#include <array>
#include <bitset>
#include <cstdint>
#include <cstring>
#include <unordered_map>

// Replay may update just a word in a captured page. Keep those bytes apart from
// the immutable upload buffer so earlier commands still see their own snapshot.
// All operations are under pools_mu, on one physical page at a time.
class U8Replay {
    struct Page {
        std::array<uint8_t, 4096> bytes;
        std::bitset<4096> valid;
    };
    std::unordered_map<uint64_t, Page> pages;
public:

    bool patched(uint64_t page) const { return pages.count(page) != 0; }
    void forget(uint64_t page) { pages.erase(page); }
    // Whether every byte of [guest, guest + n), on one page, was written here.
    bool covers(uint64_t guest, uint64_t n) const {
        const auto it = pages.find(guest >> 12);
        if (it == pages.end()) return false;
        for (uint64_t i = 0; i < n; ++i)
            if (!it->second.valid[(guest & 4095) + i]) return false;
        return true;
    }
    void write(uint64_t guest, const uint8_t* src, uint64_t n) {
        Page& p = pages[guest >> 12];
        std::memcpy(p.bytes.data() + (guest & 4095), src, n);
        if (n == 4096) p.valid.set();   // (a whole page: a big copy's, one store)
        else
            for (uint64_t i = 0; i < n; ++i) p.valid.set((guest & 4095) + i);
    }
    void apply(uint64_t guest, void* dst, uint64_t n) const {
        const auto it = pages.find(guest >> 12);
        if (it == pages.end()) return;
        for (uint64_t i = 0; i < n; ++i) {
            const auto at = (guest & 4095) + i;
            if (it->second.valid[at]) static_cast<uint8_t*>(dst)[i] = it->second.bytes[at];
        }
    }
};

// Dirty pages omitted by a failed or oversized capture must not be widened
// from the live window until a later capture actually copies them.
class U8Missing {
    std::set<uint32_t> missing;
public:
    void update(const std::vector<uint32_t>& dirty, const std::vector<uint32_t>& copied) {
        if (missing.empty() && dirty.size() == copied.size()) return;
        // The copied list is an ordered subset. Unrelated submits say nothing
        // about pages missed earlier, including a submit with no dirty pages.
        size_t i = 0;
        for (uint32_t page : dirty) {
            if (i < copied.size() && copied[i] == page) {
                missing.erase(page);
                ++i;
            } else missing.insert(page);
        }
    }
    bool empty() const { return missing.empty(); }
    bool contains(uint64_t guest, uint64_t n) const {
        const auto it = missing.lower_bound(static_cast<uint32_t>(guest >> 12));
        return it != missing.end() && *it <= ((guest + n - 1) >> 12);
    }
};
