// A recording's stream buffers and descriptor pools (vk_draw.cpp) against failed buffer, map, pool, set and container
// commits: nothing half made is published or leaked, the old bindings stay, and a retry recovers. Each case a process.
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/flat_map.h"
#include "settings_stand_in.h"
#include "self_run.h"
#define _CRT_SECURE_NO_WARNINGS
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <array>
#include <new>
static void require(bool ok, const char* why) {
    if (!ok) std::printf("FAIL: %s\n", why), std::exit(1);
}
static bool fail_stream_commit, fail_pool_commit, fail_buffer, fail_map, fail_pool;
template <class T> struct FaultVector : std::vector<T> {   // (the container's commit can fail)
    using Base = std::vector<T>;
    bool failing() const { return std::is_same_v<T, VkDescriptorPool> ? fail_pool_commit : fail_stream_commit; }
    typename Base::iterator insert(typename Base::iterator at, const T& v) { return failing() ? throw std::bad_alloc() : Base::insert(at, v); }
    void push_back(const T& v) { failing() ? throw std::bad_alloc() : Base::push_back(v); }
};
struct Allocation { std::vector<uint8_t> bytes; };
using VmaAllocation = Allocation*;
struct { VkDevice device{}; VkPhysicalDeviceProperties props{}; struct { bool set_for_tables = false; } policy; } dev;
static std::map<VkBuffer, Allocation> buffers;
static std::set<VkDescriptorPool> pools;
static std::map<VkDescriptorSet, VkDescriptorPool> sets;
static std::atomic<uintptr_t> serial{100};
template <class T> T handle() { return reinterpret_cast<T>(++serial); }
static int fail_sets, allocation_calls, invalid_pool_calls, updates, binds;
static std::mutex fake_mutex, recording_mutex;
using FakeLock = std::lock_guard<std::mutex>;
namespace rec {   // (vk_recorder.h's marks, with the recorder off)
inline void slot_begin(uint64_t) {}
inline void slot_done() {}
inline uint64_t produced() { return 0; }
struct OwnSlot { OwnSlot() {} };
inline bool on() { return false; }
template <class Pack> void update_and_bind_descriptor_set(VkDevice, VkDescriptorSet, VkDescriptorUpdateTemplate, VkCommandBuffer,
                                                          VkPipelineBindPoint, VkPipelineLayout, size_t, const Pack&) {}
}
uint64_t rec_end_pos[64];
void logf(const char*, ...) {}
void invalidate_mapped(VmaAllocation, uint64_t) {}
struct RecordingRes;
void sim_turf_begin_recording(RecordingRes&) {}
bool create_buffer(uint64_t bytes, VkBufferUsageFlags, bool, VkBuffer& buffer, VmaAllocation& allocation, void** map, bool = false) {
    FakeLock lock(fake_mutex);
    ++allocation_calls;
    if (fail_buffer || bytes > (16ull << 20)) return false;
    buffer = handle<VkBuffer>();
    auto& a = buffers[buffer];
    a.bytes.assign((size_t)bytes, 0);
    allocation = &a, *map = fail_map ? nullptr : a.bytes.data();
    return true;
}
void destroy_buffer(VkBuffer buffer, VmaAllocation allocation) {
    FakeLock lock(fake_mutex);
    require(buffer && buffers.count(buffer) && &buffers.at(buffer) == allocation, "buffer ownership/double free");
    buffers.erase(buffer);
}
static void drop_sets(VkDescriptorPool pool) { std::erase_if(sets, [&](auto& s) { return s.second == pool; }); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorPool(VkDevice, const VkDescriptorPoolCreateInfo*, const VkAllocationCallbacks*, VkDescriptorPool* pool) {
    FakeLock lock(fake_mutex);
    if (fail_pool) { *pool = reinterpret_cast<VkDescriptorPool>(uintptr_t(0xdead)); return VK_ERROR_OUT_OF_HOST_MEMORY; }   // (not to be trusted)
    *pool = handle<VkDescriptorPool>(), pools.insert(*pool);
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkResetDescriptorPool(VkDevice, VkDescriptorPool pool, VkDescriptorPoolResetFlags) {
    FakeLock lock(fake_mutex);
    require(pools.count(pool), "reset invalid pool"), drop_sets(pool);
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorPool(VkDevice, VkDescriptorPool pool, const VkAllocationCallbacks*) {
    FakeLock lock(fake_mutex);
    require(pools.erase(pool) == 1, "pool ownership/double free"), drop_sets(pool);
}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* set) {
    FakeLock lock(fake_mutex);
    if (!pools.count(info->descriptorPool)) return ++invalid_pool_calls, VK_ERROR_UNKNOWN;
    if (fail_sets > 0) return --fail_sets, VK_ERROR_OUT_OF_POOL_MEMORY;
    *set = handle<VkDescriptorSet>(), sets[*set] = info->descriptorPool;
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, uint32_t n, const VkWriteDescriptorSet* w, uint32_t, const VkCopyDescriptorSet*) {
    FakeLock lock(fake_mutex);
    for (uint32_t i = 0; i < n; ++i) require(sets.count(w[i].dstSet), "update failed/destroyed set");
    ++updates;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t n,
                                                   const VkDescriptorSet* bound, uint32_t, const uint32_t*) {
    FakeLock lock(fake_mutex);
    require(n == 1 && sets.count(bound[0]), "bind failed/destroyed set"), ++binds;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSetWithTemplate(VkDevice, VkDescriptorSet, VkDescriptorUpdateTemplate, const void*) {}
#include "cut/dsv_sim_turf_sample.inc"
;
#include "cut/ra_recording_res.inc"
;
std::deque<RecordingRes> res;
thread_local RecordingRes* cur = nullptr;
const uint64_t kStream = 1024;
constexpr VkBufferUsageFlags kStreamUse = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
static VkBufferUsageFlags stream_usage() { return kStreamUse; }
std::atomic<uint64_t> seg_arena_made{0};   // (SegXfer: no arenas here)
static void mesh_batch_recording_begun(RecordingRes&) {}   // (MeshBatch: MoltenVK's)
static void null_storage_make() {}
static void make_stand_ins() {}
thread_local VkDescriptorSet last_desc_set = VK_NULL_HANDLE;
std::atomic<uint64_t> stream_extra{0}, stream_grown{0}, stream_peak{0}, pools_extra{0}, pools_grown{0};
struct BufferRef { VkBuffer buffer{}; uint64_t offset = 0, size = 0, address = 0; };
#include "cut/ra_pool.inc"
#include "cut/dsv_stream.inc"
thread_local VkCommandBuffer rec_cmd{};
thread_local uint64_t rec_value = 0, targets_serial = 0;
VkBuffer zero_buffer = reinterpret_cast<VkBuffer>(uintptr_t(99));
VmaAllocation zero_alloc{};
struct Pass {};
Pass& pass() { static thread_local Pass p; return p; }
thread_local bool work_since_barrier = false;
struct CmdBound { void reset() {} };
CmdBound& bound() { static CmdBound b; return b; }
void descriptors_disturbed() {}
std::unordered_map<int, int>& handle_hits() { static thread_local std::unordered_map<int, int> h; return h; }
struct Program {};
constexpr int kNvnStages = 8;
int desc_reuse_level() { return 2; }
#include "cut/ra_bank_cache.inc"
;
std::array<std::array<BankCache, kNvnStages>, 2>& bank_cache() { static thread_local std::array<std::array<BankCache, kNvnStages>, 2> b; return b; }
void make_dummies() {}
void make_depth_dummies() {}
void cmd_fast_begin_recording() {}
void clear_load_op_begin_recording() {}
void desc_span_fast_begin_recording() {}
void pipe_fast_begin_recording() {}
void pipelines_undrawn_tick() {}
void ubo_ssbo_fast_begin_recording() {}
void span_heat_plain_begin_recording() {}
void draw_overhead_lean_begin_recording() {}
void push_words_bulk_begin_recording() {}
void vrs_begin_recording() {}
void mesh_conv_begin_recording() {}
void tex_desc_memo_begin_recording() {}
bool cmd_fast_on() { return false; }
struct DescTemplate { VkDescriptorUpdateTemplate set_tpl{}; size_t data_bytes = 0; };
template <class P> const DescTemplate* desc_template_for(const P&) { return nullptr; }
template <class W> void pack_template_data(const W&, uint8_t*) {}
enum { CK_BindDescriptorSets };
inline void call_count(int) {}
#include "cut/dsv_begin.inc"
#define FINE_SCOPE(...) ((void)0)
#define FINE_N(...) ((void)0)
struct NvnState { uint64_t bind_gen = 1, tex_gen[kNvnStages]{}, ssbo_gen[kNvnStages]{}; uint32_t grid[3]{1, 1, 1}; uint8_t value = 17; };
struct Stage { int nvn_stage = 0; };
thread_local bool grid_patch_want = false;
thread_local uint64_t grid_patch_at = UINT64_MAX;
thread_local VkBuffer grid_patch_buf{};
thread_local int bank_fills = 0;
void driver_bank_fill(const NvnState& s, int, int, void* out, size_t n) { ++bank_fills, std::memset(out, s.value, n); }
uint32_t driver_bank_word(const NvnState& s, int, int, uint32_t) { return uint32_t(s.value) * 0x01010101u; }
VkDescriptorBufferInfo cached_bank(const NvnState& s, const Stage& st) {
    const uint32_t index = 0, used = 16;
    const uint64_t align = 256;
    VkDescriptorBufferInfo bi{VK_NULL_HANDLE, 0, VK_WHOLE_SIZE};
#include "cut/ra_bank_branch.inc"
    return bi;
}
struct Writes { std::vector<VkWriteDescriptorSet> writes{VkWriteDescriptorSet{}}; std::vector<uint8_t> tpl_data; } writes;
bool bind_tail() {   // (bind_descriptors from its set's allocation on)
    VkCommandBuffer cmd{};
    VkPipelineBindPoint bp = VK_PIPELINE_BIND_POINT_GRAPHICS;
    struct { VkDescriptorSetLayout set_layout{}; VkPipelineLayout layout{}; } p;
    Writes& wr = writes;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
#include "cut/ra_descriptors.inc"
    return true;
}
static void begin(int slot = 0, uint64_t value = 1) {   // (vk_replay.cpp holds replay_mu around it)
    std::lock_guard lock(recording_mutex);
    draw_begin_recording(slot, VkCommandBuffer{}, value);
}
static void cleanup() {
    for (auto& r : res) {
        for (auto& s : r.streams) destroy_buffer(s.buffer, s.alloc);
        for (auto p : r.extra) vkDestroyDescriptorPool(dev.device, p, nullptr);
        if (r.pool) vkDestroyDescriptorPool(dev.device, r.pool, nullptr);
        if (r.sim_turf_readback) destroy_buffer(r.sim_turf_readback, r.sim_turf_readback_mem);
    }
    require(buffers.empty() && pools.empty() && sets.empty(), "owned resources leaked");
}
static void copied(size_t bytes, uint8_t value) {
    std::vector<uint8_t> input(bytes, value);
    const auto b = stream_copy(input.data(), input.size());
    require(b.buffer && b.size == bytes && b.offset <= buffers.at(b.buffer).bytes.size() - bytes, "copy binding bounds");
    require(std::equal(input.begin(), input.end(), buffers.at(b.buffer).bytes.begin() + b.offset), "CPU copy data");
}
static int run_case(const char* m) {
    const std::string mode = m;
    dev.props.limits.minUniformBufferOffsetAlignment = 256;
    dev.props.limits.minStorageBufferOffsetAlignment = 64;
    if (mode == "no-recording") {
        require(stream_alloc(16, 256) == UINT64_MAX && allocation_calls == 0, "absent recording authorizes write");
    } else if (mode.starts_with("initial-")) {
        fail_buffer = mode == "initial-buffer", fail_map = mode == "initial-map", fail_stream_commit = mode == "initial-commit";
        begin();
        require(res[0].streams.empty() && !cur->stream && !cur->mapped && cur->size == 0, "incomplete initial stream published");
        // (the slot's simulated-turf readback is no stream: made before them, kept when only the stream fails)
        require(stream_alloc(16, 256) == UINT64_MAX && buffers.size() == (res[0].sim_turf_readback ? 1u : 0u) &&
                (!res[0].sim_turf_readback || buffers.count(res[0].sim_turf_readback)),
                "missing initial stream authorizes write/leaks");
        fail_buffer = fail_map = fail_stream_commit = false;
        begin(0, 2), copied(31, 17);
        require(res[0].streams.size() == 1, "initial retry must create exactly one owned stream");
    } else if (mode == "pool-retry") {
        fail_pool = true;
        begin();
        const auto first = cur->stream;
        require(!bind_tail() && !invalid_pool_calls, "null initial pool reached Vulkan");
        begin(0, 2);
        require(res[0].streams.size() == 1 && cur->stream == first, "pool retry duplicated/replaced stream");
        fail_pool = false;
        begin(0, 3);
        require(bind_tail(), "pool retry did not recover");
        copied(63, 51);
    } else if (mode == "parallel") {   // (each thread its own slot)
        const auto worker = [](int slot, size_t n) {
            begin(slot);
            std::vector<uint8_t> input(n, 17);
            require(stream_copy(input.data(), input.size()).buffer != VK_NULL_HANDLE, "worker copy");
        };
        std::thread a(worker, 0, 31), b(worker, 1, 63);
        a.join(), b.join();
        require(res.size() == 2 && res[0].stream != res[1].stream, "worker slot ownership");
    } else {
        begin(), copied(127, 23);
        const auto old = cur->stream;
        const auto used = cur->used;
        const auto count = buffers.size();
        if (mode == "bank-same") {
            NvnState state;
            state.ssbo_gen[0] = 1;
            const auto first = cached_bank(state, Stage{});
            state.ssbo_gen[0] = 2, state.bind_gen = 2, state.grid[0] = 7;
            const auto second = cached_bank(state, Stage{});
            const int fills = bank_fills;
            const auto third = cached_bank(state, Stage{});
            require(first.buffer == second.buffer && first.offset == second.offset && third.buffer == first.buffer && bank_fills == fills,
                    "identical bank must retain its binding and cache the new generation");
        } else if (mode == "bank-retry") {
            NvnState state;
            state.ssbo_gen[0] = 1;
            const auto first = cached_bank(state, Stage{});
            require(first.buffer, "initial shader bank");
            if (const auto rest = cur->size - ((cur->used + 255) & ~255ull)) copied((size_t)rest, 91);   // (the change must grow it)
            state.ssbo_gen[0] = 2, state.bind_gen = 2, state.value = 29, fail_buffer = true;
            require(!cached_bank(state, Stage{}).buffer, "failed shader-bank allocation accepted");
            fail_buffer = false;
            const auto retry = cached_bank(state, Stage{});
            require(retry.buffer, "shader bank retry did not recover");
            const auto& bytes = buffers.at(retry.buffer).bytes;
            require(std::all_of(bytes.begin() + retry.offset, bytes.begin() + retry.offset + retry.range, [](uint8_t v) { return v == 29; }),
                    "bank retry returned stale shader bytes");
            require(buffers.at(first.buffer).bytes[first.offset] == 17, "old shader bank binding lost");
        } else if (mode.starts_with("growth-")) {
            fail_buffer = mode == "growth-buffer", fail_map = mode == "growth-map", fail_stream_commit = mode == "growth-commit";
            std::vector<uint8_t> input(4096, 9);
            require(!stream_copy(input.data(), input.size()).buffer, "failed growth accepted");
            require(cur->stream == old && cur->used == used && cur->si == 0 && buffers.size() == count && stream_extra == 0 && stream_grown == 0,
                    "failed growth changed ownership/cursor/counters");
            fail_buffer = fail_map = fail_stream_commit = false;
            copied(4096, 9), copied(1100000, 7);
            require(cur->si == 2 && buffers.count(old) && stream_grown == 2, "growth retry retains old bindings");
        } else if (mode == "overflow" || mode == "rounding" || mode.starts_with("alignment-")) {
            const auto calls = allocation_calls;
            const uint64_t n = mode == "overflow" ? UINT64_MAX : mode == "rounding" ? UINT64_MAX - 1024 : 16;
            const uint64_t align = mode == "alignment-zero" ? 0 : mode == "alignment-three" ? 3 : 256;
            require(stream_alloc(n, align) == UINT64_MAX && cur->stream == old && cur->used == used && allocation_calls == calls,
                    "invalid/overflow range changed or admitted");
        } else if (mode == "retention" || mode == "reuse") {
            copied(4096, 91);
            const auto grown = cur->stream;
            begin(0, 2);
            require(cur->stream == old && cur->used == 0 && cur->streams.size() == 2, "recording reuse reset");
            copied(4096, 73);
            require(cur->stream == grown && buffers.size() == count + 1, "cached grown stream reuse");
            if (mode == "retention") {
                for (int i = 0; i < 121; ++i) begin(0, uint64_t(i + 3));
                require(cur->streams.size() == 1 && !buffers.count(grown) && stream_extra == 0, "idle grown stream retirement");
            }
        } else if (mode == "descriptor-retained") {
            fail_sets = 1;
            require(bind_tail() && cur->extra.size() == 1 && pools_extra == 1, "first extra pool, counted");
            const auto retained = cur->extra[0];
            const auto before = pools.size();
            fail_sets = 2;
            require(!bind_tail(), "second pool allocation failure");
            require(cur->extra.size() == 1 && cur->extra[0] == retained && pools.count(retained) && pools.size() == before,
                    "rollback destroyed or displaced a retained pool");
            require(pools_extra == 1, "a pool that could not be kept is counted as made");
            require(bind_tail() && cur->extra.size() == 1, "retained pool could not retry");
        } else if (mode.starts_with("descriptor-")) {
            const auto before = pools.size();
            fail_sets = mode == "descriptor-set" ? 2 : 1, fail_pool = mode == "descriptor-pool", fail_pool_commit = mode == "descriptor-commit";
            require(!bind_tail() && !updates && !binds && !invalid_pool_calls, "failed descriptor allocation updated/bound/invalid pool");
            require(cur->extra.empty() && pools.size() == before, "failed descriptor pool ownership retained/leaked");
            fail_pool = fail_pool_commit = false, fail_sets = 1;
            require(bind_tail() && cur->extra.size() == 1 && updates == 1 && binds == 1, "descriptor retry did not recover");
        } else if (mode == "healthy") {
            require(bind_tail() && cur->extra.empty() && updates == 1 && binds == 1, "healthy primary descriptor binding");
            copied(17, 51);
            require(cur->stream == old && cur->used == 273, "alignment/prefix preservation");
        } else {
            require(false, "unknown case");
        }
    }
    require(!invalid_pool_calls, "invalid pool call escaped");
    cleanup();
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("a recording's streams and descriptor pools under failed allocations") {
    for (const char* c : {"healthy", "no-recording", "initial-buffer", "initial-map", "initial-commit", "pool-retry", "parallel",
                          "growth-buffer", "growth-map", "growth-commit", "overflow", "rounding", "alignment-zero", "alignment-three",
                          "reuse", "retention", "descriptor-pool", "descriptor-set", "descriptor-commit", "descriptor-retained",
                          "bank-retry", "bank-same"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
