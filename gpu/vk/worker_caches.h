// (longshot) Pipeline caches of their own for the threads that compile, so that no compile waits on another's.
//
// MoltenVK 1.4.2 holds one mutex per VkPipelineCache across the SPIR-V to MSL conversion and Metal's MSL compile
// (MVKPipeline.mm getShaderLibrary, _shaderCacheLock), and only a cache made with VK_PIPELINE_CACHE_CREATE_EXTERNALLY_SYNCHRONIZED_BIT
// skips it. The preparation's 8 workers all compiled with the one start cache (vk_draw.cpp pcache), so they compiled one pipeline
// at a time: the Mac's first start (M4 Max, 16 CPUs) ran in strict pairs of Metal compiles every ~195 ms, 5.05 compute variants a
// second, an estimated 33 minutes for the compute programs alone. A synthetic benchmark on the same Mac (MoltenVK 1.4.2, macOS
// 26.7.1): one shared cache stays at 10.5 compute and 9.6 graphics pipelines a second from 4 to 16 threads; a cache per thread,
// merged after, gives 31.5 / 29.7 at 8 threads and 49-51 / 40-41 at 16.
//
// A phase's workers each get a cache here (Set), entered with Scope: vk_draw.cpp create_cached then asks the start cache first
// without compiling (what it holds, a saved file's or an earlier phase's, is found there as before) and compiles a pipeline it
// lacks with the worker's own (create). After the join, the phase merges its caches into the start cache in their slot order
// (merge_into, one vkMergePipelineCaches; MoltenVK copies each Metal library over, no compile), so the next phase and the saved
// file have them. Play has no join: a compile there goes into a cache of its own that is merged into the generation's at once
// (made_alone). None of these caches is externally synchronized, so a slot two threads come to share (more threads than slots)
// is still correct, only shared. A merge's destination must be held alone (vk.xml: vkMergePipelineCaches dstCache
// externsync="maybe", without VK_PIPELINE_CACHE_CREATE_INTERNALLY_SYNCHRONIZED_MERGE_BIT_KHR), which the callers' locks see to;
// the sources need nothing.
//
// The header makes no Vulkan call itself: the includer gives the three it needs (Calls; vk_draw.cpp worker_cache_calls, made
// after vk_work.h, where destroying a cache is a recorder boundary: tests/test_recorder_sync.py).
//
// MoltenVK's driver only (device_policy.h worker_caches, RX_VK_WORKER_CACHES): elsewhere nothing measured says a driver's cache holds
// a lock across its compiles, and a cache per worker would only add merges. tests/test_worker_caches.py.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#ifndef VK_NULL_HANDLE   // (else the includer's own: vk_draw.cpp's Vulkan, or a test's stand-ins, tests/pipeline_play_cache_test.cpp)
#include <vulkan/vulkan_core.h>
#endif

namespace worker_caches {

/// The Vulkan calls a set makes, from the file that includes this
struct Calls {
    VkResult (*make)(VkPipelineCache* out);   // (a new, empty cache)
    void (*destroy)(VkPipelineCache cache);
    VkResult (*merge)(VkPipelineCache dst, uint32_t count, const VkPipelineCache* src);
};

/// A pipeline cache for each worker of one phase, empty when made
class Set {
public:
    Set(const Calls& calls, unsigned workers) : calls_(calls), id_(next_id()), caches_(workers ? workers : 1, VK_NULL_HANDLE) {
        for (VkPipelineCache& c : caches_)
            if (calls_.make(&c) != VK_SUCCESS) c = VK_NULL_HANDLE;   // (that slot: the shared cache)
    }
    ~Set() {
        for (VkPipelineCache c : caches_)
            if (c) calls_.destroy(c);
    }
    Set(const Set&) = delete;
    Set& operator=(const Set&) = delete;

