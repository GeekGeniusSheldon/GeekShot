// (longshot) The precompile where Metal's compiler service does the compiles (vk_vendor.h compiler_service: MoltenVK): what lets
// the title start while that service is still on a few huge compiles, and what names those compiles for the next run.
//
// The start's precompile (vk_draw.cpp precompile_run) builds every noted pipeline, every listed compute program's pipeline and
// every mesh fallback program's compute pipelines before vk_main.cpp's start returns, and the title waits for all of it. Its
// stall rule (RX_VK_PRECOMPILE_STALL_S, 30 s) lets the game start only once every item has been handed out to a worker and
// nothing has finished for that long: the last stragglers, never the bulk (a driver that never finishes two of 4,926). On an
// M4 Max with MoltenVK 1.4.2 (reports/2026-11-14-mac-startup-12.md) the first 4,600 of 42,234 items were done in 10 s, then
// about 13 compiles of minutes each held every worker for 160 s, and later 80 s more, with the game at 0.3% CPU and the
// compiler service at about 1,300%; one of them crashed the service (an LLVM bad_alloc). 4,616 items had been handed out of
// 42,234, so the rule could not apply, and the title never came in the 430 s the run had.
//
// Here, on such a driver (Rule::Behind):
// - the rest goes on behind the game once nothing has finished for the stall time, whatever is still to hand out, or once
//   everything has been handed out and each compile still running has run for the slow time or more (due);
// - behind the game, at most a quarter of the CPUs' workers (two to four, as an update's preparation in play) take new items;
//   the others finish the one they hold and stop (Behind). Every item is still built: none is left out, the last worker's
//   line says when they are all done, and each straggler (an item in flight at the hand-off) is named when it finishes;
// - the work list puts the noted graphics pipelines first, then the mesh fallback programs and then the compute programs
//   by the size of their SPIR-V, and what an earlier run found slow (longshot_pipelines.bin.slow) last (order); but ahead of
//   them all the few compute and mesh fallback programs an earlier run found slow for minutes (slow_first, RX_VK_SLOW_FIRST_S),
//   so that each compiles beside the rest instead of beginning in play, and is play's from the hand-off (Giants::hand_over);
// - a compile running for longer than the slow time is named while it runs, at the slow time and each doubling of it, and
//   again when it ends, with its kind, key, variant, stage and SPIR-V words (Watch), and written to the slow list;
// - at most a few compiles of a giant's SPIR-V are in flight at once, before the game and behind it; one more is deferred,
//   never dropped, while the workers take the smaller items, and taken as soon as one of them ends (Giants);
// - behind the game no giant starts until the game has shown its first frame (Giants::hold): run 17's game thread waited about
//   four minutes in its first submit, for a driver blit program whose compile request was queued behind giants on Metal's
//   compiler connections; and the workers build behind the game, and every giant, at a QoS class below the game's (Qos);
// - behind the game, a compile play waits for goes ahead of every giant not started yet (Board);
// - a failed compile is tried again alone in one place for both, a giant of the precompile's (Giants::solo) and one of play's that
//   failed beside a giant compile (retry_alone), play's first, with RX_VK_ALONE_TRIES tries alone a program in all (Board);
// - behind the game, memory too (Giants::memory, Board::memory; system_memory.h): a giant starts only while the system's memory
//   pressure is normal and one giant's room is available, and no more are in flight at once than fit beside the game in RAM; the
//   ones in flight finish, none is dropped; play's own giant compile waits while the pressure is critical (run 21: a compiler
//   service compiling giants reached 12.7-15.1 GB, and the Mac went to critical pressure as the save's first scene loaded with
//   three giants in flight behind the game; Metal then aborted a command buffer for want of memory and the device was lost).
// Every other driver keeps Rule::Classic, which is the rule as it was, and none of the rest.
//
// No Vulkan here: tests/test_precompile_handoff.py runs it with a create that blocks.
#pragma once

#include <algorithm>
#include <atomic>
#include <type_traits>
#include <chrono>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "system_memory.h"

