// (longshot, MeshProvoking: reports/2026-11-14-mesh-provoking.md) The mesh fallback's draws through ProvokingFirst's rotation list
// with MeshCountDraws' count draws and growing records area, on the CPU. tests/test_mesh_provoking.py cuts vk_draw.cpp/vk_draw_quirks.* own
// FallbackRotation, fallback_record_count, fallback_record, provoking_rotation, provoking_fallback, provoking_fallback_drawn and
// draw()'s fallback draw into this file and runs them against a model of the GPU: the commands they record act on buffers in order
// (header updates, fills, copies), a dispatch runs its mesh workgroups (in a random order) through emit_spirv_mesh.cpp
// MeshFallbackEpilogue's allocation (one add on the allocator, kept only if base <= fit and taken <= fit - base, the fit the header's
// area word over a record's words, the census of what does not fit), and a draw reads its commands, the bound index list and the
// records it names. Each case is drawn on a device with provokingVertexLast (the reference: drawn as it is, NVN's vertex the last
// corner of each triangle) and on one without (MoltenVK): there, for a triangle program that depends on the provoking vertex, every
// command must draw the reference's triangles with their last corner first, command for command, in a records area grown past the
// first, for single draws and for count draws of N > 1 records; where the renderer's allowance holds the list back, the header's
// area is cut to what the list covers, the reference is drawn on that area, and the census counts every corner not drawn; no index
// is read past the list, a rotated count command's first instance is 0, every command is read inside what was written for it. Lines,
// programs that do not depend on it and the kept cases (no list, no drawIndirectFirstInstance for a single draw) are drawn exactly as
// the reference. No GPU.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "count_draws.h"
#include "mesh_area.h"
#include "provoking.h"

namespace {
int failures = 0;
long long checks = 0;
std::string where;
void expect(bool ok, const std::string& what) {
    checks++;
    if (!ok && failures++ < 25) std::printf("FAIL: %s: %s\n", where.c_str(), what.c_str());
}
uint32_t rng_state = 0x2545F491u;
uint32_t rnd() {
    rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
    return rng_state;
}
}   // namespace

// ---- what the cut code is given: emit_spirv.h's words, the first records area scaled down so that a few workgroups fill it ----
namespace Shader::Backend::SPIRV {
constexpr uint32_t MESH_FALLBACK_CAPACITY = 65535, MESH_FALLBACK_DRAW_WORD = 0, MESH_FALLBACK_ALLOC_WORD = 4,
                   MESH_FALLBACK_DISPATCH_WORD = 5, MESH_FALLBACK_CENSUS_WORD = 8, MESH_FALLBACK_AREA_WORD = 10,
                   MESH_FALLBACK_HEADER_WORDS = 16, MESH_DRAW_ID_PUSH_OFFSET = 76, MESH_FALLBACK_INDIRECT_INPUT_PUSH_OFFSET = 64;
// (the attribute pool, the shared warp's counters and the dropped meshlets' word: never reached here, records_bytes is 0)
constexpr uint64_t MESH_FALLBACK_POOL_OFFSET = 1ull << 40, MESH_FALLBACK_POOL_BYTES = 0, MESH_FALLBACK_POOL_HEADER_BYTES = 0,
                   WARP_COUNTER_BYTES = 0;
constexpr uint32_t MESH_FALLBACK_DROPPED_WORD = 0;
inline bool mesh_fallback_global_attributes = false;
inline bool MeshFallbackCounters() { return false; }
inline uint64_t MeshFallbackRecordsBytes() { return 1ull << 40; }
constexpr uint32_t MESH_FALLBACK_RECORD_WORDS = 240;   // (the first area: 16M words in emit_spirv.h)
}   // namespace Shader::Backend::SPIRV
constexpr uint64_t kFirst = Shader::Backend::SPIRV::MESH_FALLBACK_RECORD_WORDS;

enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
int log_lines = 0, error_lines = 0;
__attribute__((format(printf, 1, 2))) void logf(const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log_lines++;
}
__attribute__((format(printf, 2, 3))) void logf_at(LogLevel level, const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    log_lines++, error_lines += level == log_error;
}

struct {
    bool provoking_vertex = false;
    struct {
        VkBool32 drawIndirectFirstInstance = VK_TRUE, multiDrawIndirect = VK_TRUE;
    } features;
    struct {
        struct {
            uint32_t maxDrawIndirectCount = 4;
        } limits;
    } props;
} dev;
/// vk_draw.cpp's provoking_first() as it reads on macOS (Windows and Linux: false): the device without provokingVertexLast
static bool provoking_first() { return !dev.provoking_vertex; }

// ---- the GPU's buffers, word by word, by handle; the records' corners by who wrote them ----
std::map<uintptr_t, std::vector<uint32_t>> buffers;
uintptr_t next_handle = 0x10000;
VkBuffer make_buffer(uint64_t words, uint32_t fill) {
    const uintptr_t h = next_handle += 0x1000;
    buffers[h].assign(words, fill);
    return reinterpret_cast<VkBuffer>(h);
}
std::vector<uint32_t>& words_of(VkBuffer b) {
    static std::vector<uint32_t> none;
    auto it = buffers.find(reinterpret_cast<uintptr_t>(b));
    expect(it != buffers.end(), "a command names a buffer that does not exist");
    return it != buffers.end() ? it->second : none;
}
struct Rec {   // (a corner of the records area: the record (draw index) and mesh workgroup that wrote it, and which of its corners)
    uint32_t record = 0, group = 0, index = 0;
    bool valid = false;
    bool operator==(const Rec& o) const { return valid == o.valid && record == o.record && group == o.group && index == o.index; }
};
std::vector<Rec> corners_area;

