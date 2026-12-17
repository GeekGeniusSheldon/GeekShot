// The compute fallback's records area holds the floor grass at the Grass distance's 4x (#1877): the blades' program (records
// of 22 words) draws every record its 7-word partner does, with the real MeshFallbackFit; and the real fallback_buffers_of
// (vk_draw.cpp, cut) makes the records buffer that area needs, with the attribute pool and the shared warp's counters.
#include "self_run.h"
#include "std_all.h"
#include <stdexcept>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
namespace SPV = Shader::Backend::SPIRV;

// (stand-ins for what fallback_buffers_of calls: a buffer is a number, its size remembered)
using VkBuffer = uint64_t;
using VkBufferUsageFlags = uint32_t;
struct Allocation { unsigned id = 0; };
using VmaAllocation = Allocation*;
constexpr VkBuffer VK_NULL_HANDLE = 0;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 1;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_TRANSFER_DST_BIT = 2;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 4;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT = 8;
constexpr VkBufferUsageFlags VK_BUFFER_USAGE_TRANSFER_SRC_BIT = 16;
constexpr int VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 1;
struct VkBufferDeviceAddressInfo { int sType; VkBuffer buffer = 0; };
struct { int device = 1; } dev;
struct Program {
    uint32_t fallback_vertices_per_workgroup = 96 * 3;
    uint32_t fallback_record_words = 22;
    uint32_t fallback_payload_words = 32;
    uint32_t fallback_task_threads = 32;
    bool fallback_task = true;
};
static std::vector<uint64_t> made;   // (each buffer's size, in the order made)
static bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool, VkBuffer& buffer, VmaAllocation& allocation, void**,
                          bool = false, uint64_t min_align = 0) {
    static Allocation allocations[16];
    if (made.size() >= 15) return false;
    // (the records buffer is the one carrying the indirect header: its allocation must keep demanding 16, the base half of
    // the packed4 vectors' Aligned-16 promise; the payload keeps the header's default of no request)
    if ((usage & VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT) && min_align != 16) throw std::runtime_error("records base alignment");
    made.push_back(size);
    buffer = made.size();
    allocation = &allocations[made.size()];
    return true;
}
[[maybe_unused]] static void logf(const char*, ...) {}   // (the rejected-base note; the fixture reads outcome through the returns)
[[maybe_unused]] static void destroy_buffer(VkBuffer, VmaAllocation) {}
static uint64_t vkGetBufferDeviceAddress(int, const VkBufferDeviceAddressInfo* info) { return info->buffer << 32; }
// (MeshCountDraws: the records area's growth, mesh_area.h: here it stays the fixed area, MESH_FALLBACK_RECORD_WORDS, the census has
// no need and no allowance is known, so no growth is tried)
template <class... T> void logf(const char*, T...) {}
namespace mesh_area {
uint64_t words_for(uint64_t) { return SPV::MESH_FALLBACK_RECORD_WORDS; }
uint64_t words_within(uint64_t, uint64_t, uint64_t) { return SPV::MESH_FALLBACK_RECORD_WORDS; }
bool affordable(uint64_t, uint64_t, uint64_t) { return false; }
}
uint64_t mesh_area_need() { return 0; }
uint64_t fallback_records_most_bytes() { return 0; }   // (the device's largest buffer: unknown)
std::atomic<bool> mesh_area_held{false};
uint64_t texture_frame_no() { return 1; }   // (the growth's cooldown: no growth is tried here)
bool vram_usage(uint64_t* used, uint64_t* allowed, uint64_t* = nullptr) { return *used = 0, *allowed = 0, false; }
uint32_t mesh_fallback_layout() { return static_cast<uint32_t>(SPV::MeshFallbackLayout::Aos); }
#include "cut/fallback_capacity_buffers.inc"
namespace {
void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
/// The records a program's draw counts after workgroups taking `taken` records each, up to `load` in all (the last one what
/// is left), take theirs from the area one after another: a workgroup's are written and drawn only where all of them fit, as
/// MeshFallbackEpilogue's atomic add and its test (base <= fit && taken <= fit - base), fit the area's words (the header's) over
/// a record's words (emit_spirv_mesh.cpp FallbackFit)
uint64_t Drawn(uint32_t words, uint64_t load, uint32_t taken, uint64_t area = SPV::MESH_FALLBACK_RECORD_WORDS) {
    const uint64_t fit{area / words};
    uint64_t alloc{0}, drawn{0};
    for (uint64_t left = load; left; ) {
        const uint32_t t{static_cast<uint32_t>(left < taken ? left : taken)};
        left -= t;
        const uint64_t base{alloc};
        alloc += t;
        if (base <= fit && t <= fit - base) drawn += t;
    }
    return drawn;
}
constexpr uint32_t kBladeWords = 22;     // (739acd678ae08655: 21 vertex lines and the record's valid word)
constexpr uint32_t kPartnerWords = 7;    // (a6a688bae3c9b80c: 6 vertex lines and the valid word)
constexpr uint32_t kWorkgroup = 96 * 3;  // (a full meshlet: 96 triangles, a record a corner)
void GrassPair(uint64_t load) {
    const uint64_t blades{Drawn(kBladeWords, load, kWorkgroup)}, partner{Drawn(kPartnerWords, load, kWorkgroup)};
    Require(partner == load, "the 7-word program dropped records");
    Require(blades == partner, "the 22-word program draws fewer records than its partner: the blades are drawn white");
}
/// The simulated turf at its max preset (2026-12-16, the census on the compute path in Hyrule Field: the most a draw needed was
/// 92500188 words of area): on the first area its colour program's records past the fit were cut while its depth partner drew
/// them, and those blades drew white (and the river with them). The area grows to that need: mesh_area.h words_for, 128M words
/// (tests/mesh_area_test.cpp), where both programs draw every record. (A 22-word colour record stands for the turf's.)
void TurfMax() {
    constexpr uint64_t kNeed = 92500188, load = kNeed / kBladeWords, grown = 128ull << 20;
    Require(Drawn(kBladeWords, load, kWorkgroup) < Drawn(kPartnerWords, load, kWorkgroup),
            "the first area holds the turf's colour records: no longer the load the census measured");
    Require(Drawn(kBladeWords, load, kWorkgroup, grown) == load, "the grown area cut the turf's colour records: blades drawn white");
    Require(Drawn(kPartnerWords, load, kWorkgroup, grown) == load, "the grown area cut the turf's depth records");
}
/// The far trees from Death Mountain's summit (#3920): their programs (3cb76827, 4f0c0b40, task workgroups of 32) draw
/// indirect, 2671 to 2896 task workgroups a frame (read back from the GPU), which the CPU cannot split. Every one of them
/// needs its payload room (and the task stage keeps as many, tests/recompiler/mesh_fallback.cpp); with room for 2048 the
/// rest were left out, a different set each frame as the game's culled list changes order, and the trees blinked
constexpr uint32_t kSummitTaskGroups = 2896;
void FarTrees(uint32_t payload_words) {
    Program p;
    p.fallback_task_threads = 32;
    p.fallback_payload_words = payload_words;
    FallbackBuffers* out = nullptr;
    Require(fallback_buffers_of(p, out) && out && out->payload, "fallback_buffers_of refused the payload buffer");
    const uint64_t map{uint64_t{SPV::MESH_FALLBACK_CAPACITY} * 4};
    const uint64_t room{out->payload_bytes > map ? (out->payload_bytes - map) / (uint64_t{payload_words} * 4) : 0};
    Require(room >= kSummitTaskGroups, "the payload buffer holds " + std::to_string(room) + " task workgroups' payloads past the "
                                       "map; the far trees from the summit ask for " + std::to_string(kSummitTaskGroups));
    // (and every task workgroup the task stage keeps, MeshFallbackTaskGroups (TaskEpilogue's test), has its whole payload in
    // the buffer, past the map and the count of meshlets left out: the last one kept writes no further than the buffer's end)
    const uint32_t kept{SPV::MeshFallbackTaskGroups(32, payload_words)};
    Require(kept >= kSummitTaskGroups, "the task stage keeps " + std::to_string(kept) + " task workgroups of 32 threads; the far "
                                       "trees from the summit ask for " + std::to_string(kSummitTaskGroups));
    const uint64_t last_end{(uint64_t{SPV::MESH_FALLBACK_PAYLOAD_BASE} + uint64_t{kept} * payload_words) * 4};
    Require(out->payload_bytes >= last_end, "the payload buffer is " + std::to_string(out->payload_bytes) + " bytes; the last task "
                                            "workgroup the task stage keeps writes up to " + std::to_string(last_end));
    Require(uint64_t{SPV::MESH_FALLBACK_PAYLOAD_BASE} > SPV::MESH_FALLBACK_DROPPED_WORD &&
                SPV::MESH_FALLBACK_DROPPED_WORD >= SPV::MESH_FALLBACK_CAPACITY,
            "the count of meshlets left out overlaps the map or the payloads");
    // (a recording thread's payload stays a few tens of MB at most, as the records area does: not sized for every workgroup
    // a dispatch could reach)
    Require(out->payload_bytes <= (40ull << 20), "the payload buffer is " + std::to_string(out->payload_bytes >> 20) + " MB");
}
void Buffers(bool pool, bool warp) {
    SPV::mesh_fallback_global_attributes = pool;
    SPV::mesh_fallback_shared_warp = warp;
    for (const uint32_t words : {kBladeWords, kPartnerWords}) {
        Program p;
        p.fallback_record_words = words;
        FallbackBuffers* out = nullptr;
        Require(fallback_buffers_of(p, out) && out && out->records_address, "fallback_buffers_of refused the records buffer");
        const uint64_t area{(uint64_t{SPV::MESH_FALLBACK_HEADER_WORDS} + uint64_t{SPV::MeshFallbackFit(words)} * words) * 4};
        Require(out->records_bytes >= area, "the records buffer is smaller than the area the programs write");
        const uint64_t counters{SPV::MeshFallbackCounters() ? SPV::WARP_COUNTER_BYTES : 0u};
        Require(out->records_bytes >= SPV::MeshFallbackRecordsBytes() + counters,
                "the records buffer has no room for the pool or the counters past the records");
    }
}
} // namespace
static int run_case(const std::string& name) {
    try {
        if (name == "grass_pair_measured") GrassPair(1023009);   // (a6a6's most a frame at 4x, standing in the field)
        else if (name == "grass_pair_cap") GrassPair(1290000);   // (the most #1877's caps let through: extrapolated)
        else if (name == "turf_max") TurfMax();                  // (the turf's colour programs at its max: the grown area)
        else if (name == "far_trees_one_line") FarTrees(32);     // (a payload of one 128-byte line)
        else if (name == "far_trees_25_lines") FarTrees(800);    // (25 lines: the size MESH_FALLBACK_CAPACITY's note measured)
        else Buffers(name.find("pool") != std::string::npos, name.find("warp") != std::string::npos);
        return 0;
    } catch (const std::exception& e) {
        std::printf("%s", e.what());
        return 1;
    }
}

TEST_CASE("the grass pair, and the records buffer with the pool and the counters off and on") {   // (one process a case)
    for (const char* c : {"grass_pair_measured", "grass_pair_cap", "turf_max", "buffers", "buffers_pool", "buffers_warp", "buffers_pool_warp"}) {
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
    }
}

TEST_CASE("an indirect task draw of the summit's far trees keeps every task workgroup (#3920)") {   // (one process a case)
    for (const char* c : {"far_trees_one_line", "far_trees_25_lines"}) {
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
    }
}
LS_SELF_MAIN(run_case)