namespace precompile_handoff {

enum class Rule { Classic, Behind };

/// Whether the wait hands what is left to the game. quiet_s: since the last item finished; youngest_s: the shortest time any
/// item still in a worker has been running (negative: none is). Classic: the rule as it was (everything handed out and
/// nothing finished for more than stall_s). Behind: nothing finished for more than stall_s, or everything handed out and
/// every item still running older than slow_s
inline bool due(Rule rule, int stall_s, double slow_s, size_t next, size_t total, double quiet_s, double youngest_s) {
    if (stall_s <= 0) return false;
    if (rule == Rule::Classic) return next >= total && quiet_s > (double)stall_s;
    if (quiet_s > (double)stall_s) return true;
    return next >= total && slow_s > 0 && youngest_s >= slow_s;
}

/// What each worker of the precompile has in hand: the item and when it began (0: nothing), for the rule above and for naming the
/// stragglers. One slot a worker; written by that worker, read by the waiting thread
class Slots {
public:
    explicit Slots(size_t workers) : began_(workers ? workers : 1), item_(workers ? workers : 1), straggler_(workers ? workers : 1) {
        for (size_t i = 0; i < began_.size(); i++) began_[i] = 0, item_[i] = 0, straggler_[i] = kNone;
    }
    static constexpr size_t kNone = ~size_t(0);
    size_t size() const { return began_.size(); }
    /// The next free slot for a starting worker (each worker takes one, once)
    size_t take() { return taken_.fetch_add(1, std::memory_order_relaxed) % began_.size(); }
    void begin(size_t slot, size_t item, int64_t now_ns) {
        item_[slot].store(item, std::memory_order_relaxed);
        began_[slot].store(now_ns ? now_ns : 1, std::memory_order_release);
    }
    /// The item done: how long it ran (ns), and whether it was in hand at the hand-off (a straggler, named when it ends)
    int64_t end(size_t slot, int64_t now_ns, bool* straggler) {
        const int64_t b = began_[slot].exchange(0, std::memory_order_acq_rel);
        const size_t was = straggler_[slot].exchange(kNone, std::memory_order_acq_rel);
        if (straggler) *straggler = b && was == item_[slot].load(std::memory_order_relaxed);
        return b ? now_ns - b : 0;
    }
    /// The shortest time an item now in a worker has run, in seconds; negative when none is
    double youngest_s(int64_t now_ns) const {
        double best = -1;
        for (const auto& b : began_) {
            const int64_t t = b.load(std::memory_order_acquire);
            if (!t) continue;
            const double s = (double)(now_ns - t) / 1e9;
            if (best < 0 || s < best) best = s;
        }
        return best;
    }
    /// At the hand-off: each item in a worker now is marked a straggler; fn(item, seconds so far) for each
    template <class Fn> size_t mark_stragglers(int64_t now_ns, Fn&& fn) {
        size_t n = 0;
        for (size_t s = 0; s < began_.size(); s++) {
            const int64_t t = began_[s].load(std::memory_order_acquire);
            if (!t) continue;
            const size_t item = item_[s].load(std::memory_order_relaxed);
            straggler_[s].store(item, std::memory_order_release);
            fn(item, (double)(now_ns - t) / 1e9);
            n++;
        }
        return n;
    }

private:
    std::vector<std::atomic<int64_t>> began_;
    std::vector<std::atomic<size_t>> item_, straggler_;
    std::atomic<size_t> taken_{0};
};

/// The workers behind the game: once on, at most cap of them take new items; the others stop after the one they hold
class Behind {
public:
    explicit Behind(unsigned workers) : alive_(workers) {}
    void start(unsigned cap) {
        cap_.store(cap ? cap : 1, std::memory_order_relaxed);
        on_.store(true, std::memory_order_release);
    }
    bool on() const { return on_.load(std::memory_order_acquire); }
    /// Before a worker takes new items: false when it is to stop (it is then counted out)
    bool go_on() {
        if (!on()) return true;
        unsigned a = alive_.load(std::memory_order_relaxed);
        const unsigned cap = cap_.load(std::memory_order_relaxed);
        while (a > cap)
            if (alive_.compare_exchange_weak(a, a - 1, std::memory_order_acq_rel)) return false;
        return true;
    }
    /// A worker that ran out of items (or was stopped) leaves: true for the last one out
    bool leave() { return alive_.fetch_sub(1, std::memory_order_acq_rel) == 1; }
    unsigned alive() const { return alive_.load(std::memory_order_relaxed); }

private:
    std::atomic<bool> on_{false};
    std::atomic<unsigned> cap_{1};
    std::atomic<unsigned> alive_;
};

/// Behind the game: a quarter of the CPUs, two to four (vk_draw.cpp prepare_run's in play)
inline unsigned behind_workers(unsigned hardware) { return std::clamp(std::max(1u, hardware) / 4, 2u, 4u); }

/// worker_caches::claim without going past total: the first item of the next run and *n how many, or total when none is left
/// (next then stays where it is). A worker that has nothing left to build says so itself, by adding one to next as it leaves:
/// the wait's "every worker ran out" (next >= total + threads) then still counts only workers that have left, while another
/// one waits to build a giant compile it deferred (Giants)
inline size_t claim_below(std::atomic<size_t>& next, const std::vector<uint32_t>& end, size_t total, size_t* n) {
    size_t at = next.load(std::memory_order_relaxed);
    for (;;) {
        if (at >= total) return total;
        const size_t take = at < end.size() ? end[at] - at : 1;
        if (next.compare_exchange_weak(at, at + take, std::memory_order_relaxed)) {
            *n = take;
            return at;
        }
    }
}

/// RX_VK_GIANT_COMPILES: how many giant compiles may be in flight at once, 4 unset (one worker of a phase always kept for the
/// smaller items: Giants::limit_for); 0: no bound
inline unsigned giant_compiles(const char* e) { return e && *e ? (unsigned)std::strtoul(e, nullptr, 10) : 4u; }
/// RX_VK_GIANT_WORDS: a compile of more SPIR-V words than this is a giant one, 100,000 unset
inline uint64_t giant_words(const char* e) { return e && *e ? (uint64_t)std::strtoull(e, nullptr, 10) : 100000ull; }
/// RX_VK_GIANT_ROOM_MB: behind the game, the memory one giant compile is given room for (Giants::memory): a giant starts only
/// while the system's memory pressure is normal and this many MB are available, and no more giants are in flight at once than
/// fit beside the game's footprint in physical memory. Unset: a quarter of physical memory, 16384 at most (run 21's compiler
/// services reached 12.7-15.1 GB each compiling giants: 16 GiB on a 64 GiB Mac); 0: no memory gate
inline uint64_t giant_room_mb(const char* e, uint64_t physical_mb) {
    if (e && *e) return std::strtoull(e, nullptr, 10);
    return std::min<uint64_t>(16384, physical_mb / 4);
}
/// Whether memory lets a giant compile start behind the game: the pressure normal and room_mb available
inline bool memory_lets_giant_start(const SystemMemory& m, uint64_t room_mb) { return m.level < 2 && m.available_mb >= room_mb; }
/// (GiantCompile2, reports/2026-11-15-giant-compile-2.md) Progress first: with no giant compile in flight one may start whatever
/// memory is available, unless the pressure is critical. Run 32 held all 1,302 giants for its whole run under a room of 16384 MB
/// that a loaded game never leaves (the room came from the compiler service's virtual size, its pointer ranges, not the physical
/// memory a compile uses); the room still bounds the second giant and those after it
inline bool memory_lets_first_giant(const SystemMemory& m, unsigned running) { return running == 0 && m.level < 4; }

/// RX_VK_HEAVY_WEIGHT: a compile whose largest Private or Function array's access chains times its 32-bit words reach this is a
/// heavy one, compiled alone (Giants: no other compile of the precompile in flight while it runs); 10,000,000 unset, 0: none by
/// weight. Run 31's three giants that ended Metal's compiler service: 8,013 x 2,276 and 7,982 x 2,316 (18.2M, 18.5M), made alone
/// or two to an instance in runs 18, 21, 26 and 31 (run 35 lost the two 464k-word ones together); every other module noted there
/// 5.4M at most (ecbbff63, 17-19 s). Probe GC-02 (synthetic, LS's lowering): the 464k giants' twin made alone, after 48 other
/// compiles too; one of four times their size ended every instance alone. The weight is a marker, not the cost: AGX pays for
/// control flow (the same program straight-line, 1/6 of the memory)
inline uint64_t heavy_weight(const char* e) { return e && *e ? std::strtoull(e, nullptr, 10) : 10000000ull; }
/// RX_VK_HEAVY_WORDS: a compile of at least this many SPIR-V words is a heavy one too; 1,000,000 unset, 0: none by size (runs 17-21:
/// the 1.09M-word mesh fallbacks ea4dd64d and 93e3e999 lost their compiler service each time they were compiled among others)
inline uint64_t heavy_words(const char* e) { return e && *e ? std::strtoull(e, nullptr, 10) : 1000000ull; }
/// Whether a compile is heavy: its local memory weight (private_memory.h local_weight) or its SPIR-V words at a threshold, 0 none
inline bool heavy_compile(uint64_t weight, uint64_t words, uint64_t weight_min, uint64_t words_min) {
    return (weight_min && weight >= weight_min) || (words_min && words >= words_min);
}
/// How many giant compiles fit beside the game: what physical memory leaves beside this process's footprint, in rooms; 1 at
/// least (the gate above still asks for one room available) and cap at most. Run 21: (65536 - 36121) / 16384, 1
inline unsigned memory_giant_limit(const SystemMemory& m, uint64_t room_mb, unsigned cap) {
    if (!room_mb || !cap) return cap;
    const uint64_t left = m.physical_mb > m.footprint_mb ? m.physical_mb - m.footprint_mb : 0;
    return (unsigned)std::clamp<uint64_t>(left / room_mb, 1, cap);
}
/// Whether play's own giant compile waits (Board::play_begin): the system's memory pressure critical. Not at warning: run 19 sat
/// at warning for 16 minutes at the title, and a dispatch is left out while its compile waits
inline bool memory_holds_play(const SystemMemory& m) { return m.known && m.level >= 4; }
/// The steady clock in nanoseconds: what a Board reads its times with (Board::clock: a test's own)
inline int64_t clock_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
/// RX_VK_STALE_COMPILE_S (GiantStarve, reports/2026-11-15-giant-starve.md): a compile in flight this long, unless it is a heavy
/// one, keeps no compile of the precompile's from starting any more (Board::stale_s): neither a heavy one, run alone (Giants),
/// nor a giant behind a compile play waits for. 240 unset, 0: never (every compile in flight counts until it ends). Run 36 left
/// seven of eight heavy compiles unstarted for its 15-minute hold behind compute 44511d69 (126,010 SPIR-V words), which play's
/// dispatch began at the load into play and which takes about 15 minutes (889 s in run 25, 965.6 s in run 34). Of the 234 other
/// compiles but the heavy ones of 10 s or more that ended in runs 32 and 34-36 and I39's eight, half took at most 20.8 s, all
/// but three at most 182.7 s (3e6fe279 216.1 and 228.3 s), and one 429.8 s
/// Anything but a whole number of seconds from 0 to 1e9 (its nanoseconds an int64_t: Board::stale_s) is the default
inline double stale_compile_s(const char* e) {
    if (!e || !*e) return 240.0;
    char* end = nullptr;
    const double s = std::strtod(e, &end);
    return end != e && !*end && s >= 0.0 && s <= 1e9 ? s : 240.0;   // (NaN and inf fail the range)
}
/// RX_VK_SLOW_FIRST_S (SlowFirst, reports/2026-11-15-slow-first.md): a compute or mesh fallback program an earlier run found slow
/// for this long or more goes first in the order, not last (slow_first); 240 unset, 0: none. Compute 44511d69 (126,010 SPIR-V words,
/// a giant but not heavy) takes about 15 minutes (889 s in run 25, 965.6 s in run 34): in the twelve runs read (runs 32 and 34-36,
/// I39's eight) it was claimed in the precompile's last minutes, among the largest computes or last of the slow list, with four
/// giants in flight, deferred at the bound, still deferred at the hand-off, and play's dispatch began it at the load into play. Of
/// the 234 other compiles but the heavy ones of 10 s or more those runs ended, one took longer than 228.3 s (cecd5e31, 429.8 s)
inline double slow_first_s(const char* e) { return e && *e ? std::max(0.0, std::strtod(e, nullptr)) : 240.0; }

/// Play's compiles against the precompile's giant compiles (compiler_service: MoltenVK). In starts 17 and 18
/// (reports/2026-11-14-mac-startup-17.md, -18.md) the precompile went on behind the game with three or four giants in flight for
/// minutes, and Metal's compiler service ended under 13 and 8 compiles; MoltenVK reports such an end as it reports any failed
/// compile (VK_ERROR_INITIALIZATION_FAILED, compile_again in vk_draw.cpp), and a compute pipeline that failed where a dispatch
/// made it was failed for good: its program was never picked again (vk_shader.cpp program_pick). Here:
/// - a compile play waits for (a dispatch's compute pipeline not made yet) is wanted (want, by its program) from when it is asked
///   for until it ends: while one is, the precompile starts no giant (Giants::share) and tries none of its own alone; play's own
///   compiles never wait on the giant bound;
/// - a compile play waits for, or a giant compile of play's, in flight for the stale time (stale_s) keeps no giant of the
///   precompile's from starting any more, nor a heavy one (Giants), unless it is heavy itself (play_keeps_heavy): it has gone
///   ahead long enough, and one that runs for a quarter of an hour (run 36) would hold them back for all of it. Tries alone keep
///   their rule: every giant compile in flight and every compile play waits for count, whatever their age (may_go);
/// - the one place where a failed compile is tried again alone (alone_ask, alone_go; alone_begin): a compile of play's that failed
///   while another giant compile was in flight (overlapped; retry_alone), and a giant of the precompile's that failed
///   (Giants::solo). One try alone at a time, once no giant compile is in flight, with none beginning beside it; play's tries go
///   ahead of the precompile's, each in the order asked; each program has alone_tries tries alone in all, the precompile's and
///   play's together (alone_left, alone_spend; RX_VK_ALONE_TRIES): a failure that persists alone that often is the program's own,
///   and more tries would only hold the giants back again. Used up, it is said once (alone_used_up);
/// - a giant compile of play's waits only while a try alone runs (play_begin), never for the precompile's giants, and while the
///   system's memory pressure is critical (memory; memory_holds_play): it still goes ahead of every giant of the precompile's
///   not started yet, as it is wanted from its push on.
/// One board a process (vk_draw.cpp compile_board); no Vulkan here: tests/loading_stall_test.cpp, tests/retry_alone_test.cpp and
/// tests/giant_memory_test.cpp drive it with threads
class Board {
public:
    explicit Board(uint64_t words = 100000) : words_(words) {}
    uint64_t words() const { return words_; }
    bool giant(uint64_t w) const { return w > words_; }
    /// The stale time (stale_compile_s, RX_VK_STALE_COMPILE_S), 0 as made: never stale. And the clock the board reads its times
    /// with (clock_ns), which a test gives its own; the precompile's runs are timed with it too (Giants)
    using Clock = int64_t (*)();
    void stale_s(double s) {
        std::lock_guard lk(mu_);
        stale_ns_ = (int64_t)(s * 1e9);
    }
    void clock(Clock c) {
        std::lock_guard lk(mu_);
        clock_ = c;
    }
    int64_t now() const {
        std::lock_guard lk(mu_);
        return clock_();
    }
    /// Whether a compile in flight since then is stale at now: in flight the stale time or longer
    bool stale(int64_t since, int64_t now) const {
        std::lock_guard lk(mu_);
        return stale_locked(since, now);
    }
    /// A compile play waits for (its program's key and variant), from when it is asked for (queued) until it ends or is given up
    void want(uint64_t key, uint64_t variant) {
        std::lock_guard lk(mu_);
        wants_.emplace(std::make_pair(key, variant), clock_());
    }
    void unwant(uint64_t key, uint64_t variant) {
        std::lock_guard lk(mu_);
        if (const auto it = wants_.find({key, variant}); it != wants_.end()) wants_.erase(it);
        cv_.notify_all();
    }
    /// The compiles play waits for that hold the precompile's giants back: those asked for less than the stale time ago
    unsigned wanted() const {
        std::lock_guard lk(mu_);
        return wanted_locked(clock_());
    }
    /// Whether the precompile is to start no giant compile now: play wants one (wanted), or a try alone is queued or runs
    bool holds() const {
        std::lock_guard lk(mu_);
        return wanted_locked(clock_()) || !queue_.empty() || alone_running_;
    }
    /// Whether one of play's giant compiles in flight keeps a heavy compile of the precompile's from beginning: a heavy one,
    /// whatever its age, or one begun less than the stale time ago
    bool play_keeps_heavy() const {
        std::lock_guard lk(mu_);
        const int64_t now = clock_();
        for (const auto& [id, f] : plays_)
            if (f.heavy || !stale_locked(f.since, now)) return true;
        return false;
    }
    /// Play's compiles in flight, whatever their age: those it waits for (want), and its giant ones (play_begin)
    unsigned play_wants() const {
        std::lock_guard lk(mu_);
        return (unsigned)wants_.size();
    }
    unsigned play_giants() const {
        std::lock_guard lk(mu_);
        return (unsigned)plays_.size();
    }
    /// A giant compile in flight: the precompile's (Giants, while it shares this board) or play's (play_begin)
    void giant_begin() {
        std::lock_guard lk(mu_);
        giants_++, begun_++;
    }
    void giant_end() {
        std::lock_guard lk(mu_);
        if (giants_) giants_--;
        cv_.notify_all();
    }
    unsigned giants() const {
        std::lock_guard lk(mu_);
        return giants_;
    }
    /// What was in flight as one of play's compiles began, for overlapped()
    struct Span {
        uint64_t begun = 0;     // (giant compiles begun before it)
        unsigned in_flight = 0; // (giant compiles in flight as it began)
        bool giant = false;     // (it is one: counted in flight until play_end)
        bool heavy = false;     // (it is a heavy one: play_keeps_heavy whatever its age)
        uint64_t id = 0;        // (its place among play's giant compiles in flight)
        double memory_wait_s = 0;   // (how long it waited for the memory pressure to leave critical: memory_wait)
    };
    /// (compiler_service on macOS) The system's memory for play's giant compiles: read() gives it now; said(waits, m, waited_s)
    /// once as one begins to wait (waits true) and once as it goes on (false, waited_s its wait); polled every poll_ms meanwhile
    using Read = std::function<SystemMemory()>;
    using Said = std::function<void(bool waits, const SystemMemory& m, double waited_s)>;
    void memory(Read read, Said said, unsigned poll_ms = 250) {
        std::lock_guard lk(mu_);
        read_ = std::move(read), said_ = std::move(said), poll_ms_ = poll_ms ? poll_ms : 1;
    }
    /// One of play's compiles of this many SPIR-V words begins (heavy: a heavy one, precompile_handoff heavy_compile; it counts as
    /// a giant one whatever its size): a giant one waits while the memory pressure is critical, and while a try alone runs; then it
    /// counts in flight, from now
    Span play_begin(uint64_t w, bool heavy = false) {
        Span s;
        s.giant = giant(w) || heavy, s.heavy = heavy;
        if (s.giant) s.memory_wait_s = memory_wait();
        std::unique_lock lk(mu_);
        if (s.giant) cv_.wait(lk, [this] { return !alone_running_; });
        s.begun = begun_, s.in_flight = giants_;
        if (s.giant) giants_++, begun_++, s.id = ++spans_, plays_[s.id] = Flight{clock_(), heavy};
        return s;
    }
    void play_end(const Span& s) {
        if (!s.giant) return;
        {
            std::lock_guard lk(mu_);
            plays_.erase(s.id);
        }
        giant_end();
    }
    /// Whether another giant compile was in flight at any time during the one the span began (before its play_end): one in flight
    /// as it began, or one begun since
    bool overlapped(const Span& s) const {
        std::lock_guard lk(mu_);
        return s.in_flight > 0 || begun_ - s.begun > (s.giant ? 1u : 0u);
    }
    /// A try alone asked for (play: a dispatch's build; else one of the precompile's giants): queued ahead of every one of the
    /// precompile's if play's, behind the ones of its kind asked before. The ticket goes when alone_go says so; alone_end after its
    /// try, alone_cancel if it never goes, alone_again to queue the same ticket for its next try (behind the ones asked meanwhile)
    size_t alone_ask(bool play) {
        std::lock_guard lk(mu_);
        const size_t ticket = ++tickets_;
        queue_locked(ticket, play);
        return ticket;
    }
    void alone_again(size_t ticket, bool play) {
        std::lock_guard lk(mu_);
        queue_locked(ticket, play);
    }
    /// Whether the ticket's try goes now, and if so it runs (until alone_end): first in the queue, no giant compile in flight, no
    /// other try running, and for one of the precompile's no compile that play waits for
    bool alone_go(size_t ticket) {
        std::lock_guard lk(mu_);
        if (!may_go(ticket)) return false;
        go_locked();
        return true;
    }
    void alone_cancel(size_t ticket) {
        std::lock_guard lk(mu_);
        for (auto it = queue_.begin(); it != queue_.end(); ++it)
            if (it->ticket == ticket) {
                queue_.erase(it);
                break;
            }
        cv_.notify_all();
    }
    /// Play's try alone (retry_alone): asked for, then waits until it goes, and runs with none beginning beside it until alone_end
    void alone_begin() {
        std::unique_lock lk(mu_);
        const size_t ticket = ++tickets_;
        queue_locked(ticket, true);
        cv_.wait(lk, [&] { return may_go(ticket); });
        go_locked();
    }
    void alone_end() {
        std::lock_guard lk(mu_);
        alone_running_ = false;
        cv_.notify_all();
    }
    /// The tries alone queued and not gone yet
    unsigned alone_waiting() const {
        std::lock_guard lk(mu_);
        return (unsigned)queue_.size();
    }
    bool alone_running() const {
        std::lock_guard lk(mu_);
        return alone_running_;
    }
    /// The tries alone that went, play's and the precompile's
    size_t alones() const {
        std::lock_guard lk(mu_);
        return alones_;
    }
    /// A program's tries alone (by its key and variant), the precompile's and play's together, against one total of tries
    /// (RX_VK_ALONE_TRIES): alone_left says how many it may still have; alone_spend counts one as it goes and gives its number;
    /// alone_used_up is true once a program, when asked after it has had them all (with tries 0, never: none were given)
    unsigned alone_left(uint64_t key, uint64_t variant, unsigned tries) const {
        std::lock_guard lk(mu_);
        const auto it = spent_.find({key, variant});
        const unsigned had = it == spent_.end() ? 0u : it->second.had;
        return had < tries ? tries - had : 0u;
    }
    unsigned alone_spend(uint64_t key, uint64_t variant) {
        std::lock_guard lk(mu_);
        return ++spent_[{key, variant}].had;
    }
    /// (MtlCrash) A try alone given back: its compile was not asked of Metal's compiler service, or failed while the service could not
    /// be reached (ServiceReach), so it says nothing of the program
    void alone_refund(uint64_t key, uint64_t variant) {
        std::lock_guard lk(mu_);
        if (const auto it = spent_.find({key, variant}); it != spent_.end() && it->second.had) it->second.had--;
    }
    bool alone_used_up(uint64_t key, uint64_t variant, unsigned tries) {
        std::lock_guard lk(mu_);
        Spent& s = spent_[{key, variant}];
        if (!tries || s.had < tries || s.told) return false;
        return s.told = true;
    }

private:
    struct Queued {
        size_t ticket;
        bool play;
    };
    struct Spent {
        unsigned had = 0;   // (tries alone it has had)
        bool told = false;  // (alone_used_up said so)
    };
    struct Flight {
        int64_t since = 0;   // (when it began, by clock_)
        bool heavy = false;
    };
    bool stale_locked(int64_t since, int64_t now) const { return stale_ns_ > 0 && now - since >= stale_ns_; }   // (under mu_)
    unsigned wanted_locked(int64_t now) const {   // (under mu_)
        unsigned n = 0;
        for (const auto& [program, since] : wants_) n += !stale_locked(since, now);
        return n;
    }
    void queue_locked(size_t ticket, bool play) {   // (under mu_)
        auto at = queue_.end();
        if (play) at = std::find_if(queue_.begin(), queue_.end(), [](const Queued& q) { return !q.play; });
        queue_.insert(at, Queued{ticket, play});
    }
    bool may_go(size_t ticket) const {   // (under mu_; every giant compile in flight and every want, whatever their age)
        return !giants_ && !alone_running_ && !queue_.empty() && queue_.front().ticket == ticket &&
               (queue_.front().play || wants_.empty());
    }
    void go_locked() {   // (under mu_, may_go)
        queue_.pop_front();
        alone_running_ = true, alones_++;
    }
    /// (play_begin, no lock held) Waits while the memory pressure is critical, saying so once as it begins and once as it ends;
    /// how long, in seconds
    double memory_wait() {
        Read read;
        Said said;
        unsigned poll = 250;
        {
            std::lock_guard lk(mu_);
            read = read_, said = said_, poll = poll_ms_;
        }
        if (!read) return 0;
        SystemMemory m = read();
        if (!memory_holds_play(m)) return 0;
        const auto t0 = std::chrono::steady_clock::now();
        if (said) said(true, m, 0);
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(poll));
            m = read();
        } while (memory_holds_play(m));
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (said) said(false, m, s);
        return s;
    }
    mutable std::mutex mu_;
    std::condition_variable cv_;
    const uint64_t words_;
    unsigned giants_ = 0;
    std::multimap<std::pair<uint64_t, uint64_t>, int64_t> wants_;   // (the compiles play waits for, by program: since when)
    std::map<uint64_t, Flight> plays_;   // (play's giant compiles in flight, by Span::id)
    uint64_t spans_ = 0;
    Clock clock_ = clock_ns;
    int64_t stale_ns_ = 0;   // (stale_s; 0: never stale)
    bool alone_running_ = false;
    uint64_t begun_ = 0;
    std::deque<Queued> queue_;
    size_t tickets_ = 0, alones_ = 0;
    std::map<std::pair<uint64_t, uint64_t>, Spent> spent_;   // (the programs that had a try alone)
    Read read_;          // (memory: none, no wait)
    Said said_;
    unsigned poll_ms_ = 250;
};

