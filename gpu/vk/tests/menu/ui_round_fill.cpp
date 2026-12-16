// A translucent rounded fill should cover its interior once. An inverted triangle in its fan blends a sliver twice.
// An unchanged frame's runs (vk_ui.cpp Runs): a list drawn alone and appended is the list drawn in place, and the
// corners and colours kept from call to call are those computed each time.
#include "check.h"
#include "std_all.h"
#include "ui_draw.h"

namespace paint {
#include "cut/paint_types.inc"
#include "cut/paint_list_head.inc"
    void AddConvexPolyFilled(const Vec2*, int, Col);
    void AddImage(Texture*, Vec2, Vec2, Vec2, Vec2, Col);
    void AddGradient(const Vec2*, int, Vec2, Vec2, const Gradient&);
    Vec4 full() const { return full_; }
    void append(const List&);
private:
    Vec4 full_;
    std::vector<Vec4> clips_;
    std::vector<Texture*> texs_;
    int gradient_;
    void header();
};
Vec2 white_uv() { return {}; }
#include "cut/paint_list.inc"
#include "cut/paint_convex.inc"
#include "cut/mask_paint.inc"
#include "cut/paint_append.inc"
struct Texture {};
}
using paint::Col;
using paint::Vec2;
#include "cut/ui_round_fill.inc"
#include "cut/mask_geometry.inc"

static void draw_mask(paint::List* dl, const MkwUiQuad& q, paint::Texture* tex, const Poly* cut) {
    Poly poly;
    switch (q.kind) {
#include "cut/mask_quad.inc"
    }
}

TEST_CASE("clipped glyphs fade towards either prompt without stretching their texture") {
    paint::List list;
    paint::Texture glyph;
    MkwUiQuad q{};
    q.kind = MKW_UI_QUAD_MASK;
    q.rect[2] = 100;
    q.rect[3] = 20;
    q.uv[2] = q.uv[3] = 1;
    q.color[0] = q.color[3] = 0.5f;
    Poly clip;
    const float box[4] = {0, 0, 50, 20};
    box_poly(box, nullptr, clip);
    for (bool left : {true, false}) {
        q.border[0] = left ? 60 : 20;
        q.border[2] = left ? 20 : 60;
        for (bool clipped : {false, true}) {
            list.reset(100, 20);
            draw_mask(&list, q, &glyph, clipped ? &clip : nullptr);
            REQUIRE(list.VtxBuffer.Size == 8);
            const float edge = clipped ? 50 : 60;
            for (int i = 0; i < list.VtxBuffer.Size; ++i) {
                const auto& v = list.VtxBuffer[i];
                // Polygon intersections can round a few ulps past the half-pixel fringe.
                CHECK(v.pos.x >= 19.5f - 0.001f);
                CHECK(v.pos.x <= edge + 0.501f);
                CHECK(std::fabs(v.uv.x * 100 - v.pos.x) < 0.001f);
                const float along = (v.pos.x - 20) / 40;
                const int alpha = v.col >> paint::kAlphaShift;
                // Every second vertex is the transparent outer edge of the antialiasing fringe.
                const int expected = i % 2 ? 0 : (int)std::round(128 * (left ? along : 1 - along));
                CHECK(alpha == expected);
                CHECK((v.col & ~paint::kAlphaMask) == 255);
            }
        }
    }
    list.reset(100, 20);
    q.border[0] = 100;
    q.border[2] = 120;
    draw_mask(&list, q, &glyph, nullptr);
    CHECK(list.IdxBuffer.Size == 0);
}

