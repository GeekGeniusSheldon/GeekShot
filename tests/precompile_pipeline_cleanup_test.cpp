// Authored fixture: execute production precompile graphics publication with no GPU.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
using VkPipeline = uint64_t;
constexpr VkPipeline VK_NULL_HANDLE = 0;
using VkPrimitiveTopology = unsigned;
#include "pipe_entry.inc"
static thread_local bool note_locked = false;
struct CacheMutex {
    std::mutex mutex;
    void lock() { mutex.lock(); note_locked = true; }
    void unlock() { note_locked = false; mutex.unlock(); }
} note_mu;
static std::unordered_map<uint64_t, std::unique_ptr<PipeEntry>> pipelines;
static std::unordered_map<VkPipeline, unsigned> destroyed;
static std::unordered_set<VkPipeline> live, in_flight;
static struct { unsigned device = 7; } dev;
struct Program {};
struct PipeNote { uint64_t key = 42; unsigned s = 3, topo = 4; };
struct Pre {
    std::mutex first_graphics;
    std::atomic<bool> graphics_begun{false};
    std::unordered_set<uint64_t> drawn;   // (the keys sessions before drew)
    bool drawn_only = false;
    std::atomic<size_t> let_go{0};
};
static std::mutex gate_mu;
static std::condition_variable gate;
static bool delay_build = false, building = false, resume_build = false;
static VkPipeline next_pipeline = 100;
static unsigned builds = 0;
static unsigned note_targets(const PipeNote&) { return 5; }
static bool note_key_holds(const Program&, const PipeNote&) { return true; }   // (every note's key holds here)
static VkPipeline build_graphics(const Program&, unsigned s, unsigned targets, VkPrimitiveTopology topo) {
    CHECK(s == 3 && targets == 5 && topo == 4);
    CHECK(!note_locked); // Drivers may take arbitrarily long; do not hold the cache lock.
    ++builds;
    if (delay_build) {
        std::unique_lock lock(gate_mu);
        building = true;
        gate.notify_all();
        gate.wait(lock, [] { return resume_build; });
    }
    if (next_pipeline) CHECK(live.insert(next_pipeline).second);
    return next_pipeline;
}
static std::unordered_set<uint64_t> kept_released;   // (vk_draw.cpp's: a key let go, its first draw makes it again)
void vkDestroyPipeline(unsigned device, VkPipeline pipeline, const void* allocator) {
    CHECK(device == 7 && allocator == nullptr);
    // Collision ownership is resolved under the publication lock; one let go at once (never published, its key let go
    // under the lock first) is destroyed outside it.
    CHECK(note_locked || kept_released.count(42));
    CHECK(pipeline != VK_NULL_HANDLE);
    CHECK(in_flight.count(pipeline) == 0);
    for (const auto& item : pipelines) CHECK(item.second->pipeline.load() != pipeline);
    CHECK(live.erase(pipeline) == 1);
    CHECK(++destroyed[pipeline] == 1);
}
// (vk_draw.cpp's: a made pipeline waits there for its key's first draw; one already waiting keeps its place)
static std::unordered_map<uint64_t, VkPipeline> kept_ready;
static bool pipeline_keep_ready(uint64_t key, VkPipeline pl) {
    CHECK(pl != VK_NULL_HANDLE);
    auto [it, inserted] = kept_ready.try_emplace(key, pl);
    if (inserted || !it->second) return it->second = pl, true;
    vkDestroyPipeline(dev.device, pl, nullptr);
    return false;
}
[[maybe_unused]] static void pipeline_let_go(uint64_t key) {
    auto [it, inserted] = kept_ready.try_emplace(key, VK_NULL_HANDLE);
    if (inserted || !it->second) kept_released.insert(key);
}
static void run(Pre* pre, const Program* p, PipeNote& n) {
#include "precompile_graphics.inc"
}
static PipeEntry* occupied(bool ready, VkPipeline pipeline = 900) {
    auto entry = std::make_unique<PipeEntry>();
    entry->pipeline = pipeline;
    entry->ready = ready;
    auto* result = entry.get();
    pipelines.emplace(42, std::move(entry));
    if (pipeline) live.insert(pipeline), in_flight.insert(pipeline);
    return result;
}
static void preserved(PipeEntry* old, bool ready, VkPipeline pipeline = 900) {
    CHECK(pipelines.size() == 1 && pipelines.at(42).get() == old);
    CHECK(old->pipeline.load() == pipeline && old->ready.load() == ready);
    CHECK(destroyed.count(pipeline) == 0);
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string mode = argv[1];
    Pre pre;
    Program program;
    PipeNote note;
    if (mode == "insert" || mode == "null-insert") {
        if (mode == "null-insert") next_pipeline = 0;
        run(&pre, &program, note);
        if (next_pipeline) {   // (made: it waits in kept_ready for the first draw of its key, the table left to play)
            CHECK(pipelines.empty() && kept_ready.size() == 1 && kept_ready.at(42) == next_pipeline);
        } else {   // (not made: the table's, its draws left out, as before)
            CHECK(pipelines.size() == 1 && pipelines.at(42)->ready.load());
            CHECK(pipelines.at(42)->pipeline.load() == next_pipeline && kept_ready.empty());
        }
        CHECK(destroyed.empty());
        CHECK(live.size() == (next_pipeline ? 1u : 0u));
    } else if (mode == "undrawn" || mode == "drawn" || mode == "no-record" || mode == "undrawn-null") {
        // (a start with a record of what sessions before drew keeps alive only those)
        pre.drawn_only = mode != "no-record";
        pre.drawn.insert(mode == "drawn" ? 42 : 7);
        if (mode == "undrawn-null") next_pipeline = 0;
        run(&pre, &program, note);
        if (mode == "undrawn") {   // (never drawn: built into the caches, destroyed at once, its key deferred and let go)
            CHECK(pipelines.empty() && kept_ready.size() == 1 && kept_ready.at(42) == VK_NULL_HANDLE);
            CHECK(kept_released.count(42) && destroyed.size() == 1 && destroyed.at(100) == 1 && live.empty());
            CHECK(pre.let_go.load() == 1);
        } else if (mode == "undrawn-null") {   // (not made: the table's, its draws left out, as before)
            CHECK(pipelines.size() == 1 && pipelines.at(42)->ready.load() && kept_ready.empty() && kept_released.empty());
            CHECK(destroyed.empty() && pre.let_go.load() == 0);
        } else {   // (drawn before, or no record yet: kept ready for its first draw, as before)
            CHECK(pipelines.empty() && kept_ready.size() == 1 && kept_ready.at(42) == 100 && kept_released.empty());
            CHECK(destroyed.empty() && live.size() == 1 && pre.let_go.load() == 0);
        }
    } else if (mode == "delayed-worker") {
        delay_build = true;
        std::thread worker([&] { run(&pre, &program, note); });
        {
            std::unique_lock lock(gate_mu);
            gate.wait(lock, [] { return building; });
        }
        // Play publishes an in-flight fast pipeline while precompile is stuck in the driver.
        PipeEntry* old;
        { std::lock_guard lock(note_mu); old = occupied(false); }
        { std::lock_guard lock(gate_mu); resume_build = true; }
        gate.notify_all();
        worker.join();
        preserved(old, false);
        CHECK(destroyed[100] == 1 && live.count(100) == 0);
        CHECK(live.size() == 1);
    } else {
        const bool ready = mode != "pending";
        PipeEntry* old = occupied(ready);
        if (mode == "null-collision") next_pipeline = 0;
        run(&pre, &program, note);
        preserved(old, ready);
        if (mode == "null-collision") CHECK(destroyed.empty());
        else CHECK(destroyed[100] == 1 && live.count(100) == 0);
        if (mode == "duplicate") {
            next_pipeline = 101;
            run(&pre, &program, note);
            preserved(old, ready);
            CHECK(destroyed[100] == 1 && destroyed[101] == 1);
        }
        CHECK(live.size() == 1);
    }
    CHECK(builds == (mode == "duplicate" ? 2u : 1u));
    CHECK(pre.graphics_begun.load());
    std::puts("PASS precompile pipeline ownership");
}
