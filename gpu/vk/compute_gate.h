// (longshot) How many of the GPU driver's compute compiles run at once (vk_draw.cpp cached_compute and prepare_run's
// warm_compute: the shader preparation, the precompile, the mesh fallback's compute pipelines and play's own builds).
//
// One on every worker (half the CPUs in the preparation's first part, every CPU in the precompile) is right where a
// compile holds a few hundred MB (prepare_workers.h: 400-520 MB a worker on AMD's Windows driver). Mesa's Intel driver
// holds gigabytes for each of the game's large compute programs held to 32 lanes, and an integrated GPU has no memory of
// its own to hold anything else in: on an Iris Xe PC with 32 GB the process passes 24 GB of private memory and 7 GB of
// swap and Linux kills it. (Intel's Windows compiler is the same in play: four at once can freeze the PC.)
//
// With only the programs that see their lanes held to 32 (compute_pin.h), ordinary compiles there were measured one at
// a time: 16a842f009aff538 (730 KB of SPIR-V) added 0.8-1 GB over 23-25 s; one at the lanes the driver chose added
// 300 MB at most. So each compile is weighed (kPinnedMB, kFreeMB) and a compile starts beside the ones running only
// while the weights of all of them fit in what was available past kReserveMB when the first one started, and the system
// still has its weight available past kReserveMB now (for whatever else took the memory meanwhile). One always starts
// when none runs; never more than kMost. A worker whose compile has to wait, waits: its program is compiled when its
// turn comes, never left out. The pinned programs of 2,000 phis or more (SPIR-V's OpPhi: Stage::phis) are the ones that
// took minutes and gigabytes: 7a548525c239b91b (2,534 phis) 7.6 GB and 531 s, abccf81b45c5eb50 (2,190, in the shipped
// list) past 5.6 GB and not done after 15 minutes; others there took 24-34 s and 1-2.2 GB, and nothing below 2,000 took more
// than 2.2 GB. So a pinned compile of kHeavyPhis or more weighs kHeavyMB: beside it only what still fits. The preparation's
// watchdog lets a compile with a CPU at work run long (vk_main.cpp).
// The mesh fallback's compute stages (the GPU has no mesh shaders) are large, and their phis do not show what they cost: with
// their records written unrolled (emit_spirv_mesh.cpp MeshFallbackEpilogue, before its loop) 6fcc901fbc8b73c7 (58 phis) took
// 3.8 GB and 207 s, and three at once took a test run on that PC from 7 GB to 14.7 GB, with 1.5 GB left to the desktop, when
// each weighed kPinnedMB. Written by a loop, the largest measured (6fcc901fbc8b73c7, 1cd6ed71bb3f651e, 0c2412f39d385c07)
// peak at 1.55 GB; most take under 200 MB. So a pinned one weighs kMeshMB, twice that, as kPinnedMB is.
//
// What a finished compile held does not go back to the system by itself: the compile runs on whichever worker's turn it
// is, glibc gives each thread its own heap, and the little the compile leaves behind (the pipeline) sits on top of the
// memory it freed, which pins it. With 20 workers taking turns the process stood at 12.6 GB with one compile running,
// where it had started the precompile at 5.5 GB. So a compile that held its turn for kTrimAfterMs or longer hands the
// freed memory back when it leaves (trims(), glibc's malloc_trim; nothing on other C libraries).
//
// On by default on Mesa's Intel driver, where it was measured, and on RADV with an integrated GPU, whose memory is the
// system's, on a PC with under kRadvSmallRamMB of RAM (radv_by_memory): a Radeon 760M PC with 12 GB and 2 GB of swap is
// killed for memory at a game's first start, while it makes the mesh fallback's compute pipelines on every CPU
// (precompile_at_create). The Steam Deck (16 GB, about 14.5 GB of it the system's) and the 16 GB APUs work without the
// gate and keep that rule: the gate is untested there. RADV weighs a compile by its phis, at twice what
// fallback_size_policy.h measured, as the Intel weights are twice theirs: about 2.9 GB for the two stages of 80,000 phis on
// GFX9 and later, under 700 MB for those up to 29,400 phis (both on discrete cards); the rest, far smaller, at twice what
// Mesa's Intel compiler took for most of them, under 200 MB (weight_radv: kRadvBigMB, kRadvMidMB, kRadvMB). None of the three
// was measured on an APU (RDNA 2 or 3). And on AMD's proprietary driver, on any PC: on a 16 GB PC the start's pass over the
// mesh fallback (precompile_at_create, a worker on every CPU) and the preparation ran 12 to 24 of its compiles at once, each
// 1.6 GB or so, and the PC froze paging (#3621, #3692, #3657, #3396); weight_amd (kAmdHeavyMB, kAmdMB). Where the memory is there, as many run as before (up to kMost); where it is short,
// the large ones run alone and the others wait for it. What is available is the system's (MemAvailable on Linux; on Windows the least of the free memory and the commit left,
// windows_available_mb), or less
// where the process's cgroup sets a limit (memory.max: a systemd slice with MemoryMax, a container), whose OOM killer ends
// the game whatever the system has (cgroup_room_mb). RX_VK_COMPUTE_AT_ONCE=<n>: at most n at once on any GPU, whatever the
// memory; 0: no limit, as before. gpu/vk/tests/compute/compute_gate.cpp.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <mutex>

