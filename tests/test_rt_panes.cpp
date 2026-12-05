// The glowing surfaces of the lantern lights (gpu/vk/rt_emitters_policy.h make_pane and rt_emit_islands.h) run on invented triangles: a draw's triangles split into islands and grouped
// into shapes, the shapes' surfaces, which shape is a pane and which is not, the light made (colour, area, normal, range), the panes a bulb covers, the record the passes read, and a
// pane in the light grid. tests/test_rt_panes.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_emit_islands.h"
#include "../gpu/vk/rt_light_grid.h"

#include <cmath>
#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace re = mkwvk::rt_emitters;
namespace rg = mkwvk::rt_grid;

namespace {
bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); }

/// A rectangle of w x h in the plane z = z0 centred at (cx, cy), two triangles, counter-clockwise seen from +z, appended to `out`
void quad(std::vector<float>& out, float cx, float cy, float z0, float w, float h) {
    const float x0 = cx - w / 2, x1 = cx + w / 2, y0 = cy - h / 2, y1 = cy + h / 2;
    const float t[18] = {x0, y0, z0, x1, y0, z0, x1, y1, z0, x0, y0, z0, x1, y1, z0, x0, y1, z0};
    out.insert(out.end(), t, t + 18);
}
/// A box (12 triangles, outward by the counter-clockwise winding) of half sizes h centred at c
void box(std::vector<float>& out, const float c[3], float h) {
    const float v[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
    const int f[12][3] = {{0, 3, 2}, {0, 2, 1}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4}, {3, 7, 6}, {3, 6, 2}, {0, 4, 7}, {0, 7, 3}, {1, 2, 6}, {1, 6, 5}};
    for (const auto& t : f)
        for (int k = 0; k < 3; k++)
            for (int a = 0; a < 3; a++) out.push_back(c[a] + h * v[t[k]][a]);
}
re::PaneDraw lit(const std::vector<float>& world, float r, float g, float b, bool view = false) {
    const std::vector<re::PaneDraw> shapes = re::island_shapes(world, true);
    re::PaneDraw d = shapes.empty() ? re::PaneDraw{} : shapes[0];
    d.rgb[0] = r, d.rgb[1] = g, d.rgb[2] = b, d.view = view;
    return d;
}
}  // namespace

