// The depth draws of a skinned mesh the game no longer shows are left out (#1370: the camera inside Link, its z-prepass
// followed by the upscalers): hidden_mesh.h's Tracker over frames as the game draws them, and where draw() asks it.
#include "check.h"
#include "hidden_mesh.h"
#include "std_all.h"
#define NEED(...) CHECK((__VA_ARGS__))
using namespace mkwvk::hidden_mesh;
constexpr uint64_t kScene = 0x5ce7e, kOther = 0x07e4;   // (the scene's depth target, and another of its size)
static int scene_asks = 0;
static bool is_scene(uint64_t target) { return scene_asks++, target == kScene; }
struct Draws {
    uint64_t key;
    int depth, colour;
    bool query, colour_elsewhere, stencil;
    Draws(uint64_t k, int d, int c, bool q = false, bool e = false, bool st = false)
        : key(k), depth(d), colour(c), query(q), colour_elsewhere(e), stencil(st) {}
};
static Draw depth_draw(uint64_t key, bool query = false, bool stencil = false, uint64_t target = kScene) {
    Draw d;
    d.key = key, d.program = 0x1000 + key, d.target = target, d.skinned = true, d.depth_write = true;
    d.stencil = stencil, d.query = query;
    return d;
}
static Draw colour_draw(uint64_t key, uint64_t target = kScene, bool skinned = true) {
    Draw d;
    d.key = key, d.program = 0x2000 + key, d.target = target, d.skinned = skinned, d.colour = true;
    return d;
}

// (one frame as the game draws it: every mesh's depth draws first, its z-prepass, then the colour. The depth draws left out)
static int frame(Tracker& t, uint64_t f, const std::vector<Draws>& meshes, bool rule = true, Summary* s = nullptr) {
    const Summary sum = t.begin(f);
    if (s) *s = sum;
    int out = 0;
    for (const Draws& m : meshes)
        for (int i = 0; i < m.depth; i++) out += t.draw(depth_draw(m.key, m.query, m.stencil), rule, is_scene);
    for (const Draws& m : meshes)
        for (int i = 0; i < m.colour; i++) t.draw(colour_draw(m.key, m.colour_elsewhere ? kOther : kScene), rule, is_scene);
    return out;
}

// (Link: 30 meshes, one depth draw and one colour draw each)
static std::vector<Draws> link(bool colour, bool query = false, bool stencil = false) {
    std::vector<Draws> v;
    for (uint64_t i = 0; i < 30; i++) v.push_back(Draws(0x7fb0000000ull + i * 0x1100, 1, colour ? 1 : 0, query, false, stencil));
    return v;
}

