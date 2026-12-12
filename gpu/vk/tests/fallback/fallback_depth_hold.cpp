// A mesh fallback's depth-only draws are held while the colour draw of the same culled list waits for its build
// (gpu/vk/vk_draw.cpp): the draw roles, the hold's 120-frame release and draw()'s order.
#include "check.h"
#include "fn_text.h"
#include "std_all.h"
struct Desc { bool is_written = false; };
struct Info {
    bool stores_global_memory = false;
    std::vector<Desc> storage_buffers_descriptors, image_buffer_descriptors, image_descriptors;
};
struct Stage { Info info; };
struct Program { uint32_t mask = 0; std::atomic<int> compute_state{0}; std::vector<Stage> stages; };
struct NvnState { struct { bool dw = false; } ds; };
struct Targets { int n = 0; const void* color[1] = {}; const void* depth = nullptr; };
struct DrawArgs { uint64_t indirect = 0; };
uint32_t target_write_mask(const Program& p, const NvnState&, int) { return p.mask; }
static uint64_t frame = 10;
uint64_t texture_frame_no() { return frame; }
#include "cut/fallback_hold.inc"
TEST_CASE("the draw roles and the depth-only draws' hold") {
    using R = FallbackRole;
    int t = 0;
    Program colour{0xf}, depth{0};
    NvnState writes{{true}}, tests{{false}};
    Targets both{1, {&t}, &t}, depth_only{0, {}, &t};
    DrawArgs listed{0x1000}, bare{0};
    CHECK(fallback_role_of(colour, tests, both, listed) == R::Colour);
    CHECK(fallback_role_of(depth, writes, both, listed) == R::DepthOnly);
    CHECK(fallback_role_of(depth, writes, depth_only, listed) == R::DepthOnly);
    CHECK(fallback_role_of(depth, tests, both, listed) == R::None);
    CHECK(fallback_role_of(depth, writes, both, bare) == R::None);
    Program writer;
    writer.stages.resize(1);
    writer.stages[0].info.stores_global_memory = true;
    CHECK((writes_memory(writer) && fallback_role_of(writer, writes, both, listed) == R::None));
    writer.stages[0].info = {};
    writer.stages[0].info.storage_buffers_descriptors.push_back({true});
    CHECK((writes_memory(writer) && fallback_role_of(writer, writes, both, listed) == R::None));
    writer.stages[0].info = {};
    writer.stages[0].info.image_buffer_descriptors.push_back({true});
    CHECK((writes_memory(writer) && fallback_role_of(writer, writes, both, listed) == R::None));
    writer.stages[0].info = {};
    writer.stages[0].info.image_descriptors.push_back({true});
    CHECK((writes_memory(writer) && fallback_role_of(writer, writes, both, listed) == R::None));
    CHECK(!fallback_list_held(0x1000));
    fallback_list_hold(0x1000, true);
    CHECK((fallback_list_held(0x1000) && !fallback_list_held(0x2000)));
    frame = 130; CHECK(fallback_list_held(0x1000));
    frame = 131; CHECK(!fallback_list_held(0x1000));
    fallback_list_hold(0x1000, true);
    fallback_list_hold(0x1000, false);
    CHECK(!fallback_list_held(0x1000));
}
