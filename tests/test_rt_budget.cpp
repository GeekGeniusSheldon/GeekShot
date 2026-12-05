// The ray tracing scene's default bottom-level budget (gpu/vk/rt_budget.h), run on invented card sizes. tests/test_rt_budget.py
// builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_budget.h"

#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace rt = mkwvk::rt;

int main() {
    CHECK("unknown", rt::default_blas_mb(0) == 768);
    CHECK("4 GB", rt::default_blas_mb(4096) == 768);
    CHECK("8 GB keeps 768", rt::default_blas_mb(8192) == 768);
    CHECK("just over 8 GB: the floor", rt::default_blas_mb(8193) == 1024);
    CHECK("12 GB", rt::default_blas_mb(12288) == 1536);
    CHECK("16 GB", rt::default_blas_mb(16384) == 2048);
    CHECK("24 GB", rt::default_blas_mb(24576) == 3072);
    CHECK("32 GB, at the ceiling", rt::default_blas_mb(32768) == 4096);
    CHECK("48 GB, clamped", rt::default_blas_mb(49152) == 4096);
    std::puts("ok");
    return 0;
}
