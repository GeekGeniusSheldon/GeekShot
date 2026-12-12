// Rebinding the same program, buffers or handles does not drop the draw's descriptors (vk_replay.cpp handles_unchanged and
// buf_unchanged, cut): each bind op asks before it bumps bind_gen.
#include "check.h"
#include "src_rules.h"

#include <cstdint>

#include "cut/same_bind.inc"

TEST_CASE("the same binding is not a new one") {
    const uint64_t have[] = {1, 2, 3}, next[] = {1, 2, 4};
    CHECK(handles_unchanged(have, have, 3));
    CHECK(handles_unchanged(have, next, 0));
    CHECK(!handles_unchanged(have, next, 3));
    CHECK(!handles_unchanged(have, next, -1));
    CHECK(buf_unchanged(1, 2, 0x1000, 64, 1, 2, 0x1000, 64));
    CHECK(!buf_unchanged(1, 2, 0x1000, 64, 1, 2, 0x2000, 64));
    CHECK(!buf_unchanged(1, 2, 0x1000, 64, 1, 3, 0x1000, 64));
    const std::string src = read_repo_file("gpu/vk/vk_replay.cpp");
    const struct { const char *from, *to, *ask; } ops[] = {{"case NOP_BIND_TEX:", "case NOP_STENCIL:", "handles_unchanged("},
                                                         {"case NOP_BIND_UBO:", "case NOP_BIND_TEX:", "buf_unchanged("},
                                                         {"case NOP_BIND_BUFS:", "case NOP_BIND_UBO:", "buf_unchanged("},
                                                         {"case NOP_BIND_PROGRAM:", "case NOP_BIND_STATE:", "std::memcmp(&s.prog"}};
    for (const auto& o : ops) {
        CAPTURE(o.from);
        const size_t a = src_at(src, o.from);
        src_in_order(src.substr(a, src_at(src, o.to) - a), {o.ask, "s.bind_gen++"});
    }
}
