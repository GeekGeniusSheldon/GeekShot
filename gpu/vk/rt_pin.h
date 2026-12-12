// (longshot) Where the render thread (vk_replay.cpp replay_thread_main, through rt_place) may run on Windows, RX_VK_RT_HOME:
// kept to its core with a guard (unset or 1, the default on Windows since 11-27), free to move (0, the kill switch: as since
// #838), or kept there with none (strict). Kept apart so the choice and the guard's rule are checked without the renderer
// (gpu/vk/tests/rt/rt_pin.cpp).
//
// The host keeps one core free of the game's threads for the render thread (hos_reserved_cpus). Since #838 the thread on
// Windows only prefers it: its ideal processor is there, and it may run on every core of the fastest kind, because kept to
// the core alone a priority-15 thread of another program (Intel's PresentMon service) took the core's one usable logical
// processor for 30-40 ms at a time and the replay waited (an i5-13600K with an Arc B580). Free to move it also runs beside
// the game's busy threads on their cores' second logical processors and loses its cache as it moves: on a Ryzen 7 5700X3D
// (8 cores, SMT on) kept to its core it made 10-13 % more frames in Hyrule Field (11-19, base 1055077d).
//
// RX_VK_RT_HOME=1 keeps it home and widens it to the free placement while something else holds it off the core. At a
// present's end, at least kSampleNs after the one before (at every present for kFineNs, below; Guard::sample), two facts
// over the time since then (the window) that both have to hold, each for at least RX_VK_RT_HOME_MS (4), and when the
// window is longer than kWindowNs for at least half of it too:
//   1. the render thread lost time: the time gone by less its own CPU time (QueryThreadCycleTime) and its own waits
//      (FpsRtWait: for a job, a recording slot, and at the present its fence, the presenter, the image and its fence), and
//   2. every logical processor of its core it could have run on was taken by other threads, together and outside its own
//      waits: a lower bound from the processors' busy times (the time gone by less their
//      idle time, QueryIdleProcessorCycleTimeEx): busy - cpu - (n - 1) x gone - waits over the core's n processors that
//      are not parked (GetSystemCpuSetInformation, read only when fact 1 holds; parked counts only for a processor idle
//      the whole window). Fact 2 then implies fact 1 in exact counts: fact 1 is what keeps the parked read rare.
// Held off, the thread is ready and every processor of its core runs something else. Blocked in the driver, on a lock or
// on the recorder thread, at least one of them is idle or runs what it waits for on one processor, and fact 2 is false
// (11-20: at boot and at each load submit jobs blocked 10-360 ms with no other program about, and a guard of fact 1 alone
// stayed wide for the run; the recorder thread may run on the core's second processor while the render thread waits for
// it, so the processors' sum alone is not enough). A thread held off cannot present, so a hold falls inside one window;
// small blocks of each frame are not summed over many windows.
// For kFineNs after a window that lost the time, and after going home from a hold, every present is a sample: a window of
// a normal frame and the held one would add the normal frame's idle sibling to the bound and hide the hold (step 3 of
// 11-21's job: 35 ms stalls let through after going home).
// A window longer than kWindowNs (no present for that long) is a load, a compile, or a hold as long as itself: there each
// fact must cover half the window, so a hitch where the thread ran (fact 1) or blocked with a processor of its core free or
// running what it waited for (fact 2) does not widen it, and the small losses of a long window do not add up to a hold;
// another program holding the core 300 ms at a time does (BeanBot's review of #2240). The waits are only those marked
// (FpsRtWait): a block of its elsewhere over 250 ms (the recorder, a lock, a shader worker, the GPU) with both processors
// of its core busy with other threads meanwhile can widen it for one stay, which is the free placement unset gives.
// A hold widens it for a stay (kStayNs, 2 s), then it goes home; a hold within kQuietNs (a minute) at home doubles the
// next stay, up to kStayMaxNs (30 s); a minute at home with none takes it back to 2 s. Nothing latches: a PC with #838's
// stalls is wide nearly always, a false hold costs its stay. Widening and going home are each one affinity call.
// A hold that never lets it present (a thread above its priority always ready on every processor of its core) is never
// judged at a present, so a game's thread that waits for the render thread looks too (vk_replay.cpp rt_held_wait,
// rt_rescue_look): when for 250 ms or more of its wait the render thread ran under a quarter of the time, it widens it, and
// at its next present the guard counts that as a hold (Guard::rescued), the stay with it (sol's review of the default).
// Elsewhere than on Windows the thread is kept to the core whatever the switch says, as before: unset there reads as 0, and
// the guard is neither built for nor measured on Linux.
//
// The default (11-27): on Windows unset is 1, chosen from the standard test (Market, child, uncapped: +5.8 % frames kept
// home with the guard on a Ryzen 7 5700X3D) and the Test Farm's runs, both in #2240. RX_VK_RT_HOME=0 (off, false, no, empty)
// is the kill switch: the placement before it, exactly.
#pragma once

