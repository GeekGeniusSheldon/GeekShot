// (longshot) Work done one item at a time on a few threads, each item made, used and let go before the thread takes the
// next: no more than `threads` items are alive at once, however many there are (vk_draw.cpp precompile_warm: every noted
// pipeline built into the pipeline cache and destroyed, where keeping them all ready needs more memory than some PCs have).
// gpu/vk/tests/pipeline/warm_bounded.cpp.
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include "thread_stack.h"   // (the pool's threads: they create pipelines)

namespace warm_bounded {

/// work(i) for every i < n, on up to `threads` threads (at least one), each call finished before its thread takes another
/// item. stop(): asked before each item; once true no new item is taken. tick(done): called on the calling thread about
/// every 50 ms while the others work, and once at the end. Returns how many items were done
template <class Work, class Stop, class Tick>
size_t run(size_t n, unsigned threads, Work&& work, Stop&& stop, Tick&& tick) {
    std::atomic<size_t> next{0}, done{0};
    std::atomic<unsigned> busy{0};
    const auto worker = [&] {
        for (;;) {
            if (stop()) break;
            const size_t i = next.fetch_add(1);
            if (i >= n) break;
            work(i);
            done.fetch_add(1);
        }
        busy.fetch_sub(1);
    };
    const unsigned count = n ? (unsigned)std::min<size_t>(threads ? threads : 1, n) : 0;
    busy = count;
    std::vector<thread_stack::thread> pool;
    for (unsigned t = 0; t < count; t++) pool.emplace_back(worker);
    while (busy.load()) {
        tick(done.load());
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    for (thread_stack::thread& t : pool) t.join();
    tick(done.load());
    return done.load();
}


/// Whether a warm may leave the marker that says every noted pipeline is in the pipeline cache (longshot_pipelines.bin.built),
/// after which a start loads at create calls and builds nothing itself. Only a warm that got to its end and was not stopped.
/// The preparation's own process (prepare_only: --prepare-shaders) leaves it too, unless prepare_leaves is false
/// (RX_VK_PREPARE_LEAVES_MARKER=0), only when the pipeline cache's file holds what it built (saved: that process ends there,
/// and nothing it built stays in memory), and only when it owes play nothing (owed: a program the supervisor gave up waiting
/// for, left out for that preparation only and not in longshot_driver_faults.txt, or a pipeline whose build failed for a
/// passing reason, failure_passes; play still compiles those, and a passing sample would hide them). It left none before, after a sample of 0 of 32 at the play
/// that followed it on NVIDIA (3,720 of 3,880 pipelines "in no cache" in that session); in those runs the preparation and the
/// play used two different NVIDIA cache folders (a test queue's own, and a nearly empty one). On Linux the Builder now gives
/// both processes the same driver cache folders (build-driver's shaders.rs game_env, build_core::driver_caches), unless the
/// player or Steam names one for play alone. On Windows the sandbox grants play the drivers' own folders, which the
/// preparation uses; whether a driver then files play's work there was not checked here. Whatever the folders, the start
/// reads the record (by_preparation) and asks the caches a sample first (vk_draw.cpp notes_lost_by_driver): it builds the
/// noted pipelines again before the title when they lost them, and for a preparation's marker also when the sample could
/// not be asked. A wrong marker costs that start the sample and the warm it would have done anyway. A play process leaves
/// it whether or not the save worked, as before: what it built is in its memory for the session
inline bool leaves_marker(bool prepare_only, bool prepare_leaves, bool got_to_the_end, bool stopped, bool saved, bool owed) {
    return got_to_the_end && !stopped && (!prepare_only || (prepare_leaves && saved && !owed));
}

/// The VkResults a failed pipeline build can pass with (vk_draw.cpp checks them against Vulkan's at compile time)
constexpr int kOutOfHostMemory = -1, kOutOfDeviceMemory = -2, kDeviceLost = -4, kCompileRequired = 1000297000;
/// Whether a pipeline the preparation's warm could not make may be made by another try, at the first start: the memory ran
/// short (host or device; also a compute compile the memory gate refused, and a program whose modules were let go for
/// memory, which vk_draw.cpp build_graphics answers as host memory), the device was lost, or a compiler gate was busy
/// (VK_PIPELINE_COMPILE_REQUIRED). Every other failure is the same at every try and in play, and never refuses the marker,
/// or each first start after a preparation would build every noted pipeline again for it: a program the driver faulted on
/// (kept out of the driver from then on, driver_faults.h, and in play), one the supervisor left out (owed counts those
/// apart), the driver rejecting the pipeline (VK_ERROR_UNKNOWN, VK_ERROR_INITIALIZATION_FAILED and the like, which it does
/// the same way for the same SPIR-V and state), and a build vk_draw.cpp refused before the driver (targets out of range).
/// Notes whose program variant is not kept are not builds at all: play has none either
inline bool failure_passes(int vk_result) {
    return vk_result == kOutOfHostMemory || vk_result == kOutOfDeviceMemory || vk_result == kDeviceLost ||
           vk_result == kCompileRequired;
}

/// The marker's record: the program cache's stamp, the note count, the compute coverage; a fourth word kBuiltWhole
/// (pcache_stamp.h) when the cache's file holds them; and a preparation's record has a fifth, kByPreparation, written with the
/// other four at once. Builds before it read three words (precompile_covers_notes) or four (pcache_stamp.h finished_for) and
/// take the record as a play process's; it reads theirs, of three or four words, as a play process's, which they are
constexpr uint64_t kByPreparation = 0x5045525045525050ull;
constexpr size_t kPreparedWords = 5;
/// Whether a record of n words (rec) is a preparation's; whole: the value of pcache_stamp::kBuiltWhole
inline bool by_preparation(const uint64_t* rec, size_t n, uint64_t whole) {
    return n == kPreparedWords && rec[3] == whole && rec[4] == kByPreparation;
}
} // namespace warm_bounded