/// RX_VK_ALONE_TRIES: how many tries alone a program has in all (Board::alone_left), the precompile's for one of its giants that
/// failed and play's for a dispatch's build that failed beside another giant compile together, 2 unset; 0: none (play's is failed at
/// once, as before; the precompile's is left to its first dispatch)
inline unsigned alone_tries(const char* e) { return e && *e ? (unsigned)std::strtoul(e, nullptr, 10) : 2u; }

/// Play's compile tried again alone (Board): at most tries times, each once no giant compile is in flight and with none beginning
/// beside it. attempt(k) says whether try k (from 1) made it; said(k, made) after each try. True once one did
template <class Attempt, class Said> bool retry_alone(Board& board, unsigned tries, Attempt&& attempt, Said&& said) {
    for (unsigned k = 1; k <= tries; k++) {
        board.alone_begin();
        bool made = false;
        try {
            made = attempt(k);
        } catch (...) {
            board.alone_end();
            throw;
        }
        board.alone_end();
        said(k, made);
        if (made) return true;
    }
    return false;
}

/// What the memory gate behind the game said (Giants::memory): giant compiles paused (Paused) or going on again (Resumed, after
/// paused_s), or the limit beside the game changed (Limit); with the memory then, the giants in flight and deferred, the limit
/// now, the phase's (Giants::limit) and one giant's room
struct MemoryTurn {
    enum Kind { Paused, Resumed, Limit } kind = Paused;
    SystemMemory m;
    double paused_s = 0;
    unsigned running = 0, limit = 0, bound = 0;
    size_t waiting = 0;
    uint64_t room_mb = 0;
};