#include <cstdint>

namespace mkwvk::rt_pin {

enum class Mode { Free, Home, Strict };

constexpr const char* name(Mode m) { return m == Mode::Home ? "1 (home, guarded)" : m == Mode::Strict ? "strict" : "0 (free to move)"; }

namespace detail {
constexpr bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
/// (whether [a, b) is word, any case)
constexpr bool is(const char* a, const char* b, const char* word) {
    for (; a < b && *word; a++, word++)
        if ((*a | 0x20) != *word) return false;
    return a == b && !*word;
}
}   // namespace detail

/// What RX_VK_RT_HOME unset gives: Home on Windows, Free elsewhere (where place keeps the thread to the core whatever it is)
constexpr Mode unset_mode(bool windows) { return windows ? Mode::Home : Mode::Free; }

/// RX_VK_RT_HOME's mode from its value (null: unset, unset_mode). Empty, 0, off, false, no: Free (env_on_or's off values: the
/// kill switch); 1, on, true, yes: Home; strict: Strict; any case. *known: false for a value it does not understand, which
/// then counts as Free (off, never the default: a mistyped off stays off)
constexpr Mode mode(const char* v, bool windows, bool* known = nullptr) {
    if (known) *known = true;
    if (!v) return unset_mode(windows);
    const char* a = v;
    while (detail::space(*a)) a++;
    const char* b = a;
    while (*b) b++;
    while (b > a && detail::space(b[-1])) b--;
    using detail::is;
    if (a == b || is(a, b, "0") || is(a, b, "off") || is(a, b, "false") || is(a, b, "no")) return Mode::Free;
    if (is(a, b, "1") || is(a, b, "on") || is(a, b, "true") || is(a, b, "yes")) return Mode::Home;
    if (is(a, b, "strict")) return Mode::Strict;
    if (known) *known = false;
    return Mode::Free;
}

/// RX_VK_RT_HOME_MS: ms off the CPU over which a job was held, 1-1000 (a hold of more than kWindowNs is judged in its own
/// longer window: Guard::need); kHeldMs when unset or out of that range (*known false for a value set but not used)
constexpr int kHeldMs = 4;
constexpr int held_ms(const char* v, bool* known = nullptr) {
    if (known) *known = true;
    if (!v) return kHeldMs;
    while (detail::space(*v)) v++;
    if (!*v) return kHeldMs;
    long n = 0;
    const char* p = v;
    for (; *p >= '0' && *p <= '9' && n <= 1000; p++) n = n * 10 + (*p - '0');
    while (detail::space(*p)) p++;
    if (p == v || *p || n < 1 || n > 1000) {
        if (known) *known = false;
        return kHeldMs;
    }
    return (int)n;
}

/// What the thread is given: its affinity mask and its ideal processor (-1: none set); wide: the mask the guard widens to
/// (the free placement's); refused: Home or Strict asked for but the placement is the free one, because the reserved core
/// is not all inside the process's affinity (kOutsideProcess: a launcher's mask, #1776) or not all of the fastest kind
/// (kNotFastest: under such a mask the host may reserve an efficiency core, which is no core to keep the thread to alone), or
/// not all in the process's default CPU sets (kOutsideCpuSets: a launcher's; a hard mask outside them would override them)
enum Refused { kKept = 0, kOutsideProcess = 1, kNotFastest = 2, kOutsideCpuSets = 3 };
struct Placement {
    uint64_t mask;
    int ideal;
    uint64_t wide;
    int refused;
};

/// reserved: the reserved core's logical processors (hos_reserved_cpus); fastest: those of the cores of the fastest kind
/// (fastest_kind_cpus); proc: the process's affinity (0: not known); sets: the logical processors of the process's default
/// CPU sets (~0: none set, or not known). On Windows, free (Free, or refused): the core plus the
/// fastest cores the process may run on, the ideal processor the core's last logical processor when that is wider, as #838
/// made it. Home and Strict: the core alone, the same ideal processor (so that widened the thread still prefers it). Not on
/// Windows, or no reserved core: the reserved mask alone, no ideal processor, the guard off, as before
constexpr Placement place(Mode m, bool windows, uint64_t reserved, uint64_t fastest, uint64_t proc, uint64_t sets = ~0ull) {
    if (!windows || !reserved) return {reserved, -1, reserved, kKept};
    const uint64_t wide = reserved | (fastest & proc);
    const int last = 63 - __builtin_clzll(reserved);
    const int wide_ideal = wide != reserved ? last : -1;
    if (m == Mode::Free) return {wide, wide_ideal, wide, kKept};
    if (!proc || (reserved & ~proc)) return {wide, wide_ideal, wide, kOutsideProcess};
    if (reserved & ~fastest) return {wide, wide_ideal, wide, kNotFastest};
    if (reserved & ~sets) return {wide, wide_ideal, wide, kOutsideCpuSets};
    return {reserved, last, wide, kKept};
}

/// The guard of Home, on the render thread alone (no lock). Times in ns on one clock. The caller (vk_replay.cpp
/// rt_home_frame) calls tick at every present while wide, and sample at a present at least kSampleNs after the last sample
/// while home, with what the clocks said since then: gone, the time gone by; lost, gone less the thread's CPU time and its
/// own waits; others, the least time every processor of its core it could run on was taken by other threads together
/// outside its waits
struct Guard {
    static constexpr int64_t kMs = 1'000'000;
    static constexpr int64_t kSampleNs = 20 * kMs;       // (between samples at least: the idle counts cost ~15 us a read)
    static constexpr int64_t kFineNs = 10'000 * kMs;     // (a sample at every present this long after a window that lost the
                                                         // time and after going home: the held frame judged alone)
    static constexpr int64_t kWindowNs = 250 * kMs;      // (in a longer window each fact must cover half of it: need)
    static constexpr int64_t kStayNs = 2'000 * kMs;      // (free to move this long after a hold, at first)
    static constexpr int64_t kStayMaxNs = 30'000 * kMs;  // (doubled up to this)
    static constexpr int64_t kQuietNs = 60'000 * kMs;    // (this long at home with no hold: back to kStayNs)
    enum class Act { None, Widen, Home };   // (Widen: to the wide mask; Home: to the core)