namespace compute_gate {

constexpr uint64_t kReserveMB = 4096;   // (memory left to the rest of the PC, as prepare_workers.h)
constexpr uint64_t kPinnedMB = 2048;    // (an ordinary compile held to 32 lanes: twice 16a842f009aff538's measured peak)
constexpr uint32_t kHeavyPhis = 2000;   // (a pinned program this big may take minutes and gigabytes)
constexpr uint64_t kHeavyMB = 8192;     // (7a548525c239b91b's measured 7.6 GB)
constexpr uint64_t kMeshMB = 3072;     // (a mesh fallback stage: twice the largest measured, 1.55 GB)
constexpr uint64_t kFreeMB = 512;       // (one at the lanes the driver chooses: the largest measured, with room)
constexpr unsigned kMost = 16;
constexpr uint64_t kUnknownMB = UINT64_MAX;   // (the system does not say what is available: one at a time)
constexpr int64_t kTrimAfterMs = 1000;        // (a compile this long held memory worth handing back; the short ones did not)
// (RADV: the two mesh fallback stages of 80,000 phis took 2.9 GB, those up to 29,400 under 700 MB, on discrete cards:
// fallback_size_policy.h. Each weighs twice that, as kPinnedMB and kMeshMB are twice their measured peaks; not measured on
// an APU)
constexpr uint32_t kRadvBigPhis = 40000;
constexpr uint64_t kRadvBigMB = 6144;
constexpr uint32_t kRadvMidPhis = 10000;
constexpr uint64_t kRadvMidMB = 1536;
constexpr uint64_t kRadvMB = 512;   // (twice the under 200 MB Mesa's Intel compiler took for most: not RADV's own figure)
constexpr uint64_t kRadvSmallRamMB = 13312;   // (a 12 GB PC is under it; a 16 GB PC or a Steam Deck, about 14.5 GB, is not)
// (AMD's proprietary driver, amdvlk64 on Windows: its compiler held 38.5 GB of private memory over 24 compiles at once of the
// mesh fallback's compute stages, about 1.6 GB each, on a 16 GB RX 580 PC that froze paging (Longshot #3621); the whole PC
// froze the same way loading pipelines at the start on an RX 6600M, 6700 XT and 5700 XT with 16 GB (#3692, #3657, #3396).
// A mesh fallback stage or a compile held to 32 lanes, those 18-80 s compiles, weighs twice that; another twice the
// preparation's measured 400-520 MB a worker (prepare_workers.h)
constexpr uint64_t kAmdHeavyMB = 3072;
constexpr uint64_t kAmdMB = 1024;

/// A compile's weight: held to 32 lanes or not, how many phis its SPIR-V has, and whether it is a mesh fallback stage
inline uint64_t weight(bool pinned, uint32_t phis, bool mesh_fallback = false) {
    return !pinned ? kFreeMB : phis >= kHeavyPhis ? kHeavyMB : mesh_fallback ? kMeshMB : kPinnedMB;
}

/// A compile's weight on RADV: by its SPIR-V's phis alone (its compiler's memory grows with them, whatever the lanes)
inline uint64_t weight_radv(uint32_t phis) {
    return phis >= kRadvBigPhis ? kRadvBigMB : phis >= kRadvMidPhis ? kRadvMidMB : kRadvMB;
}

/// A compile's weight on AMD's proprietary driver: a mesh fallback stage or one held to 32 lanes, kAmdHeavyMB; another, kAmdMB
inline uint64_t weight_amd(bool pinned, bool mesh_fallback) { return pinned || mesh_fallback ? kAmdHeavyMB : kAmdMB; }

/// What is available on Windows, in MB: the least of the free physical memory and the commit left (the commit limit, RAM and
/// page file, less the commit charge). Past the commit limit an allocation fails, and near it Windows pages everything out:
/// with 16 GB and 2.4 GB of page file the commit runs out long before the free memory says so (#3692)
inline uint64_t windows_available_mb(uint64_t avail_phys_mb, uint64_t avail_commit_mb) {
    return std::min(avail_phys_mb, avail_commit_mb);
}

/// Whether RADV's compiles are gated by the memory by default: an integrated GPU (its memory is the system's) on a PC with
/// under kRadvSmallRamMB of RAM, ram_mb as the system reports it (0: not known, no gate)
inline bool radv_by_memory(bool integrated, uint64_t ram_mb) { return integrated && ram_mb && ram_mb < kRadvSmallRamMB; }

/// What a cgroup's limit leaves, in MB: memory.max's text less memory.current's bytes; 0 at or past the limit. No limit
/// ("max") or text that is not a number: kUnknownMB, no bound from it. memory.current counts the page cache too, which the
/// kernel takes back first: the safe side
inline uint64_t cgroup_room_mb(const char* max_text, uint64_t current_bytes) {
    if (!max_text || *max_text < '0' || *max_text > '9') return kUnknownMB;
    uint64_t max = 0;
    for (const char* c = max_text; *c >= '0' && *c <= '9'; c++) max = max * 10 + (uint64_t)(*c - '0');
    return max > current_bytes ? (max - current_bytes) >> 20 : 0;
}

#ifndef _WIN32
struct CgroupMemory {
    uint64_t limit_mb = kUnknownMB;
    uint64_t available_mb = kUnknownMB;
};

enum class CgroupRoom { Raw, ReclaimFileCache };

/// Estimate what can be reclaimed without swap or writeback. Swap-backed shmem is on the anon LRUs.
inline uint64_t cgroup_file_cache(const std::string& dir, uint64_t current) {
    FILE* f = fopen((dir + "/memory.stat").c_str(), "r");
    if (!f) return kUnknownMB;
    char key[64];
    unsigned long long bytes = 0;
    uint64_t active = kUnknownMB, inactive = kUnknownMB, dirty = 0, writeback = 0;
    while (fscanf(f, "%63s %llu", key, &bytes) == 2) {
        if (!strcmp(key, "active_file")) active = bytes;
        else if (!strcmp(key, "inactive_file")) inactive = bytes;
        else if (!strcmp(key, "file_dirty")) dirty = bytes;
        else if (!strcmp(key, "file_writeback")) writeback = bytes;
    }
    fclose(f);
    if (active == kUnknownMB || inactive == kUnknownMB) return kUnknownMB;
    uint64_t cache = std::min(active, current);
    cache += std::min(inactive, current - cache);
    cache -= std::min(dirty, cache);
    return cache - std::min(writeback, cache);
}

/// A parent slice can impose a tighter limit or have less room than the leaf.
inline CgroupMemory cgroup_memory(const char* membership = "/proc/self/cgroup", const char* mount = "/sys/fs/cgroup",
                                  CgroupRoom room = CgroupRoom::Raw) {
    CgroupMemory result;
    char line[4096];
    bool found = false;
    if (FILE* f = fopen(membership, "r")) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "0::", 3)) {
                found = true;
                break;
            }
        fclose(f);
    }
    if (!found) return result;
    std::string path = line + 3;
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    if (path.empty() || path[0] != '/') return result;
    // A namespace may expose a membership outside its root. Only the mounted root is visible then.
    if (path.find("/../") != std::string::npos || (path.size() >= 3 && path.compare(path.size() - 3, 3, "/..") == 0)) path = "/";
    for (;;) {
        const std::string dir = std::string(mount) + (path == "/" ? std::string() : path);
        char max[64] = {};
        unsigned long long current = 0;
        bool read = false;
        if (FILE* f = fopen((dir + "/memory.max").c_str(), "r")) {
            read = fgets(max, sizeof max, f) != nullptr;
            fclose(f);
        }
        if (read && max[0] >= '0' && max[0] <= '9') {
            result.limit_mb = std::min(result.limit_mb, cgroup_room_mb(max, 0));
            bool have_current = false;
            if (FILE* f = fopen((dir + "/memory.current").c_str(), "r")) {
                have_current = fscanf(f, "%llu", &current) == 1;
                fclose(f);
            }
            if (have_current) {
                const uint64_t cache = room == CgroupRoom::ReclaimFileCache ? cgroup_file_cache(dir, current) : 0;
                if (cache != kUnknownMB) {
                    current -= cache;
                    result.available_mb = std::min(result.available_mb, cgroup_room_mb(max, current));
                }
            }
        }
        if (path == "/") break;
        const size_t slash = path.find_last_of('/');
        path = slash == 0 ? "/" : path.substr(0, slash);
    }
    return result;
}
#endif

