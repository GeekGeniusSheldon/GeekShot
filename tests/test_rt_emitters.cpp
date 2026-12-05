// The lantern lights' rules (gpu/vk/rt_emitters_policy.h) run on invented draws: which draws are bulbs and why not, the light made (colour, radius, range), the list (held by place,
// the stronger of two draws of a frame, a dim draw's light let go, a particle's light let go with its draw, the cap, an area change), and the record the passes read.
// tests/test_rt_emitters.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_emitters_policy.h"

#include <cmath>
#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace re = mkwvk::rt_emitters;

namespace {
bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); }

/// The Market gate's lantern at night: a small ball, alpha blended, colour from the draw's words
re::BulbDraw lantern(float x = 1.0f, float y = 2.0f, float z = 3.0f) {
    re::BulbDraw d;
    d.rgb[0] = 6.7f, d.rgb[1] = 3.2f, d.rgb[2] = 1.0f, d.alpha = 0.5f;
    d.exact = d.alpha_exact = d.blended = true, d.src = re::kBlendSrcAlpha, d.dst = re::kBlendOneMinusSrcAlpha;
    d.placed = true, d.centre[0] = x, d.centre[1] = y, d.centre[2] = z, d.radius = 0.05f, d.tris = 80;
    return d;
}
}  // namespace

