// A recording thread's mesh fallback buffers (vk_draw.cpp, cut): authored allocation and address failures clean up
// what was made, a retry recovers, RX_VK_FALLBACK_OVERLAP's outgrown slot payloads are retired (#1383). One process a case.
#include "self_run.h"
#include "std_all.h"
#include <array>
#include <stdexcept>
#include "fallback_overlap.h"   // (kSlotTaskGroups: a slot's payload room)
using VkBuffer = uint64_t;
using VkBufferUsageFlags = uint32_t;
struct Allocation { unsigned id = 0; };
using VmaAllocation = Allocation*;
constexpr VkBuffer VK_NULL_HANDLE = 0;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 1;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_TRANSFER_DST_BIT = 2;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 4;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT = 8;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_TRANSFER_SRC_BIT = 16;   // (MeshCountDraws: the records are copied from)
constexpr int VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 1;
struct VkBufferDeviceAddressInfo { int sType; VkBuffer buffer = 0; };
struct { int device = 1; } dev;
namespace Shader::Backend::SPIRV {
constexpr uint64_t MESH_FALLBACK_CAPACITY = 5, MESH_FALLBACK_HEADER_WORDS = 8, MESH_FALLBACK_RECORD_WORDS = 16;
// (emit_spirv.h's payload layout, small: the map's 5 words, the meshlets left out, a payload a task workgroup from word 8; a
// draw keeps the slots' task workgroups, rounded up)
constexpr uint64_t MESH_FALLBACK_PAYLOAD_BASE = 8;
constexpr uint64_t MeshFallbackPayloadBytes(uint32_t threads, uint32_t payload_words) {
    return (MESH_FALLBACK_PAYLOAD_BASE + (MESH_FALLBACK_CAPACITY + threads - 1) / threads * payload_words) * 4;
}
// (mma_layout.h mesh_fallback_global_attributes: the records buffer then holds the attribute regions' pool past the records)
constexpr uint64_t MESH_FALLBACK_POOL_OFFSET = 128, MESH_FALLBACK_POOL_BYTES = 64;
constexpr uint64_t MESH_FALLBACK_RECORDS_LIMIT = 1024;   // (the largest records buffer made: these all fit)
inline bool mesh_fallback_global_attributes = false;
// (mma_layout.h mesh_fallback_shared_warp: its counters past the records, or past the pool; the pool's own wait counts there too)
constexpr uint64_t WARP_COUNTER_BYTES = 16;
inline bool mesh_fallback_shared_warp = false;
inline bool MeshFallbackCounters() { return mesh_fallback_shared_warp || mesh_fallback_global_attributes; }
// (emit_spirv.h MeshFallbackLayout: the host keeps the fixed area for the line-after-line layout, which is addressed from it)
enum class MeshFallbackLayout : uint32_t { Aos = 0, Soa = 1 };
}
inline uint32_t mesh_fallback_layout() { return static_cast<uint32_t>(Shader::Backend::SPIRV::MeshFallbackLayout::Aos); }
// (MeshCountDraws: the records area grows on demand, mesh_area.h. Its rule here, small: the first area (MESH_FALLBACK_RECORD_WORDS)
// up to a need of it, else four times it; the census's need (need_words) is 0, so the first area, unless a case sets it; the
// allowance is unknown (no growth) unless a case says it holds any; the frame for the growth's cooldown is frame_now)
static uint64_t need_words = 0, frame_now = 1;
static bool allowance_known = false;
static unsigned vram_asks = 0;   // (how often the allowance was asked)
namespace mesh_area {
uint64_t words_for(uint64_t need) {
    return need <= Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS ? Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS
                                                                      : Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS * 4;
}
uint64_t words_within(uint64_t, uint64_t, uint64_t) { return Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS * 64; }
bool affordable(uint64_t, uint64_t, uint64_t allowed) { return allowed != 0; }
}
uint64_t mesh_area_need() { return need_words; }
uint64_t fallback_records_most_bytes() { return 0; }   // (the device's largest buffer: unknown)
std::atomic<bool> mesh_area_held{false};
bool vram_usage(uint64_t* used, uint64_t* allowed, uint64_t* = nullptr) {
    ++vram_asks;
    *used = 0, *allowed = allowance_known ? (1ull << 40) : 0;
    return allowance_known;
}
static uint64_t texture_frame_no() { return frame_now; }
void logf(const char*, ...) {}
struct Program {
    uint32_t fallback_vertices_per_workgroup = 3;
    uint32_t fallback_record_words = 4;
    uint32_t fallback_payload_words = 2;
    uint32_t fallback_task_threads = 2;
    bool fallback_task = true;
};
static std::array<Allocation, 16> allocations;
static Allocation poison;
static std::unordered_map<VkBuffer, VmaAllocation> live;
static unsigned create_calls, destroy_calls, address_calls;
static unsigned fail_create, zero_address, crooked_address;
static VkBufferUsageFlags records_usage;   // (the first buffer made: the records)
static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
static bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool,
                          VkBuffer& buffer, VmaAllocation& allocation, void**, bool = false, uint64_t min_align = 0) {
    // (the records buffer is the one carrying the indirect header: its allocation must keep demanding 16, the base
    // half of the packed4 vectors' Aligned-16 promise; the payload keeps the header's default of no request)
    require(!(usage & VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) || min_align == 16,
            "the records allocation no longer demands 16-byte alignment");
    require(size != 0, "fixture received a zero allocation size");
    ++create_calls;
    if (create_calls == 1) records_usage = usage;
    if (create_calls == fail_create) {
        // An output written on failure must never be treated as a confirmed allocation.
        buffer = 0xffff;
        allocation = &poison;
        return false;
    }
    require(create_calls < allocations.size(), "fixture allocation limit");
    buffer = create_calls;
    allocation = &allocations[create_calls];
    allocation->id = create_calls;
    require(live.emplace(buffer, allocation).second, "duplicate mock handle");
    return true;
}
[[maybe_unused]] static void destroy_buffer(VkBuffer buffer, VmaAllocation allocation) {
    const auto it = live.find(buffer);
    require(it != live.end() && it->second == allocation,
            "destroyed an unconfirmed or already-destroyed allocation");
    ++destroy_calls;
    live.erase(it);
}
static uint64_t vkGetBufferDeviceAddress(int device, const VkBufferDeviceAddressInfo* info) {
    require(device == 1 && info->sType == VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            "invalid authored BDA request");
    require(live.contains(info->buffer), "queried an unconfirmed allocation");
    if (++address_calls == zero_address) return 0;
    if (address_calls == crooked_address) return info->buffer * 4096 + 4;   // (a base VMA placed at a 4-mod-16 offset)
    return info->buffer * 4096;
}

