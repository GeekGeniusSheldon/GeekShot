// (compiled to assembly only, by tests.cmake: a counting lookup of ubo_ssbo_fast.h with the plain add, PLAIN, or the locked)
#include "vk_internal.h"
#include "cut/span_heat_header.inc"   // (the header, beside the stub vk_internal.h)
extern "C" bool span_hit(mkwvk::ReadSpanTable& t, uint64_t a, uint64_t s, uint64_t st, BufferRef& o) {
    return t.lookup(a, s, st, o, true, PLAIN);
}
