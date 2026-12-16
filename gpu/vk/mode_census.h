// (longshot, ModeCensus) Two counts that the Apple drivers' gaps ask for before anything is fixed. Log-only: nothing here
// changes a draw, a pipeline or a shader.
//  - Polygon modes. KosmicKrisp has no fillModeNonSolid, so a LINE or POINT pipeline is invalid there; MoltenVK has no POINT
//    polygons (portability subset pointPolygons 0). Counted: the graphics pipelines built and the draws recorded, by the mode
//    NVN's state asks for, and the first few LINE and POINT pipelines and programs by key.
//  - Primitive restart. Metal restarts an indexed strip or fan at the index type's all-ones value whatever Vulkan's restart
//    enable says, and MoltenVK cannot turn that off. Such a draw with restart off differs from Vulkan only where its indices
//    hold that value. Those draws' indices are scanned on the CPU, all of them, in page-sized pieces, through the replay's read
//    of guest memory as submitted. An indirect draw takes its range from records the GPU reads, which the CPU does not know at
//    recording: it is counted as not scanned, never guessed. So is a range the CPU cannot read.
// Every other draw costs the compares in restart_off_strip and its polygon mode's count, one thread's own (no shared write).
// On Apple only (kOn): the questions are the Apple drivers'; elsewhere vk_draw.cpp's calls compile to nothing.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace mode_census {

#if defined(__APPLE__)
constexpr bool kOn = true;
#else
constexpr bool kOn = false;
#endif

enum : int { kPoint = 0, kLine = 1, kFill = 2, kModes = 3 };
inline const char* const kModeNames[kModes] = {"POINT", "LINE", "FILL"};

/// The polygon mode the renderer gives the driver for NVN's (nvn_api.h: POINT 0, LINE 1, FILL 2). vk_draw.cpp's build_graphics
/// and dynamic_state take anything past LINE as FILL
constexpr int mode_of(uint32_t nvn) {
    return nvn == 0 ? kPoint : nvn == 1 ? kLine : kFill;
}

/// Vulkan's strip and fan topologies, by VkPrimitiveTopology's values (fixed by the specification; vk_draw.cpp checks them):
/// LINE_STRIP 2, TRIANGLE_STRIP 4, TRIANGLE_FAN 5, LINE_STRIP_WITH_ADJACENCY 7, TRIANGLE_STRIP_WITH_ADJACENCY 9
constexpr bool strip_or_fan(int topo) {
    return topo == 2 || topo == 4 || topo == 5 || topo == 7 || topo == 9;
}
/// Whether a draw's indices are a restart question: indexed, not a mesh draw, a strip or fan, and NVN's restart off (the
/// renderer then turns Vulkan's off too: vk_draw.cpp dynamic_state)
constexpr bool restart_off_strip(bool indexed, bool mesh, int topo, bool restart) {
    return indexed && !mesh && !restart && strip_or_fan(topo);
}
/// NVN's index types (0 byte, 1 short, 2 int) as vk_draw.cpp binds them: anything past 1 is 32-bit
constexpr int width_of(int itype) {
    return itype == 0 ? 0 : itype == 1 ? 1 : 2;
}
constexpr uint32_t index_unit(int itype) {
    return 1u << width_of(itype);
}
/// The value Metal restarts at: 0xFF (MoltenVK widens 8-bit indices to 16 bits with 0xFF as 0xFFFF), 0xFFFF, 0xFFFFFFFF
constexpr uint32_t all_ones(int itype) {
    return width_of(itype) == 0 ? 0xFFu : width_of(itype) == 1 ? 0xFFFFu : 0xFFFFFFFFu;
}

constexpr size_t kNone = ~(size_t)0;
/// The first index in n bytes of indices of that type that is the all-ones value, kNone when none is
inline size_t find_all_ones(const uint8_t* p, size_t n, int itype) {
    switch (width_of(itype)) {
    case 0: {
        const void* q = std::memchr(p, 0xFF, n);
        return q ? (size_t)((const uint8_t*)q - p) : kNone;
    }
    case 1:
        for (size_t i = 0; i < n / 2; i++) {
            uint16_t v;
            std::memcpy(&v, p + i * 2, 2);
            if (v == 0xFFFFu) return i;
        }
        return kNone;
    default:
        for (size_t i = 0; i < n / 4; i++) {
            uint32_t v;
            std::memcpy(&v, p + i * 4, 4);
            if (v == 0xFFFFFFFFu) return i;
        }
        return kNone;
    }
}