/// The giant compiles: at most limit of them in flight at once among the precompile's workers, before the game and behind it. On
/// the Mac's cold start 14 (reports/2026-11-14-mac-startup-14.md) 13 compute compiles of 122k-209k SPIR-V words were in flight
/// together, each for 205-274 s, while the other programs went at 0.1-0.3 a second, and Metal's compiler service aborted twice
/// (LLVM bad_alloc). A giant claimed while limit are in flight is deferred, never dropped: its worker takes the next item
/// instead, and the deferred ones are taken first, in the order they were deferred, by whichever worker asks once a giant has
/// ended. A worker with nothing else to take waits for that (Got::Wait) and leaves only when no giant is deferred (Got::None), so
/// every deferred one is built by a worker still there: the one that deferred it at the latest. The limit is the phase's
/// (phase): giants never hold every worker of it. Behind the game, memory too (memory): while the system's memory is short a
/// giant is deferred as at the limit, and the limit is what fits beside the game.
/// Heavy compiles (heavy_compile: run 31's three giants, which ended four compiler service instances in a row with three of them
/// in one instance; reports/2026-11-15-giant-compile-2.md) run alone: one starts only once no run of the precompile is in flight
/// (every run a worker takes counts until run_left), and nothing else starts while it runs. One claimed while others run waits in
/// its own queue; while the hold, play or memory keep it back the other runs go on, and once only the runs in flight do, no worker
/// takes anything new, so they drain and it starts. The workers wait (Got::Wait) meanwhile, and leave only when nothing is queued.
/// A compile in flight for the stale time (Board::stale_s, RX_VK_STALE_COMPILE_S; reports/2026-11-15-giant-starve.md) no longer
/// keeps it back, nor play's want of it the other giants: a run of the precompile's (timed from when next() gave it), play's giant
/// compile or a compile play waits for (Board). Never a heavy one: one heavy compile never begins beside another, play's
/// included, whatever its age (Board::play_keeps_heavy; the precompile's own run alone, alone_running_), nor while memory or the
/// hold keep it back; one that began beside stale compiles says so (alone_beside).
/// At the hand-off, a giant run in flight that the order put first because an earlier run found it slow for minutes (slow_first;
/// reports/2026-11-15-slow-first.md) is handed to play (hand_over): before the game it held one of the limit's places like any
/// giant, behind it it is counted as play's compile of the same program would be, which is how it ran in every run before (play's
/// dispatch began 44511d69 at the load into play): it keeps no place of the limit and is not counted by the memory gate (counted),
/// still counts on the board, so a try alone waits for it (solo, Board::may_go), and while young keeps a heavy one back
/// (fresh_run). Never a heavy one's run
class Giants {
public:
    Giants(unsigned cap, uint64_t words, unsigned workers) : cap_(cap), words_(words), limit_(limit_for(cap, workers)) {}
    /// The bound in a phase of this many workers: cap, but never every worker (workers - 1), and at least 1; 0 when cap is 0
    /// (no bound). The precompile's 16 workers on an M4 Max: 4; the 4 behind the game: 3
    static unsigned limit_for(unsigned cap, unsigned workers) {
        return cap ? std::max(1u, std::min(cap, workers ? workers - 1 : 0u)) : 0u;
    }
    /// The workers of the phase now: the precompile's until the hand-off, then the share behind the game (Behind::start). Giants
    /// already in flight over the new limit finish; no more starts until they are under it
    void phase(unsigned workers) {
        std::lock_guard lk(mu_);
        limit_ = limit_for(cap_, workers);
    }
    unsigned limit() const {
        std::lock_guard lk(mu_);
        return limit_;
    }
    /// The limit as the giants start now: behind the game with memory, the fewer of limit() and what fits beside the game as last
    /// read (memory_giant_limit)
    unsigned limit_now() const {
        std::lock_guard lk(mu_);
        return read_ && mem_limit_ ? std::min(limit_, mem_limit_) : limit_;
    }
    /// Behind the game (vk_draw.cpp, at the hand-off; compiler_service on macOS): a giant starts only while memory lets it
    /// (memory_lets_giant_start: the pressure normal and room_mb available; with none in flight, unless the pressure is critical:
    /// memory_lets_first_giant), the deferred ones and a try alone included, and no
    /// more are in flight at once than fit beside the game (memory_giant_limit); the ones in flight finish. read() gives the
    /// memory now, read at each start asked for; said(turn) once as giants are paused, once as they go on, and as the limit beside
    /// the game changes (under this gate's lock: it must not call in here). room_mb 0, or memory unread (known false): as before
    using Read = std::function<SystemMemory()>;
    using Said = std::function<void(const MemoryTurn&)>;
    void memory(uint64_t room_mb, Read read, Said said) {
        std::lock_guard lk(mu_);
        room_mb_ = room_mb, read_ = std::move(read), said_ = std::move(said);
    }
    /// Giants paused for memory now, and the pauses so far
    bool memory_paused() const {
        std::lock_guard lk(mu_);
        return paused_;
    }
    size_t memory_pauses() const {
        std::lock_guard lk(mu_);
        return pauses_;
    }
    /// Behind the game until it has shown its first frames: no giant starts, the deferred ones included; the ones in flight
    /// finish. A giant claimed meanwhile is deferred as at the bound. Metal's compiler service serves a compile on one of a fixed
    /// number of connections (16 on an M4 Max), and a request the game's thread makes itself (the driver's blit programs, at its
    /// first submit) waits for the compile running on the connection it was given: a giant's minutes (run 17)
    void hold() {
        std::lock_guard lk(mu_);
        held_ = true;
    }
    /// The hold over: the deferred giants go on first, as at the bound. True only for the call that ended it
    bool release() {
        std::lock_guard lk(mu_);
        const bool was = held_;
        held_ = false;
        return was;
    }
    bool held() const {
        std::lock_guard lk(mu_);
        return held_;
    }
    unsigned cap() const { return cap_; }
    uint64_t words() const { return words_; }
    bool giant(uint64_t w) const { return cap_ && w > words_; }
    /// The board play's compiles share (Board): while it holds (play wants a compile, or a try alone is queued or runs), no giant
    /// starts here, deferred ones included; each giant run here is counted in flight on it until end(); and this precompile's
    /// failed giants are tried again alone in its one place for that (solo), behind play's. With none shared, a board of its own
    /// holds those tries alone
    void share(Board* board) {
        std::lock_guard lk(mu_);
        board_ = board;
    }
    enum class Got { Run, Wait, None };
    /// The next run for a worker. claim(&n): the first item of the next run in the order and n, or total when none is left
    /// (claim_below); words_of(at): the SPIR-V words of the run at at; heavy_of(at): whether it is a heavy compile's;
    /// deferred(at, count): once for each run deferred, count being how many have been so far. Run: the run in *at and *n, *held
    /// when it is a giant's (one of the limit's places, until end()), *alone when it is a heavy one run alone (until run_left);
    /// every Run counts in flight until run_left(*at), from now. Wait: nothing to take now (a heavy one waits for the runs in
    /// flight or runs, or a giant is deferred with no place free: ask again shortly); None: nothing left
    template <class Claim, class WordsOf, class HeavyOf, class Deferred>
    Got next(Claim&& claim, size_t total, WordsOf&& words_of, HeavyOf&& heavy_of, Deferred&& deferred, size_t* at, size_t* n,
             bool* held, bool* alone) {
        *held = *alone = false;
        {
            std::lock_guard lk(mu_);
            if (alone_running_) return Got::Wait;
            if (!heavy_.empty() && heavy_ready()) {
                if (fresh_run(false)) return Got::Wait;   // (the runs in flight drain, or go stale: nothing new is taken)
                *at = heavy_.front().first, *n = heavy_.front().second;
                heavy_.pop_front();
                begin_alone_locked(*at);
                *held = *alone = true;
                return Got::Run;
            }
            if (!ready_.empty()) {   // (an ordinary run claimed while a heavy one ran alone: taken first now)
                *at = ready_.front().first, *n = ready_.front().second;
                ready_.pop_front();
                run_begin(*at, false);
                return Got::Run;
            }
            if (!deferred_.empty() && !held_back() && may_start()) {
                *at = deferred_.front().first, *n = deferred_.front().second;
                deferred_.pop_front();
                begin_locked();
                run_begin(*at, true);
                *held = true;
                return Got::Run;
            }
        }
        for (;;) {
            size_t take = 1;
            const size_t i = claim(&take);
            if (i >= total) {
                std::lock_guard lk(mu_);
                return deferred_.empty() && heavy_.empty() && ready_.empty() ? Got::None : Got::Wait;
            }
            if (heavy_of(i)) {
                size_t count = 0;
                bool drain = false;
                {
                    std::lock_guard lk(mu_);
                    // (checked again under the lock: a heavy one may have begun alone since the check above)
                    if (!alone_running_ && heavy_.empty() && heavy_may_start()) {
                        begin_alone_locked(i);
                        *at = i, *n = take, *held = *alone = true;
                        return Got::Run;
                    }
                    heavy_.emplace_back(i, take);
                    count = ++ever_;
                    drain = heavy_ready();
                }
                deferred(i, count);
                if (drain) return Got::Wait;   // (nothing new is taken while it waits: the runs in flight drain)
                continue;   // (it waits for the hold, play or memory: the other runs go on meanwhile)
            }
            if (!giant(words_of(i))) {
                std::lock_guard lk(mu_);
                if (alone_running_) {   // (one began alone since the check above: this run kept, taken once it ends)
                    ready_.emplace_back(i, take);
                    return Got::Wait;
                }
                run_begin(i, false);
                *at = i, *n = take;
                return Got::Run;
            }
            size_t count = 0;
            {
                std::lock_guard lk(mu_);
                if (!alone_running_ && !held_back() && may_start()) {
                    begin_locked();
                    run_begin(i, true);
                    *at = i, *n = take, *held = true;
                    return Got::Run;
                }
                deferred_.emplace_back(i, take);
                count = ++ever_;
            }
            deferred(i, count);
        }
    }
    /// next() with no heavy compile (the gate as before it)
    template <class Claim, class WordsOf, class Deferred>
    Got next(Claim&& claim, size_t total, WordsOf&& words_of, Deferred&& deferred, size_t* at, size_t* n, bool* held) {
        bool alone = false;
        return next(claim, total, words_of, [](size_t) { return false; }, deferred, at, n, held, &alone);
    }
    /// The run next() gave at at is done (or left): no longer in flight; a heavy one's (alone) lets the others go. A giant's place is
    /// given back by end() after this (vk_draw.cpp behind_worker): a run handed to play leaves the gate's count (counted) only as its
    /// place does, never before it
    void run_left(size_t at, bool alone) {
        std::lock_guard lk(mu_);
        if (const auto it = runs_.find(at); it != runs_.end()) {
            if (it->second.handed) handed_--;
            runs_.erase(it);
        }
        if (alone) alone_running_ = false;
    }
    /// At the hand-off (vk_draw.cpp precompile_run): each giant run in flight among the order's first places (first: what slow_first
    /// put there) is play's from now on (the class comment). How many were handed; handed(): those still in flight
    size_t hand_over(size_t first) {
        std::lock_guard lk(mu_);
        size_t n = 0;
        for (auto& [at, r] : runs_)
            if (at < first && r.giant && !r.alone && !r.handed) r.handed = true, handed_++, n++;
        return n;
    }
    unsigned handed() const {
        std::lock_guard lk(mu_);
        return handed_;
    }
    /// A heavy compile runs alone now; one waits for the runs in flight to drain; runs in flight; heavy compiles run alone so far
    bool alone_running() const {
        std::lock_guard lk(mu_);
        return alone_running_;
    }
    bool alone_waiting() const {
        std::lock_guard lk(mu_);
        return !heavy_.empty();
    }
    unsigned in_flight() const {
        std::lock_guard lk(mu_);
        return (unsigned)runs_.size();
    }
    size_t alone_runs() const {
        std::lock_guard lk(mu_);
        return alone_runs_;
    }
    /// What the last heavy compile to begin began beside, each in flight for the stale time or longer and none heavy: the
    /// precompile's other runs, play's compiles it waits for, and play's giant compiles (all 0: it began alone)
    struct Beside {
        size_t runs = 0;
        unsigned wanted = 0, giants = 0;
    };
    Beside alone_beside() const {
        std::lock_guard lk(mu_);
        return beside_;
    }
    /// A giant's run done (or left): its place free
    void end() {
        std::lock_guard lk(mu_);
        if (!running_) return;
        running_--;
        if (board_) board_->giant_end();
    }
    unsigned running() const {
        std::lock_guard lk(mu_);
        return running_;
    }
    /// The most giants that were in flight at once
    unsigned peak() const {
        std::lock_guard lk(mu_);
        return peak_;
    }
    /// Deferred and not taken yet; deferred in all
    size_t waiting() const {
        std::lock_guard lk(mu_);
        return deferred_.size();
    }
    size_t deferred_in_all() const {
        std::lock_guard lk(mu_);
        return ever_;
    }
    /// A giant whose compile failed, as when Metal's compiler service ended under it (runs 12 to 18: an LLVM allocation failure
    /// in a service instance holding up to 8 compiles, XPC_ERROR_CONNECTION_INTERRUPTED after Metal's retries): tried again
    /// alone, in the board's one place for tries alone (Board::alone_ask), behind play's. solo_ask(at) gives the place of the run at
    /// at back (one handed to play no longer counts as handed: hand_over) and queues it; solo(ticket) says when it may go: the hold
    /// over, no giant compile in flight (this precompile's, play's or one handed to play), no
    /// other try alone running, no compile that play waits for, and the tries asked before it gone. No giant starts while one is
    /// queued or runs alone. solo_end() after each try; solo_again(ticket) queues it for its next (RX_VK_ALONE_TRIES), behind those
    /// asked meanwhile; solo_cancel() if its worker is stopped before it went
    size_t solo_ask(size_t at) {
        std::lock_guard lk(mu_);
        if (const auto it = runs_.find(at); it != runs_.end()) {
            if (it->second.handed) it->second.handed = false, handed_--;
            it->second.giant = false;   // (no place of the limit any more: hand_over passes it)
        }
        if (running_) {
            running_--;
            if (board_) board_->giant_end();
        }
        return slot().alone_ask(false);
    }
    void solo_again(size_t ticket) {
        std::lock_guard lk(mu_);
        slot().alone_again(ticket, false);
    }
    bool solo(size_t ticket) {
        std::lock_guard lk(mu_);
        if (held_ || running_ || !memory_lets(false) || !slot().alone_go(ticket)) return false;
        running_ = 1, solos_++;
        peak_ = std::max(peak_, running_);
        return true;
    }
    void solo_end() {
        std::lock_guard lk(mu_);
        if (running_) running_--;
        slot().alone_end();
    }
    void solo_cancel(size_t ticket) {
        std::lock_guard lk(mu_);
        slot().alone_cancel(ticket);
    }
    /// The tries alone of this precompile's failed giants
    size_t solos() const {
        std::lock_guard lk(mu_);
        return solos_;
    }

private:
    /// (under mu_) A giant may start: no hold, a place free and memory letting it (memory_lets); a try alone queued or running
    /// holds it back too (held_back). The places are the giants in flight but those handed to play (counted)
    bool may_start() { return !held_ && counted() < limit_ && memory_lets(true); }
    /// (under mu_) The giants in flight that the limit and the memory gate count: all of them but those handed to play (hand_over;
    /// none before the hand-off). A handed run gives its place back as it leaves (run_left before end), never counted below the
    /// giants in flight that hold one
    unsigned counted() const { return running_ > handed_ ? running_ - handed_ : 0u; }
    /// (under mu_) A heavy compile may start alone: no run of the precompile in flight but stale ones (fresh_run), and ready
    /// (heavy_ready)
    bool heavy_may_start() { return !fresh_run(false) && heavy_ready(); }
    /// (under mu_) Whether a heavy compile would start but for the runs in flight: no hold, no heavy compile of play's in flight
    /// and no giant one begun less than the stale time ago (Board::play_keeps_heavy), no giant run of the precompile's given less
    /// than the stale time ago, play waiting for no compile asked for less than the stale time ago and no try alone queued or
    /// running (held_back), and memory letting a first giant start. Only then do the runs in flight drain for it; until then the
    /// others go on
    bool heavy_ready() {
        return !held_ && !held_back() && !(board_ && board_->play_keeps_heavy()) && !fresh_run(true) && memory_lets(false);
    }
    void begin_alone_locked(size_t at) {
        const bool shared = board_ != nullptr;
        beside_ = Beside{runs_.size(), shared ? board_->play_wants() : 0u, shared ? board_->play_giants() : 0u};
        begin_locked();
        run_begin(at, true, true);
        alone_runs_++;
        alone_running_ = true;
    }
    /// (under mu_) A run in flight from now, until run_left(at); whether a giant's, and a heavy one's run alone
    void run_begin(size_t at, bool giant, bool alone = false) { runs_[at] = Run{slot().now(), giant, alone}; }
    /// (under mu_) Whether a run of the precompile's in flight (a giant's, with giants) was given less than the stale time ago
    bool fresh_run(bool giants) {
        if (runs_.empty()) return false;
        const Board& b = slot();
        const int64_t now = b.now();
        for (const auto& [at, r] : runs_)
            if ((!giants || r.giant) && !b.stale(r.since, now)) return true;
        return false;
    }
    /// (under mu_) Behind the game with memory (memory): whether it lets a giant start (the first one whatever is available, unless
    /// the pressure is critical: memory_lets_first_giant), its pause and its resume said once each; with limit, also no more in
    /// flight than fit beside the game, a change of that said. The giants it counts: counted, as play's own are not
    bool memory_lets(bool limit) {
        if (!read_ || !room_mb_) return true;
        const SystemMemory m = read_();
        if (!m.known) return true;
        if (!memory_lets_giant_start(m, room_mb_) && !memory_lets_first_giant(m, counted())) {
            if (!paused_) {
                paused_ = true, pauses_++, paused_at_ = std::chrono::steady_clock::now();
                turn(MemoryTurn::Paused, m, 0);
            }
            return false;
        }
        if (paused_) {
            paused_ = false;
            turn(MemoryTurn::Resumed, m, std::chrono::duration<double>(std::chrono::steady_clock::now() - paused_at_).count());
        }
        if (!limit) return true;
        const unsigned fit = memory_giant_limit(m, room_mb_, limit_);
        if (fit != mem_limit_) {
            mem_limit_ = fit;
            turn(MemoryTurn::Limit, m, 0);
        }
        return counted() < fit;
    }
    void turn(MemoryTurn::Kind kind, const SystemMemory& m, double paused_s) {   // (under mu_)
        if (!said_) return;
        MemoryTurn t;
        t.kind = kind, t.m = m, t.paused_s = paused_s, t.running = running_, t.waiting = deferred_.size(), t.room_mb = room_mb_;
        t.limit = mem_limit_ ? std::min(limit_, mem_limit_) : limit_, t.bound = limit_;
        said_(t);
    }
    /// (under mu_; the board never calls in here) Play wants a compile, or a try alone is queued or runs: on the board shared, or
    /// on this precompile's own
    bool held_back() const { return board_ ? board_->holds() : own_.holds(); }
    void begin_locked() {
        running_++, peak_ = std::max(peak_, running_);
        if (board_) board_->giant_begin();
    }
    /// (under mu_) Where this precompile's tries alone queue: the board shared, else its own (which counts no giant: solo asks
    /// running_ for those)
    Board& slot() { return board_ ? *board_ : own_; }
    mutable std::mutex mu_;
    const unsigned cap_;
    const uint64_t words_;
    unsigned limit_, running_ = 0, peak_ = 0;
    bool held_ = false;
    std::deque<std::pair<size_t, size_t>> deferred_;
    std::deque<std::pair<size_t, size_t>> heavy_;   // (heavy runs waiting to run alone, in the order claimed)
    size_t ever_ = 0, solos_ = 0, alone_runs_ = 0;
    struct Run {
        int64_t since = 0;    // (when next() gave it, by the board's clock)
        bool giant = false;   // (it holds one of the limit's places: given back by end(), or by solo_ask for its try alone)
        bool alone = false;   // (a heavy one's, run alone)
        bool handed = false;  // (handed to play at the hand-off: hand_over)
    };
    std::map<size_t, Run> runs_;   // (runs next() gave, not yet left (run_left), by their first item)
    unsigned handed_ = 0;          // (runs in runs_ handed to play, each still holding its place in running_ until end())
    Beside beside_;                // (alone_beside)
    bool alone_running_ = false;   // (a heavy run alone in flight)
    std::deque<std::pair<size_t, size_t>> ready_;   // (ordinary runs claimed as a heavy one began alone: next() hands them out first after it)
    Board own_;
    Board* board_ = nullptr;
    // (memory behind the game: memory())
    uint64_t room_mb_ = 0;
    Read read_;
    Said said_;
    bool paused_ = false;
    size_t pauses_ = 0;
    unsigned mem_limit_ = 0;   // (what fits beside the game, as last read; 0 not yet)
    std::chrono::steady_clock::time_point paused_at_{};
};

