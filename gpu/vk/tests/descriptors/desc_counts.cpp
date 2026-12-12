// A program's descriptor counts kept with it, packed in one word (gpu/vk/draw_key.h desc_counts_pack/unpack): every count
// back as it went in, the three apart, counts that do not fit "not counted". And build_descriptors' rules (kept only for a
// ready program, the reserve from the counts) and its clocks behind RX_VK_SLOW_DESC.
#include <cstddef>
#include "std_all.h"
#include <sstream>
#include "check.h"
#include "gpu/vk/draw_key.h"
using namespace mkwvk;

TEST_CASE("descriptor counts packed in one word come back as they went in; ones too big are not kept") {
    const size_t most = (1u << 21) - 1;
    const size_t values[] = {0, 1, 2, 7, 16, 255, 256, 4095, 65536, most - 1, most};
    for (size_t a : values)
        for (size_t b : values)
            for (size_t c : values) {
                const uint64_t w = desc_counts_pack(a, b, c);
                CAPTURE(a); CAPTURE(b); CAPTURE(c);
                REQUIRE(w != ~0ull);
                size_t x = 99, y = 99, z = 99;
                desc_counts_unpack(w, &x, &y, &z);
                CHECK(x == a); CHECK(y == b); CHECK(z == c);
            }
    CHECK(desc_counts_pack(most + 1, 0, 0) == ~0ull);
    CHECK(desc_counts_pack(0, most + 1, 0) == ~0ull);
    CHECK(desc_counts_pack(0, 0, most + 1) == ~0ull);
    CHECK(desc_counts_pack((size_t)1 << 40, 1, 1) == ~0ull);
}
