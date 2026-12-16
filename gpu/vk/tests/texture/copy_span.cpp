// buffer_side (vk_xfer.cpp): a buffer/image copy's layout and the pool span it binds, exactly as long as the rows it
// reads (no padding after the last row), for uploads and readbacks; a truncated pool or a short row is refused.
#include "check.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <algorithm>
struct Texture {};
struct NvnState { int64_t copy_stride = 0; };
struct BufferRef { VkBuffer buffer{}; uint64_t offset = 0, size = 0; explicit operator bool() const { return buffer != VK_NULL_HANDLE; } };
uint64_t pool_size, requested;
unsigned binds;
bool expect_written;
void warn(int, const char*) {}
BufferRef gpu_buffer_bind(uint64_t addr, uint64_t size, bool written) {
    ++binds, requested = size;
    CHECK(written == expect_written);
    return addr && size <= pool_size ? BufferRef{(VkBuffer)1, 0, size} : BufferRef{};
}
// (SegXfer, vk_internal.h: no segmented domain here, so the span path never runs)
struct SpanRef { uint32_t count = 0; explicit operator bool() const { return count != 0; } };
static bool gpu_span_any() { return false; }
static SpanRef gpu_span_bind(uint64_t, uint64_t, bool) { return {}; }
#include "cut/xfer_sub.inc"
;
#include "cut/xfer_copy_layout.inc"

static void run(uint32_t w, uint32_t h, uint32_t d, uint32_t layers_n, int bw, int bh, uint32_t bpb, int64_t stride,
                uint64_t available, uint64_t expected, bool valid) {
    Sub s;
    s.w = w, s.h = h, s.d = d, s.layers = layers_n, s.bw = bw, s.bh = bh, s.bpb = bpb;
    s.aspect = VK_IMAGE_ASPECT_COLOR_BIT, s.level = 2, s.layer = 3, s.x = 4, s.y = 8;
    for (bool written : {false, true}) {
        NvnState state{stride};
        BufferRef span;
        VkBufferImageCopy copy{};
        uint64_t size = 0;
        pool_size = available, requested = 0, binds = 0, expect_written = written;
        CAPTURE(w);
        CAPTURE(h);
        CAPTURE(written);
        REQUIRE(buffer_side(state, s, 0x1000, size, copy, span, written) == valid);
        if (!valid) continue;
        CHECK((binds == 1 && requested == expected && size == expected));
        CHECK((copy.bufferOffset == 0 && copy.bufferRowLength == (stride ? stride / bpb * bw : ((w + bw - 1) / bw) * bw)));
        CHECK(copy.bufferImageHeight == ((h + bh - 1) / bh) * bh);
        CHECK((copy.imageSubresource.mipLevel == 2 && copy.imageSubresource.baseArrayLayer == 3 && copy.imageSubresource.layerCount == layers_n));
        CHECK((copy.imageOffset.x == 4 && copy.imageOffset.y == 8));
        CHECK((copy.imageExtent.width == w && copy.imageExtent.height == h && copy.imageExtent.depth == d));
    }
}

TEST_CASE("copy layouts and their exact spans") {
    run(2, 2, 1, 1, 1, 1, 4, 16, 24, 24, true);   // (no padding read after the last row)
    run(2, 1, 1, 1, 1, 1, 4, 16, 8, 8, true);
    run(2, 2, 1, 3, 1, 1, 4, 16, 88, 88, true);   // (layers between keep their padding)
    run(2, 2, 3, 1, 1, 1, 4, 16, 88, 88, true);
    run(5, 5, 1, 1, 4, 4, 16, 48, 80, 80, true);  // (partial BC edge blocks)
    run(2, 2, 1, 1, 1, 1, 4, 0, 16, 16, true);
    run(2, 2, 1, 1, 1, 1, 4, 16, 23, 24, false);  // (a truncated pool)
    run(2, 2, 1, 1, 1, 1, 4, 7, 32, 0, false);    // (a row too short)
}