/// How vk_draw.cpp create_watched treats a compile that fails (VK_ERROR_INITIALIZATION_FAILED, which a compiler service that ended
/// under it gives too): Now, once more at once with a new pipeline cache (compile_again); Later, not now, only said
/// (compile_failed_later): a giant's in the precompile, tried again alone (Giants::solo); Fresh, a try alone (the precompile's or
/// play's), with a new pipeline cache from the start (its first one left the failed library in the cache it was compiled with)
enum class Retry { Now, Later, Fresh };

/// RX_VK_GIANT_HOLD_PRESENTS: behind the game, no giant compile starts until the game has shown this many frames since the
/// hand-off (Giants::hold); 1 unset, 0: no hold
inline unsigned giant_hold_presents(const char* e) { return e && *e ? (unsigned)std::strtoul(e, nullptr, 10) : 1u; }
/// RX_VK_GIANT_HOLD_S: the hold lasts this long at most, so that a start that shows no frame still builds every giant; 120 unset
inline double giant_hold_s(const char* e) { return e && *e ? std::max(0.0, std::strtod(e, nullptr)) : 120.0; }
/// Whether the hold is over: 0 not yet, 1 the frames shown since the hand-off, 2 its time up
inline int hold_over(int64_t presents_since, unsigned want, double held_s, double max_s) {
    if (presents_since >= (int64_t)want) return 1;
    return held_s >= max_s ? 2 : 0;
}

