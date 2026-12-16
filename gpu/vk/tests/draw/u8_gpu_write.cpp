// Adapted from llun’s 8-bit index tests in Longshot PR 3614.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>
static int fails;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkBuffer_T* VkBuffer;
struct BufferRef {
    VkBuffer buffer = nullptr;
    uint64_t offset = 0, size = 0;
    explicit operator bool() const { return buffer != nullptr; }
};
// (addresses from 2^40 are the GPU's own, page k of them guest page kMapped[k], pages apart)
static constexpr uint64_t kGpuVa = 1ull << 40;
static constexpr uint64_t kMapped[4] = {0x200000, 0x204000, 0x202000, 0x206000};
static struct {
    uint64_t gpu_guest(uint64_t a) const {
        if (a < kGpuVa) return a;
        const uint64_t page = (a - kGpuVa) >> 12;
        return page < 4 ? kMapped[page] + (a & 4095) : 0;
    }
} host_, *host = &host_;
// (an import holds piece bytes at most; put_ok: the GPU's update recorded, else no room and the CPU writes them)
static uint64_t piece = UINT64_MAX;
static bool put_ok = true;
static BufferRef gpu_piece_bind(uint64_t gpu, uint64_t& n) {
    n = std::min(n, piece);
    BufferRef b;
    b.buffer = reinterpret_cast<VkBuffer>(0x6a), b.offset = gpu, b.size = n;
    return b;
}
static bool gpu_put(VkCommandBuffer, const BufferRef&, const uint8_t*, uint64_t) { return put_ok; }
static int cpu_writes;
static int guest_cpu_write(uint64_t, const void*, uint64_t) { return ++cpu_writes, 1; }
static uint64_t patched;
static const void* payload;
static void memory_u8_patch(uint64_t gpu, const void* data, uint64_t) { patched = gpu; payload = data; }
struct Note { uint64_t guest, size; };
static std::vector<Note> notes;
static void memory_u8_writes_note(uint64_t guest, uint64_t size) { notes.push_back({guest, size}); }
static struct { bool index_uint8 = false; } dev;

// (SegXfer, vk_internal.h: no segmented domain here, so the span path never runs)
struct SpanRef { uint32_t count = 0; explicit operator bool() const { return count != 0; } };
static bool gpu_span_any() { return false; }
static SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
static bool gpu_write_pieces(VkCommandBuffer, const SpanRef&, const uint8_t*) { return false; }
#include "cut/u8_gpu_write.inc"

// (the notes, in order, cover [guest, guest + size) whole)
static bool covered(uint64_t guest, uint64_t size) {
    uint64_t at = guest;
    for (const Note& n : notes) {
        if (n.guest != at) return false;
        at += n.size;
    }
    return at == guest + size;
}

int main() {
    const uint32_t v = 1;
    std::vector<uint8_t> big(0x18000, 0x5a);
    // (an event's signal written on the GPU: noted for the widening of 8-bit indices, as guest memory has it once done.
    // BeanBot's L4 on #3614)
    gpu_write(nullptr, 0x5000, &v, 4);
    CHECK(patched == 0x5000 && payload == &v);
    CHECK(notes.size() == 1 && covered(0x5000, 4) && cpu_writes == 0);
    notes.clear(), put_ok = false;   // (written on the CPU instead: guest memory has it now, nothing noted)
    gpu_write(nullptr, 0x5000, &v, 4);
    CHECK(notes.empty() && cpu_writes == 1);
    put_ok = true;
    notes.clear();   // (the GPU's own address: as the guest address it maps to)
    gpu_write(nullptr, kGpuVa + 0x10, &v, 4);
    CHECK(covered(kMapped[0] + 0x10, 4));
    notes.clear();   // (across a page of them: each page as the guest page it maps to, pages apart)
    gpu_write(nullptr, kGpuVa + 0xff0, big.data(), 0x20);
    CHECK(notes.size() == 2 && notes[0].guest == kMapped[0] + 0xff0 && notes[0].size == 0x10 && notes[1].guest == kMapped[1] &&
          notes[1].size == 0x10);
    notes.clear();   // (more than an update holds, and an import's pieces: every byte the GPU writes, each once)
    gpu_write(nullptr, 0x100000, big.data(), big.size());
    CHECK(covered(0x100000, big.size()));
    notes.clear(), piece = 0x1000;
    gpu_write(nullptr, 0x100000, big.data(), 0x3000);
    CHECK(notes.size() == 3 && covered(0x100000, 0x3000));
    notes.clear(), piece = UINT64_MAX, dev.index_uint8 = true;   // (a card with 8-bit index buffers widens nothing: none noted)
    gpu_write(nullptr, kGpuVa + 0x10, &v, 4);
    CHECK(notes.empty() && cpu_writes == 1);
    return fails ? 1 : 0;
}