// (the timeline, for the slot payloads' retirement: the value a recording completes at, and the one completed)
static std::atomic<uint64_t> retire_value{0}, completed_value{0};
[[maybe_unused]] static uint64_t vk_retirement_value() { return retire_value; }
[[maybe_unused]] static uint64_t vk_timeline_completed() { return completed_value; }
#include "cut/fallback_buffers.inc"

// (the buffers are a recording thread's, not a program's (#1383): a failure is not remembered, the next draw tries again, and
// with the injected failure spent that try succeeds; an invalid program still allocates nothing)
static void no_retry(const Program& p, FallbackBuffers*& out) {
    const auto calls = create_calls;
    const bool ok = fallback_buffers_of(p, out);
    if (!p.fallback_record_words || !p.fallback_vertices_per_workgroup)
        require(!ok && create_calls == calls, "an invalid program allocated on a retry");
    else
        require(ok && out && out->records_address, "a retry after a failure did not recover");
}
static void cleaned(const Program& p, unsigned expected_destroyed) {
    require(live.empty(), "failed initialization retained a successfully created buffer");
    require(destroy_calls == expected_destroyed, "wrong confirmed-allocation cleanup count");
    (void)p;
    require(fallback_buffers().empty(), "a failed pair was kept for later draws");
}
static void success_reuse(bool task) {
    Program p;
    p.fallback_task = task;
    FallbackBuffers* out = nullptr;
    require(fallback_buffers_of(p, out), "valid initialization failed");
    require(out && out->records_address, "successful result incomplete");
    require(out->records_bytes == 96, "expected a fixed record arena with an indirect command header");
    require(live.size() == (task ? 2u : 1u) && destroy_calls == 0,
            "successful allocations were destroyed");
    if (task) {
        require(out->payload_address != 0, "successful payload address missing");
        require(out->payload_bytes == 56, "expected a slot map and a payload for each task group, including a partial last group");
    }
    const auto calls = create_calls;
    auto* same = out;
    require(fallback_buffers_of(p, out) && out == same && create_calls == calls,
            "successful reuse changed");
}
#ifdef FALLBACK_SLOTS
// (RX_VK_FALLBACK_OVERLAP's slots past a batch's first: one payload each beside slot 0's records. One outgrown is retired at the
// recording that made its successor, a thread's last ones when the thread ends, at the value each was last used at; each is
// destroyed once the timeline has passed it, and slot 0's records, which they share, never are)
static bool retired_has(VkBuffer payload, uint64_t after) {
    std::lock_guard lk(fallback_retired_mu);
    for (const FallbackRetired& r : fallback_retired())
        if (r.buf == payload) return r.after == after;
    return false;
}
static void slot_case(const std::string& name) {
    Program p;
    if (name == "slot_growth_retires") {
        retire_value = 5;
        FallbackBuffers* out = nullptr;
        require(fallback_slot_buffers_of(p, out, 1) && out && out->payload, "a slot's payload was not made");
        const VkBuffer records = out->records, small = out->payload;
        require(out->payload_bytes == (8 + fallback_overlap::kSlotTaskGroups * 2) * 4,
                "a slot's payload is not the map and kSlotTaskGroups task workgroups' payloads");
        const auto calls = create_calls;
        require(fallback_slot_buffers_of(p, out, 1) && out->payload == small && create_calls == calls, "a slot was made again");
        Program big = p;
        big.fallback_payload_words = 8;   // (outgrows it: the next recording)
        retire_value = 6;
        require(fallback_slot_buffers_of(big, out, 1) && out && out->payload != small && out->records == records,
                "a grown slot did not take a bigger payload beside slot 0's records");
        require(fallback_slot_buffers().slot.size() == 1, "a slot holds more than one payload");
        require(live.contains(small) && retired_has(small, 6),
                "the outgrown payload was not retired at the recording that last used it, or was destroyed while it may be read");
        completed_value = 5;
        fallback_slot_reap();
        require(live.contains(small), "the outgrown payload was destroyed before its last recording completed");
        completed_value = 6;
        fallback_slot_reap();
        require(!live.contains(small) && live.contains(records) && fallback_retired().empty(),
                "the outgrown payload was not destroyed once its recording completed, or slot 0's records went with it");
    } else {
        // (a recording thread that ends, as with synchronous replay: its slots' payloads go to the list, not with the thread)
        VkBuffer records = 0, slot1 = 0, slot2 = 0;
        std::thread t([&] {
            retire_value = 7;
            FallbackBuffers* out = nullptr;
            require(fallback_slot_buffers_of(p, out, 1) && out->payload, "slot 1's payload was not made");
            slot1 = out->payload, records = out->records;
            require(fallback_slot_buffers_of(p, out, 2) && out->payload, "slot 2's payload was not made");
            slot2 = out->payload;
            retire_value = 8;
            require(fallback_slot_buffers_of(p, out, 2) && out->payload == slot2, "slot 2 was made again");
        });
        t.join();
        require(slot1 && slot2 && slot1 != slot2 && live.contains(slot1) && live.contains(slot2),
                "a thread's slot payloads were destroyed as it ended, while the GPU may still read them");
        require(retired_has(slot1, 7) && retired_has(slot2, 8),
                "a thread's slot payloads were not retired at the last recording that used each, as it ended");
        completed_value = 7;
        fallback_slot_reap();
        require(!live.contains(slot1) && live.contains(slot2), "the retired payloads were not destroyed each at its own value");
        completed_value = 8;
        fallback_slot_reap();
        require(!live.contains(slot2) && live.contains(records) && fallback_retired().empty(),
                "a thread's last slot payload stayed, or slot 0's records went with it");
    }
}
#endif
static void run(const std::string& name) {
    Program p;
    FallbackBuffers* out = nullptr;
    if (name == "initial_allocation_failure") {
        fail_create = 1;
        require(!fallback_buffers_of(p, out), "first allocation failure was accepted");
        require(!out && live.empty() && destroy_calls == 0, "unconfirmed first output was destroyed");
        no_retry(p, out);
    } else if (name == "payload_allocation_failure") {
        fail_create = 2;
        require(!fallback_buffers_of(p, out), "payload allocation failure was accepted");
        require(!out, "failed result was published");
        cleaned(p, 1);
        no_retry(p, out);
    } else if (name == "records_address_zero") {
        zero_address = 1;
        require(!fallback_buffers_of(p, out), "zero records address was accepted");
        require(!out, "zero-address result was published");
        cleaned(p, 1);   // (the payload is not made once the records have no address)
        no_retry(p, out);
    } else if (name == "records_address_crooked") {
        // (#1477 CS-1: a records base that is not a multiple of 16 breaks the packed4 vectors' Aligned-16 promise: the
        // draw is left out like any other impossible case, the buffer is destroyed, the next draw tries again)
        crooked_address = 1;
        require(!fallback_buffers_of(p, out), "a 4-mod-16 records address was accepted");
        require(!out, "crooked-address result was published");
        cleaned(p, 1);
        no_retry(p, out);
    } else if (name == "aligned_base_shared_on_growth") {
        // (the reuse conditions hold across growth: the shared records base is the first one, still 16-aligned. The
        // first set's pointer must not be read after the second call: sets.push_back can move the vector)
        require(fallback_buffers_of(p, out), "first task pair failed");
        const VkBuffer records = out->records;
        const uint64_t base = out->records_address, payload_bytes = out->payload_bytes;
        require(!(base & 15), "a fresh records base is not 16-aligned");
        Program big = p;
        big.fallback_payload_words = 40;   // (a bigger payload than the first pair's: records go with it, shared)
        FallbackBuffers* grown = nullptr;
        require(fallback_buffers_of(big, grown), "payload growth failed");
        require(grown->records == records && grown->records_address == base && !(grown->records_address & 15),
                "the shared records base is not the first 16-aligned one");
        require(grown->payload_bytes > payload_bytes, "growth did not make a bigger payload");
    } else if (name == "records_only_address_zero") {
        p.fallback_task = false;
        zero_address = 1;
        require(!fallback_buffers_of(p, out), "zero records-only address was accepted");
        cleaned(p, 1);
        no_retry(p, out);
    } else if (name == "payload_address_zero") {
        zero_address = 2;
        require(!fallback_buffers_of(p, out), "zero required payload address was accepted");
        require(!out, "zero-payload result was published");
        cleaned(p, 2);
        no_retry(p, out);
    } else if (name == "records_only_success") {
        success_reuse(false);
    } else if (name == "task_success") {
        success_reuse(true);
    } else if (name == "pool_records") {
        // (the attribute regions' pool: the records buffer reaches its end, then the counters its wait counts in; the payload as
        // without it)
        Shader::Backend::SPIRV::mesh_fallback_global_attributes = true;
        require(fallback_buffers_of(p, out) && out && out->records_address, "initialization with the pool failed");
        require(out->records_bytes == 128 + 64 + 16, "the records buffer does not hold the pool, and its counters, past the records");
        require(out->payload_bytes == 56, "the pool changed the payload buffer");
        require(records_usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "the pool's counters cannot be copied out of the records");
    } else if (name == "warp_counters" || name == "warp_counters_pool") {
        // (the shared warp's counters: right past the records' regular end, with the pool or without, and the buffer a copy's source)
        Shader::Backend::SPIRV::mesh_fallback_shared_warp = true;
        Shader::Backend::SPIRV::mesh_fallback_global_attributes = name == "warp_counters_pool";
        require(fallback_buffers_of(p, out) && out && out->records_address, "initialization with the shared warp failed");
        require(out->records_bytes == (name == "warp_counters_pool" ? 128 + 64 : 96) + 16,
                "the records buffer has no room for the shared warp's counters");
        require(!out->warp_counters_cleared, "a new records buffer's counters count as cleared");
        require(records_usage & VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "the counters cannot be copied out of the records");
        require(out->payload_bytes == 56, "the shared warp changed the payload buffer");
    } else if (name == "invalid_program") {
        p.fallback_record_words = 0;
        require(!fallback_buffers_of(p, out), "invalid program was accepted");
        require(!out && create_calls == 0 && destroy_calls == 0, "invalid program allocated resources");
        no_retry(p, out);
    } else if (name == "program_isolation") {
        fail_create = 2;
        require(!fallback_buffers_of(p, out), "first program payload failure was accepted");
        cleaned(p, 1);
        Program next;
        require(fallback_buffers_of(next, out) && out && out->records_address, "another program inherited failure");
        require(live.size() == 2 && destroy_calls == 1, "another program's buffers were freed or leaked");
    } else if (name == "payload_growth_keeps_records") {
        // (the record arena is the same size for every program: a program whose payloads need more takes a bigger payload
        // buffer, and the records it has already)
        require(fallback_buffers_of(p, out) && out && out->payload_bytes == 56 && create_calls == 2, "first program's pair");
        const VkBuffer records = out->records;
        const uint64_t records_address = out->records_address;
        Program bigger;
        bigger.fallback_payload_words = 8;
        require(fallback_buffers_of(bigger, out) && out && out->payload_bytes == 128, "a bigger payload was not made");
        require(out->records == records && out->records_address == records_address && create_calls == 3 && live.size() == 3,
                "a bigger payload made another record arena");
        const auto calls = create_calls;
        require(fallback_buffers_of(p, out) && out->payload_bytes == 128 && create_calls == calls, "the smaller program made more");
    } else if (name == "shared_records_payload_failure") {
        // (a growth step that shares the record arena and then cannot make its payload: its create fails, and on a retry its
        // address comes back 0. The shared arena must stay, and the set before it still serve. Passes on main trivially, where a
        // growth makes its own arena and never shares; guards that the fix's cleanup leaves a shared arena alone)
        require(fallback_buffers_of(p, out) && out && create_calls == 2 && address_calls == 2, "first program's pair");
        const VkBuffer records = out->records;
        const uint64_t payload_bytes = out->payload_bytes;
        const auto still_usable = [&](const char* why) {
            const auto calls = create_calls;
            require(live.contains(records), why);
            require(fallback_buffers_of(p, out) && out->records == records && out->payload_bytes == payload_bytes &&
                    create_calls == calls, why);
        };
        Program bigger;
        bigger.fallback_payload_words = 8;
        fail_create = 3;
        require(!fallback_buffers_of(bigger, out), "a failed payload create was accepted");
        require(live.size() == 2 && destroy_calls == 0, "a failed payload create destroyed the shared record arena");
        still_usable("the set before a failed payload create is gone");
        zero_address = address_calls + 1;   // (the next address asked: the payload's when the arena is shared)
        require(!fallback_buffers_of(bigger, out), "a payload with no address was accepted");
        require(create_calls == 4 && destroy_calls == 1 && live.size() == 2,
                "a payload with no address left a buffer or took the shared record arena");
        still_usable("the set before a payload with no address is gone");
    } else if (name == "grows_to_need") {
        // (#4187: the census's need past the first area makes the records area grow to it on a new thread, the allowance
        // holding it; the stages' fit is then the header's area, MESH_FALLBACK_AREA_WORD, which fallback_record writes from it)
        need_words = 48, allowance_known = true;
        require(fallback_buffers_of(p, out) && out && out->records_address, "a growth to the need failed");
        require(out->area_words == 64 && out->records_bytes == (8 + 64) * 4, "the records area did not grow to the need's size");
        require(!mesh_area_held, "an area that holds the need is held");
        const auto calls = create_calls;
        require(fallback_buffers_of(p, out) && out->area_words == 64 && create_calls == calls, "the grown set was not reused");
    } else if (name == "refused_growth_retries") {
        // (#4187, BeanBot F4: refused by the allowance, the thread keeps the first area, held, and the allowance is not asked again
        // at each draw; after the cooldown (600 frames) it is, and the area grows then)
        need_words = 48;
        require(fallback_buffers_of(p, out) && out && out->area_words == 16, "a refused growth did not keep the first area");
        require(mesh_area_held && vram_asks == 1, "a refused growth is not held, or the allowance was not asked once");
        const VkBuffer first = out->records;
        frame_now += 10;
        require(fallback_buffers_of(p, out) && out->records == first && vram_asks == 1,
                "within the cooldown the allowance was asked again, or another set was taken");
        frame_now += 600, allowance_known = true;
        require(fallback_buffers_of(p, out) && out->area_words == 64 && vram_asks == 2,
                "after the cooldown the growth was not asked again, or not made");
        require(!mesh_area_held, "a grown area that holds the need is still held");
    } else if (name == "grown_records_fail" || name == "grown_records_crooked" || name == "grown_payload_fails") {
        // (#4187, BeanBot F3: a grown pair not made whole, its records, their address or its payload, leaves no buffer of its own and
        // this draw takes the thread's largest set; the growth is held until the cooldown ends)
        require(fallback_buffers_of(p, out) && out && create_calls == 2, "first program's pair");
        const VkBuffer first = out->records;
        need_words = 48, allowance_known = true;
        if (name == "grown_records_fail") fail_create = create_calls + 1;
        else if (name == "grown_records_crooked") crooked_address = address_calls + 1;
        else fail_create = create_calls + 2;   // (the payload: the records' create comes first)
        require(fallback_buffers_of(p, out) && out && out->records == first && out->area_words == 16,
                "a grown pair not made whole did not leave the draw the thread's largest set");
        require(live.size() == 2 && destroy_calls == (name == "grown_records_fail" ? 0u : 1u),
                "a grown pair not made whole left a buffer, or took the set before it");
        require(mesh_area_held, "a growth that failed is not held");
        const auto calls = create_calls;
        require(fallback_buffers_of(p, out) && out->records == first && create_calls == calls,
                "within the cooldown the failed size was asked for again");
        frame_now += 600;
        require(fallback_buffers_of(p, out) && out->area_words == 64, "after the cooldown the growth was not made");
    } else if (name == "slot_growth_retires" || name == "slot_thread_exit_retires") {
#ifdef FALLBACK_SLOTS
        slot_case(name);
#else
        throw std::runtime_error("vk_draw.cpp keeps outgrown slot payloads and a thread's last ones for the session: none retired");
#endif
    } else throw std::runtime_error("unknown authored case");
}
static int run_case(const char* name) {
    try {
        run(name);
        std::printf("PASS %s\n", name);
        return 0;
    } catch (const std::exception& e) {
        std::printf("FAIL %s: %s\n", name, e.what());
        return 1;
    }
}

TEST_CASE("fallback buffers: failures clean up, retries recover, slot payloads retire") {
    for (const char* c : {"initial_allocation_failure", "payload_allocation_failure", "records_address_zero",
                          "records_address_crooked", "aligned_base_shared_on_growth", "records_only_address_zero",
                          "payload_address_zero", "records_only_success", "task_success", "pool_records", "warp_counters",
                          "warp_counters_pool", "invalid_program", "program_isolation", "payload_growth_keeps_records",
                          "shared_records_payload_failure", "grows_to_need", "refused_growth_retries", "grown_records_fail",
                          "grown_records_crooked", "grown_payload_fails"}) {   // (the slot cases: RX_VK_FALLBACK_OVERLAP, gone with MeshBatch)
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CAPTURE(r.out);
        CHECK(r.status == 0);
    }
}
LS_SELF_MAIN(run_case)