/// The QoS class a precompile worker builds a run at. Keep: the thread's own, QOS_CLASS_DEFAULT (pthread_create's, the game's
/// threads' too). Utility or Background: below the game's threads, whose requests Metal's compiler then serves first and whose
/// compiles get the service's CPU first (Metal takes a request's QoS from the thread that makes it; WWDC25 205, 254)
enum class Qos { Keep, Utility, Background };
/// RX_VK_COMPILE_QOS: utility (unset), background, or anything else (default, 0) for the thread's own
inline Qos compile_qos(const char* e) {
    if (!e || !*e || !std::strcmp(e, "utility")) return Qos::Utility;
    return !std::strcmp(e, "background") ? Qos::Background : Qos::Keep;
}
/// Which: behind the game every run; before it a giant's run alone (lowered: compile_qos), so that a giant still in flight at
/// the hand-off already asks below the game. The title waits for the rest, which keep the thread's own; and vk_draw.cpp passes a
/// run the order put first (slow_first) as no giant's: play's dispatch, which began it in every run before, asks at its own class,
/// and a compile asks at the class of its request for all its minutes (utility could leave it to the efficiency cores while the
/// precompile's default class fills the others)
inline Qos qos_for(Qos lowered, bool behind, bool giant) { return behind || giant ? lowered : Qos::Keep; }
/// A worker thread's QoS class, changed only when the next run needs another: apply(q) sets it on the calling thread
class ThreadQos {
public:
    template <class Apply> void want(Qos q, Apply&& apply) {
        if (q == now_) return;
        apply(q);
        now_ = q;
    }
    Qos now() const { return now_; }

private:
    Qos now_ = Qos::Keep;
};