    size_t size() const { return caches_.size(); }
    VkPipelineCache at(size_t slot) const { return caches_[slot]; }
    /// The calling thread's cache: the next slot the first time it asks this set, the same one after (past the last slot they
    /// wrap). VK_NULL_HANDLE when that one could not be made
    VkPipelineCache mine() {
        thread_local uint64_t owner = 0;
        thread_local size_t slot = 0;
        if (owner != id_) owner = id_, slot = claimed_.fetch_add(1, std::memory_order_relaxed) % caches_.size();
        return caches_[slot];
    }
    /// How many threads took a slot
    size_t claimed() const { return claimed_.load(std::memory_order_relaxed); }
    /// Every cache merged into dst in slot order (slot 0 first), with one vkMergePipelineCaches. The caller holds dst alone; the
    /// caches stay as they are (destroyed with the set)
    VkResult merge_into(VkPipelineCache dst) const {
        std::vector<VkPipelineCache> src;
        src.reserve(caches_.size());
        for (VkPipelineCache c : caches_)
            if (c && c != dst) src.push_back(c);
        if (!dst || src.empty()) return VK_SUCCESS;
        return calls_.merge(dst, (uint32_t)src.size(), src.data());
    }

private:
    static uint64_t next_id() {
        static std::atomic<uint64_t> n{0};
        return n.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    Calls calls_;
    uint64_t id_;   // (a set made where a destroyed one was is still another set for mine)
    std::vector<VkPipelineCache> caches_;
    std::atomic<size_t> claimed_{0};
};

inline Set*& current_ref() {
    thread_local Set* set = nullptr;
    return set;
}
/// The set the calling thread compiles with, null outside a phase that has one
inline Set* current() { return current_ref(); }
/// The calling thread compiles with set (null: with the shared cache, as before) until the scope ends
class Scope {
public:
    explicit Scope(Set* set) : before_(current_ref()) { current_ref() = set; }
    ~Scope() { current_ref() = before_; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Set* before_;
};

/// A worker's pipeline: shared(ci) asks the shared cache, without compiling, for what it holds; when a compile would be needed
/// own(ci) makes it with the worker's own cache (asked of that alone when the caller only asks: its flags have
/// VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT). Anything else the ask returns is the answer (a fault the driver
/// had in it, which a compile would meet too)
template <class CI, class Shared, class Own>
VkResult create(const CI* ci, VkPipeline* pl, Shared&& shared, Own&& own) {
    CI ask = *ci;
    ask.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;
    const VkResult r = shared(&ask);
    if (r != VK_PIPELINE_COMPILE_REQUIRED) return r;
    *pl = VK_NULL_HANDLE;
    return own(ci);
}

/// A compile in play: make(cache) with a new cache of its own, then merge(cache) puts it into the generation's (holding that alone)
/// and the cache goes. Where no cache can be made, fallback() (the generation's own, as before)
template <class Make, class Merge, class Fallback>
VkResult made_alone(const Calls& calls, Make&& make, Merge&& merge, Fallback&& fallback) {
    VkPipelineCache own = VK_NULL_HANDLE;
    if (calls.make(&own) != VK_SUCCESS || !own) return fallback();
    const VkResult r = make(own);
    if (r == VK_SUCCESS) merge(own);
    calls.destroy(own);
    return r;
}

/// The longest run of work one worker takes whole (runs)
constexpr size_t kRunMax = 32;
/// Work that shares a compile kept on one worker: for items [0, total) whose first `singles` are taken one at a time and whose rest
/// are grouped by same(a, b) (items next to each other, so sorted first), the end of the run each item begins: i + 1 for a
/// single, the end of its group for the first item of one, cut every kRunMax items. With a cache per worker, two workers given
/// pipelines of one program at once would each compile its shader libraries; in one run the second finds them in the cache
template <class Same>
std::vector<uint32_t> runs(size_t total, size_t singles, Same&& same) {
    std::vector<uint32_t> end(total);
    for (size_t i = 0; i < total;) {
        size_t j = i + 1;
        if (i >= singles)
            while (j < total && j - i < kRunMax && same(i, j)) j++;
        for (size_t k = i; k < j; k++) end[k] = (uint32_t)j;
        i = j;
    }
    return end;
}
/// The next run from the counter: its first item, and *n how many (1 past total, as next++ would). end: runs(); empty: one at a time
inline size_t claim(std::atomic<size_t>& next, const std::vector<uint32_t>& end, size_t* n) {
    size_t at = next.load(std::memory_order_relaxed);
    for (;;) {
        const size_t take = at < end.size() ? end[at] - at : 1;
        if (next.compare_exchange_weak(at, at + take, std::memory_order_relaxed)) {
            *n = take;
            return at;
        }
    }
}

} // namespace worker_caches