// ---- vk_draw.cpp's own types and state, as the cut code reads them ----
struct Stage {
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
};
struct Program {
    uint64_t key = 0x5150;
    std::vector<Stage> stages;
    bool fallback_task = false;
    uint32_t fallback_task_threads = 32;
    std::vector<VkPipeline> fallback_compute;
    std::atomic<int> compute_state{2};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderStageFlags push_stages = VK_SHADER_STAGE_ALL;
    VkPrimitiveTopology fallback_topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    uint32_t fallback_record_words = 1;
    bool need = true;   // (the fixture's: provoking_need's answer)
};
uint8_t provoking_need(const Program& p) { return p.need ? provoking::kFlat : 0; }
struct DrawArgs {
    bool mesh = true, indexed = false;
    int count = 0, max = 0, stride = 0;
    uint64_t indirect = 0, count_addr = 0;
    int groups[3] = {0, 1, 1};
    uint32_t first_task = 0;
};
struct BufferRef {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0;
    VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct SpanRef {
    uint32_t count = 0;
};
struct SegArenaRef {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0;
    VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
struct FallbackBuffers {
    VkBuffer records = VK_NULL_HANDLE, payload = VK_NULL_HANDLE;
    uint64_t records_address = 0, payload_address = 0;
    uint64_t area_words = 0;
    uint64_t records_bytes = 0;
    bool warp_counters_cleared = false, dropped_cleared = true;
} fb;
std::vector<FallbackBuffers>& fallback_buffers() {
    static std::vector<FallbackBuffers> none;
    return none;
}
void fallback_warp_counters(VkCommandBuffer, FallbackBuffers&) {}
void fallback_dropped(VkCommandBuffer) {}
void mesh_census_copy(VkCommandBuffer);   // (defined after Run: it notes when the census rows were copied)
// (RX_VK_MESH_FB_LAYOUT as vk_shader.cpp reads it: 2 asks Packed4 (packed4; no default asks it), and stage_packed: whether the
// case's program is laid out so, its records its vertex lines alone (no per-primitive lines), the stages' fit the area over one
// word fewer)
uint32_t fb_layout = 1;
bool stage_packed = false;
uint32_t mesh_fallback_layout() { return fb_layout; }
namespace rt {
inline bool on() { return false; }
inline void scene_fallback_recorded(VkCommandBuffer, const Program&) {}
}   // namespace rt
bool gprof_on() { return false; }
struct GprofSpan {
    GprofSpan(VkCommandBuffer, const char*) {}
};
bool fallback_buffers_of(const Program&, FallbackBuffers*& f) {
    f = &fb;
    return true;
}
bool fallback_pipelines_ready(Program&) { return true; }
struct {
    const Program* prog = nullptr;
} desc_writer;
decltype(desc_writer)& dw() { return desc_writer; }
enum MeshLost : int { kLostRecords, kLostRewrite, kLostDescriptors, kLostBuffers, kLostCompiling, kLostRefused, kLostArena, kLostConverted, kLostBind };
int lost = 0;
void mesh_lost(MeshLost) { lost++; }
struct MeshTally {
    std::atomic<int64_t> groups_past{0}, count_dispatches{0};
} mesh_tally;
uint64_t mesh_census_row(const Program&) { return 0; }
namespace perf_lines {
enum class PassEnd : uint8_t { MeshFallback };
inline void why(PassEnd) {}
}   // namespace perf_lines
void end_pass(VkCommandBuffer) {}
void full_barrier(VkCommandBuffer, const char* = "barrier (other)") {}
// (fallback_record's narrow barriers since bda37021b: an order the model's in-order commands keep anyway)
void stage_barrier(VkCommandBuffer, VkPipelineStageFlags2, VkAccessFlags2, VkPipelineStageFlags2, VkAccessFlags2, const char* = nullptr) {}
bool writes_memory(const Program&) { return false; }
void note_pass_start_clean(VkCommandBuffer) {}
bool gpu_span_any() { return false; }
SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
void seg_xfer_refused(const char*, uint64_t, uint64_t, const char*) {}
void seg_gather(VkCommandBuffer, const SpanRef&, const SegArenaRef&, uint64_t) {}
uint64_t fallback_buffer_address(VkBuffer b) { return (uint64_t)reinterpret_cast<uintptr_t>(b) << 12; }
uint32_t mesh_count_word() { return 0; }
uint64_t fallback_count_bytes(const DrawArgs& d) { return (uint64_t)std::max(d.max, 1) * (uint64_t)(d.stride > 0 ? d.stride : 8); }
bool bind_descriptors(VkCommandBuffer, VkPipelineBindPoint, const Program&) { return true; }
void private_memory_bound(VkPipeline, const Program&, bool, int = -1) {}
VkBuffer mesh_conv_buf = VK_NULL_HANDLE;
uint64_t mesh_conv_off = 0;
uint64_t fallback_indirect_input = 0, fallback_payload_address = 0, fallback_records_address = 0;
uint32_t fallback_draw_id = 0;
VkBuffer fallback_draw_records = VK_NULL_HANDLE;
uint64_t fallback_draw_offset = 0;
uint32_t fallback_draw_count = 1;
FallbackBuffers* mesh_batch_slot = nullptr;   // (MeshBatch: no batch here: fallback_record ends the pass itself)
bool mesh_batch_owed = false;

// (the guest's records and count, and where count draws' commands go: the recording's arena, fresh every draw)
constexpr uint64_t kGameRecords = 0x7000000000ull, kGameCount = 0x7100000000ull;
VkBuffer game_records = VK_NULL_HANDLE, game_count = VK_NULL_HANDLE, arena = VK_NULL_HANDLE, dispatch_records = VK_NULL_HANDLE;
uint64_t arena_used = 0;
SegArenaRef commands_taken;
BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool) {
    if (gpu == kGameRecords) return {game_records, 0, size, fallback_buffer_address(game_records)};
    if (gpu == kGameCount) return {game_count, 0, 4, fallback_buffer_address(game_count)};
    expect(false, "a bind of memory the draw does not have");
    return {};
}
SegArenaRef seg_arena_take(uint64_t n, uint64_t align) {
    arena_used = (arena_used + align - 1) / align * align;
    if (arena_used + n > words_of(arena).size() * 4) return {};
    SegArenaRef r{arena, arena_used, n, fallback_buffer_address(arena) + arena_used};
    arena_used += n;
    commands_taken = r;
    return r;
}

// ---- the commands, carried out as the GPU would, in order (a full barrier orders everything here) ----
VkPipeline task_pipeline = reinterpret_cast<VkPipeline>(uintptr_t(0x7A5C)), mesh_pipeline = reinterpret_cast<VkPipeline>(uintptr_t(0x3E54));
VkPipeline bound_pipeline = VK_NULL_HANDLE;
uint32_t pushed_draw_id = 0, record_words = 1;
struct Scenario {   // (per record: its task workgroups (a task program's), the records each of its mesh workgroups takes, their order)
    std::vector<uint32_t> tasks;
    std::vector<std::vector<uint32_t>> takes;
    std::vector<std::vector<uint32_t>> order;
} sc;
struct Run {
    std::vector<std::vector<Rec>> commands;   // (what each command drew, corner by corner, in order)
    uint64_t taken = 0, past = 0, unfit = 0, past_list = 0, past_area = 0, outside = 0, first_instance_bad = 0, calls = 0, too_many = 0;
    uint64_t runaway = 0;   // (commands whose vertex or index count passes every corner there is: garbage read as a command)
    uint64_t header_area = 0, list = 0;   // (the area word the header carried; the list's corners the code chose, fallback_rotation)
    uint64_t copies = 0, unfit_copied = 0;   // (mesh_census_copy's calls, and the census's unfit workgroups recorded before the last)
} run;
// (vk_draw.cpp's copies the census rows for mesh_area_need; in the model's in-order commands, what the census counted before it)
void mesh_census_copy(VkCommandBuffer) { run.copies++, run.unfit_copied = run.unfit; }
void cmd_update_buffer(VkCommandBuffer, VkBuffer dst, uint64_t offset, uint64_t n, const void* data) {
    std::vector<uint32_t>& w = words_of(dst);
    expect(offset % 4 == 0 && n % 4 == 0 && (offset + n) / 4 <= w.size(), "an update inside its buffer");
    if ((offset + n) / 4 <= w.size()) std::memcpy(w.data() + offset / 4, data, n);
}
void vkCmdFillBuffer(VkCommandBuffer, VkBuffer b, VkDeviceSize offset, VkDeviceSize size, uint32_t value) {
    std::vector<uint32_t>& w = words_of(b);
    expect(offset % 4 == 0 && size % 4 == 0 && (offset + size) / 4 <= w.size(), "a fill inside its buffer");
    for (uint64_t i = offset / 4; i < (offset + size) / 4 && i < w.size(); i++) w[i] = value;
}
void vkCmdCopyBuffer(VkCommandBuffer, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* r) {
    for (uint32_t k = 0; k < n; k++) {
        std::vector<uint32_t>& s = words_of(src);
        std::vector<uint32_t>& d = words_of(dst);
        const bool in = r[k].srcOffset % 4 == 0 && r[k].dstOffset % 4 == 0 && r[k].size % 4 == 0 &&
                        (r[k].srcOffset + r[k].size) / 4 <= s.size() && (r[k].dstOffset + r[k].size) / 4 <= d.size();
        expect(in, "a copy inside its buffers");
        if (in) std::memmove(d.data() + r[k].dstOffset / 4, s.data() + r[k].srcOffset / 4, r[k].size);
    }
}
void push_constants(VkCommandBuffer, const Program&, const void*, uint32_t = 0) { pushed_draw_id = fallback_draw_id; }
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t offset, uint32_t size, const void* v) {
    if (offset == Shader::Backend::SPIRV::MESH_DRAW_ID_PUSH_OFFSET && size == 4) std::memcpy(&pushed_draw_id, v, 4);
}
void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline p) { bound_pipeline = p; }
/// MeshFallbackEpilogue: a mesh workgroup of record `record` taking `taken` records (emit_spirv_mesh.cpp)
void epilogue(uint32_t record, uint32_t group, uint32_t taken) {
    std::vector<uint32_t>& h = words_of(fb.records);
    if (!taken) return;
    run.taken += taken;
    const uint32_t base = h[4];
    h[4] += taken;
    const uint32_t fit = h[10] / record_words;
    const bool fits = base <= fit && taken <= fit - base;
    if (!fits) {
        run.past += taken, run.unfit++;
        return;
    }
    h[0] += taken;
    for (uint32_t j = 0; j < taken; j++) {
        expect(base + j < corners_area.size(), "a corner written inside the records area");
        if (base + j < corners_area.size()) corners_area[base + j] = {record, group, j, true};
    }
}
void workgroups(uint32_t n) {
    const uint32_t r = pushed_draw_id;
    expect(r < sc.takes.size(), "a dispatch's draw index is one of the draw's records");
    if (r >= sc.takes.size()) return;
    if (bound_pipeline == task_pipeline) {   // (the task workgroups start the record's mesh workgroups: the header's dispatch counts them)
        if (n) words_of(fb.records)[5] += (uint32_t)sc.takes[r].size();
        return;
    }
    expect(bound_pipeline == mesh_pipeline && n <= sc.takes[r].size(), "the mesh workgroups the record started");
    for (const uint32_t k : sc.order[r])
        if (k < n) epilogue(r, k, sc.takes[r][k]);
}
void vkCmdDispatch(VkCommandBuffer, uint32_t x, uint32_t y, uint32_t z) { workgroups(x * y * z); }
void vkCmdDispatchIndirect(VkCommandBuffer, VkBuffer b, VkDeviceSize offset) {
    const std::vector<uint32_t>& w = words_of(b);
    expect(offset % 4 == 0 && offset / 4 + 3 <= w.size(), "a dispatch's arguments inside their buffer");
    if (offset / 4 + 3 <= w.size()) workgroups(w[offset / 4] * w[offset / 4 + 1] * w[offset / 4 + 2]);
}
/// (CountDraws' rewrite, count_draws::mesh(): each record's count word copied with {1, 1} under the count, {0, 0, 0} at or past it)
bool count_rewrite_records(VkCommandBuffer, const BufferRef& records, uint64_t at, uint32_t stride, uint32_t m, const BufferRef& cnt,
                           count_draws::Layout layout, std::atomic<int64_t>& dispatches, BufferRef& out, const char**) {
    const std::vector<uint32_t>& g = words_of(records.buffer);
    const uint32_t count = words_of(cnt.buffer)[cnt.offset / 4];
    dispatch_records = make_buffer((uint64_t)m * layout.record() / 4, 0xA5A5A5A5u);
    std::vector<uint32_t>& d = words_of(dispatch_records);
    for (uint32_t i = 0; i < m; i++) {
        const uint32_t x = i < count ? g[(at + (uint64_t)i * stride) / 4] : 0u, one = i < count ? 1u : 0u;
        d[i * 3] = x, d[i * 3 + 1] = one, d[i * 3 + 2] = one;
    }
    dispatches++;
    out = {dispatch_records, 0, (uint64_t)m * layout.record(), 0};
    return true;
}