    int64_t held_ns = kHeldMs * kMs;
    bool wide = false;
    int64_t until = 0;              // (wide: when it goes home)
    int64_t stay = kStayNs;         // (the next hold's stay)
    int64_t home_since = 0;         // (home: since when)
    bool started = false;
    int64_t t_last = 0;
    // (what the log says)
    uint64_t holds = 0, blocked = 0;   // (holds; windows that lost the time with a processor of its core not taken: not holds)
    uint64_t long_holds = 0;           // (holds in windows longer than kWindowNs)
    uint64_t rescues = 0;              // (holds seen by a waiting game thread, not at a present: rescued)
    int64_t home_ns = 0, wide_ns = 0;
    int64_t hold_span = 0, hold_lost = 0, hold_others = 0, hold_stay = 0;   // (the last hold's window and stay)
    int64_t top_lost = 0, top_others = 0;   // (the window of kWindowNs or less that lost the most since clear_top; its
                                            // others at least 0: the bound below zero says only that a processor was free)

    void clear_top() { top_lost = top_others = 0, blocked = 0; }
    /// (what each fact must reach in a window of gone: RX_VK_RT_HOME_MS, and over kWindowNs half the window if that is more)
    int64_t need(int64_t gone) const { return gone > kWindowNs && gone / 2 > held_ns ? gone / 2 : held_ns; }
    /// (the time home and wide; at every present)
    void account(int64_t now) {
        if (started) (wide ? wide_ns : home_ns) += now - t_last;
        else started = true, home_since = now;
        t_last = now;
    }
    /// While wide, at a present: Home when the stay is over
    Act tick(int64_t now) {
        account(now);
        if (!wide || now - until < 0) return Act::None;
        wide = false, home_since = now;
        return Act::Home;
    }
    /// While home, one window (above): Widen when both facts hold
    Act sample(int64_t now, int64_t gone, int64_t lost, int64_t others) {
        account(now);
        if (wide) return Act::None;
        const int64_t at_least = need(gone);
        if (gone <= kWindowNs && lost > top_lost) top_lost = lost, top_others = others > 0 ? others : 0;
        if (lost < at_least) return Act::None;   // (fact 1: it did not lose the time)
        if (others < at_least) {   // (fact 2: a processor of its core was free or ran what it waited for: it blocked)
            blocked++;
            return Act::None;
        }
        return widen(now, gone, lost, others);
    }
    /// While home, a hold so long that the thread could not present: a game's thread that waited gone for it saw it run under
    /// a quarter of that and widened it already (vk_replay.cpp rt_rescue_look); counted as a hold of sample's, the stay with it
    Act rescued(int64_t now, int64_t gone) {
        account(now);
        if (wide) return Act::None;
        rescues++;
        return widen(now, gone, gone, gone);
    }

private:
    Act widen(int64_t now, int64_t gone, int64_t lost, int64_t others) {
        if (now - home_since >= kQuietNs) stay = kStayNs;
        holds++, long_holds += gone > kWindowNs;
        hold_span = gone, hold_lost = lost, hold_others = others, hold_stay = stay;
        wide = true, until = now + stay;
        stay = stay * 2 < kStayMaxNs ? stay * 2 : kStayMaxNs;
        return Act::Widen;
    }
};

}   // namespace mkwvk::rt_pin