/// What the compiles may hold together, with avail_mb available when the first one starts: what is past kReserveMB.
/// 0 (one at a time) when the system does not say
inline uint64_t budget_for(uint64_t avail_mb) {
    return avail_mb == kUnknownMB || avail_mb <= kReserveMB ? 0 : avail_mb - kReserveMB;
}

/// Whether a compile of weight_mb may start now, running compiles holding running_mb by their weights.
/// limit: a count that was asked for (RX_VK_COMPUTE_AT_ONCE), 0 for none. by_memory: the budget and the memory decide.
/// Neither: no gate. With none running: always (the preparation never stops for lack of memory, it only stops adding to
/// what it holds)
inline bool may_start(unsigned running, uint64_t running_mb, uint64_t weight_mb, unsigned limit, bool by_memory,
                      uint64_t budget_mb, uint64_t avail_mb) {
    if (!limit && !by_memory) return true;
    if (!running) return true;
    if (limit && running >= limit) return false;
    if (!by_memory) return true;
    if (running >= kMost || running_mb + weight_mb > budget_mb) return false;
    return avail_mb != kUnknownMB && avail_mb >= kReserveMB + weight_mb;
}

/// Whether a compile that held its turn for held_ms hands the freed memory back to the system as it leaves: only where
/// there is a gate (none: nothing changes), and only after a long one
inline bool trims(bool gated, int64_t held_ms) { return gated && held_ms >= kTrimAfterMs; }