// (the draw: the index list bound, and each command's corners read through it or directly)
VkBuffer bound_index = VK_NULL_HANDLE;
VkDeviceSize bound_index_offset = 0;
void bind_index(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset, VkIndexType type, VkDeviceSize = VK_WHOLE_SIZE) {
    expect(type == VK_INDEX_TYPE_UINT32, "the rotation list's indices are 32-bit");
    bound_index = buffer, bound_index_offset = offset;
}
Rec corner_at(uint64_t c) {
    if (c < corners_area.size()) return corners_area[c];
    run.past_area++;
    return {};
}
/// The words of command c of a draw at offset with stride, checked to lie in what was written for it: a single draw's header, or a
/// count draw's commands in the arena
const uint32_t* command_words(VkBuffer b, VkDeviceSize offset, uint32_t c, uint32_t stride, uint32_t bytes) {
    const uint64_t at = offset + (uint64_t)c * stride;
    const bool header = b == fb.records && at == 0;
    const bool taken = b == commands_taken.buffer && at >= commands_taken.offset && at + bytes <= commands_taken.offset + commands_taken.size;
    if (!header && !taken) run.outside++;
    const std::vector<uint32_t>& w = words_of(b);
    static const uint32_t zero[5] = {};
    return at % 4 == 0 && at / 4 + bytes / 4 <= w.size() ? w.data() + at / 4 : zero;
}
void draw_call(uint32_t n) {
    run.calls++;
    const uint32_t most = dev.features.multiDrawIndirect ? dev.props.limits.maxDrawIndirectCount : 1u;
    if (n == 0 || n > most) run.too_many++;
}
void vkCmdDrawIndirect(VkCommandBuffer, VkBuffer b, VkDeviceSize offset, uint32_t n, uint32_t stride) {
    draw_call(n);
    for (uint32_t c = 0; c < n; c++) {
        const uint32_t* w = command_words(b, offset, c, stride, 16);
        expect(w[1] == 1, "a command draws one instance");
        std::vector<Rec> got;
        if (w[0] > corners_area.size()) {
            run.runaway++, run.commands.push_back({});
            continue;
        }
        for (uint32_t v = 0; v < w[0]; v++) got.push_back(corner_at((uint64_t)w[2] + v));
        run.commands.push_back(got);
    }
}
void vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer b, VkDeviceSize offset, uint32_t n, uint32_t stride) {
    draw_call(n);
    expect(bound_index != VK_NULL_HANDLE && bound_index_offset == 0, "an indexed draw with the list bound");
    const std::vector<uint32_t>& list = words_of(bound_index);
    for (uint32_t c = 0; c < n; c++) {
        const uint32_t* w = command_words(b, offset, c, stride, 20);
        expect(w[1] == 1, "a command draws one instance");
        if (b != fb.records && w[4] != 0) run.first_instance_bad++;   // (a count draw's: 0; a single draw's is the allocator's word)
        std::vector<Rec> got;
        if (w[0] > list.size() + corners_area.size()) {
            run.runaway++, run.commands.push_back({});
            continue;
        }
        for (uint32_t k = 0; k < w[0]; k++) {
            const uint64_t i = (uint64_t)w[2] + k;
            if (i >= list.size()) {
                run.past_list++;
                got.push_back({});
                continue;
            }
            got.push_back(corner_at((uint64_t)list[i] + (uint64_t)(int64_t)(int32_t)w[3]));
        }
        run.commands.push_back(got);
    }
}