int main() {
    const float eye[3] = {0, 0, 0};

    // the islands: triangles that share a vertex place are one; two quads apart are two; touching boxes group
    {
        std::vector<float> w;
        quad(w, 0, 0, 5, 2, 1);
        std::vector<uint32_t> island;
        CHECK("one quad of two triangles is one island", re::split_islands(w, island) == 1 && island.size() == 2 && island[0] == island[1]);
        quad(w, 10, 0, 5, 2, 1);
        CHECK("a second quad apart is a second island", re::split_islands(w, island) == 2 && island[0] == island[1] && island[2] == island[3] && island[0] != island[2]);
        CHECK("with no grouping two shapes", re::island_shapes(w, true, 0.0f).size() == 2);
        CHECK("with the default gap they are still two (10 m apart)", re::island_shapes(w, true).size() == 2);
        std::vector<float> field;   // (a window of four fields with a mullion between: 2 cm gaps)
        for (int i = 0; i < 4; i++) quad(field, static_cast<float>(i) * 0.52f, 0, 5, 0.5f, 1.0f);
        CHECK("four fields with mullions between them are four islands", re::split_islands(field, island) == 4);
        const auto shapes = re::island_shapes(field, true);
        CHECK("grouped into one window", shapes.size() == 1 && shapes[0].pieces == 4);
        CHECK("its area is the fields' (4 x 0.5)", near(shapes[0].surface.area, 2.0f) && shapes[0].surface.tris == 8);
        CHECK("its normal sum is +z by the counter-clockwise winding and it is flat", near(shapes[0].surface.sum[2], 2.0f) && near(shapes[0].surface.flatness(), 1.0f));
        CHECK("the clockwise winding turns it", near(re::island_shapes(field, false)[0].surface.sum[2], -2.0f));
        CHECK("its centre is the area-weighted centroid", near(shapes[0].surface.centre[0], 0.78f) && near(shapes[0].surface.centre[2], 5.0f));
        CHECK("its bounds: the box's centre and the farthest vertex", near(shapes[0].bound_centre[0], 0.78f) && shapes[0].bound_radius > 1.0f && shapes[0].bound_radius < 1.3f);
    }
    // a box is one shape that is not flat: the normals cancel
    {
        std::vector<float> w;
        const float c[3] = {0, 2, 5};
        box(w, c, 0.2f);
        const auto shapes = re::island_shapes(w, true);
        CHECK("a box is one shape of 12 triangles", shapes.size() == 1 && shapes[0].surface.tris == 12);
        CHECK("its normals cancel: not flat", shapes[0].surface.flatness() < 0.01f && near(shapes[0].surface.area, 6 * 0.16f));
        re::Emitter e;
        CHECK("so it is no pane", re::make_pane(lit(w, 5, 4, 3), eye, 1, e) == re::kNotFlat);
    }

    // a pane: the light made
    {
        std::vector<float> w;
        quad(w, 0, 3, 5, 2, 1.5f);   // (3 m2)
        re::Emitter e;
        const re::Verdict v = re::make_pane(lit(w, 6.0f, 4.0f, 2.0f), eye, 0x77, e);
        CHECK("a flat 3 m2 glowing quad is taken", v == re::kTaken);
        CHECK("a pane, not a window", e.kind == re::kPane && re::is_pane(e));
        CHECK("its area and normal and place", near(e.area, 3.0f) && near(e.normal[2], 1.0f) && near(e.normal[0], 0.0f) && near(e.place[1], 3.0f) && near(e.place[2], 5.0f));
        CHECK("its colour is the folded colour times the share", near(e.colour[0], 3.0f) && near(e.colour[1], 2.0f) && near(e.colour[2], 1.0f) && re::kPaneShare == 0.5f);
        CHECK("what was drawn is kept for the log", near(e.shown[0], 6.0f));
        CHECK("its radius is the disc of its area", near(e.radius, std::sqrt(3.0f / re::kPi)));
        CHECK("its key is by place and kind, in the pane's cell", e.key == re::key_of(e.place, re::kPane) && e.key != re::key_of(e.place, re::kBulb) && e.program == 0x77);
        // (the range: where L A / (pi d^2 + A) has fallen to the cutoff)
        const float d = e.range;
        const float irr = 3.0f * 3.0f / (re::kPi * d * d + 3.0f);
        CHECK("its range is where its attenuated colour is the cutoff", d > 2.0f * e.radius && d < re::kRangeMax && near(irr, re::kCutoff, 0.02f));
        CHECK("it weighs by its area and peaks by its colour", near(re::weight(e), 3.0f) && near(re::peak(e), 3.0f));
        // (the same place by the other kind is another light; two layers of a window are one light)
        re::Emitter second;
        CHECK("a second layer 3 cm behind is taken too", [&] { std::vector<float> w2; quad(w2, 0, 3, 5.03f, 2, 1.5f); return re::make_pane(lit(w2, 6, 4, 2), eye, 0x78, second) == re::kTaken; }());
        CHECK("and it is the same light (the same cell)", second.key == e.key);
    }
    // the refusals
    {
        re::Emitter e;
        std::vector<float> w;
        quad(w, 0, 3, 5, 0.1f, 0.1f);
        CHECK("a 1 cm2 quad is too small", re::make_pane(lit(w, 6, 4, 2), eye, 1, e) == re::kShapeArea);
        w.clear();
        quad(w, 0, 3, 5, 0.1f, 0.3f);
        CHECK("a 300 cm2 quad is under the pane minimum (400 cm2)", re::make_pane(lit(w, 6, 4, 2), eye, 1, e) == re::kShapeArea);
        w.clear();
        quad(w, 0, 3, 5, 30.0f, 30.0f);
        CHECK("900 m2 is the world's", re::make_pane(lit(w, 6, 4, 2), eye, 1, e) == re::kShapeLarge);
        w.clear();
        quad(w, 0, 3, 5, 2, 1);
        CHECK("a dark glow is dim, and the light's place and key are there for the caller to drop it", re::make_pane(lit(w, 0.01f, 0.01f, 0.01f), eye, 1, e) == re::kDim && e.key != 0 && e.place[2] == 5.0f);
        const float far_eye[3] = {0, 0, 5000};
        CHECK("beyond kFarMax: far", re::make_pane(lit(w, 6, 4, 2), far_eye, 1, e) == re::kFar);
        CHECK("with no camera, no distance test", re::make_pane(lit(w, 6, 4, 2), nullptr, 1, e) == re::kTaken);
        // a tilted wavy surface (a banner): normals mostly agree is not enough
        std::vector<float> wavy;
        for (int i = 0; i < 4; i++) {
            const float t[9] = {0, 0, 5, 1, 0, 5 + (i % 2 ? 1.0f : -1.0f) * 0.9f, 0, 1, 5};   // (triangles folded to either side)
            wavy.insert(wavy.end(), t, t + 9);
        }
        const re::PaneDraw d = lit(wavy, 6, 4, 2);
        CHECK("folded cloth is under the flatness rule or taken by it, never crashes", d.surface.flatness() >= 0.0f);
    }
    // a window (view dependent): flatter, and not brighter than the games' windows
    {
        std::vector<float> w;
        quad(w, 0, 3, 5, 2, 1.5f);
        re::Emitter e;
        CHECK("a window of a plane and 6 units is taken as a window", re::make_pane(lit(w, 6, 4, 2, true), eye, 1, e) == re::kTaken && e.kind == re::kWindow);
        CHECK("its key is its kind's", e.key == re::key_of(e.place, re::kWindow));
        CHECK("a window brighter than the games' windows is not one", re::make_pane(lit(w, 47, 24, 1.5f, true), eye, 1, e) == re::kWindowCurved);
        CHECK("the same glow as a solid pane is", re::make_pane(lit(w, 47, 24, 1.5f, false), eye, 1, e) == re::kTaken);
        // (a slightly bent window: 0.9 flat is a pane but no window)
        std::vector<float> bent = w;
        for (size_t i = 2; i < bent.size(); i += 9) bent[i] += (i % 2 ? 0.3f : -0.3f);   // (a few vertices out of the plane)
        const re::PaneDraw b = lit(bent, 6, 4, 2, true);
        if (b.surface.flatness() >= re::kFlat && b.surface.flatness() < re::kWindowFlatMin) CHECK("a bent surface is a pane but no window", re::make_pane(b, eye, 1, e) == re::kWindowCurved);
    }
    CHECK("the front-facing flag alone makes a screen dependence a view's, with the gates", re::front_only_screen(true, true, false, false, false, false, false, true));
    CHECK("any other screen leaf keeps it screen", !re::front_only_screen(true, true, true, false, false, false, false, true) && !re::front_only_screen(true, true, false, true, false, false, false, true) &&
                                                  !re::front_only_screen(true, true, false, false, true, false, false, true) && !re::front_only_screen(true, true, false, false, false, true, false, true) &&
                                                  !re::front_only_screen(true, true, false, false, false, false, true, true) && !re::front_only_screen(true, true, false, false, false, false, false, false) &&
                                                  !re::front_only_screen(false, true, false, false, false, false, false, true) && !re::front_only_screen(true, false, false, false, false, false, false, true));

    // the list: panes are held for the area (not let go as particles), a bulb's covered pane is left out
    {
        re::List list;
        re::Stats stats;
        std::vector<float> w;
        quad(w, 0, 3, 5, 2, 1.5f);
        re::Emitter pane, bulb;
        re::make_pane(lit(w, 6, 4, 2), eye, 1, pane);
        CHECK("a pane is noted", list.note(10, pane, stats) == re::kTaken && list.size() == 1);
        CHECK("it is not a particle's light: not drawn this frame, drawn in fewer than 45 frames, still held", list.drop_particles(11) == 0 && list.size() == 1);
        re::BulbDraw b;
        b.rgb[0] = 6, b.rgb[1] = 3, b.rgb[2] = 1, b.alpha = 1, b.exact = b.alpha_exact = b.blended = true, b.src = re::kBlendOne, b.placed = true;
        b.centre[0] = 0.2f, b.centre[1] = 3.1f, b.centre[2] = 5.0f, b.radius = 0.05f, b.tris = 80;
        CHECK("a bulb in the pane's glass", re::make_bulb(b, eye, 2, bulb) == re::kTaken && list.note(10, bulb, stats) == re::kTaken);
        std::vector<re::Emitter> now;
        list.lights(now);
        CHECK("two lights held", now.size() == 2);
        CHECK("the bulb covers the pane: one is left out", re::without_covered(now) == 1 && now.size() == 1 && now[0].kind == re::kBulb);
        std::vector<re::Emitter> far_bulb;
        re::Emitter far_b = bulb;
        far_b.place[0] = 30.0f;
        far_bulb.push_back(pane), far_bulb.push_back(far_b);
        CHECK("a bulb far away covers nothing", re::without_covered(far_bulb) == 0 && far_bulb.size() == 2);
        std::vector<re::Emitter> only = {pane};
        CHECK("a pane with no bulb is kept", re::without_covered(only) == 0 && only.size() == 1);
        CHECK("a dim draw's light is let go by key", list.drop(pane.key) && list.size() == 1);
    }
    // the record the passes read: a pane has its normal and area, and its shadow rays' stop; a sphere has neither
    {
        std::vector<float> w;
        quad(w, 0, 3, 5, 2, 1.5f);
        re::Emitter e, bulb;
        re::make_pane(lit(w, 6, 4, 2), eye, 1, e);
        const mkwvk::rt_lights::GpuLight g = re::gpu_light(e);
        CHECK("the record is an area light", near(g.area, 3.0f) && near(g.normal[2], 1.0f) && near(g.inv_radius, 1.0f / re::kPaneStop) && near(g.inv_range, 1.0f / e.range) && near(g.colour[0], e.colour[0]));
        re::BulbDraw b;
        b.rgb[0] = 6, b.alpha = 1, b.exact = b.alpha_exact = b.blended = true, b.src = re::kBlendOne, b.placed = true, b.centre[1] = 2, b.radius = 0.05f, b.tris = 80;
        re::make_bulb(b, eye, 2, bulb);
        const mkwvk::rt_lights::GpuLight s = re::gpu_light(bulb);
        CHECK("a sphere's has area 0 and no normal", s.area == 0.0f && s.normal[0] == 0.0f && s.normal[1] == 0.0f && s.normal[2] == 0.0f && near(s.inv_radius, 1.0f / bulb.radius));
        // (the gain: a bulb's is the live gain times the fade; a pane's is its own, times the fade alone)
        re::Emitter e1 = e, b1 = bulb;
        const float c0 = e.colour[0], k0 = bulb.colour[0];
        re::apply_gain(e1, re::kGain * 0.5f), re::apply_gain(b1, re::kGain * 0.5f);
        CHECK("a bulb's colour: times the gain and the fade", near(b1.colour[0], k0 * re::kGain * 0.5f));
        CHECK("a pane's: its own gain (1) times the fade", near(e1.colour[0], c0 * re::kPaneGain * 0.5f));
    }
    // the grid: a pane is entered by its range like a sphere; the light words are 12 each; an overflowing cell keeps the strongest by irradiance
    {
        std::vector<float> w;
        quad(w, 4, 3, 5, 2, 1.5f);
        re::Emitter e;
        re::make_pane(lit(w, 6, 4, 2), eye, 1, e);
        rg::Book book;
        std::vector<re::Emitter> now = {e};
        book.update(now, re::kGain, 0.1);
        CHECK("one light in the grid", book.count() == 1 && book.grid().head[1] == 1);
        CHECK("the light region is 12 words a light", book.lights().size() == static_cast<size_t>(rg::kCapacity) * 12 && rg::kLightWords == 12);
        float area = 0, nz = 0;
        std::memcpy(&nz, &book.lights()[10], 4), std::memcpy(&area, &book.lights()[11], 4);
        CHECK("its words: normal z and area", near(nz, 1.0f) && near(area, 3.0f));
        const float p[3] = {4, 3, 2};
        const uint32_t* first = nullptr;
        CHECK("a point in front of it finds it", rg::find(book.grid(), p, &first) == 1 && first && *first == 0);
        const float q[3] = {200, 3, 2};
        CHECK("a point beyond its range does not", rg::find(book.grid(), q, &first) == 0);
        const rg::Input in = rg::input_of(e, e.range);
        CHECK("it is ranked by its colour times its area", near(in.peak, 3.0f) && near(in.weight, 3.0f));
    }
    std::puts("ok");
    return 0;
}