int main() {
    const float eye[3] = {0, 0, 0};

    // the blend's weight
    CHECK("source factor one: all", re::blend_weight(re::kBlendOne, 0, 0.3f) == 1.0f);
    CHECK("source alpha over one minus source alpha: alpha", re::blend_weight(re::kBlendSrcAlpha, re::kBlendOneMinusSrcAlpha, 0.3f) == 0.3f);
    CHECK("source alpha added: alpha", re::blend_weight(re::kBlendSrcAlpha, re::kBlendOne, 0.3f) == 0.3f);
    CHECK("a blend we do not know has no weight", re::blend_weight(0x9, 0x9, 0.3f) < 0.0f && re::blend_weight(re::kBlendSrcAlpha, 0x9, 0.3f) < 0.0f);

    // a lantern: colour = rgb * alpha, the radius 15 cm, the range where C R^2 / d^2 has fallen to 0.02, a place, a key
    {
        re::Emitter e;
        const re::Verdict v = re::make_bulb(lantern(), eye, 0x38cdd9d8563b16ebull, e);
        CHECK("a lantern is taken", v == re::kTaken);
        CHECK("its colour is rgb times the blend's weight", near(e.colour[0], 3.35f) && near(e.colour[1], 1.6f) && near(e.colour[2], 0.5f));
        CHECK("its radius is 15 cm", near(e.radius, 0.15f));
        const float expect = 0.15f * std::sqrt(3.35f / 0.02f);
        CHECK("its range is where its irradiance falls to the cutoff", near(e.range, expect, 1e-3f) && e.range > 1.0f && e.range < re::kRangeMax);
        CHECK("its place and program", e.place[0] == 1.0f && e.place[2] == 3.0f && e.program == 0x38cdd9d8563b16ebull && e.key == re::key_of(e.place));
        CHECK("what was drawn is kept for the log", near(e.shown[0], 6.7f));
        CHECK("the far field C R^2 at the range is the cutoff of a unit lamp", near(peak(e) * e.radius * e.radius / (e.range * e.range), 0.02f, 1e-3f));
    }
    // a light too bright for the cap grows its radius and keeps its far field
    {
        re::BulbDraw d = lantern();
        d.rgb[0] = 400.0f, d.alpha = 1.0f, d.src = re::kBlendOne;
        re::Emitter e;
        CHECK("taken", re::make_bulb(d, eye, 1, e) == re::kTaken);
        CHECK("colour held at the cap", near(re::peak(e), re::kColourMax));
        CHECK("the radius grows by sqrt(400 / 100), the far field C R^2 stays", near(e.radius, 0.3f) && near(re::peak(e) * e.radius * e.radius, 400.0f * 0.15f * 0.15f, 1e-3f));
    }
    // a range is held to its bounds
    {
        re::BulbDraw d = lantern();
        d.rgb[0] = d.rgb[1] = d.rgb[2] = 0.06f, d.alpha = 1.0f, d.src = re::kBlendOne;
        re::Emitter e;
        CHECK("a dim bulb is taken", re::make_bulb(d, eye, 1, e) == re::kTaken);
        CHECK("its range is at least twice its radius", e.range >= 2.0f * e.radius);
        d.rgb[0] = d.rgb[1] = d.rgb[2] = 90.0f;
        CHECK("a bright one is taken", re::make_bulb(d, eye, 1, e) == re::kTaken);
        CHECK("its range is at most 30 m", e.range <= re::kRangeMax && e.range > 1.0f);
    }
    // why not
    {
        re::Emitter e;
        re::BulbDraw d = lantern();
        d.blended = false;
        CHECK("not blended", re::make_bulb(d, eye, 1, e) == re::kNoBlend);
        d = lantern(), d.src = 0x9;
        CHECK("a blend we do not know", re::make_bulb(d, eye, 1, e) == re::kBlendUnknown);
        d = lantern(), d.exact = false;
        CHECK("a colour that is not exact", re::make_bulb(d, eye, 1, e) == re::kNotExact);
        d = lantern(), d.alpha_exact = false;
        CHECK("an alpha that is not exact", re::make_bulb(d, eye, 1, e) == re::kNotExact);
        d = lantern(), d.placed = false;
        CHECK("no place", re::make_bulb(d, eye, 1, e) == re::kNoPlace);
        d = lantern(), d.centre[1] = NAN;
        CHECK("a place that is not a number", re::make_bulb(d, eye, 1, e) == re::kNoPlace);
        d = lantern(), d.rgb[0] = 0.16f, d.rgb[1] = 0.07f, d.rgb[2] = 0.02f, d.alpha = 0.1f;
        CHECK("by day the same ball is out: dim", re::make_bulb(d, eye, 1, e) == re::kDim && e.key == re::key_of(e.place));
        d = lantern(), d.tris = 600;
        CHECK("over 512 triangles is no bulb", re::make_bulb(d, eye, 1, e) == re::kShape);
        d = lantern(), d.tris = 0;
        CHECK("no triangles is no bulb", re::make_bulb(d, eye, 1, e) == re::kShape);
        d = lantern(), d.radius = 0.6f;
        CHECK("a ball over half a metre is no bulb", re::make_bulb(d, eye, 1, e) == re::kShape);
        d = lantern(1000.0f, 0, 0);
        CHECK("a place 1000 m from the camera is no place", re::make_bulb(d, eye, 1, e) == re::kFar);
        CHECK("with no camera there is no distance test", re::make_bulb(d, nullptr, 1, e) == re::kTaken);
        d = lantern(), d.rgb[0] = NAN, d.rgb[1] = d.rgb[2] = 0.0f;
        CHECK("a colour that is not a number counts as 0: dim", re::make_bulb(d, eye, 1, e) == re::kDim);
        for (uint32_t v = 0; v < re::kVerdicts; v++) CHECK("every verdict has words", re::verdict_name(v) && *re::verdict_name(v));
    }
    // keys: lights within 5 cm are one
    {
        const float a[3] = {1.0f, 2.0f, 3.0f}, near_a[3] = {1.01f, 2.0f, 3.0f}, far_a[3] = {1.2f, 2.0f, 3.0f};
        CHECK("a place within the cell is one key", re::key_of(a) == re::key_of(near_a));
        CHECK("another place is another key", re::key_of(a) != re::key_of(far_a));
    }
    // the list
    {
        re::List list;
        re::Stats stats;
        bool is_new = false;
        re::Emitter e, f;
        CHECK("a", re::make_bulb(lantern(), eye, 1, e) == re::kTaken);
        CHECK("a light is new", list.note(10, e, stats, &is_new) == re::kTaken && is_new && list.size() == 1 && stats.created == 1);
        is_new = false;
        CHECK("the same place again, another frame: carried, not new", list.note(11, e, stats, &is_new) == re::kTaken && !is_new && list.size() == 1 && stats.merged == 0);
        re::BulbDraw weak = lantern();
        weak.rgb[0] = 1.0f, weak.rgb[1] = 0.5f, weak.rgb[2] = 0.2f;
        CHECK("b", re::make_bulb(weak, eye, 1, f) == re::kTaken);
        CHECK("a second draw of the frame: merged, the stronger stands", list.note(11, f, stats) == re::kTaken && stats.merged == 1 && near(list.brightest()->colour[0], e.colour[0]));
        CHECK("and the other way: a weaker light of the next frame stands", list.note(12, f, stats) == re::kTaken && near(list.brightest()->colour[0], f.colour[0]));
        CHECK("a dim draw's light is let go", list.drop(e.key) && list.size() == 0 && !list.drop(e.key));
        // particles: drawn in few frames, not in this one
        re::Emitter ember;
        re::BulbDraw d = lantern(5, 5, 5);
        CHECK("c", re::make_bulb(d, eye, 1, ember) == re::kTaken);
        for (uint64_t frame = 100; frame < 100 + re::kAnchorFrames; frame++) CHECK("anchored", list.note(frame, ember, stats) == re::kTaken);
        re::Emitter spark;
        d = lantern(9, 9, 9);
        CHECK("d", re::make_bulb(d, eye, 1, spark) == re::kTaken);
        list.note(100 + re::kAnchorFrames - 1, spark, stats);
        CHECK("two lights held", list.size() == 2);
        CHECK("the light seen this frame stays whatever its age", list.drop_particles(100 + re::kAnchorFrames - 1) == 0);
        CHECK("the one drawn in a frame and not in the next is a particle's: let go; the anchored one (45 frames) stays", list.drop_particles(100 + re::kAnchorFrames) == 1 && list.size() == 1);
        CHECK("the anchored one is kept while unseen", list.drop_particles(100 + 4 * re::kAnchorFrames) == 0 && list.size() == 1);
        std::vector<re::Emitter> held;
        list.lights(held);
        CHECK("the held lights", held.size() == 1 && held[0].key == ember.key);
        CHECK("an area's change lets every light go", list.clear() == 1 && list.size() == 0 && list.brightest() == nullptr);
    }
    // the cap
    {
        re::List list;
        list.cap = 4;
        re::Stats stats;
        uint32_t taken = 0, refused = 0;
        for (int i = 0; i < 10; i++) {
            re::Emitter e;
            re::make_bulb(lantern(static_cast<float>(i) * 3.0f, 1, 1), eye, 1, e);
            (list.note(1, e, stats) == re::kTaken ? taken : refused)++;
        }
        CHECK("beyond the cap a light is refused, not taken", taken == 4 && refused == 6 && list.size() == 4);
        CHECK("the cap is the grid's capacity", re::kCap == 1024);
    }
    // the area
    {
        const float a[3] = {0, 0, 0}, b[3] = {10, 0, 0}, c[3] = {40, 0, 0};
        CHECK("a step of 10 m is the same area", !re::area_changed(b, a, 101, 100));
        CHECK("a step of 40 m is another", re::area_changed(c, a, 101, 100));
        CHECK("a gap of frames with no scene is another", re::area_changed(a, a, 100 + re::kGap + 1, 100) && !re::area_changed(a, a, 100 + re::kGap, 100));
        CHECK("no frame before is no gap (the camera hook asks only with one)", !re::area_changed(a, a, 100000, 0));
    }
    // the gain and the record
    {
        re::Emitter e;
        re::make_bulb(lantern(), eye, 1, e);
        const float range = e.range, radius = e.radius, c0 = e.colour[0];
        re::apply_gain(e, re::kGain);
        CHECK("the gain scales the colour and nothing else", near(e.colour[0], c0 * 0.328f) && e.range == range && e.radius == radius && re::kGain == 0.328f);
        const mkwvk::rt_lights::GpuLight g = re::gpu_light(e);
        CHECK("the record: place, colour, one over the range and radius", g.position[1] == 2.0f && near(g.colour[0], e.colour[0]) && near(g.inv_range, 1.0f / range) && near(g.inv_radius, 1.0f / radius));
    }
    std::puts("ok");
    return 0;
}
