// draw()'s 8-bit index path (vk_draw.cpp, cut from the 8-bit widening decision to the end of the quads path) on a device without
// VK_EXT_index_type_uint8: quads' indices are read on the CPU and bound as 32-bit, so they are drawn; triangles select 16-bit indices.
#include "check.h"
#include "std_all.h"
enum VkIndexType { VK_INDEX_TYPE_UINT16 = 0, VK_INDEX_TYPE_UINT32 = 1, VK_INDEX_TYPE_UINT8_EXT = 1000265000 };
enum { NVN_DRAW_PRIMITIVE_TRIANGLES = 0x4, NVN_DRAW_PRIMITIVE_QUADS = 0x7 };
using VkCommandBuffer = int;
using VkBuffer = int;
int skipped, draws, binds, bound_type = -1, drawn_count, drawn_instances;
#define SKIP_HERE() { ++skipped; return; }
struct Dev { bool index_uint8 = false; uint32_t driver_id = 0; struct { bool driver_census = false; } policy; } dev;   // (driver_id: not MoltenVK, no Index8 notes)
template <class D> static void index8_note(const D&) {}
constexpr uint32_t VK_DRIVER_ID_MOLTENVK = 14;
struct Occ { void issue() {} } occ;
struct Stream { uint8_t* mapped; VkBuffer stream = 1; };
uint8_t mapped[4096];
Stream stream{mapped};
Stream* cur = &stream;
struct Stats { int draws = 0; } ps;
int st_draws;
std::vector<uint8_t> game;   // (the game's index buffer)
bool memory_read_as_submitted(uint64_t, void* dst, uint64_t n) {
    if (n > game.size()) return false;
    std::memcpy(dst, game.data(), n);
    return true;
}
uint64_t stream_alloc(uint64_t, uint64_t) { return 0; }
void bind_index(VkCommandBuffer, VkBuffer, uint64_t, VkIndexType type) { ++binds, bound_type = type; }
void vkCmdDrawIndexed(VkCommandBuffer, uint32_t count, uint32_t instances, uint32_t, int32_t, uint32_t) {
    ++draws, drawn_count = (int)count, drawn_instances = (int)instances;
}
struct DrawArgs {
    bool indexed = true, indirect = false;
    int itype = 0, prim = NVN_DRAW_PRIMITIVE_QUADS, count = 0, first = 0, instances = 1, base_vertex = 0, base_instance = 0;
    uint64_t ibuf = 0x1000;
};
using VkPrimitiveTopology = int;
enum { VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST,
       VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_PATCH_LIST };
// (IndirectQuads, quad_draws.h: the triangles; DrawId's direct records; the census and perf lines off)
#include "gpu/vk/quad_draws.h"
#include "gpu/vk/drawid_direct.h"
struct Program { uint64_t key = 0; };
struct PipeEntry {};
using VkPipeline = int;
static bool quad_rotated() { return false; }
static void quad_drawn(const Program&, bool) {}
template <class... A> static bool drawid_indirect(A&&...) { return false; }
template <class... A> static void census_draw(A&&...) {}
template <class... A> static void census_fan_draw(A&&...) {}
template <class... A> static void provoking_note(A&&...) {}
template <class... A> static void perf_drawn(A&&...) {}
static bool perf_timeline_on() { return false; }
namespace perf_lines { inline bool lines() { return false; } }
#include "cut/u8_restart.inc"
void draw(const DrawArgs& d) {
    VkCommandBuffer cmd = 0;
    struct { bool restart = false; } s;
    const auto topo = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const auto game_topo = topo;
    Program p;
    PipeEntry e, *pe = &e;
    VkPipeline pl = 0;
#include "cut/uint8_quads.inc"
        return;
    }
    bound_type = itype;
}
void reset() { skipped = draws = binds = drawn_count = drawn_instances = 0, bound_type = -1; std::memset(mapped, 0xCD, sizeof mapped); }

TEST_CASE("8-bit quads are drawn without uint8 index support; 8-bit triangles select the widened type") {
    reset();
    game = {0x00, 0x80, 0xFF, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    DrawArgs quads;
    quads.count = 8;
    draw(quads);
    const uint32_t want[12] = {0x00, 0x80, 0xFF, 0x00, 0xFF, 0x01, 0x7F, 0x80, 0xFE, 0x7F, 0xFE, 0xFF};
    CHECK((!skipped && draws == 1));
    CHECK((binds == 1 && bound_type == VK_INDEX_TYPE_UINT32));
    CHECK((drawn_count == 12 && drawn_instances == 1));
    CHECK(std::memcmp(mapped, want, sizeof want) == 0);   // (each byte one 32-bit index, two triangles a quad)
    reset();
    DrawArgs tris;
    tris.prim = NVN_DRAW_PRIMITIVE_TRIANGLES, tris.count = 3;
    draw(tris);
    CHECK((!skipped && !draws && !binds && bound_type == VK_INDEX_TYPE_UINT16));
    dev.index_uint8 = true;
    draw(tris);
    CHECK((!skipped && bound_type == VK_INDEX_TYPE_UINT8_EXT));
    dev.index_uint8 = false;
}