enum class Scan : uint8_t { None, AllOnes, Unreadable };
constexpr uint64_t kPiece = 4096;   // (bytes a read: a page, and a multiple of every index width; no allocation)
/// count indices of type itype at gpu, read with read(gpu, dst, bytes) (memory_read_as_submitted) a piece at a time, every one
/// of them: AllOnes with *first the first such index, None, or Unreadable as soon as a read fails (nothing is assumed of the rest)
template <class Read>
Scan scan_indices(uint64_t gpu, uint64_t count, int itype, Read&& read, uint64_t* first) {
    const uint64_t unit = index_unit(itype);
    alignas(8) uint8_t piece[kPiece];
    for (uint64_t done = 0, left = count * unit; left;) {
        const uint64_t n = std::min(left, kPiece);
        if (!read(gpu + done, piece, n)) return Scan::Unreadable;
        if (const size_t at = find_all_ones(piece, (size_t)n, itype); at != kNone) {
            *first = done / unit + at;
            return Scan::AllOnes;
        }
        done += n, left -= n;
    }
    return Scan::None;
}

using Count = std::atomic<int64_t>;
/// A count one thread writes alone: a load and a store, no read-modify-write between threads
inline void bump(Count& c) {
    c.store(c.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

/// One recording thread's draw counts (Census::join): written by that thread, summed by the report
struct DrawCounts {
    Count mode[kModes]{};
    Count restart_off{0};       // (indexed strip or fan draws with restart off)
    Count scanned{0};           // (... whose indices the CPU read, all of them)
    Count all_ones{0};          // (... and held the all-ones index)
    Count all_ones_width[3]{};  // (... by index width: 8, 16, 32 bits)
    Count indirect{0};          // (... not scanned: an indirect draw, its range read on the GPU)
    Count unreadable{0};        // (... not scanned: a read of its indices failed)
    uint64_t last_named[2]{};   // (the program this thread last offered for a POINT or LINE name: a repeat takes no lock)
};

struct Totals {
    int64_t pipes[kModes]{}, draws[kModes]{};
    int64_t restart_off = 0, scanned = 0, all_ones = 0, all_ones_width[3]{}, indirect = 0, unreadable = 0;
};

/// A restart-off strip or fan draw, as draw() records it: the index buffer's address, the count Vulkan draws (from there,
/// first index 0), NVN's index type
struct IndexedDraw {
    bool indexed = false, mesh = false, restart = false, indirect = false;
    int topo = 0, itype = 0;
    uint64_t ibuf = 0;
    uint32_t count = 0;
    uint64_t prog = 0;
};

constexpr size_t kNamed = 8;   // (the first LINE and POINT pipelines, programs and restart hits named; all of them counted)

class Census {
public:
    struct Pipe {
        uint64_t prog, key;
        int topo;
    };
    struct Hit {
        uint64_t prog;
        int topo, itype;
        uint32_t count;
        uint64_t first;
    };

    /// A whole graphics pipeline built with NVN's mode `mode`; key() gives its pipeline key, asked only for one named
    template <class Key>
    void pipeline(int mode, uint64_t prog, int topo, Key&& key) {
        pipes_[mode].fetch_add(1, std::memory_order_relaxed);
        if (mode == kFill || named_full_[mode].load(std::memory_order_relaxed)) return;
        const uint64_t k = key();
        std::lock_guard lk(mu_);
        if (named_pipes_[mode].size() < kNamed) named_pipes_[mode].push_back({prog, k, topo});
        if (named_pipes_[mode].size() >= kNamed) named_full_[mode].store(true, std::memory_order_relaxed);
    }

    /// A recording thread's counts, kept for the session (the report sums them)
    DrawCounts* join() {
        std::lock_guard lk(mu_);
        threads_.push_back(std::make_unique<DrawCounts>());
        return threads_.back().get();
    }

    /// A draw recorded with NVN's mode `mode`, on the thread that owns c
    void draw(DrawCounts& c, int mode, uint64_t prog) {
        bump(c.mode[mode]);
        if (mode == kFill || c.last_named[mode] == prog || progs_full_[mode].load(std::memory_order_relaxed)) return;
        c.last_named[mode] = prog;
        std::lock_guard lk(mu_);
        std::vector<uint64_t>& v = named_progs_[mode];
        if (v.size() < kNamed && std::find(v.begin(), v.end(), prog) == v.end()) v.push_back(prog);
        if (v.size() >= kNamed) progs_full_[mode].store(true, std::memory_order_relaxed);
    }

    /// An indexed draw about to be recorded, on the thread that owns c. Only a restart-off strip or fan is counted, and only a
    /// direct one is read (read: memory_read_as_submitted's shape); any other draw returns after restart_off_strip's compares
    template <class Read>
    void restart(DrawCounts& c, const IndexedDraw& d, Read&& read) {
        if (!restart_off_strip(d.indexed, d.mesh, d.topo, d.restart)) return;
        bump(c.restart_off);
        if (d.indirect) return bump(c.indirect);
        uint64_t first = 0;
        switch (scan_indices(d.ibuf, d.count, d.itype, read, &first)) {
        case Scan::Unreadable: return bump(c.unreadable);
        case Scan::None: return bump(c.scanned);
        case Scan::AllOnes: break;
        }
        bump(c.scanned), bump(c.all_ones), bump(c.all_ones_width[width_of(d.itype)]);
        if (hits_full_.load(std::memory_order_relaxed)) return;
        std::lock_guard lk(mu_);
        if (hits_.size() < kNamed) hits_.push_back({d.prog, d.topo, d.itype, d.count, first});
        if (hits_.size() >= kNamed) hits_full_.store(true, std::memory_order_relaxed);
    }

    Totals totals() const {
        Totals t;
        for (int m = 0; m < kModes; m++) t.pipes[m] = pipes_[m].load(std::memory_order_relaxed);
        std::lock_guard lk(mu_);
        for (const auto& c : threads_) {
            for (int m = 0; m < kModes; m++) t.draws[m] += c->mode[m].load(std::memory_order_relaxed);
            t.restart_off += c->restart_off.load(std::memory_order_relaxed);
            t.scanned += c->scanned.load(std::memory_order_relaxed);
            t.all_ones += c->all_ones.load(std::memory_order_relaxed);
            for (int w = 0; w < 3; w++) t.all_ones_width[w] += c->all_ones_width[w].load(std::memory_order_relaxed);
            t.indirect += c->indirect.load(std::memory_order_relaxed);
            t.unreadable += c->unreadable.load(std::memory_order_relaxed);
        }
        return t;
    }

    /// The log lines (when: "at present N", "at close"; baked: the device has no dynamic polygon mode, so each pipeline holds
    /// its mode). The counts' two lines always; the named keys' lines only when there is something to name
    std::vector<std::string> report(const char* when, bool baked) const {
        const Totals t = totals();
        std::vector<std::string> out;
        char line[512];
        snprintf(line, sizeof line,
                 "vk: polygon modes (%s; NVN's, %s): graphics pipelines built FILL %lld, LINE %lld, POINT %lld; draws FILL %lld, "
                 "LINE %lld, POINT %lld",
                 when, baked ? "baked into each pipeline: no dynamic polygon mode" : "set per draw: dynamic polygon mode",
                 (long long)t.pipes[kFill], (long long)t.pipes[kLine], (long long)t.pipes[kPoint], (long long)t.draws[kFill],
                 (long long)t.draws[kLine], (long long)t.draws[kPoint]);
        out.push_back(line);
        std::lock_guard lk(mu_);
        if (t.pipes[kLine] || t.pipes[kPoint] || t.draws[kLine] || t.draws[kPoint]) {
            std::string s = std::string("vk: polygon modes (") + when + "): the first pipelines (program/pipeline key/topology)";
            for (int m : {kLine, kPoint}) {
                s += std::string(m == kLine ? " LINE:" : "; POINT:");
                if (named_pipes_[m].empty()) s += " none";
                for (const Pipe& p : named_pipes_[m]) {
                    snprintf(line, sizeof line, " %016llx/%016llx/%d", (unsigned long long)p.prog, (unsigned long long)p.key, p.topo);
                    s += line;
                }
            }
            s += "; the first programs drawn";
            for (int m : {kLine, kPoint}) {
                s += std::string(m == kLine ? " LINE:" : "; POINT:");
                if (named_progs_[m].empty()) s += " none";
                for (const uint64_t prog : named_progs_[m]) {
                    snprintf(line, sizeof line, " %016llx", (unsigned long long)prog);
                    s += line;
                }
            }
            out.push_back(s);
        }
        snprintf(line, sizeof line,
                 "vk: primitive restart off (%s): %lld indexed strip or fan draws; %lld scanned on the CPU, %lld holding the "
                 "all-ones index (8-bit %lld, 16-bit %lld, 32-bit %lld); not scanned: %lld indirect (their indices are read on "
                 "the GPU), %lld unreadable on the CPU",
                 when, (long long)t.restart_off, (long long)t.scanned, (long long)t.all_ones, (long long)t.all_ones_width[0],
                 (long long)t.all_ones_width[1], (long long)t.all_ones_width[2], (long long)t.indirect, (long long)t.unreadable);
        out.push_back(line);
        if (!hits_.empty()) {
            std::string s = std::string("vk: primitive restart off (") + when +
                            "): the first draws holding the all-ones index (program/topology/index bits/count/first at):";
            for (const Hit& h : hits_) {
                snprintf(line, sizeof line, " %016llx/%d/%u/%u/%llu", (unsigned long long)h.prog, h.topo, 8u << width_of(h.itype),
                         h.count, (unsigned long long)h.first);
                s += line;
            }
            out.push_back(s);
        }
        return out;
    }

private:
    Count pipes_[kModes]{};
    std::atomic<bool> named_full_[kModes]{}, progs_full_[kModes]{}, hits_full_{false};
    mutable std::mutex mu_;
    std::vector<std::unique_ptr<DrawCounts>> threads_;
    std::vector<Pipe> named_pipes_[kModes];
    std::vector<uint64_t> named_progs_[kModes];
    std::vector<Hit> hits_;
};

}  // namespace mode_census
