// (longshot, PerfInstr) Log-only measurements of what a frame costs (reports/2026-11-14-mac-perf.md section 5), all off unless asked:
//   RX_VK_PERF_LINES=1      L1-L6: why passes end, attachment traffic, what MoltenVK splits, NVN's discards, readback waits per
//                           thread, mesh fallback runs (vk_perf.cpp logs them every 120 presents, L5 every 600);
//   RX_VK_GPU_TIMELINE=1    T1: each recording's two timestamps (the ones the "GPU time" line already reads) put on the CPU's clock
//                           (VK_KHR_calibrated_timestamps), per frame and per frame type; =2 also a timestamp pair around each render
//                           pass and dispatch (the top passes by GPU ms; each pair costs MoltenVK two blit encoders, so read shares).
// Nothing drawn changes: the hooks count what the replay records. Off, each hook is one load of a flag set before the first replay.
// This header holds the bookkeeping, tested on the CPU (tests/perf_lines_test.cpp); perf_op.h the replay ops' reasons; vk_perf.cpp the
// switches, the Vulkan calls and the log lines. It names no NVN record (fixtures that cut replay code include it beside their own).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <vector>

namespace perf_lines {

// ---- the switches: set once by vk_perf.cpp perf_start, before the first replay; read by every thread after ----
inline bool g_lines = false;   // RX_VK_PERF_LINES=1
inline int g_timeline = 0;     // RX_VK_GPU_TIMELINE=1|2
inline bool lines() { return g_lines; }

// ======== L1: why each render pass ended, and the passes begun again on the same attachments right after ========
enum class PassEnd : uint8_t {
    Unnamed,          // (no op being replayed and nothing said: the present's recording, the upscalers)
    TargetChange,     // begin_pass: other attachments
    GameBarrier,      // NOP_BARRIER
    Dispatch,         // a dispatch (and its stand-ins)
    MeshFallback,     // fallback_record: a mesh draw's task and mesh dispatches
    PartSplit,        // maybe_split: the submission's next part
    Handoff,          // admission_handoff
    RecordingEnd,     // the submission's last part, a parallel replay's segment, a burst's next submit, the bench
    ClearAfterDraws,  // clear_after_draws: a clear after draws gets a pass of its own
    Hazard,           // draw_hazards: a draw that samples what the pass wrote
    Copy,             // copies, texture and buffer clears
    EventSignal,      // an event's write (barrier, write, barrier)
    CountDraw,        // count_rewrite: a count draw's records rewritten
    Gathers,          // segment gathers before a draw
    MeshArgs,         // a mesh draw's arguments rewritten or converted
    ReactiveCopy,     // the reactive mask's scene copy
    DrawOther,        // a draw's other work (experiments, statistics, stand-ins)
    Index8Raw,        // (Widen8, index8_raw) a restart-off 8-bit draw's indices widened at the draw (widen8_before_draw)
    kCount
};
constexpr int kEnds = (int)PassEnd::kCount;
inline const char* name(PassEnd w) {
    static const char* const n[kEnds] = {"unnamed", "target change", "game barrier", "dispatch", "mesh fallback", "part split",
                                         "admission handoff", "recording end", "clear after draws", "hazard", "copy", "event signal",
                                         "count draw", "segment gathers", "mesh arguments", "reactive copy", "a draw's other work",
                                         "restart-off 8-bit indices"};
    return (int)w < kEnds ? n[(int)w] : "?";
}
/// A pass's attachments as one number: the same attachments, the same key (views and extent)
inline uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xFF51AFD7ED558CCDull;
}

// ======== L2: bytes a texel of an attachment's format (what LOAD_OP_LOAD reads and STORE_OP_STORE writes), 0: not known ========
inline uint32_t texel_bytes(uint32_t f) {   // (VkFormat's numbers: the core formats are 1-184, in families of consecutive values)
    if (f == 1 || f == 127) return 1;                       // R4G4_UNORM_PACK8, S8_UINT
    if (f >= 2 && f <= 8) return 2;                         // R4G4B4A4 .. A1R5G5B5 (16-bit packed)
    if (f >= 9 && f <= 15) return 1;                        // R8_*
    if (f >= 16 && f <= 22) return 2;                       // R8G8_*
    if (f >= 23 && f <= 36) return 3;                       // R8G8B8_*, B8G8R8_*
    if (f >= 37 && f <= 69) return 4;                       // R8G8B8A8_*, B8G8R8A8_*, A8B8G8R8_*, A2R10G10B10_*, A2B10G10R10_*
    if (f >= 70 && f <= 76) return 2;                       // R16_*
    if (f >= 77 && f <= 83) return 4;                       // R16G16_*
    if (f >= 84 && f <= 90) return 6;                       // R16G16B16_*
    if (f >= 91 && f <= 97) return 8;                       // R16G16B16A16_*
    if (f >= 98 && f <= 100) return 4;                      // R32_*
    if (f >= 101 && f <= 103) return 8;                     // R32G32_*
    if (f >= 104 && f <= 106) return 12;                    // R32G32B32_*
    if (f >= 107 && f <= 109) return 16;                    // R32G32B32A32_*
    if (f >= 110 && f <= 121) return (f - 110) / 3 * 8 + 8; // R64 .. R64G64B64A64
    if (f == 122 || f == 123) return 4;                     // B10G11R11_UFLOAT_PACK32, E5B9G9R9_UFLOAT_PACK32
    if (f == 124) return 2;                                 // D16_UNORM
    if (f == 125 || f == 126) return 4;                     // X8_D24_UNORM_PACK32, D32_SFLOAT
    if (f == 128) return 3;                                 // D16_UNORM_S8_UINT
    if (f == 129) return 4;                                 // D24_UNORM_S8_UINT
    if (f == 130) return 5;                                 // D32_SFLOAT_S8_UINT (the depth's 4, the stencil's 1)
    return 0;                                               // (compressed, planar, extensions: not an attachment LS makes)
}

