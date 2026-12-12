// cube_compat (gpu/vk/cube_compat.h): which square 2D images are made cube compatible. On AMD's Windows driver on GCN the ordinary BC arrays
// whose layer count is not a multiple of six are not (issue 2520); everywhere else, and for every explicit cube target and
// every other format, the bit stays.
// No game, no GPU.
#include "check.h"
#include "gpu/vk/cube_compat.h"

#include <cstdio>

namespace {

using cube_compat::compatible;

void expect(bool ok, const char* what) { CHECK_MESSAGE(ok, what); }

// (the draw seen on an RX 580 2048SP: three 128 x 128 arrays of 88 layers, BC3, BC5 and BC4)
static_assert(!compatible(true, true, true, true, 88), "a BC 2D array of 88 layers is not a cube");
static_assert(!compatible(true, true, true, true, 7), "nor one of 7");
static_assert(!compatible(true, true, true, true, 13), "nor one of 13");
// (a multiple of six may be a stack of cubes: the bit stays, as before)
static_assert(compatible(true, true, true, true, 6), "a BC array of 6 layers stays cube compatible");
static_assert(compatible(true, true, true, true, 90), "a BC array of 90 layers stays cube compatible");
// (explicit cube targets keep it, whatever their layers)
static_assert(compatible(true, true, false, true, 6), "a BC cube keeps the bit");
static_assert(compatible(true, true, false, true, 88), "a BC target that is not a 2D array keeps the bit");
// (other formats keep it)
static_assert(compatible(true, true, true, false, 88), "an uncompressed array of 88 layers keeps the bit");
static_assert(compatible(true, true, true, false, 7), "an uncompressed array of 7 layers keeps the bit");
// (not a candidate at all: never)
static_assert(!compatible(false, true, false, true, 6), "an image that cannot be a cube is not");
static_assert(!compatible(false, true, true, false, 6), "an image that cannot be a cube is not, array or not");

// (any other driver: the bit stays on every image that could be a cube, an array of 88 layers included)
static_assert(compatible(true, false, true, true, 88), "another driver keeps the bit on a BC array of 88 layers");
static_assert(compatible(true, false, true, true, 7), "another driver keeps the bit on a BC array of 7 layers");
static_assert(!compatible(false, false, true, true, 7), "and an image that cannot be a cube is not, on any driver");

}  // namespace

TEST_CASE("BC 2D arrays are cube compatible only in multiples of six; nothing else changed") {
    // (the same, at run time: a constexpr that folds wrongly in one place only is caught here)
    for (uint32_t layers = 1; layers <= 256; ++layers) {
        expect(compatible(true, true, true, true, layers) == (layers % 6 == 0), "BC 2D arrays: only a multiple of six");
        expect(compatible(true, true, false, true, layers), "BC non-array targets: always");
        expect(compatible(true, true, true, false, layers), "non-BC arrays: always");
        expect(!compatible(false, true, true, true, layers), "no shape, no cube");
    }
}