// ---- ProvokingFirst's list and counters (vk_draw.cpp provoking_kept, provoking_tally), and its buffer's memory ----
typedef struct VmaAllocation_T* VmaAllocation;
bool create_fails = false, vram_known = true;
uint64_t vram_used = 0, vram_allowed = 1ull << 40;
int lists_made = 0;
bool create_buffer(uint64_t size, VkBufferUsageFlags usage, bool host_visible, VkBuffer& buffer, VmaAllocation& allocation, void** mapped,
                   bool = false) {
    expect(usage == VK_BUFFER_USAGE_INDEX_BUFFER_BIT && host_visible && size % 4 == 0, "the list: a host-visible index buffer");
    if (create_fails) return false;
    buffer = make_buffer(size / 4, 0xCDCDCDCDu);
    allocation = reinterpret_cast<VmaAllocation>(buffer);
    *mapped = words_of(buffer).data();
    lists_made++;
    return true;
}
void destroy_buffer(VkBuffer b, VmaAllocation) { buffers.erase(reinterpret_cast<uintptr_t>(b)); }
bool flush_mapped_checked(VmaAllocation, uint64_t) { return true; }
bool vram_usage(uint64_t* used, uint64_t* budget, uint64_t* = nullptr) {
    *used = vram_used, *budget = vram_allowed;
    return vram_known;
}
int kept = 0;
std::string kept_why;
void provoking_kept(const DrawArgs&, const char* why) { kept++, kept_why = why; }
struct {
    std::atomic<int64_t> rotated{0}, cut{0};
} provoking_tally;

