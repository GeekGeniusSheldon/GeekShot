// The ray tracing scene's default bottom-level budget (gpu/vk/rt_budget.h), run on invented card sizes.
#include "check.h"
#include "gpu/vk/rt_budget.h"

#include <cstdio>

#define NEED(name, ...) CHECK_MESSAGE((__VA_ARGS__), name)

namespace rt = mkwvk::rt;

TEST_CASE("rt budget") {
    NEED("unknown", rt::default_blas_mb(0) == 768);
    NEED("4 GB", rt::default_blas_mb(4096) == 768);
    NEED("8 GB keeps 768", rt::default_blas_mb(8192) == 768);
    NEED("just over 8 GB: the floor", rt::default_blas_mb(8193) == 1024);
    NEED("12 GB", rt::default_blas_mb(12288) == 1536);
    NEED("16 GB", rt::default_blas_mb(16384) == 2048);
    NEED("24 GB", rt::default_blas_mb(24576) == 3072);
    NEED("32 GB, at the ceiling", rt::default_blas_mb(32768) == 4096);
    NEED("48 GB, clamped", rt::default_blas_mb(49152) == 4096);
}
