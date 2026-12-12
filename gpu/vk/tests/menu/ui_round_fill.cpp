// A translucent rounded fill should cover its interior once. An inverted triangle in its fan blends a sliver twice.
#include "check.h"
#include "std_all.h"

namespace paint {
#include "cut/paint_types.inc"
#include "cut/paint_list_head.inc"
    void AddConvexPolyFilled(const Vec2*, int, Col);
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
}
using paint::Col;
using paint::Vec2;
#include "cut/ui_round_fill.inc"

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