TEST_CASE("rounded controls have no folded fill triangles") {
    for (const auto& size : {Vec2(12, 1048), Vec2(1048, 12), Vec2(26, 26), Vec2(360, 52)}) {
        CAPTURE(size.x);
        CAPTURE(size.y);
        const float rect[] = {20.5f, 26.5f, 20.5f + size.x, 26.5f + size.y};
        const float radius = std::min(size.x, size.y) / 2;
        const float radii[] = {radius, radius, radius, radius};
        Poly points;
        round_rect(rect, radii, 0, points);
        paint::List list;
        list.reset(1920, 1080);
        fill_poly(&list, points, paint::rgba(210, 190, 158, 128));
        int folded = 0, fills = 0;
        for (int i = 0; i < list.IdxBuffer.Size; i += 3) {
            const auto& a = list.VtxBuffer.v[list.IdxBuffer[i]];
            const auto& b = list.VtxBuffer.v[list.IdxBuffer[i + 1]];
            const auto& c = list.VtxBuffer.v[list.IdxBuffer[i + 2]];
            if (!(a.col & b.col & c.col & paint::kAlphaMask)) continue;  // skip the antialiasing fringe
            const auto u = b.pos - a.pos, v = c.pos - a.pos;
            if (u.x * v.y - u.y * v.x < 0) ++folded;
            ++fills;
        }
        CHECK(fills > 0);
        CHECK(folded == 0);
    }
}

TEST_CASE("a rounded rect's corners are the cos and sin of their angles, bit for bit") {
    const float start[4] = {3.1415927f, 4.712389f, 0.0f, 1.5707964f};
    const float rect[4] = {10.25f, 20.5f, 140.75f, 150.5f};
    Poly got;
    int differ = 0, points = 0;
    for (const int segments : {0, 1, 2, 7, 32})
        for (float r = 0; r <= 70; r += 0.75f) {
            const float radii[4] = {r, r * 0.5f, r * 0.25f, r > 30 ? 0.3f : r};
            round_rect(rect, radii, segments, got);
            // (the loop as it was, each angle's cos and sin computed)
            Poly want;
            const float half = std::max(std::min(rect[2] - rect[0], rect[3] - rect[1]) * 0.5f, 0.0f);
            const float cx[4] = {rect[0], rect[2], rect[2], rect[0]}, cy[4] = {rect[1], rect[1], rect[3], rect[3]};
            const float sx[4] = {1, -1, -1, 1}, sy[4] = {1, 1, -1, -1};
            for (int k = 0; k < 4; k++) {
                const float rad = std::clamp(radii[k], 0.0f, half);
                const int n = segments > 0 ? segments : arc_segments(rad);
                const float ox = cx[k] + sx[k] * rad, oy = cy[k] + sy[k] * rad;
                for (int i = 0; i <= n; i++) {
                    const float a = start[k] + 1.5707964f * (n ? (float)i / (float)n : 0.0f);
                    want.push_back(Pt{ox + std::cos(a) * rad, oy + std::sin(a) * rad, 0, 0, {}});
                    if (!n) break;
                }
            }
            REQUIRE(got.size() == want.size());
            for (size_t i = 0; i < got.size(); i++, points++)
                differ += std::memcmp(&got[i].x, &want[i].x, sizeof(float)) != 0 || std::memcmp(&got[i].y, &want[i].y, sizeof(float)) != 0;
        }
    CHECK(points > 1000);
    CHECK(differ == 0);
}

TEST_CASE("a colour asked again is the colour it was") {
    const float a[4] = {0.2f, 0.1f, 0.05f, 0.5f}, b[4] = {0.05f, 0.1f, 0.2f, 0.5f}, clear[4] = {0, 0, 0, 0};
    const Col ca = col_of(a), cb = col_of(b), ca_half = col_of(a, 0.5f);
    CHECK(ca != cb);
    CHECK(ca != ca_half);
    CHECK(col_of(a) == ca);
    CHECK(col_of(a) == ca);
    CHECK(col_of(b) == cb);
    CHECK(col_of(a, 0.5f) == ca_half);
    CHECK(col_of(clear) == 0);
    CHECK(col_of(a) == ca);
}