/// The precompile's wait on the calling thread, while its workers build: tick() then sleep() (100 ms) each round; it ends when
/// every item is done, when stopped(), when the workers ran out of items, or when due() says the rest go on behind the game:
/// hand_off() is called then, once, and true returned. now_s(): a clock in seconds. youngest_s(): Slots::youngest_s, or a
/// negative number (the classic rule never asks it). stall_s: the seconds, or a callable asked each round for them (vk_draw.cpp:
/// 0 while a --prepare-shaders run's compile is under way with the CPU at work)
template <class StallS, class Tick, class Stopped, class Sleep, class Now, class Youngest, class HandOff>
bool wait(const std::atomic<size_t>& done, const std::atomic<size_t>& next, size_t total, size_t threads, StallS&& stall_of, double slow_s,
          Rule rule, Tick&& tick, Stopped&& stopped, Sleep&& sleep, Now&& now_s, Youngest&& youngest_s, HandOff&& hand_off) {
    const auto stall_now = [&]() -> int {
        if constexpr (std::is_invocable_v<StallS&>) return stall_of();
        else return stall_of;
    };
    size_t last_done = 0;
    double last_change = now_s();
    while (done.load() < total && !stopped()) {
        tick();
        sleep();
        if (next.load() >= total + threads) break;
        const double now = now_s();
        if (done.load() != last_done) last_done = done.load(), last_change = now;
        else if (due(rule, stall_now(), slow_s, next.load(), total, now - last_change, rule == Rule::Classic ? -1.0 : youngest_s())) {
            hand_off(now - last_change);
            return true;
        }
    }
    return false;
}

/// Which of the first `singles` items of the classic list (the compute programs and the mesh fallback programs, one compile each) go
/// first in the order: those slow_s(item) says an earlier run found slow for first_s or more (slow_first_s) and ok(item) lets go
/// first (vk_draw.cpp: not a heavy one, which runs alone), the longest first, at most most of them (vk_draw.cpp: the giant limit
/// less one, so that they never hold every place of it). A program variant's noted graphics pipelines are never among them: they
/// are one run, built by one worker with its cache (worker_caches::runs)
template <class SlowS, class Ok>
std::vector<uint32_t> slow_first(size_t singles, SlowS&& slow_s, double first_s, size_t most, Ok&& ok) {
    std::vector<uint32_t> first;
    if (!(first_s > 0) || !most) return first;
    for (size_t i = 0; i < singles; i++)
        if (slow_s(i) >= first_s && ok(i)) first.push_back((uint32_t)i);
    std::stable_sort(first.begin(), first.end(), [&](uint32_t a, uint32_t b) { return slow_s(a) > slow_s(b); });
    if (first.size() > most) first.resize(most);
    return first;
}

/// The order the work is handed out in, as indices of the classic list [computes | fallbacks | notes]: first the items slow_first
/// gave (first, as they are), then the notes as they are (a program variant's notes stay together), then the fallback programs
/// and then the compute programs by their SPIR-V words, the fewest first, and last whatever else slow_s(item) says an earlier run
/// found slow (by those seconds, the least first)
template <class SlowS, class Words>
std::vector<uint32_t> order(size_t computes, size_t fallbacks, size_t notes, SlowS&& slow_s, Words&& words,
                            const std::vector<uint32_t>& first) {
    const size_t total = computes + fallbacks + notes;
    std::vector<char> is_first(total, 0);
    for (uint32_t i : first) is_first[i] = 1;
    std::vector<uint32_t> head(first), noted, mid, tail, slow;
    for (size_t i = 0; i < total; i++) {
        if (is_first[i]) continue;
        if (slow_s(i) > 0) slow.push_back((uint32_t)i);
        else if (i >= computes + fallbacks) noted.push_back((uint32_t)i);
        else if (i >= computes) mid.push_back((uint32_t)i);
        else tail.push_back((uint32_t)i);
    }
    const auto by_words = [&](uint32_t a, uint32_t b) { return words(a) < words(b); };
    std::stable_sort(mid.begin(), mid.end(), by_words);
    std::stable_sort(tail.begin(), tail.end(), by_words);
    std::stable_sort(slow.begin(), slow.end(), [&](uint32_t a, uint32_t b) { return slow_s(a) < slow_s(b); });
    head.insert(head.end(), noted.begin(), noted.end());
    head.insert(head.end(), mid.begin(), mid.end());
    head.insert(head.end(), tail.begin(), tail.end());
    head.insert(head.end(), slow.begin(), slow.end());
    return head;
}