// ======== the counters (relaxed atomics: a parallel replay's threads count too) ========
struct Counts {
    // L1
    std::atomic<int64_t> ends[kEnds]{}, reopened[kEnds]{};
    // L2
    std::atomic<int64_t> passes{0}, load_bytes{0}, unknown_formats{0}, lead_clear_passes{0}, dead_loads{0}, dead_load_bytes{0},
        empty_passes{0};
    // L3
    std::atomic<int64_t> draws{0}, index8{0}, fans{0}, occ_passes{0};
    // L6
    std::atomic<int64_t> fb_draws{0}, fb_split{0}, runs[5]{}, batchable{0}, fb_writes{0};
};
inline Counts g;
/// Run lengths' buckets (L6): 1, 2, 3-4, 5-8, 9 or more
inline int run_bucket(int n) { return n <= 1 ? 0 : n == 2 ? 1 : n <= 4 ? 2 : n <= 8 ? 3 : 4; }

/// A thread's state: its own pass (Pass in vk_draw.cpp is thread-local too)
struct ThreadState {
    PassEnd said = PassEnd::Unnamed;   // (why(): the next pass end's reason)
    PassEnd op = PassEnd::Unnamed;     // (the replay op being recorded: OpScope)
    bool ended = false;                // (a pass ended and none begun since: its key and why)
    bool reopened = false;             // (the open pass began on the attachments of the pass that ended right before it)
    uint64_t ended_key = 0;
    PassEnd ended_why = PassEnd::Unnamed;
    uint64_t key = 0, serial = 0;      // (the open pass)
    bool no_draw = true, any_clear = false, occ = false;
    uint16_t cleared = 0;              // (attachments cleared whole before the pass's first draw: colour i bit i, depth bit 8)
    uint64_t run_key = 0;              // (L6: the run of fallback draws open, on the pass key it draws in)
    int run_len = 0;
};
inline thread_local ThreadState tls;
inline std::atomic<uint64_t> pass_serials{0};

/// What the next pass end on this thread is (said right before the end_pass it names)
inline void why(PassEnd w) {
    if (g_lines) tls.said = w;
}
/// The replay op being recorded (replay(): each op), and OpScope: none once the replay returns
inline void op(PassEnd w) {   // (perf_op.h of_op: the reason a pass end during that op has)
    if (g_lines) tls.op = w;
}
struct OpScope {
    ~OpScope() {
        if (g_lines) tls.op = PassEnd::Unnamed;
    }
};

// ---- L6: the runs of mesh fallback draws a batch could take together ----
/// Whether an end_pass for w (open: a pass was open) ends the run of fallback draws. A run is fallback draws on the same attachments
/// that would be one pass if their task and mesh dispatches went first: the ends the fallback draws make themselves (their mesh
/// arguments' conversion, their dispatches) do not end it; any other pass that ends between them does. With no pass open, the work
/// that orders what comes after it does (a barrier of the game's, a dispatch, a copy, an event's write, a new recording); a draw's own
/// begin_pass with nothing open does not. (A draw between that may write memory ends the run in pass_draw.) An upper bound of what
/// batching could take: the uniform updates between the draws are not looked at
inline bool ends_run(PassEnd w, bool open) {
    if (w == PassEnd::MeshFallback || w == PassEnd::MeshArgs) return false;
    if (open) return true;
    switch (w) {
    case PassEnd::GameBarrier: case PassEnd::Dispatch: case PassEnd::Copy: case PassEnd::EventSignal: case PassEnd::PartSplit:
    case PassEnd::Handoff: case PassEnd::RecordingEnd: case PassEnd::Unnamed:
        return true;
    default:
        return false;
    }
}
inline void run_close() {
    if (tls.run_len) {
        g.runs[run_bucket(tls.run_len)].fetch_add(1, std::memory_order_relaxed);
        if (tls.run_len >= 2) g.batchable.fetch_add(tls.run_len, std::memory_order_relaxed);
    }
    tls.run_len = 0;
}