namespace {
void same_lists(const paint::List& a, const paint::List& b) {
    CHECK(a._VtxCurrentIdx == b._VtxCurrentIdx);
    REQUIRE(a.VtxBuffer.Size == b.VtxBuffer.Size);
    int vertices = 0;
    for (int i = 0; i < a.VtxBuffer.Size; i++)
        vertices += std::memcmp(&a.VtxBuffer[i], &b.VtxBuffer[i], sizeof(paint::Vertex)) != 0;
    CHECK(vertices == 0);
    CHECK(a.IdxBuffer.v == b.IdxBuffer.v);
    REQUIRE(a.CmdBuffer.Size == b.CmdBuffer.Size);
    for (int i = 0; i < a.CmdBuffer.Size; i++) {
        const paint::Cmd &x = a.CmdBuffer[i], &y = b.CmdBuffer[i];
        CAPTURE(i);
        CHECK((x.ClipRect.x == y.ClipRect.x && x.ClipRect.y == y.ClipRect.y && x.ClipRect.z == y.ClipRect.z &&
               x.ClipRect.w == y.ClipRect.w));
        CHECK(x.tex == y.tex);
        CHECK(x.IdxOffset == y.IdxOffset);
        CHECK(x.ElemCount == y.ElemCount);
        CHECK(x.gradient == y.gradient);
        CHECK(x.VtxOffset == y.VtxOffset);
    }
    REQUIRE(a.Gradients.Size == b.Gradients.Size);
    for (int i = 0; i < a.Gradients.Size; i++) {   // (its whole payload: both colours, a shadow's flag and radii)
        const paint::Gradient &x = a.Gradients[i], &y = b.Gradients[i];
        CHECK(std::memcmp(x.centre, y.centre, sizeof x.centre) == 0);
        CHECK(std::memcmp(x.outer, y.outer, sizeof x.outer) == 0);
        CHECK(x.shadow == y.shadow);
        CHECK(std::memcmp(x.radii, y.radii, sizeof x.radii) == 0);
    }
}
}  // namespace

TEST_CASE("a run drawn alone and appended is the run drawn in place") {
    paint::Texture image;
    paint::Gradient g;
    for (int k = 0; k < 4; k++) g.centre[k] = 0.25f * (float)k, g.outer[k] = 1.0f - 0.25f * (float)k;
    const Vec2 tri[3] = {{5, 5}, {40, 8}, {20, 30}}, square[4] = {{60, 10}, {120, 10}, {120, 70}, {60, 70}};
    const auto gradient = [&](paint::List& l, float x) {
        const Vec2 box[4] = {{x, 20}, {x + 30, 20}, {x + 30, 50}, {x, 50}};
        g.centre[0] = x / 200.0f, g.outer[1] = x / 300.0f;   // (each its own: which one a command draws shows)
        g.shadow = x > 50.0f;   // (a shadow's flag and corners ride in the same buffer)
        for (int k = 0; k < 4; k++) g.radii[k] = g.shadow ? x / 10.0f + (float)k : 0.0f;
        l.AddGradient(box, 4, Vec2(x + 15, 35), Vec2(15, 15), g);
    };
    // (what the overlays' list holds before the run: nothing, a fill in a clip of its own and a gradient, a fill whose
    //  header the run's first takes on, and a header no primitive used after one the run's first is or is not)
    const std::function<void(paint::List&)> prefixes[] = {
        [](paint::List&) {},
        [&](paint::List& l) {
            l.PushClipRect(Vec2(0, 0), Vec2(50, 50));
            l.AddConvexPolyFilled(tri, 3, paint::rgba(200, 10, 10, 128));
            gradient(l, 5);
            l.PopClipRect();
        },
        [&](paint::List& l) { gradient(l, 150), l.AddConvexPolyFilled(tri, 3, paint::rgba(10, 200, 10)); },
        [&](paint::List& l) {
            l.AddConvexPolyFilled(tri, 3, paint::rgba(10, 10, 200));
            l.PushClipRect(Vec2(0, 0), Vec2(20, 20));
            l.PrimReserve(0, 0);
            l.PopClipRect();
        },
        [&](paint::List& l) {
            l.PushClipRect(Vec2(0, 0), Vec2(20, 20));
            l.AddConvexPolyFilled(tri, 3, paint::rgba(10, 10, 200));
            l.PopClipRect();
            l.PushClipRect(Vec2(5, 5), Vec2(30, 30));
            l.PrimReserve(0, 0);
            l.PopClipRect();
        },
    };
    const auto run = [&](paint::List& l) {
        l.AddConvexPolyFilled(square, 4, paint::rgba(90, 80, 70, 200));
        l.PushClipRect(Vec2(10, 10), Vec2(90, 60));
        l.AddImage(&image, Vec2(12, 12), Vec2(40, 30), Vec2(0, 0), Vec2(0.5f, 0.5f), paint::rgba(255, 255, 255));
        gradient(l, 50);
        l.AddConvexPolyFilled(tri, 3, paint::rgba(1, 2, 3, 4));
        l.PopClipRect();
        l.AddImage(&image, Vec2(100, 80), Vec2(130, 95), Vec2(0.5f, 0.5f), Vec2(1, 1), paint::rgba(255, 0, 0));
    };
    const auto suffix = [&](paint::List& l) {
        l.AddConvexPolyFilled(square, 4, paint::rgba(5, 6, 7, 8));
        gradient(l, 120);
    };
    for (size_t p = 0; p < std::size(prefixes); p++) {
        CAPTURE(p);
        paint::List direct, appended, again, alone;
        direct.reset(200, 100);
        prefixes[p](direct);
        run(direct);
        suffix(direct);
        appended.reset(200, 100);
        prefixes[p](appended);
        alone.reset(appended.full().z, appended.full().w);
        run(alone);
        appended.append(alone);
        suffix(appended);
        same_lists(direct, appended);
        again.reset(200, 100);   // (the same run's list appended again, as at the next present)
        prefixes[p](again);
        again.append(alone);
        suffix(again);
        same_lists(direct, again);
    }
}

