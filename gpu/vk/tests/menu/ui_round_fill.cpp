// A translucent rounded fill should cover its interior once. An inverted triangle in its fan blends a sliver twice.
#include "check.h"
#include "std_all.h"
#include "ui_draw.h"

namespace paint {
#include "cut/paint_types.inc"
#include "cut/paint_list_head.inc"
    void AddConvexPolyFilled(const Vec2*, int, Col);
    void AddImage(Texture*, Vec2, Vec2, Vec2, Vec2, Col);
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