// ---- vk_draw.cpp, cut by tests/test_mesh_provoking.py ----
/* CUT_ROTATION */
FallbackRotation fallback_rotation;
/* CUT_RECORD_COUNT */
/* CUT_RECORD */
/* CUT_PROVOKING */
void draw_fallback(VkCommandBuffer cmd, const Program& p, const DrawArgs& d) {
/* CUT_DRAW */
}

namespace {
VkCommandBuffer const kCmd = reinterpret_cast<VkCommandBuffer>(uintptr_t(0xC0DE));

struct Case {
    const char* name;
    uint32_t words;          // (a record's words)
    uint64_t area;           // (the records area's words, fallback_buffers_of's: the first, kFirst, or grown)
    bool count, task;        // (a count draw, else a single direct draw; a task program, else mesh-only)
    uint32_t max_draws;      // (a count draw's maxDrawCount)
    uint32_t multi;          // (maxDrawIndirectCount; 0: no multiDrawIndirect)
    uint32_t groups_most, prims_most;
    VkPrimitiveTopology topo;
    bool need, first_instance;
};

uint32_t corners_of(VkPrimitiveTopology t) { return t == VK_PRIMITIVE_TOPOLOGY_POINT_LIST ? 1 : t == VK_PRIMITIVE_TOPOLOGY_LINE_LIST ? 2 : 3; }

void make_scenario(const Case& c) {
    const uint32_t m = c.count ? c.max_draws : 1;
    sc = {};
    for (uint32_t r = 0; r < m + 3; r++) {
        const uint32_t g = r % 5 == 3 ? 0 : rnd() % (c.groups_most + 1);
        std::vector<uint32_t> takes;
        for (uint32_t k = 0; k < g; k++) takes.push_back(rnd() % 6 == 0 ? 0 : (rnd() % (c.prims_most + 1)) * corners_of(c.topo));
        std::vector<uint32_t> order(g);
        for (uint32_t k = 0; k < g; k++) order[k] = k;
        for (uint32_t k = g; k > 1; k--) std::swap(order[k - 1], order[rnd() % k]);
        sc.takes.push_back(takes), sc.order.push_back(order);
        sc.tasks.push_back(g ? 1 + rnd() % 3 : rnd() % 2);
    }
}

/// One draw of the scenario: on a device with provokingVertexLast or without, its records area `area` words
Run draw_once(const Case& c, bool provoking_last, uint64_t area, uint32_t count_value) {
    run = {};
    dev.provoking_vertex = provoking_last;
    dev.features.drawIndirectFirstInstance = c.first_instance ? VK_TRUE : VK_FALSE;
    dev.features.multiDrawIndirect = c.multi ? VK_TRUE : VK_FALSE;
    dev.props.limits.maxDrawIndirectCount = c.multi ? c.multi : 1;
    record_words = stage_packed && c.words > 1 ? c.words - 1 : c.words;   // (the stages' divisor: a Packed4 record has no validity word)
    fb = {};
    fb.records = make_buffer(Shader::Backend::SPIRV::MESH_FALLBACK_HEADER_WORDS + area, 0x5A5A5A5Au);
    fb.records_address = fallback_buffer_address(fb.records);
    fb.area_words = area;
    corners_area.assign(area / record_words + 4, Rec{});
    arena = make_buffer(1 << 14, 0xDEADBEEFu), arena_used = 48, commands_taken = {};
    bound_index = VK_NULL_HANDLE, fallback_draw_records = VK_NULL_HANDLE, fallback_draw_offset = 7, fallback_draw_count = 9;
    Program p;
    p.fallback_task = c.task, p.fallback_topology = c.topo, p.fallback_record_words = c.words, p.need = c.need;
    if (c.task) {
        p.stages = {Stage{}, Stage{}, Stage{VK_SHADER_STAGE_VERTEX_BIT}, Stage{VK_SHADER_STAGE_FRAGMENT_BIT}};
        p.fallback_compute = {task_pipeline, mesh_pipeline, VK_NULL_HANDLE, VK_NULL_HANDLE};
    } else {
        p.stages = {Stage{}, Stage{VK_SHADER_STAGE_VERTEX_BIT}, Stage{VK_SHADER_STAGE_FRAGMENT_BIT}};
        p.fallback_compute = {mesh_pipeline, VK_NULL_HANDLE, VK_NULL_HANDLE};
    }
    desc_writer.prog = &p;
    DrawArgs d;
    const uint32_t stride = 16;
    if (c.count) {
        d.indirect = kGameRecords, d.count_addr = kGameCount, d.max = (int)c.max_draws, d.stride = (int)stride;
        game_records = make_buffer((uint64_t)(c.max_draws + 3) * stride / 4, 0);
        std::vector<uint32_t>& g = words_of(game_records);
        for (uint32_t r = 0; r < c.max_draws + 3; r++) {
            for (uint32_t w = 0; w < stride / 4; w++) g[r * stride / 4 + w] = rnd();
            g[r * stride / 4] = c.task ? sc.tasks[r] : (uint32_t)sc.takes[r].size();
        }
        game_count = make_buffer(1, count_value);
    } else {
        d.groups[0] = c.task ? (int)sc.tasks[0] : (int)sc.takes[0].size();
    }
    const int64_t rotated0 = provoking_tally.rotated, cut0 = provoking_tally.cut;
    const int kept0 = kept;
    const bool ok = fallback_record(kCmd, p, d);
    expect(ok, "fallback_record draws");
    run.header_area = words_of(fb.records)[10];
    // (single and count draws alike: the census copied once, after every workgroup's count, so the area's growth sees a count
    // draw's need too: #4187's F12)
    if (ok) expect(run.copies == 1 && run.unfit_copied == run.unfit, "the census rows copied once, after the draw's last dispatch");
    if (ok) draw_fallback(kCmd, p, d);
    run.list = fallback_rotation.corners;
    const int64_t rotated = provoking_tally.rotated - rotated0, cut = provoking_tally.cut - cut0;
    if (provoking_last) expect(rotated == 0 && cut == 0 && kept == kept0, "a device with provokingVertexLast: nothing rotated or counted");
    for (VkBuffer b : {fb.records, arena, game_records, game_count, dispatch_records})
        if (b) buffers.erase(reinterpret_cast<uintptr_t>(b));
    game_records = game_count = dispatch_records = VK_NULL_HANDLE;
    return run;
}

uint64_t drawn_corners(const Run& r) {
    uint64_t n = 0;
    for (const auto& cmd : r.commands) n += cmd.size();
    return n;
}

uint64_t list_corners = 0;   // (the model's: the corners of the largest list made so far)
long long rotated_triangles = 0, rotated_count_commands = 0, cut_draws = 0, reference_cut = 0, remainder_draws = 0;

/// A case drawn as reference and subject, for one count value; what the subject must draw against the reference
void check(const Case& c, uint32_t count_value) {
    char w[200];
    std::snprintf(w, sizeof w, "%s (words %u, area %llu, %s, %s, max %u, count %u, multi %u)", c.name, c.words, (unsigned long long)c.area,
                  c.count ? "count draw" : "single draw", c.task ? "task" : "mesh-only", c.max_draws, count_value, c.multi);
    where = w;
    make_scenario(c);
    // what the subject's code should decide (the list: as large as the area needs, past the first area's corners only within the
    // allowance; none if never made), apart from the code
    const bool depends = c.topo == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && c.need;
    const bool wanted = depends && (c.count || c.first_instance);
    // (the host's words for a record: one fewer where Packed4 is asked, provoking.h fallback_fit_words)
    const uint32_t hw = fb_layout == 2 && c.words > 1 ? c.words - 1 : c.words;
    const uint64_t want = c.area / hw, first = kFirst / hw;
    if (wanted && list_corners < want) {
        uint64_t n = want;
        if (n > first && !(vram_known && mesh_area::affordable(n * 4, vram_used, vram_allowed))) n = first;
        if (n > list_corners && !create_fails) list_corners = n;
    }
    const bool rotated = wanted && list_corners != 0;
    // (the header's area: the area's own while the list covers every corner it holds, even when its last words hold less than a
    // record (run #32: 16,777,216 words of 31-word records leave 16); else what the list covers)
    const uint64_t area = rotated && list_corners < want ? list_corners * hw : c.area;
    if (rotated && list_corners >= want && c.area % hw) remainder_draws++;
    const int kept0 = kept;
    const int64_t cut0 = provoking_tally.cut;
    const Run s = draw_once(c, false, c.area, count_value);
    const int kept_now = kept - kept0;
    const Run r = draw_once(c, true, area, count_value);   // (the reference, on what the subject's header carried)
    const Run full = area == c.area ? r : draw_once(c, true, c.area, count_value);
    expect(s.header_area == area && r.header_area == area, "the header carries the area, or what the list covers");
    expect(s.past_list == 0, "no index read past the rotation list");
    expect(s.runaway == 0 && r.runaway == 0, "no command read from what was not written as one (a count past every corner)");
    expect(s.past_area == 0 && r.past_area == 0, "no corner read past the records area");
    expect(s.outside == 0 && r.outside == 0, "every command read where it was written");
    expect(s.first_instance_bad == 0, "a rotated count command's first instance is 0");
    expect(s.too_many == 0 && r.too_many == 0, "as many commands to a call as the device draws at once");
    expect(s.commands.size() == (c.count ? c.max_draws : 1u) && r.commands.size() == s.commands.size(),
           "every command drawn, maxDrawCount of a count draw's");
    expect(drawn_corners(s) + s.past == s.taken && drawn_corners(r) + r.past == r.taken && drawn_corners(full) + full.past == full.taken,
           "the census counts every corner not drawn");
    expect(s.past == r.past && s.unfit == r.unfit, "the census as the reference's on the same area");
    expect(provoking_tally.cut - cut0 == (rotated && area < c.area ? 1 : 0), "a cut area counted once, only when cut");
    expect(kept_now == (depends && !rotated ? 1 : 0), "a dependent draw not rotated is counted as kept");
    if (rotated) expect(s.list == list_corners, "the list the code made is as large as the area needs, or as the allowance lets it");
    for (size_t k = 0; k < s.commands.size() && k < r.commands.size(); k++) {
        const std::vector<Rec>& a = s.commands[k];
        const std::vector<Rec>& b = r.commands[k];
        expect(a.size() == b.size(), "command " + std::to_string(k) + " draws as many corners as the reference's");
        for (const Rec& x : a) expect(x.valid && x.record == k, "command " + std::to_string(k) + " draws only its own record's corners");
        if (a.size() != b.size()) continue;
        if (!rotated) {
            expect(a == b, "command " + std::to_string(k) + " drawn as the reference");
            continue;
        }
        expect(a.size() % 3 == 0, "whole triangles");
        bool same = a.size() % 3 == 0;
        for (size_t t = 0; same && t + 3 <= a.size(); t += 3)
            same = a[t] == b[t + 2] && a[t + 1] == b[t] && a[t + 2] == b[t + 1];   // (the last corner, NVN's provoking vertex, first)
        expect(same, "command " + std::to_string(k) + " draws the reference's triangles, each with its last corner first");
        rotated_triangles += (long long)a.size() / 3, rotated_count_commands += c.count && !a.empty();
    }
    // (with the list held back, what was cut is what the area past the list held: the full area's draw drew at least as much)
    if (area < c.area) {
        expect(drawn_corners(full) >= drawn_corners(s) && full.past <= s.past, "the cut only takes away");
        cut_draws++, reference_cut += drawn_corners(full) > drawn_corners(s);
    }
}

void case_all_counts(const Case& c) {
    if (!c.count) {
        for (int k = 0; k < 6; k++) check(c, 0);
        return;
    }
    std::vector<uint32_t> counts = {0u, 1u, c.max_draws / 2, c.max_draws, c.max_draws + 2, 0xFFFFFFFFu};
    for (const uint32_t n : counts) check(c, n);
    for (int k = 0; k < 3; k++) check(c, c.max_draws);
}
}   // namespace