// ---- vk_ui.cpp's Runs, with a drawer that counts what it draws ----
namespace runs_cut {
uint64_t textures_gen = 0;
int draws = 0;
void draw_batches(paint::List* dl, const MkwUiFrame*, uint32_t first, uint32_t count) {
    draws++;
    const Vec2 box[4] = {{(float)first, 0}, {(float)first + 10, 0}, {(float)first + 10, (float)count}, {(float)first, (float)count}};
    dl->AddConvexPolyFilled(box, 4, paint::rgba(255, 255, 255, 255));
}
#include "cut/ui_runs.inc"
}  // namespace runs_cut

TEST_CASE("a kept run is drawn again only for what it is drawn from, found by its groups and let go when gone") {
    using runs_cut::draws;
    MkwUiRoot roots[3] = {};
    for (uint32_t i = 0; i < 3; i++) roots[i].first = 10 * i, roots[i].count = 1 + i;
    MkwUiFrame f = {};
    f.serial = 1, f.nroots = 3, f.roots = roots, f.nbatches = 30;
    runs_cut::Runs runs;
    paint::List out;
    // (one present: each of `groups` a run of its own, into a list of size w x h; how many runs it drew again)
    const auto present = [&](std::initializer_list<uint32_t> groups, float w = 200, float h = 100, bool keep = true) {
        out.reset(w, h);
        runs.begin(&out, &f, keep);
        const int was = draws;
        for (const uint32_t g : groups) {
            if (!runs.add(g)) runs_cut::draw_batches(&out, &f, roots[g].first, roots[g].count);
            runs.close();
        }
        runs.end();
        return draws - was;
    };
    CHECK(present({0, 1}) == 2);
    const int vertices = out.VtxBuffer.Size;
    CHECK(present({0, 1}) == 0);   // kept: no draw
    CHECK(out.VtxBuffer.Size == vertices);
    f.serial = 2;
    CHECK(present({0, 1}) == 2);   // a new frame
    runs_cut::textures_gen++;
    CHECK(present({0, 1}) == 2);   // a texture taken, the same serial
    CHECK(present({0, 1}, 300, 100) == 2);   // another size
    CHECK(present({0, 1}, 300, 100) == 0);
    // (a run before them that comes and goes: theirs found again, wherever they are now)
    CHECK(present({2, 0, 1}, 300, 100) == 1);   // found again
    CHECK(runs.kept.size() == 3);
    CHECK(present({0, 1}, 300, 100) == 0);
    CHECK(runs.kept.size() == 2);   // let go
    // (a shot keeps none and uses none: it draws as it comes, and leaves the kept runs as they were)
    CHECK(present({0, 1}, 300, 100, false) == 2);
    CHECK(present({0, 1}, 300, 100) == 0);
}
