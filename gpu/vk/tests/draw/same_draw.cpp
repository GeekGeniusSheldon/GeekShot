// A draw keeps the last program, pipeline and dynamic state when they did not change: prog_same (vk_shader.cpp, cut),
// draw_key.h's pipe_same and dyn_same (what vk_draw.cpp includes), each asked before the key is hashed or the state built.
#include "check.h"
#include "gpu/vk/draw_key.h"
#include "std_all.h"
#include <regex>
using namespace mkwvk;
#include "cut/same_prog.inc"

TEST_CASE("the same material keeps its program and pipeline") {
    uint32_t va[16]{}, vb[16]{}, fm[8]{}, fn[8]{}, dv[16]{}, dw[16]{};
    uint8_t ct[8]{}, cu[8]{};
    uint64_t bl[8]{}, bm[8]{};
    va[3] = vb[3] = 7, ct[1] = cu[1] = 2, fm[0] = fn[0] = 9, dv[1] = dw[1] = 4, bl[0] = bm[0] = 11;
    CHECK(prog_same(1, 5, 9, 3, 4, 8, 2, va, ct, 1, 5, 9, 3, 4, 8, 2, vb, cu));
    CHECK(!prog_same(1, 5, 9, 3, 4, 8, 2, va, ct, 1, 5, 9, 99, 4, 8, 2, vb, cu));
    CHECK(!prog_same(1, 5, 9, 3, 4, 8, 2, va, ct, 1, 5, 9, 3, 4, 1, 2, vb, cu));
    cu[1] = 3;
    CHECK(!prog_same(1, 5, 9, 3, 4, 8, 2, va, ct, 1, 5, 9, 3, 4, 8, 2, vb, cu));
    CHECK(pipe_same(1, 2, 3, 4, 1, 5, fm, 6, va, dv, 7, bl, 8, 9, 0, 1, 1, 2, 3, 4, 1, 5, fn, 6, vb, dw, 7, bm, 8, 9, 0, 1));
    CHECK(!pipe_same(1, 2, 3, 4, 1, 5, fm, 6, va, dv, 7, bl, 8, 9, 0, 1, 1, 99, 3, 4, 1, 5, fn, 6, vb, dw, 7, bm, 8, 9, 0, 1));
    fn[0] = 10;
    CHECK(!pipe_same(1, 2, 3, 4, 1, 5, fm, 6, va, dv, 7, bl, 8, 9, 0, 1, 1, 2, 3, 4, 1, 5, fn, 6, vb, dw, 7, bm, 8, 9, 0, 1));
}

TEST_CASE("the same dynamic state is not built again") {
    float fp[2]{1.f, 2.f}, cfp[2]{1.f, 2.f};
    uint32_t up[2]{3, 4}, cup[2]{3, 4};
    uint8_t raw[2]{5, 6}, craw[2]{5, 6};
    CHECK(dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    cfp[1] = 9.f;
    CHECK(!dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    cfp[1] = 2.f, cup[0] = 8;
    CHECK(!dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    cup[0] = 3, cup[1] = 4 | 1u << 31;   // (the words compared whole)
    CHECK(!dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    cup[1] = 4, craw[1] = 7;
    CHECK(!dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    craw[1] = 6, cfp[0] = -0.f, fp[0] = 0.f;   // (the floats by value: -0 is 0)
    CHECK(dyn_same(fp, 2, up, 2, raw, 2, cfp, cup, craw));
    CHECK(!dyn_same(fp, 0, up, 2, raw, 2, cfp, cup, craw));
}