/// The gate itself. No gate until set: every enter() returns at once
class Gate {
public:
    /// (before the first enter, or at any time: the waiting compiles see it at their next look). refresh: the budget is
    /// worked out again (budget_for) from the memory available whenever a compile asks with none running, so a batch that
    /// starts after the memory came back (another program closed) runs as many as it now holds, and one after the memory
    /// went runs fewer
    void set(unsigned limit, bool by_memory, uint64_t budget_mb = 0, bool refresh = false) {
        std::lock_guard lk(mu);
        limit_ = limit, by_memory_ = by_memory, budget_mb_ = budget_mb, refresh_ = refresh;
        cv.notify_all();
    }
    bool on() {
        std::lock_guard lk(mu);
        return limit_ || by_memory_;
    }
    /// Waits for a turn for a compile of weight_mb. avail(): the memory available now, in MB (kUnknownMB when the system
    /// does not say), asked only when it decides. stop(): looked at while waiting; once true the wait ends and enter
    /// returns false, with no turn taken (the caller does not compile). True: the turn is taken, leave(weight_mb) gives
    /// it back
    template <class Avail, class Stop>
    bool enter(uint64_t weight_mb, Avail&& avail, Stop&& stop) {
        std::unique_lock lk(mu);
        bool waited = false;
        for (;;) {
            // (a wait that was stopped ends before a turn freed by a leave() is taken: a stopped compile never starts)
            if (waited && stop()) return false;
            // (with none running a batch starts: on the memory available now, whether it asked first or waited)
            if (by_memory_ && refresh_ && !running_) budget_mb_ = budget_for(avail());
            const bool memory_decides = by_memory_ && running_ && running_ < kMost && (!limit_ || running_ < limit_) &&
                                        running_mb_ + weight_mb <= budget_mb_;
            if (may_start(running_, running_mb_, weight_mb, limit_, by_memory_, budget_mb_, memory_decides ? avail() : kUnknownMB))
                break;
            if (stop()) return false;
            if (!waited) waited = true, waits_++;
            // (a look every 250 ms as well as at each leave(): memory comes back without one, and stop() is only asked here)
            cv.wait_for(lk, std::chrono::milliseconds(250));
        }
        running_++, running_mb_ += weight_mb;
        most_ = std::max(most_, running_);
        return true;
    }
    void leave(uint64_t weight_mb) {
        {
            std::lock_guard lk(mu);
            running_--, running_mb_ -= std::min(running_mb_, weight_mb);
        }
        cv.notify_all();
    }
    /// (for the log: the most that ran at once, and how many compiles had to wait for a turn)
    void seen(unsigned* most, uint64_t* waits) {
        std::lock_guard lk(mu);
        *most = most_, *waits = waits_;
    }

private:
    std::mutex mu;
    std::condition_variable cv;
    unsigned limit_ = 0, running_ = 0, most_ = 0;
    bool by_memory_ = false, refresh_ = false;
    uint64_t budget_mb_ = 0, running_mb_ = 0, waits_ = 0;
};

}  // namespace compute_gate