int main() {
    const VkPrimitiveTopology tri = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    int cases = 0;
    const auto both = [&](Case c) {
        for (const bool task : {false, true}) {
            c.task = task;
            case_all_counts(c), cases++;
        }
    };
    // 1. no list can be made (and none was): every dependent draw drawn as it was, counted as kept
    create_fails = true;
    both({"no list", 4, kFirst * 2, false, false, 1, 4, 4, 6, tri, true, true});
    both({"no list", 4, kFirst * 2, true, false, 6, 4, 4, 6, tri, true, true});
    expect(list_corners == 0 && lists_made == 0, "no list made");
    create_fails = false;
    // 2. the allowance holds the list to the first area's corners (unknown, then known and tight). First, areas whose last words hold
    // less than a record and a list of exactly the corners they hold (as run #32's 16M-word area of 31-word records): not cut. Then
    // grown areas, cut to what the list covers
    vram_known = false;
    both({"a remainder, words 31", 31, kFirst, true, false, 6, 3, 3, 4, tri, true, true});
    both({"a remainder, words 7", 7, kFirst, false, false, 1, 3, 5, 8, tri, true, true});
    both({"a remainder, words 7, count", 7, kFirst, true, false, 7, 64, 4, 8, tri, true, true});
    expect(list_corners == kFirst / 7, "the list as large as the corners the first area holds");
    for (const uint32_t multi : {0u, 3u, 64u}) {
        both({"held back, single", 7, kFirst * 2, false, false, 1, multi, 5, 8, tri, true, true});
        both({"held back, count", 7, kFirst * 2, true, false, 7, multi, 4, 8, tri, true, true});
    }
    vram_known = true, vram_used = (1ull << 20) - 64, vram_allowed = 1ull << 20;
    for (const uint32_t multi : {0u, 3u, 64u}) {
        both({"held back, grown 4x", 4, kFirst * 4, true, false, 9, multi, 6, 10, tri, true, true});
        both({"held back, first area", 4, kFirst, true, false, 5, multi, 3, 6, tri, true, true});
        both({"held back, words 1", 1, kFirst * 2, true, false, 6, multi, 6, 10, tri, true, true});
        both({"held back, words 1 single", 1, kFirst * 4, false, false, 1, multi, 6, 12, tri, true, true});
    }
    expect(list_corners == kFirst, "the list held to the first area's corners");
    // 3. within the allowance: the list grows with the area, nothing cut
    vram_used = 0, vram_allowed = 1ull << 40;
    for (const uint32_t multi : {0u, 3u, 64u}) {
        both({"grown, words 1", 1, kFirst * 4, true, false, 8, multi, 6, 10, tri, true, true});
        both({"grown 16x, words 1", 1, kFirst * 16, true, false, 12, multi, 6, 12, tri, true, true});
        both({"grown, words 4", 4, kFirst * 8, true, false, 9, multi, 6, 12, tri, true, true});
        both({"grown, single", 1, kFirst * 16, false, false, 1, multi, 8, 14, tri, true, true});
        both({"grown, words 31", 31, kFirst * 32, true, false, 5, multi, 4, 6, tri, true, true});
        both({"one record", 1, kFirst * 16, true, false, 1, multi, 6, 10, tri, true, true});
    }
    expect(list_corners == kFirst * 16, "the list as large as the largest area's corners");
    both({"grown, a remainder", 7, kFirst * 128, true, false, 9, 3, 6, 12, tri, true, true});
    both({"grown, a remainder, single", 7, kFirst * 128, false, false, 1, 0, 8, 14, tri, true, true});
    expect(list_corners == kFirst * 128 / 7, "the list grown to exactly the corners an area with a remainder holds");
    // 4. drawn as they are: lines, points, a program that does not depend on it; a single draw without drawIndirectFirstInstance
    // (kept); a count draw without it, rotated (its commands' first instance 0)
    both({"lines", 1, kFirst * 4, true, false, 6, 3, 5, 8, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, true, true});
    both({"points", 1, kFirst * 4, false, false, 1, 3, 5, 8, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, true, true});
    both({"not dependent", 1, kFirst * 4, true, false, 6, 3, 5, 8, tri, false, true});
    both({"no first instance, single", 1, kFirst * 4, false, false, 1, 3, 5, 8, tri, true, false});
    both({"no first instance, count", 1, kFirst * 4, true, false, 6, 3, 5, 8, tri, true, false});
    // 5. Packed4 asked (RX_VK_MESH_FB_LAYOUT=packed4): a program of vertex lines alone takes its records without the validity word,
    // its fit the area over one word fewer, and its list must cover that many corners (#4187's review, finding 4: sized with the
    // validity word, the list covered fewer, and the draw read indices past its end). Areas past every list made above, so that
    // each sizes its own; the scenarios take more corners than the list sized with the validity word would cover
    fb_layout = 2, stage_packed = true;
    for (const uint32_t multi : {0u, 64u})
        both({"packed4, words 2", 2, kFirst * 256, true, false, 24, multi, 64, 64, tri, true, true});
    expect(list_corners == kFirst * 256, "a Packed4 program's list covers its fit: the area over its words less the validity word");
    both({"packed4, words 5, single", 5, kFirst * 2048, false, false, 1, 0, 2048, 126, tri, true, true});
    expect(list_corners == kFirst * 2048 / 4, "a Packed4 program's list covers its fit (a single draw)");
    // (held back: the area cut to the list's corners at the Packed4 record's words, which the stages divide it by again)
    vram_used = (1ull << 20) - 64, vram_allowed = 1ull << 20;
    both({"packed4, held back", 2, kFirst * 4096, true, false, 24, 64, 128, 126, tri, true, true});
    vram_used = 0, vram_allowed = 1ull << 40;
    // (asked Packed4, a program with per-primitive lines is laid out Soa, with the validity word: its list a few corners longer
    // than its fit, never shorter)
    stage_packed = false;
    both({"packed4 asked, soa laid out", 7, kFirst * 8192, true, false, 9, 3, 64, 64, tri, true, true});
    expect(list_corners == kFirst * 8192 / 6, "asked Packed4, a list sized at one word fewer than a Soa record's");
    fb_layout = 1;
    expect(rotated_triangles > 0 && rotated_count_commands > 0 && cut_draws > 0 && reference_cut > 0 && remainder_draws > 0,
           "the cases rotate, cut, and draw areas with a remainder");
    std::printf("mesh_provoking: %d cases, %lld checks, %d failures; %lld triangles rotated (%lld count commands with corners), %lld "
                "draws cut to the list (%lld of them drawing less than the full area would), %lld not cut with an area's remainder; %d "
                "lists made, the largest %llu corners\n",
                cases, checks, failures, rotated_triangles, rotated_count_commands, cut_draws, reference_cut, remainder_draws,
                lists_made, (unsigned long long)list_corners);
    if (failures) return 1;
    std::printf("ALL PASS\n");
    return 0;
}
