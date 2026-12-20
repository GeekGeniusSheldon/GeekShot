// draw()'s pass step (vk_draw.cpp, cut) under each RX_VK_DRAW_OVERHEAD_LEAN: the lean mode (the default) compares the open
// pass's targets itself and calls begin_pass only for other targets; 0 calls it for every draw; check (2) calls it too and
// counts any draw where the comparison and begin_pass's own (pass_keeps) differ. The lean mode trusts the targets' serial
// first, as begin_pass does under RX_VK_CMD_FAST, but only in the same depth layout. A mesh fallback draw's begin_pass may
// open a batch (mesh_batch_opens), only within the call.
#include "check.h"
#include "std_all.h"
#include "draw_overhead_lean.h"
using namespace mkwvk;
namespace {
template <typename T>
T H(uint64_t v) { return reinterpret_cast<T>(static_cast<uintptr_t>(v)); }
struct Texture {};
struct Pass {
    bool open = false;
    VkImageView color[8]{};
    VkImageView depth = VK_NULL_HANDLE;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    int n = 0;
    uint32_t width = 0, height = 0;
    uint64_t rt_serial = ~0ull;
};
struct Targets {
    VkImageView color_view[8]{};
    Texture* depth = nullptr;
    VkImageView depth_view = VK_NULL_HANDLE;
    VkImageLayout depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    int n = 0;
    uint32_t width = 0, height = 0;
    uint64_t rt_serial = ~0ull;
};
struct Program { bool fallback = false, writes = false; };
struct DrawArgs { bool mesh = false; };
#define FINE_SCOPE(x) ((void)0)
#include "cut/draw_pass_keeps.inc"
Pass ps;
bool mesh_batch_opens = false, opens_in_call = false;
int begins = 0, mismatches = 0, checks = 0;
uint64_t barrier_epoch = 0, shader_write_barrier_epoch = UINT64_MAX;   // (vk_texture.cpp's last barrier, vk_draw.cpp's last writing draw)
bool fallback_narrow_barriers_on() { return true; }
uint64_t barrier_last_epoch() { return barrier_epoch; }
bool cmd_fast = false;
[[maybe_unused]] bool cmd_fast_on() { return cmd_fast; }
void begin_pass(VkCommandBuffer, const Targets& at) {
    ++begins, opens_in_call = mesh_batch_opens;
    if (pass_keeps(ps, at)) return;   // (begin_pass's own test: the pass kept, no barrier)
    ++barrier_epoch;   // (a pass-start barrier)
    ps.open = true, ps.n = at.n, ps.depth = at.depth_view, ps.depth_layout = at.depth ? at.depth_layout : VK_IMAGE_LAYOUT_UNDEFINED;
    ps.width = at.width, ps.height = at.height, ps.rt_serial = at.rt_serial;
    for (int i = 0; i < 8; i++) ps.color[i] = i < at.n ? at.color_view[i] : VK_NULL_HANDLE;
}
[[maybe_unused]] void draw_lean_note_check(const char*, bool ok, bool = false, uint64_t = 0, uint64_t = 0) { ++checks, mismatches += !ok; }
[[maybe_unused]] bool mesh_batch_on() { return true; }
[[maybe_unused]] bool writes_memory(const Program& p) { return p.writes; }
void Step(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, const Targets& at, int lean_mode) {
    const bool joined = false, batched = false;
    (void)lean_mode;   // (main's block, before the lean comparison came back, read none)
    {
#include "cut/draw_pass_step.inc"
}
} // namespace

TEST_CASE("draw() begins a pass only for other targets under RX_VK_DRAW_OVERHEAD_LEAN, and for every draw without it") {
    VkCommandBuffer cmd = H<VkCommandBuffer>(1);
    Texture depth;
    Targets a{};
    a.n = 2, a.color_view[0] = H<VkImageView>(0x11), a.color_view[1] = H<VkImageView>(0x12);
    a.depth = &depth, a.depth_view = H<VkImageView>(0x21), a.width = 1280, a.height = 720;
    Targets b = a;
    b.color_view[1] = H<VkImageView>(0x13);
    Targets c = b;
    c.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    for (int lean : {0, 1, 2}) {
        CAPTURE(lean);
        ps = Pass{}, begins = mismatches = checks = 0, cmd_fast = false;
        const Program plain{}, fallback{true};
        const DrawArgs draw{}, mesh{true};
        Step(cmd, plain, draw, a, lean);   // (no pass open)
        CHECK((begins == 1 && ps.open && ps.color[1] == a.color_view[1]));
        Step(cmd, plain, draw, a, lean);   // (the same targets)
        Step(cmd, plain, draw, a, lean);
        CHECK_MESSAGE(begins == (lean == 1 ? 1 : 3), "same targets should skip repeated begin_pass calls only in lean mode");
        const int before = begins;
        Step(cmd, fallback, mesh, b, lean);   // (another colour target, a mesh fallback draw)
        CHECK_MESSAGE((begins == before + 1 && ps.color[1] == b.color_view[1]), "other targets: no pass begun");
        CHECK(opens_in_call);
        CHECK(!mesh_batch_opens);   // (only within the call)
        Step(cmd, plain, draw, c, lean);   // (the depth in another layout)
        CHECK_MESSAGE((begins == before + 2 && ps.depth_layout == c.depth_layout), "another depth layout: no pass begun");
        CHECK(!opens_in_call);
        CHECK(mismatches == 0);
        CHECK_MESSAGE(checks == (lean == 2 ? 5 : 0), "check mode compares each draw's decision, the others none");
    }
}

TEST_CASE("a draw whose shaders write memory notes the barrier its own pass start made, any other draw none") {
    VkCommandBuffer cmd = H<VkCommandBuffer>(1);
    Targets a{};
    a.n = 1, a.color_view[0] = H<VkImageView>(0x11);
    ps = Pass{}, barrier_epoch = 4, shader_write_barrier_epoch = UINT64_MAX, cmd_fast = false;
    Step(cmd, Program{}, DrawArgs{}, a, 1);
    CHECK(shader_write_barrier_epoch == UINT64_MAX);
    ps = Pass{};
    Step(cmd, Program{false, true}, DrawArgs{}, a, 1);
    CHECK_MESSAGE(shader_write_barrier_epoch == 6, "the epoch after begin_pass, not before it");
}

TEST_CASE("draw()'s lean pass step trusts the targets' serial under RX_VK_CMD_FAST, in the same depth layout only") {
    VkCommandBuffer cmd = H<VkCommandBuffer>(1);
    Texture depth;
    Targets a{};
    a.n = 1, a.color_view[0] = H<VkImageView>(0x11), a.depth = &depth, a.depth_view = H<VkImageView>(0x21);
    a.width = 1280, a.height = 720, a.rt_serial = 7;
    Targets moved = a;   // (the same serial, attachments that differ: only the serial can keep the pass)
    moved.color_view[0] = H<VkImageView>(0x14);
    Targets relaid = a;   // (the same serial and attachments, the depth in another layout)
    relaid.depth_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    const Program plain{};
    const DrawArgs draw{};
    for (bool fast : {false, true}) {
        CAPTURE(fast);
        ps = Pass{}, begins = mismatches = checks = 0, cmd_fast = fast;
        Step(cmd, plain, draw, a, 1);
        Step(cmd, plain, draw, moved, 1);
        CHECK_MESSAGE(begins == (fast ? 1 : 2), "a matching serial keeps the pass only under RX_VK_CMD_FAST");
        ps = Pass{}, begins = 0;
        Step(cmd, plain, draw, a, 1);
        Step(cmd, plain, draw, relaid, 1);
        CHECK_MESSAGE((begins == 2 && ps.depth_layout == relaid.depth_layout), "another depth layout: no pass begun");
        ps = Pass{}, begins = mismatches = checks = 0;
        Step(cmd, plain, draw, a, 2);
        Step(cmd, plain, draw, a, 2);
        CHECK((checks == 2 && mismatches == 0));
        Step(cmd, plain, draw, moved, 2);   // (a serial that names other attachments: check mode reports it under RX_VK_CMD_FAST)
        CHECK_MESSAGE(mismatches == (fast ? 1 : 0), "a serial hit pass_keeps refuses: reported in check mode");
    }
}
