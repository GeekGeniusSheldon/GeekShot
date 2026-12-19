// gpu_write (vk_replay.cpp, cut) with full_barrier and vk_work.h's work counts and wrappers over a recording spy:
// overlapping inline GPU writes keep stream order with barrier deduplication; unaligned writes are copied from the
// recording's stream; only writes no import holds fall back to the CPU.
#define VK_NO_PROTOTYPES
#include "gpu/vk/perf_lines.h"   // (a cut of the renderer uses it)
#include <vulkan/vulkan_core.h>
#include "check.h"
#include "std_all.h"
namespace mkwvk {
const VkCommandBuffer cb = (VkCommandBuffer)(uintptr_t)7;
const VkBuffer buffer = (VkBuffer)(uintptr_t)1, stream = (VkBuffer)(uintptr_t)2;
constexpr uint64_t base = 0x1000;
std::vector<uint8_t> memory(131104), stream_bytes(65536);
struct Range { uint64_t lo, hi; };
std::vector<Range> pending;
unsigned hazards, updates, copies, barriers, fallbacks;
std::atomic<int64_t> st_barriers_left_out{0}, st_barriers_made{0};
VkCommandBuffer last_barrier_cmd{};
uint64_t last_barrier_epoch = 0, stream_used;
bool stream_full;
bool env_on(const char*) { return false; }
struct GprofSpan { GprofSpan(VkCommandBuffer, const char*) {} };
struct BufferRef { VkBuffer buffer; uint64_t offset; explicit operator bool() const { return buffer != VK_NULL_HANDLE; } };
BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t n, bool) {
    return gpu >= base && gpu - base <= memory.size() && n <= memory.size() - (gpu - base) ? BufferRef{buffer, gpu - base} : BufferRef{};
}
uint64_t gpu_pool_piece(uint64_t gpu, uint64_t n, bool& in_pool) {   // (one pool, [base, base + memory.size()))
    in_pool = gpu >= base && gpu - base < memory.size();
    return in_pool ? std::min<uint64_t>(n, memory.size() - (gpu - base)) : gpu < base ? std::min<uint64_t>(n, base - gpu) : n;
}
BufferRef stream_copy(const void* src, uint64_t n) {
    const uint64_t at = (stream_used + 255) & ~255ull;
    if (stream_full || !n || at + n > stream_bytes.size()) return {};
    std::memcpy(stream_bytes.data() + at, src, n);
    stream_used = at + n;
    return {stream, at};
}
void guest_cpu_write(uint64_t, const void*, uint64_t) { ++fallbacks; }
static void touch(uint64_t lo, uint64_t n) {
    for (auto r : pending) hazards += lo < r.hi && r.lo < lo + n;
    pending.push_back({lo, lo + n});
}
namespace rec {   // (the recorder's packers the wrappers call: the spy)
void rx_vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* d) {
    const auto& b = *d->pMemoryBarriers;
    if ((b.srcStageMask & b.dstStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) &&
        (b.srcAccessMask & b.dstAccessMask & VK_ACCESS_2_MEMORY_WRITE_BIT)) pending.clear();
    ++barriers;
}
void rx_vkCmdUpdateBuffer(VkCommandBuffer, VkBuffer, VkDeviceSize offset, VkDeviceSize n, const void* data) {
    REQUIRE((n <= 65536 && !(offset & 3) && !(n & 3) && offset + n <= memory.size()));
    touch(offset, n), ++updates;
    std::memcpy(memory.data() + offset, data, n);
}
void rx_vkCmdCopyBuffer(VkCommandBuffer, VkBuffer src, VkBuffer, uint32_t, const VkBufferCopy* r) {
    REQUIRE((src == stream && r->size && r->srcOffset + r->size <= stream_used && r->dstOffset + r->size <= memory.size()));
    touch(r->dstOffset, r->size), ++copies;
    std::memcpy(memory.data() + r->dstOffset, stream_bytes.data() + r->srcOffset, r->size);
}
}  // namespace rec
#include "cut/inline_work_note.inc"
thread_local uint64_t work_epoch = 0;
thread_local bool other_work_since_barrier = true;
thread_local bool dispatch_barrier_owed = false;   // (no dispatch of the game's here: never owed)
void dispatch_owed_barrier() {}
bool gprof_glue_on() { return false; }
GprofGlue::GprofGlue(VkCommandBuffer c, const char* l) : cmd(c), label(l) {}
GprofGlue::~GprofGlue() {}
}  // namespace mkwvk
#include "cut/inline_work_wrappers.inc"
namespace mkwvk {
void full_barrier(VkCommandBuffer cmd, const char* why = "barrier (other)");
#include "cut/inline_full_barrier.inc"
void u8_writes_note_gpu(uint64_t, uint64_t, const uint8_t* = nullptr) {}
// (SegXfer, vk_internal.h: no segmented domain here)
struct SpanRef { uint32_t count = 0; };
static bool gpu_span_any() { return false; }
static SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
static bool gpu_write_pieces(VkCommandBuffer, const SpanRef&, const uint8_t*) { return false; }
#include "cut/inline_write.inc"
void reset() {
    pending.clear(), hazards = updates = copies = barriers = fallbacks = 0, stream_used = 0, stream_full = false;
    last_barrier_cmd = VK_NULL_HANDLE;
    std::fill(memory.begin(), memory.end(), 0);
}
}  // namespace mkwvk

TEST_CASE("overlapping inline writes keep stream order: chunks, unaligned copies, fallbacks, deduplicated barriers") {
    using namespace mkwvk;
    std::vector<uint8_t> first(65536 + 16, 0x11), second(64, 0x22);
    reset();
    full_barrier(cb, "test"), full_barrier(cb, "test");
    CHECK(barriers == 1);
    gpu_write(cb, base + 64, first.data(), 16);
    gpu_write(cb, base + 72, second.data(), 64);
    CHECK((updates == 2 && !fallbacks && !hazards));
    CHECK((memory[64] == 0x11 && memory[71] == 0x11 && memory[72] == 0x22 && memory[135] == 0x22));
    reset();
    gpu_write(cb, base, first.data(), first.size());
    CHECK((updates == 2 && !hazards && std::equal(first.begin(), first.end(), memory.begin())));
    gpu_write(cb, base + 65536, second.data(), 16);
    CHECK((updates == 3 && !hazards && std::equal(second.begin(), second.begin() + 16, memory.begin() + 65536)));
    reset();
    gpu_write(cb, base + 1, first.data(), 4);
    gpu_write(cb, base, second.data(), 3);
    CHECK((copies == 2 && !updates && !fallbacks && !hazards));
    CHECK((memory[0] == 0x22 && memory[2] == 0x22 && memory[3] == 0x11 && memory[4] == 0x11));
    gpu_write(cb, 0, first.data(), 4);
    gpu_write(cb, base, nullptr, 0);
    stream_full = true;
    gpu_write(cb, base + 1, first.data(), 4);
    CHECK((fallbacks == 2 && copies == 2 && !updates));
}