/// What a compile is of, for its lines: the program's key and variant, its kind, the stage compiled and its SPIR-V words
struct Tag {
    uint64_t key = 0, variant = 0;
    const char* kind = "pipeline";   // (compute, graphics, mesh fallback, mesh fallback graphics)
    const char* stage = "?";
    uint64_t words = 0;
};

/// The compiles under way, for a watcher that names those that run long while they still run (a compile that never ends before
/// the quit is named too), at slow_s and each doubling of it
class Watch {
public:
    uint64_t begin(const Tag& tag, int64_t now_ns) {
        std::lock_guard lk(mu_);
        const uint64_t id = ++last_;
        running_[id] = Entry{tag, now_ns, 0};
        return id;
    }
    /// The compile done: how long it ran, in ns, and its tag
    int64_t end(uint64_t id, int64_t now_ns, Tag* tag = nullptr) {
        std::lock_guard lk(mu_);
        const auto it = running_.find(id);
        if (it == running_.end()) return 0;
        const int64_t ns = now_ns - it->second.began;
        if (tag) *tag = it->second.tag;
        running_.erase(it);
        return ns;
    }
    /// fn(tag, seconds so far) for each compile that has crossed slow_s, then 2, 4, 8... times it since it was last named
    template <class Fn> size_t due(int64_t now_ns, double slow_s, Fn&& fn) {
        if (slow_s <= 0) return 0;
        std::vector<std::pair<Tag, double>> out;
        {
            std::lock_guard lk(mu_);
            for (auto& [id, e] : running_) {
                const double s = (double)(now_ns - e.began) / 1e9;
                const double at = slow_s * (double)(1ull << std::min(e.told, 40u));
                if (s < at) continue;
                while (s >= slow_s * (double)(1ull << std::min(e.told, 40u))) e.told++;
                out.emplace_back(e.tag, s);
            }
        }
        for (const auto& [tag, s] : out) fn(tag, s);
        return out.size();
    }
    size_t running() const {
        std::lock_guard lk(mu_);
        return running_.size();
    }

private:
    struct Entry {
        Tag tag;
        int64_t began = 0;
        unsigned told = 0;
    };
    mutable std::mutex mu_;
    uint64_t last_ = 0;
    std::map<uint64_t, Entry> running_;
};

/// The slow list (longshot_pipelines.bin.slow): a line a slow compile, "<key> <variant> <seconds> <words> <kind>", the key and
/// variant in hex. Appended to; read whole at the precompile's start, the longest time per program variant kept
inline std::string slow_line(const Tag& t, double seconds, bool finished) {
    char line[160];
    std::snprintf(line, sizeof line, "%016llx %016llx %.1f %llu %s%s\n", (unsigned long long)t.key, (unsigned long long)t.variant,
                  seconds, (unsigned long long)t.words, t.kind, finished ? "" : " (running)");
    return line;
}
inline std::map<std::pair<uint64_t, uint64_t>, double> slow_parse(const std::string& text) {
    std::map<std::pair<uint64_t, uint64_t>, double> out;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        unsigned long long key = 0, variant = 0;
        double s = 0;
        if (std::sscanf(line.c_str(), "%16llx %16llx %lf", &key, &variant, &s) != 3 || !(s > 0)) continue;
        double& kept = out[{key, variant}];
        kept = std::max(kept, s);
    }
    return out;
}

/// (MtlCrash, reports/2026-11-15-mtlcompiler-crash.md §6-7) Whether Metal's compiler service can be reached, as the compiles' own
/// results tell it: MoltenVK reports nothing else. Run N3 (2026-11-15 12:26-12:28) never reached it: 17,946 "Unable to reach
/// MTLCompilerService … Connection init failed at lookup" lines, every compile failing within milliseconds, every try alone spent in
/// a second and 7,932 compute pipelines given up before the game started. Here:
/// - a compile that fails in less than fast_ns is a fast failure; `burst` of them in a row, with nothing made and no slower failure
///   between, say the service cannot be reached (note: Change::Lost);
/// - while it cannot, no compile goes to it (ask: Ask::Wait): the precompile's workers and the tries alone wait (the game starts once
///   nothing has finished for the stall time all the same, and they go on behind it), the preparation's compiles and play's builds
///   are left out for now and asked for again later, and no failure is counted against a program (its tries alone stay);
/// - one compile at a time asks again (Ask::Probe): the first first_ns after the loss, then after twice as long each time, cap_ns
///   at most; a probe whose result never comes is given up after cap_ns;
/// - a compile made, or one that failed after fast_ns or more (the service answered: a compile that failed in it), says it is back
///   (Change::Back), and everything goes on as before. A fast failure noted while lost backs off only when it is the probe's.
/// A run of conversion failures (MoltenVK's SPIR-V to MSL, as fast) can look the same: then the next compile, the probe, is made
/// and the pause has cost first_ns. RX_VK_SERVICE_FAST_MS (250) and RX_VK_SERVICE_BURST (8; 0: never judged unreachable).
/// Thread-safe; times from the caller (clock_ns in vk_draw.cpp, a test's own)
class ServiceReach {
public:
    enum class Change { None, Lost, Back };
    enum class Ask { Go, Probe, Wait };
    ServiceReach(int64_t fast_ns, unsigned burst, int64_t first_ns, int64_t cap_ns)
        : fast_ns_(fast_ns), burst_(burst), first_ns_(first_ns), cap_ns_(std::max(cap_ns, first_ns)), backoff_ns_(first_ns) {}

    /// Whether a compile may go to the service now: Go while it can be reached; while not, Probe for the one compile that asks
    /// again once its time has come (its result must be noted with probe true), Wait for every other
    Ask ask(int64_t now_ns) {
        std::lock_guard lk(mu_);
        if (!lost_) return Ask::Go;
        if (probe_out_ && now_ns - probe_at_ < cap_ns_) return skipped_++, Ask::Wait;
        if (now_ns < next_ns_) return skipped_++, Ask::Wait;
        probe_out_ = true, probe_at_ = now_ns;
        return Ask::Probe;
    }
    /// A compile's result: made, or failed after took_ns; probe: it was the one ask() let go while lost
    Change note(bool made, int64_t took_ns, int64_t now_ns, bool probe) {
        std::lock_guard lk(mu_);
        if (probe) probe_out_ = false;
        if (made || took_ns >= fast_ns_) {
            fast_run_ = 0;
            if (!lost_) return Change::None;
            lost_ = false, backoff_ns_ = first_ns_;
            return Change::Back;
        }
        if (lost_) {
            if (probe) backoff_ns_ = std::min(backoff_ns_ * 2, cap_ns_), next_ns_ = now_ns + backoff_ns_;
            return Change::None;
        }
        if (!burst_ || ++fast_run_ < burst_) return Change::None;
        lost_ = true, fast_run_ = 0, losses_++, backoff_ns_ = first_ns_, next_ns_ = now_ns + first_ns_;
        return Change::Lost;
    }
    bool lost() const {
        std::lock_guard lk(mu_);
        return lost_;
    }
    /// How long until a probe may go (0: the service can be reached, or a probe may go now)
    int64_t wait_ns(int64_t now_ns) const {
        std::lock_guard lk(mu_);
        return lost_ && now_ns < next_ns_ ? next_ns_ - now_ns : 0;
    }
    uint64_t skipped() const {
        std::lock_guard lk(mu_);
        return skipped_;
    }
    uint64_t losses() const {
        std::lock_guard lk(mu_);
        return losses_;
    }

private:
    mutable std::mutex mu_;
    const int64_t fast_ns_;
    const unsigned burst_;
    const int64_t first_ns_, cap_ns_;
    bool lost_ = false, probe_out_ = false;
    unsigned fast_run_ = 0;
    int64_t backoff_ns_, next_ns_ = 0, probe_at_ = 0;
    uint64_t skipped_ = 0, losses_ = 0;
};
/// RX_VK_SERVICE_FAST_MS: a failed compile faster than this many milliseconds counts toward the compiler service being out of reach
/// (ServiceReach); 250 unset
/// (anything but a whole number from 0 to the most whose nanoseconds fit an int64_t is the default)
inline int64_t service_fast_ns(const char* e) {
    constexpr int64_t standard = 250ll * 1000000ll;
    if (!e || !*e) return standard;
    char* end = nullptr;
    errno = 0;
    const long long ms = std::strtoll(e, &end, 10);
    if (end == e || *end || errno == ERANGE || ms < 0 || ms > INT64_MAX / 1000000ll) return standard;
    return (int64_t)ms * 1000000ll;
}
/// RX_VK_SERVICE_BURST: how many such failures in a row, nothing made between, say it cannot be reached; 8 unset, 0: never
inline unsigned service_burst(const char* e) { return e && *e ? (unsigned)std::strtoul(e, nullptr, 10) : 8u; }

} // namespace precompile_handoff