// ======== L4: NVN's discards, and what reads a discarded target before it is wholly rewritten ========
enum class Read : uint8_t { Loaded, Sampled, Copied };
struct Discards {
    static constexpr int kMax = 64;
    struct Entry {
        uint64_t tex = 0;   // (its storage's GPU address: the memory, whatever image or view of it)
        uint64_t pass = 0;   // (the pass serial it is attached to now, 0 none)
    };
    std::mutex mu;
    std::atomic<int> n{0};
    Entry e[kMax];
    int64_t color = 0, depth = 0, before_end = 0, before_begin = 0, read[3]{}, cleared = 0, untracked = 0, renewed = 0;
};
inline Discards dis;
/// A discard of tex (depth: the depth-stencil one); in_pass: the open pass has it attached (it came before that pass's end)
inline void discard(uint64_t tex, bool depth, bool in_pass, uint64_t pass_serial) {
    std::lock_guard lk(dis.mu);
    (depth ? dis.depth : dis.color)++;
    (in_pass ? dis.before_end : dis.before_begin)++;
    if (!tex) return;
    const int n = dis.n.load(std::memory_order_relaxed);
    for (int i = 0; i < n; i++)
        if (dis.e[i].tex == tex) {   // (discarded again while waiting: one entry)
            dis.renewed++;
            dis.e[i].pass = in_pass ? pass_serial : 0;
            return;
        }
    if (n == Discards::kMax) {
        dis.untracked++;
        return;
    }
    dis.e[n] = {tex, in_pass ? pass_serial : 0};
    dis.n.store(n + 1, std::memory_order_relaxed);
}
inline void discard_drop(int i) {   // (dis.mu held)
    const int n = dis.n.load(std::memory_order_relaxed);
    dis.e[i] = dis.e[n - 1];
    dis.n.store(n - 1, std::memory_order_relaxed);
}
/// tex read: by the draws of a pass it is attached to (Loaded), sampled, or copied from
inline void discard_read(uint64_t tex, Read how) {
    if (!dis.n.load(std::memory_order_relaxed) || !tex) return;
    std::lock_guard lk(dis.mu);
    for (int i = 0; i < dis.n.load(std::memory_order_relaxed); i++)
        if (dis.e[i].tex == tex) {
            dis.read[(int)how]++;
            discard_drop(i);
            return;
        }
}
/// A pass begins with these attachments (serial: its number): a discarded one waits there for its first draw or whole clear
inline void discard_attach(const uint64_t* tex, int n, uint64_t serial) {
    if (!dis.n.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(dis.mu);
    for (int i = 0; i < dis.n.load(std::memory_order_relaxed); i++)
        for (int k = 0; k < n; k++)
            if (tex[k] && dis.e[i].tex == tex[k]) dis.e[i].pass = serial;
}
/// The pass serial drew: what it has attached was loaded (LOAD_OP_LOAD, then drawn over)
inline void discard_drawn(uint64_t serial) {
    if (!dis.n.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(dis.mu);
    for (int i = 0; i < dis.n.load(std::memory_order_relaxed);)
        if (dis.e[i].pass == serial) dis.read[(int)Read::Loaded]++, discard_drop(i);
        else i++;
}
/// tex cleared whole before its pass drew: rewritten, nothing of it read
inline void discard_cleared(uint64_t tex) {
    if (!dis.n.load(std::memory_order_relaxed) || !tex) return;
    std::lock_guard lk(dis.mu);
    for (int i = 0; i < dis.n.load(std::memory_order_relaxed); i++)
        if (dis.e[i].tex == tex) {
            dis.cleared++;
            discard_drop(i);
            return;
        }
}
/// The pass serial ended: what waited in it still waits (partly cleared, or not drawn)
inline void discard_pass_end(uint64_t serial) {
    if (!dis.n.load(std::memory_order_relaxed)) return;
    std::lock_guard lk(dis.mu);
    for (int i = 0; i < dis.n.load(std::memory_order_relaxed); i++)
        if (dis.e[i].pass == serial) dis.e[i].pass = 0;
}

// ======== the pass hooks (vk_draw.cpp: begin_pass, end_pass, the clears, the draws) ========
/// end_pass was called (open: a pass was open, and is ending now). Returns the reason it counted
inline PassEnd pass_end(bool open) {
    const PassEnd w = tls.said != PassEnd::Unnamed ? tls.said : tls.op;
    tls.said = PassEnd::Unnamed;
    if (ends_run(w, open)) run_close();
    if (!open) return w;
    g.ends[(int)w].fetch_add(1, std::memory_order_relaxed);
    if (tls.no_draw && !tls.any_clear) g.empty_passes.fetch_add(1, std::memory_order_relaxed);
    if (tls.occ) g.occ_passes.fetch_add(1, std::memory_order_relaxed);
    discard_pass_end(tls.serial);
    tls.ended = true, tls.ended_key = tls.key, tls.ended_why = w;
    return w;
}
/// A pass begins: key (its attachments), bytes (what loading its attachments reads, and storing them writes), unknown: an attachment
/// whose texel size is not known (not in bytes). Returns its serial
inline uint64_t pass_begin(uint64_t key, uint64_t bytes, bool unknown) {
    tls.reopened = tls.ended && tls.ended_key == key;
    if (tls.reopened) g.reopened[(int)tls.ended_why].fetch_add(1, std::memory_order_relaxed);
    tls.ended = false;
    tls.key = key, tls.serial = pass_serials.fetch_add(1, std::memory_order_relaxed) + 1;
    tls.no_draw = true, tls.any_clear = false, tls.occ = false, tls.cleared = 0;
    g.passes.fetch_add(1, std::memory_order_relaxed);
    g.load_bytes.fetch_add((int64_t)bytes, std::memory_order_relaxed);
    if (unknown) g.unknown_formats.fetch_add(1, std::memory_order_relaxed);
    return tls.serial;
}
/// A clear in the open pass: slot (colour i, depth 8), whole (all of the attachment's texels and aspects), bytes (the attachment's)
inline void pass_clear(int slot, bool whole, uint64_t bytes, uint64_t tex) {
    tls.any_clear = true;
    if (!tls.no_draw || !whole || slot < 0 || slot > 8 || (tls.cleared >> slot & 1)) return;
    if (!tls.cleared) g.lead_clear_passes.fetch_add(1, std::memory_order_relaxed);   // (once a pass: its first whole leading clear)
    tls.cleared |= (uint16_t)(1u << slot);
    g.dead_loads.fetch_add(1, std::memory_order_relaxed);
    g.dead_load_bytes.fetch_add((int64_t)bytes, std::memory_order_relaxed);
    discard_cleared(tex);
}
/// A clear the open pass's load op made (slot: colour i, depth 8; whole: every texel and aspect): rewritten before any draw, as a
/// whole leading clear is, but nothing was loaded for it (not a dead load)
inline void pass_load_op_clear(int slot, bool whole, uint64_t tex) {
    tls.any_clear = true;
    if (!whole || slot < 0 || slot > 8) return;
    tls.cleared |= (uint16_t)(1u << slot);
    discard_cleared(tex);
}
struct DrawFacts {
    bool index8 = false, fan = false, occ = false, fallback = false, writes_memory = false;
};
/// A draw recorded into the open pass
inline void pass_draw(const DrawFacts& f) {
    if (tls.no_draw) {
        discard_drawn(tls.serial);
        // (L6: a fallback draw the pass was ended and begun again on the same attachments for: by its mesh arguments' rewrite or its
        // dispatches, the two ends a fallback draw makes before its pass)
        if (f.fallback && tls.reopened && (tls.ended_why == PassEnd::MeshFallback || tls.ended_why == PassEnd::MeshArgs))
            g.fb_split.fetch_add(1, std::memory_order_relaxed);
    }
    tls.no_draw = false;
    tls.occ |= f.occ;
    g.draws.fetch_add(1, std::memory_order_relaxed);
    if (f.index8) g.index8.fetch_add(1, std::memory_order_relaxed);
    if (f.fan) g.fans.fetch_add(1, std::memory_order_relaxed);
    if (f.fallback) {
        g.fb_draws.fetch_add(1, std::memory_order_relaxed);
        if (f.writes_memory) g.fb_writes.fetch_add(1, std::memory_order_relaxed);
        if (tls.run_len && tls.run_key == tls.key) {
            tls.run_len++;
        } else {
            run_close();
            tls.run_key = tls.key, tls.run_len = 1;
        }
    }
    if (f.writes_memory) run_close();   // (a draw that may write memory: the fallback draws after it read what it wrote)
}

// ======== L5: readback waits per thread ========
enum class Wait : uint8_t { Part, WholeInPlace, WholeHeldBack, Whole, CatchUp };
constexpr int kWaitKinds = 5;
struct RbThread {
    char name[32] = "";
    int64_t waits = 0, ns = 0, longest = 0, inside = 0, kinds[kWaitKinds]{};
};
struct Readbacks {
    static constexpr int kMax = 32;
    std::mutex mu;
    RbThread t[kMax + 1];   // (the last one: every thread past kMax)
    int n = 0;
};
inline Readbacks rb;
inline thread_local int rb_slot = -1;
/// A readback waited ns (inside: of it, while the present poll slept); name: the thread's, asked once per thread
template <class NameFn>
void readback_wait(Wait kind, int64_t ns, int64_t inside, NameFn&& name_of) {
    std::lock_guard lk(rb.mu);
    if (rb_slot < 0) {   // (a thread's place is kept for the run: the periods' lines reset the counts, not the names)
        if (rb.n < Readbacks::kMax) {
            rb_slot = rb.n++;
            name_of(rb.t[rb_slot].name, sizeof rb.t[rb_slot].name);
        } else {
            rb_slot = Readbacks::kMax;
            std::snprintf(rb.t[rb_slot].name, sizeof rb.t[rb_slot].name, "(other threads)");
        }
    }
    RbThread& r = rb.t[rb_slot];
    r.waits++, r.ns += ns, r.longest = std::max(r.longest, ns), r.inside += std::clamp<int64_t>(inside, 0, ns), r.kinds[(int)kind]++;
}
/// The wait's kind, from what invalidate() knew: parted (it waited for its part), part (the pages' part: 0 when written in place),
/// held_back (a later part reads guest memory in place), value_wait (it waited for a submission at all)
inline Wait wait_kind(bool value_wait, bool parted, uint64_t part, bool held_back) {
    if (!value_wait) return Wait::CatchUp;
    if (parted) return Wait::Part;
    if (!part) return Wait::WholeInPlace;
    return held_back ? Wait::WholeHeldBack : Wait::Whole;
}

// ======== medians over bounded samples ========
template <size_t N>
struct Samples {
    std::array<double, N> v{};
    size_t n = 0;
    int64_t seen = 0;
    void add(double x) {
        if (n < N) v[n++] = x;
        else v[(size_t)(seen % (int64_t)N)] = x;   // (past N: the latest N kept)
        seen++;
    }
    double median() {
        if (!n) return 0;
        std::nth_element(v.begin(), v.begin() + n / 2, v.begin() + n);
        return v[n / 2];
    }
    double max() const { return n ? *std::max_element(v.begin(), v.begin() + n) : 0; }
    void clear() { n = 0, seen = 0; }
};

// ======== T1: the GPU timeline ========
/// A GPU timestamp on the CPU's clock: host = host0 + (gpu - gpu0) * period (vkGetCalibratedTimestamps, at least every 120 presents)
struct Calibration {
    bool ok = false;
    uint64_t gpu = 0;
    int64_t host = 0;
    double period = 1.0;     // (ns a tick: timestampPeriod)
    int64_t deviation = 0;   // (ns: what the driver said)
    int64_t to_host(uint64_t t) const { return host + (int64_t)(((double)(int64_t)(t - gpu)) * period); }
};
/// What T1 labels a span by (a pass's attachments' extent and first format, or a dispatch)
struct Shape {
    uint32_t w = 0, h = 0, format = 0;
    uint8_t colors = 0, depth = 0, dispatch = 0, pad = 0;
    uint64_t prog = 0;   // (a pass's first program, a dispatch's program: the label, not the type)
    std::string label() const {
        char b[96];
        if (dispatch) std::snprintf(b, sizeof b, "dispatch prog %016llx", (unsigned long long)prog);
        else std::snprintf(b, sizeof b, "pass %ux%u f%u %uc%s first prog %016llx", w, h, format, colors, depth ? "+d" : "",
                           (unsigned long long)prog);
        return b;
    }
};
inline uint64_t shape_hash(uint64_t h, const Shape& s) {
    return mix(mix(mix(h, (uint64_t)s.w << 32 | s.h), (uint64_t)s.format << 8 | s.colors), (uint64_t)s.depth << 1 | s.dispatch);
}

class Timeline {
public:
    static constexpr int kRing = 32;      // (frames whose parts the GPU may still be finishing)
    static constexpr int kSpans = 512;    // (spans a frame: passes and dispatches, in recording order)
    static constexpr int kTypes = 8;      // (frame types kept a period; the rest counted together)
    static constexpr int kSlots = 64;     // (recording slots: vk_replay.cpp's kRecordings, 48)

    /// The CPU's side of the frame now ending (at its present): what it recorded
    struct FrameCpu {
        int64_t present_host = 0;      // (the game's present call, on the CPU clock)
        int64_t poll_slept = -1;       // (the present poll's sleeps since the last present, ns; -1 not known)
        int64_t full_barriers = 0, game_barriers = 0;
    };

    /// A recording begins in slot, for the frame now being made
    void part_begin(int slot) {
        if (slot < 0 || slot >= kSlots) return;
        if (slots_[slot].used) part_done(slot, 0, 0, nullptr, 0);   // (its timestamps never read: its frame finishes without them)
        Frame& f = frame(cur_);
        if (f.no != cur_) reset(f, cur_);
        slots_[slot] = {cur_, f.parts, 0, true};
        f.parts++;
    }
    /// The recording in slot is submitted (host: the CPU's clock)
    void part_submit(int slot, int64_t host) {
        if (slot >= 0 && slot < kSlots && slots_[slot].used) slots_[slot].submit = host;
    }
    /// A span begins in the frame being made (in recording order): its ordinal, kSpans past the last kept
    int span_begin(const Shape& s) {
        Frame& f = frame(cur_);
        if (f.no != cur_) reset(f, cur_);
        f.type = shape_hash(f.type, s);
        s.dispatch ? f.dispatches++ : f.passes++;
        const int ord = f.nshapes;
        if (f.nshapes < kSpans) f.shapes[f.nshapes] = s;
        f.nshapes++;
        return ord < kSpans ? ord : -1;
    }
    /// The last span begun drew first with prog (its label's program, not part of the type)
    void span_prog(uint64_t prog) {
        Frame& f = frame(cur_);
        if (f.no == cur_ && f.nshapes && f.nshapes <= kSpans && !f.shapes[f.nshapes - 1].prog) f.shapes[f.nshapes - 1].prog = prog;
    }
    /// The slot's work is done: its two timestamps (gpu ticks), and its spans' (ordinal, ns)
    void part_done(int slot, uint64_t b, uint64_t e, const std::pair<int, double>* spans, int nspans) {
        if (slot < 0 || slot >= kSlots || !slots_[slot].used) return;
        PartMeta m = slots_[slot];
        slots_[slot].used = false;
        Frame& f = frame(m.frame);
        if (f.no != m.frame || f.folded) return;   // (its frame dropped)
        if (m.index < kParts) f.part[m.index] = {b, e, m.submit, e > b};
        f.parts_done++;
        for (int i = 0; i < nspans; i++)
            if (spans[i].first >= 0 && spans[i].first < kSpans) f.span_ns[spans[i].first] += spans[i].second;
        fold_ready();
    }
    /// The frame now being made ends (its present): the next begins
    void frame_end(const FrameCpu& c) {
        Frame& f = frame(cur_);
        if (f.no != cur_) reset(f, cur_);
        f.cpu = c, f.cpu_done = true;
        cur_++;
        Frame& n = frame(cur_);
        if (cur_ > kRing && n.no == cur_ - kRing && !n.folded) {   // (its parts never all came back: dropped. Not a slot never used)
            dropped_++;
            if (next_fold_ == n.no) next_fold_++;
        }
        reset(n, cur_);
        fold_ready();
    }
    void calibrate(const Calibration& c) { cal_ = c; }
    const Calibration& calibration() const { return cal_; }
    /// The period's lines (every 120 presents), then a new period
    std::vector<std::string> report(int level, int presents) {
        std::vector<std::string> out;
        char b[1024];   // (the medians line runs to about 640 characters)
        const double ms = 1e-6;
        std::snprintf(b, sizeof b,
                      "vk: GPU timeline (RX_VK_GPU_TIMELINE=%d), %d presents: %lld frames finished on the GPU, %lld dropped, %lld "
                      "without parts; the CPU's clock %s (deviation %.1f us)",
                      level, presents, (long long)p_.frames, (long long)dropped_, (long long)p_.empty,
                      cal_.ok ? "calibrated (VK_KHR_calibrated_timestamps)" : "not calibrated (CPU-side fields n/a)",
                      cal_.deviation / 1e3);
        out.push_back(b);
        dropped_ = 0;
        if (p_.frames) {
            std::snprintf(b, sizeof b,
                          "vk:   medians a frame: GPU busy %.2f ms in %.1f parts (part %.2f ms, longest %.2f); GPU idle before the "
                          "frame's first part %.2f ms, between its parts %.2f ms; its last part submitted before the present ends -> "
                          "the game's present %.2f ms; the present -> the next frame's first submit %.2f ms, -> its first part on the "
                          "GPU %.2f ms; a part's submit -> its start on the GPU %.2f ms (longest %.2f); the present poll asleep %.2f ms",
                          p_.busy.median() * ms, p_.parts.median(), p_.part.median() * ms, p_.part.max() * ms,
                          p_.idle_before.median() * ms, p_.gaps.median() * ms, cal_.ok ? p_.end_to_present.median() * ms : NAN,
                          cal_.ok ? p_.present_to_submit.median() * ms : NAN, cal_.ok ? p_.present_to_gpu.median() * ms : NAN,
                          cal_.ok ? p_.submit_to_start.median() * ms : NAN, cal_.ok ? p_.submit_to_start.max() * ms : NAN,
                          p_.poll.n ? p_.poll.median() * ms : NAN);
            out.push_back(b);
        }
        std::vector<int> order;
        for (int i = 0; i < ntypes_; i++) order.push_back(i);
        std::sort(order.begin(), order.end(), [&](int a, int c) { return types_[a].frames > types_[c].frames; });
        for (int i : order) {
            Type& t = types_[i];
            const double f = std::max<int64_t>(t.frames, 1);
            std::snprintf(b, sizeof b,
                          "vk:   frame type %016llx: %lld frames; a frame: %.1f passes, %.1f dispatches, %.1f full barriers (%.1f the "
                          "game's), %.1f parts; GPU busy %.2f ms (median)",
                          (unsigned long long)t.hash, (long long)t.frames, t.passes / f, t.dispatches / f, t.full_barriers / f,
                          t.game_barriers / f, t.parts / f, t.busy.median() * ms);
            out.push_back(b);
            if (level < 2) continue;
            std::vector<int> ords;
            for (int k = 0; k < std::min(t.nshapes, kSpans); k++)
                if (t.span_n[k]) ords.push_back(k);
            std::sort(ords.begin(), ords.end(), [&](int a, int c) { return t.span_ns[a] > t.span_ns[c]; });
            double all = 0;
            for (int k : ords) all += t.span_ns[k];
            for (size_t k = 0; k < ords.size() && k < 12; k++) {
                const int o = ords[k];
                std::snprintf(b, sizeof b, "vk:     #%d %s: %.3f ms a frame (%.1f%% of the timed spans)", o, t.shapes[o].label().c_str(),
                              t.span_ns[o] / f * ms, all > 0 ? 100.0 * t.span_ns[o] / all : 0.0);
                out.push_back(b);
            }
        }
        if (other_frames_) {
            std::snprintf(b, sizeof b, "vk:   frames of the types past these %d: %lld", kTypes, (long long)other_frames_);
            out.push_back(b);
        }
        p_.clear();
        ntypes_ = 0, other_frames_ = 0;
        return out;
    }

private:
    static constexpr int kParts = 128;   // (parts a frame timed one by one (run #25: 24.8 a frame); more are counted, not placed)
    struct PartMeta {
        uint64_t frame = 0;
        int index = 0;
        int64_t submit = 0;
        bool used = false;
    };
    struct PartTime {
        uint64_t b = 0, e = 0;
        int64_t submit = 0;
        bool ok = false;
    };
    struct Frame {
        uint64_t no = ~0ull;
        bool cpu_done = false, folded = false;
        FrameCpu cpu;
        uint64_t type = 0;
        int passes = 0, dispatches = 0, parts = 0, parts_done = 0, nshapes = 0;
        PartTime part[kParts];
        Shape shapes[kSpans];
        double span_ns[kSpans];
    };
    struct Type {
        uint64_t hash = 0;
        int64_t frames = 0, passes = 0, dispatches = 0, full_barriers = 0, game_barriers = 0, parts = 0;
        Samples<128> busy;
        int nshapes = 0;
        Shape shapes[kSpans];
        double span_ns[kSpans];
        int64_t span_n[kSpans];
    };
    struct Period {
        int64_t frames = 0, empty = 0;
        Samples<128> busy, parts, idle_before, gaps, end_to_present, present_to_submit, present_to_gpu, poll;
        Samples<4096> part, submit_to_start;
        void clear() {
            frames = empty = 0;
            for (auto* s : {&busy, &parts, &idle_before, &gaps, &end_to_present, &present_to_submit, &present_to_gpu, &poll}) s->clear();
            part.clear(), submit_to_start.clear();
        }
    };
    Frame& frame(uint64_t no) { return ring_[no % kRing]; }
    static void reset(Frame& f, uint64_t no) {
        f.no = no, f.cpu_done = f.folded = false, f.cpu = {}, f.type = 0;
        f.passes = f.dispatches = f.parts = f.parts_done = f.nshapes = 0;
        std::fill(std::begin(f.span_ns), std::end(f.span_ns), 0.0);
    }
    void fold_ready() {
        while (next_fold_ < cur_) {
            Frame& f = frame(next_fold_);
            if (f.no != next_fold_ || f.folded) {   // (dropped)
                next_fold_++;
                continue;
            }
            if (!f.cpu_done || f.parts_done < f.parts) return;
            fold(f);
            f.folded = true;
            next_fold_++;
        }
    }
    void fold(Frame& f) {
        const double per = cal_.period;
        const int n = std::min(f.parts, kParts);
        uint64_t first_b = 0, last_e = 0, game_e = 0;
        int64_t first_submit = 0;
        double busy = 0, gaps = 0;
        int timed = 0;
        for (int i = 0; i < n; i++) {
            const PartTime& t = f.part[i];
            if (!t.ok) continue;
            busy += (double)(t.e - t.b) * per;
            p_.part.add((double)(t.e - t.b) * per);
            if (timed && t.b > last_e) gaps += (double)(t.b - last_e) * per;
            if (!timed) first_b = t.b, first_submit = t.submit;
            last_e = std::max(last_e, t.e);
            if (t.submit && t.submit <= f.cpu.present_host) game_e = std::max(game_e, t.e);
            if (cal_.ok && t.submit) p_.submit_to_start.add((double)(cal_.to_host(t.b) - t.submit));
            timed++;
        }
        if (!timed) {
            p_.empty++;
            return;
        }
        p_.frames++;
        p_.busy.add(busy), p_.parts.add(f.parts), p_.gaps.add(gaps);
        if (prev_.ok && first_b > prev_.last_e) p_.idle_before.add((double)(first_b - prev_.last_e) * per);
        else if (prev_.ok) p_.idle_before.add(0);
        if (cal_.ok) {
            if (game_e && f.cpu.present_host) p_.end_to_present.add((double)(f.cpu.present_host - cal_.to_host(game_e)));
            if (prev_.ok && prev_.present) {
                if (first_submit) p_.present_to_submit.add((double)(first_submit - prev_.present));
                p_.present_to_gpu.add((double)(cal_.to_host(first_b) - prev_.present));
            }
        }
        if (f.cpu.poll_slept >= 0) p_.poll.add((double)f.cpu.poll_slept);
        prev_ = {true, last_e, f.cpu.present_host};
        Type* t = nullptr;
        for (int i = 0; i < ntypes_ && !t; i++)
            if (types_[i].hash == f.type) t = &types_[i];
        if (!t && ntypes_ < kTypes) {
            t = &types_[ntypes_++];
            t->hash = f.type, t->frames = t->passes = t->dispatches = t->full_barriers = t->game_barriers = t->parts = 0;
            t->busy.clear();
            t->nshapes = std::min(f.nshapes, kSpans);
            std::copy(f.shapes, f.shapes + t->nshapes, t->shapes);
            std::fill(std::begin(t->span_ns), std::end(t->span_ns), 0.0);
            std::fill(std::begin(t->span_n), std::end(t->span_n), 0);
        }
        if (!t) {
            other_frames_++;
            return;
        }
        t->frames++, t->passes += f.passes, t->dispatches += f.dispatches, t->full_barriers += f.cpu.full_barriers;
        t->game_barriers += f.cpu.game_barriers, t->parts += f.parts;
        t->busy.add(busy);
        for (int k = 0; k < t->nshapes; k++)
            if (f.span_ns[k] > 0) t->span_ns[k] += f.span_ns[k], t->span_n[k]++;
    }
    struct Prev {
        bool ok = false;
        uint64_t last_e = 0;
        int64_t present = 0;
    };
    Frame ring_[kRing];
    PartMeta slots_[kSlots];
    uint64_t cur_ = 1, next_fold_ = 1;
    int64_t dropped_ = 0;
    Calibration cal_;
    Prev prev_;
    Period p_;
    Type types_[kTypes];
    int ntypes_ = 0;
    int64_t other_frames_ = 0;   // (frames of types past the kTypes kept)
};

// ======== B1: the bench's A/B arm (RX_VK_BENCH_AB=<name>), read by the code under test ========
inline thread_local bool g_bench_b = false;   // (this thread is replaying the bench's B arm now: the display thread's commands never see it)
inline char g_bench_ab[32] = "";   // (RX_VK_BENCH_AB=<name>[:<value>]: the name)
inline int64_t g_bench_ab_value = 0;   // (and its value: chunk:60's 60)
inline thread_local int64_t g_bench_b_took = 0;   // (times bench_b said yes on this thread: the B arm changed a decision)
/// The bench's B arm asks for name now (a switch the code under test reads each time it decides). Each caller asks last, only
/// where a yes changes what is recorded, so g_bench_b_took counts the decisions B changed: 0 after B's replays, nothing exercised
inline bool bench_b(const char* name) {
    const bool b = g_bench_b && !std::strcmp(g_bench_ab, name);
    if (b) g_bench_b_took++;
    return b;
}
/// RX_VK_BENCH_AB's name and value: one the code under test reads (pass_barrier, dedupe_off, mesh_batch with no value; chunk with
/// a value over 0). nullptr when valid, else why not
inline const char* bench_ab_invalid(const char* name, bool has_value, int64_t value) {
    if (!std::strcmp(name, "chunk")) return has_value && value > 0 ? nullptr : "chunk needs a part length over 0 (chunk:<n>)";
    for (const char* n : {"pass_barrier", "dedupe_off", "mesh_batch"})
        if (!std::strcmp(name, n)) return has_value ? "this name takes no value" : nullptr;
    return "not a name the code under test reads (pass_barrier, dedupe_off, chunk:<n>, mesh_batch)";
}
/// 64-bit FNV-1a: the bench's hash of the window texture's bytes
inline uint64_t fnv1a(const uint8_t* p, size_t n, uint64_t h = 0xCBF29CE484222325ull) {
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
/// The bench's verdict from its blocks' hashes (A, B, A again): each block's last two replays equal (the frame repeats), then
/// whether B's picture is A's
enum class Verdict { Exact, Differs, NoRepeat, NoHash };
inline Verdict bench_verdict(const std::vector<uint64_t>& a1, const std::vector<uint64_t>& b, const std::vector<uint64_t>& a2) {
    const auto stable = [](const std::vector<uint64_t>& v) { return v.size() >= 2 && v[v.size() - 1] == v[v.size() - 2]; };
    for (const auto* v : {&a1, &b, &a2})
        for (uint64_t h : *v)
            if (!h) return Verdict::NoHash;
    if (!stable(a1) || !stable(b) || !stable(a2) || a1.back() != a2.back()) return Verdict::NoRepeat;
    return b.back() == a1.back() ? Verdict::Exact : Verdict::Differs;
}

} // namespace perf_lines