TEST_CASE("the hidden-mesh rule over the game's frames") {
    NEED(kHiddenAfter == 3);
    {   // (Link visible: nothing left out; the camera in him: drawn for kHiddenAfter frames, then all 30 left out a frame;
        //  out again: the frame his colour comes back still has them left out, and is counted; the next ones none)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 100;
        for (int i = 0; i < 20; i++) NEED(frame(*t, f++, link(true)) == 0);
        for (uint32_t i = 0; i < kHiddenAfter; i++) NEED(frame(*t, f++, link(false)) == 0);
        for (int i = 0; i < 10; i++) NEED(frame(*t, f++, link(false)) == 30);
        Summary s;
        NEED(frame(*t, f++, link(true), true, &s) == 30);   // (decided before the colour came)
        NEED(s.frame == f - 2 && s.meshes == 30 && s.bare == 30 && s.coloured == 0 && s.hidden == 30 && s.inherited == 30);
        NEED(s.f && s.f->left_out == 30 && s.f->depth_draws == 30 && s.f->back == 0 && s.f->stencil == 0);
        NEED(s.one && s.one->key >= 0x7fb0000000ull && s.f->scene_colour == 0);
        NEED(frame(*t, f++, link(true), true, &s) == 0);
        NEED(s.coloured == 30 && s.hidden == 0 && s.inherited == 30 && s.f->back == 30 && s.f->scene_colour == 30);
        for (int i = 0; i < 10; i++) NEED(frame(*t, f++, link(true), true, &s) == 0);
        NEED(s.f->back == 0 && s.f->left_out == 0);
        // (and in again: the same; the stencil test of the draws left out is counted)
        for (uint32_t i = 0; i < kHiddenAfter; i++) NEED(frame(*t, f++, link(false, false, true)) == 0);
        NEED(frame(*t, f++, link(false, false, true)) == 30);
        NEED(frame(*t, f++, link(false, false, true), true, &s) == 30);
        NEED(s.f->stencil == 30);
    }
    {   // (the scene's depth target is asked about once a frame, at its first skinned depth draw)
        auto t = std::make_unique<Tracker>();
        scene_asks = 0;
        for (uint64_t f = 1; f <= 5; f++) frame(*t, f, link(true));
        NEED(scene_asks == 5);
    }
    {   // (a mesh that never had colour: never left out)
        auto t = std::make_unique<Tracker>();
        for (uint64_t f = 1; f < 40; f++) NEED(frame(*t, f, {Draws(0x5000, 2, 0)}) == 0);
    }
    {   // (the game's culling: an occluded mesh's depth draws carry its occlusion query and are drawn, however long it is
        //  hidden; the summary counts them)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
        Summary s;
        for (int i = 0; i < 20; i++) NEED(frame(*t, f++, link(false, true), true, &s) == 0);
        NEED(s.f && s.f->kept_query == 30 && s.f->left_out == 0 && s.hidden == 30);
    }
    {   // (meshes that blink, their depth drawn every frame: never left out, so the EQUAL colour test still finds it)
        for (int period : {1, 2}) {
            auto t = std::make_unique<Tracker>();
            uint64_t f = 1;
            for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
            for (int i = 0; i < 60; i++) NEED(frame(*t, f++, link((i / period) % 2 != 0)) == 0);
        }
        // (a colour lost for one frame or two: nothing left out either)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int gap = 1; gap < (int)kHiddenAfter; gap++) {
            for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
            for (int i = 0; i < gap; i++) NEED(frame(*t, f++, link(false)) == 0);
            NEED(frame(*t, f++, link(true)) == 0);
        }
    }
    {   // (the limit: a mesh that blinks with kHiddenAfter frames off loses its first frame back each time; the log counts it)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
        int backs = 0;
        for (int cycle = 0; cycle < 5; cycle++) {
            for (uint32_t i = 0; i < kHiddenAfter; i++) frame(*t, f++, link(false));
            NEED(frame(*t, f++, link(true)) == 30);
            Summary s;
            frame(*t, f, link(false), true, &s);   // (the next frame closes the one with the colour back)
            backs += s.f->back;
            f++;
            frame(*t, f++, link(true));   // (and one frame on, so each cycle starts from colour)
        }
        NEED(backs == 5 * 30);
    }
    {   // (colour into another target is colour, and so is colour from a draw that is no skinned one (another program,
        //  another target size): a mesh shown there is not hidden)
        for (int how = 0; how < 2; how++) {
            auto t = std::make_unique<Tracker>();
            for (uint64_t f = 1; f < 30; f++) {
                t->begin(f);
                int out = t->draw(depth_draw(0x6000), true, is_scene);
                if (how == 0) t->draw(colour_draw(0x6000, kOther), true, is_scene);
                else t->draw(colour_draw(0x6000, 0, false), true, is_scene);
                NEED(out == 0);
            }
        }
        // (but a draw that is no skinned one, from a buffer nobody follows, counts nothing)
        auto t = std::make_unique<Tracker>();
        t->begin(1);
        t->draw(colour_draw(0x6100, kScene, false), true, is_scene);
        NEED(!t->active() && !t->followed(0x6100));
    }
    {   // (depth into another target than the scene's (another view of the scene's size, a shadow): never counted, never
        //  left out, even from a hidden mesh)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
        for (int i = 0; i < 10; i++) {
            const int out = frame(*t, f, link(false));
            NEED(!t->draw(depth_draw(0x7fb0000000ull, false, false, kOther), true, is_scene));
            NEED(!t->draw(depth_draw(0x7fb0000000ull, false, false, 0), true, is_scene));
            NEED(out == (i < (int)kHiddenAfter ? 0 : 30));
            f++;
        }
        // (a draw with no vertex from stream 0 (key 0): nothing)
        Draw none = depth_draw(0);
        NEED(!t->draw(none, true, is_scene));
        none = colour_draw(0);
        t->draw(none, true, is_scene);
        NEED(!Tracker::find(t->now, 0));
    }
    {   // (a frame skipped: nothing is known of the frame before, so a hidden mesh is drawn, and stays drawn until it
        //  has colour again; the same for a mesh with no draw at all in a frame)
        for (int missing = 0; missing < 2; missing++) {
            auto t = std::make_unique<Tracker>();
            uint64_t f = 1;
            for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true)) == 0);
            for (uint32_t i = 0; i < kHiddenAfter; i++) NEED(frame(*t, f++, link(false)) == 0);
            if (missing) NEED(frame(*t, f++, {Draws(0x9000, 1, 1)}) == 0);   // (another mesh's frame: Link's not followed)
            else f++;                                                          // (no draw at all in that frame)
            for (int i = 0; i < 10; i++) NEED(frame(*t, f++, link(false)) == 0);
            for (int i = 0; i < 2; i++) NEED(frame(*t, f++, link(true)) == 0);
            for (uint32_t i = 0; i < kHiddenAfter; i++) NEED(frame(*t, f++, link(false)) == 0);
            NEED(frame(*t, f++, link(false)) == 30);
        }
    }
    {   // (a full table: kSlots * 3 / 4 meshes followed, the next ones not, and never left out; the first ones still are)
        auto t = std::make_unique<Tracker>();
        std::vector<Draws> all;
        for (uint64_t i = 0; i < kSlots * 3 / 4; i++) all.push_back(Draws(0x100000 + i * 0x40, 1, 1));
        all.push_back(Draws(0xdead000, 1, 1));
        uint64_t f = 1;
        Summary s;
        for (int i = 0; i < 5; i++) NEED(frame(*t, f++, all) == 0);
        all.back().colour = 0;
        all.front().colour = 0;
        int out = 0;
        for (int i = 0; i < 10; i++) out += frame(*t, f++, all, true, &s);
        NEED(out == 10 - (int)kHiddenAfter);   // (the first mesh, from its kHiddenAfter-th frame without colour)
        NEED(s.f && s.f->over == 1 && s.f->meshes == kSlots * 3 / 4);
        NEED(!Tracker::find(t->now, 0xdead000) && Tracker::find(t->now, 0x100000));
    }
    {   // (the rule off: everything counted, nothing left out)
        auto t = std::make_unique<Tracker>();
        uint64_t f = 1;
        Summary s;
        for (int i = 0; i < 5; i++) NEED(frame(*t, f++, link(true), false) == 0);
        for (int i = 0; i < 10; i++) NEED(frame(*t, f++, link(false), false, &s) == 0);
        NEED(s.hidden == 30 && s.f && s.f->left_out == 0 && s.f->depth_draws == 30);
    }
    {   // (begin: the same frame again is no new frame; what is followed and when)
        auto t = std::make_unique<Tracker>();
        NEED(!t->active() && t->begin(7).frame == ~0ull && t->begin(7).frame == ~0ull);
        t->draw(colour_draw(0x4000), true, is_scene);
        NEED(t->active() && t->followed(0x4000) && !t->followed(0x4040) && !t->followed(0));
        NEED(t->begin(8).frame == 7 && t->followed(0x4000));   // (in the frame before)
        NEED(t->begin(9).frame == 8 && !t->followed(0x4000) && !t->active());
    }
}
