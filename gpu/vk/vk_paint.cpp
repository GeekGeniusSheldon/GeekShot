// (longshot) The painter (vk_paint.h): the overlays over the window's image, at the window's size, after the game's picture,
// its scaling and frame generation, in present_image. A pipeline of the renderer's own (shaders/paint.vert, paint.frag; paint_gradient.frag for gradients)
// a target format, alpha blended as the overlays always were (colour: src alpha, 1 - src alpha; alpha: 1, 1 - src alpha).
// It takes no input: the menu keeps its keys, gamepad and mouse (gpu/vk/settings/ renderer_tick), UI its own (vk_ui.cpp ui_tick).
//
// Textures (the glyph atlas, UI's pages, the mods' images) are copied in on the present's own command buffer, before its
// render pass, as only the rects that changed: nothing waits on the queue, so a new glyph never stalls the game. Each has a
// descriptor set of the painter's pool; a coverage texture is an R8 image seen as (1, 1, 1, R).
//
// Colours are sRGB-encoded with straight alpha in the lists; at record they are made what the target wants: linear for an
// sRGB window image (which encodes them again), HDR10's PQ code values at the HDR rows' paper white for an HDR10 one, and
// corrected for the Colour vision mode. A colour image is uploaded the same way (sampled as sRGB for an sRGB target; made
// HDR10 for an HDR10 one). A target change or an SDR capture converts any cached images at draw time.
//
// Fonts: the game's own menu font, read in memory from the player's game files (romfs Font2, vk_game_font.h), never written
// anywhere; else Libertinus (SIL OFL 1.1, third_party/fonts, compiled in by builder/crates/build-compile/src/generated).
// Glyphs are rasterized by stb_truetype when first drawn, into the atlas.
#include "vk_paint.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "colour_vision.h"
#include "vk_builtin_spv.h"   // (RX_VK_SHADER_DIR)
#include "vk_draw.h"          // (extern_guarded_graphics, extern_guarded_shader_module)
#include "vk_game_font.h"     // (the game's font files; stb_truetype, a static copy)
#include "settings/options.h"          // (settings_now's hdr_paper_white: the overlays' white on an HDR10 display)
#include "vk_lang.h"     // (the menu's language: the letters its fonts need, script_fonts)
#include "shaders/paint_frag_spv.h"
#include "shaders/paint_gradient_frag_spv.h"
#include "shaders/paint_vert_spv.h"

// (builder/crates/build-compile/src/generated: the bundled fonts)
extern const unsigned longshot_font_body_size, longshot_font_strong_size, longshot_font_heading_size;
extern const unsigned char longshot_font_body[], longshot_font_strong[], longshot_font_heading[];

namespace mkwvk {
extern std::atomic<bool> present_native_pq;   // (vk_replay.cpp do_present: the game's last presentation)
}

namespace mkwvk::paint {

struct Texture {
    int w = 0, h = 0;
    Format format = Format::kRgba8;
    bool kept = false;                 // (its pixels stay for updates: UI's pages, the glyph atlas)
    std::vector<unsigned char> pixels;  // (until it is up; a kept one's always)
    struct Rect { int x, y, w, h; };
    std::vector<Rect> updates;          // (a kept one's rects changed since its last upload)
    bool up = false;                    // (made on the GPU: its layout SHADER_READ_ONLY_OPTIMAL)
    bool srgb = false;                  // (sRGB view: the sampler decodes its RGB to linear)
    float pq_white = 0;                 // (paper white used at upload, zero for SDR and coverage)
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    int bpp() const { return format == Format::kAlpha8 ? 1 : 4; }
};

namespace {

// ---- the glyph atlas: an Alpha8 texture, a 2 x 2 white block at its top left, shelves of glyphs ----
constexpr int kAtlas = 2048;
Texture atlas_tex;
int shelf_x = 4, shelf_y = 0, shelf_h = 0;
bool atlas_full_told = false;
bool atlas_made = false;
void atlas_init() {
    if (atlas_made) return;
    atlas_made = true;
    atlas_tex.w = atlas_tex.h = kAtlas, atlas_tex.format = Format::kAlpha8, atlas_tex.kept = true;
    atlas_tex.pixels.assign((size_t)kAtlas * kAtlas, 0);
    for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) atlas_tex.pixels[(size_t)y * kAtlas + x] = 255;
}
/// Room for a w x h glyph (a texel apart from the others): its top left, or false when the atlas is full
bool atlas_place(int w, int h, int* x, int* y) {
    atlas_init();
    if (shelf_x + w + 1 > kAtlas) shelf_y += shelf_h + 1, shelf_x = 4, shelf_h = 0;
    if (shelf_y + h + 1 > kAtlas || w + 1 > kAtlas) {
        if (!atlas_full_told) atlas_full_told = true, logf("vk: paint: the glyph atlas is full: some letters not drawn");
        return false;
    }
    *x = shelf_x, *y = shelf_y;
    shelf_x += w + 1, shelf_h = std::max(shelf_h, h);
    return true;
}
void mark(Texture& t, int x, int y, int w, int h) {
    if (t.up) t.updates.push_back({x, y, w, h});
}

uint32_t utf8_next(const char*& p, const char* end) {
    const unsigned char c = (unsigned char)*p;
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n < 0) { p++; return 0xFFFD; }
    uint32_t v = n == 0 ? c : n == 1 ? c & 0x1F : n == 2 ? c & 0x0F : c & 0x07;
    p++;
    for (int i = 0; i < n; i++) {
        if (p >= end || ((unsigned char)*p & 0xC0) != 0x80) return 0xFFFD;
        v = v << 6 | ((unsigned char)*p & 0x3F), p++;
    }
    return v;
}

} // namespace

// ---- fonts ----
struct Glyph {
    float x0, y0, x1, y1;   // (its box from the pen, the baseline at y 0)
    float u0, v0, u1, v1;
    float advance;
    bool visible;
};
struct Font::Impl {
    std::vector<stbtt_fontinfo> faces;   // (the first, then those merged in)
    std::unordered_map<uint64_t, Glyph> glyphs;   // (by size in 64ths of a pixel and code point)
    std::unordered_map<uint32_t, float> ascents;
    /// The face that has c, and its glyph's index (the first face's ? when none has it)
    int face_of(uint32_t c, int* index) const {
        for (size_t i = 0; i < faces.size(); i++)
            if (int g = stbtt_FindGlyphIndex(&faces[i], (int)c)) return *index = g, (int)i;
        *index = faces.empty() ? 0 : stbtt_FindGlyphIndex(&faces[0], '?');
        return 0;
    }
    const Glyph& glyph(float px, uint32_t c) {
        const uint32_t size = (uint32_t)std::lround(px * 64.0f);
        const uint64_t key = (uint64_t)size << 32 | c;
        if (const auto it = glyphs.find(key); it != glyphs.end()) return it->second;
        Glyph g{};
        int index = 0;
        const int f = face_of(c, &index);
        const stbtt_fontinfo& face = faces[(size_t)f];
        const float scale = stbtt_ScaleForPixelHeight(&face, size / 64.0f);
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(&face, index, &adv, &lsb);
        g.advance = adv * scale;
        int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        stbtt_GetGlyphBitmapBox(&face, index, scale, scale, &ix0, &iy0, &ix1, &iy1);
        const int w = ix1 - ix0, h = iy1 - iy0;
        int ax = 0, ay = 0;
        if (w > 0 && h > 0 && !stbtt_IsGlyphEmpty(&face, index) && atlas_place(w, h, &ax, &ay)) {
            stbtt_MakeGlyphBitmap(&face, &atlas_tex.pixels[(size_t)ay * kAtlas + ax], w, h, kAtlas, scale, scale, index);
            mark(atlas_tex, ax, ay, w, h);
            g.x0 = (float)ix0, g.y0 = (float)iy0, g.x1 = (float)ix1, g.y1 = (float)iy1;
            g.u0 = (float)ax / kAtlas, g.v0 = (float)ay / kAtlas, g.u1 = (float)(ax + w) / kAtlas, g.v1 = (float)(ay + h) / kAtlas;
            g.visible = true;
        }
        return glyphs.emplace(key, g).first->second;
    }
};

Font::Font(const unsigned char* data, size_t size) : impl(new Impl) { merge(data, size); }
Font::~Font() { delete impl; }
void Font::merge(const unsigned char* data, size_t size) {
    if (!data || size < 12) return;
    const int at = stbtt_GetFontOffsetForIndex(data, 0);
    stbtt_fontinfo info{};
    if (at < 0 || !stbtt_InitFont(&info, data, at)) return;
    impl->faces.push_back(info);
    impl->glyphs.clear();   // (a letter drawn as ? before may have its own glyph now)
}
bool Font::ok() const { return !impl->faces.empty(); }
bool Font::has(uint32_t c) const {
    for (const stbtt_fontinfo& f : impl->faces)
        if (stbtt_FindGlyphIndex(&f, (int)c)) return true;
    return false;
}
float Font::ascent(float px) const {
    if (impl->faces.empty()) return px * 0.8f;
    const uint32_t key = (uint32_t)std::lround(px * 64.0f);
    if (const auto it = impl->ascents.find(key); it != impl->ascents.end()) return it->second;
    int a = 0, d = 0, g = 0;
    stbtt_GetFontVMetrics(&impl->faces[0], &a, &d, &g);
    const float v = std::ceil(a * stbtt_ScaleForPixelHeight(&impl->faces[0], key / 64.0f));
    impl->ascents[key] = v;
    return v;
}
const char* Font::CalcWordWrapPosition(float px, const char* t, const char* end, float wrap) {
    if (!end) end = t + strlen(t);
    if (wrap <= 0 || impl->faces.empty()) return end;
    float x = 0, word_start_x = 0;
    const char* last_break = nullptr;
    bool in_word = false;
    for (const char* p = t; p < end;) {
        const char* at = p;
        const uint32_t c = utf8_next(p, end);
        if (c == '\n') return at;
        const float adv = impl->glyph(px, c).advance;
        const bool space = c == ' ' || c == '\t';
        if (space) {
            if (in_word) last_break = at, in_word = false;
        } else {
            if (!in_word) word_start_x = x, in_word = true;
            if (x + adv > wrap && at != t) return last_break ? last_break : at;
        }
        x += adv;
        (void)word_start_x;
    }
    return end;
}
Vec2 Font::CalcTextSizeA(float px, float, float wrap, const char* t, const char* end) {
    if (!end) end = t + strlen(t);
    float widest = 0, x = 0;
    int lines = 1;
    const char* line_end = wrap > 0 ? CalcWordWrapPosition(px, t, end, wrap) : nullptr;
    for (const char* p = t; p < end;) {
        if (line_end && p >= line_end) {
            widest = std::max(widest, x), x = 0, lines++;
            while (p < end && (*p == ' ' || *p == '\t')) p++;
            if (p < end && *p == '\n') p++;
            line_end = CalcWordWrapPosition(px, p, end, wrap);
            continue;
        }
        const uint32_t c = utf8_next(p, end);
        if (c == '\n') {
            widest = std::max(widest, x), x = 0, lines++;
            if (wrap > 0) line_end = CalcWordWrapPosition(px, p, end, wrap);
            continue;
        }
        if (c == '\r') continue;
        x += impl->glyph(px, c).advance;
    }
    return Vec2(std::max(widest, x), px * (float)lines);
}

// ---- the lists ----
namespace {
bool same(const Vec4& a, const Vec4& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }
int circle_segments(float r) {
    if (r <= 0) return 4;
    const float e = std::min(0.30f, r);
    int n = (int)std::ceil(3.14159265f / std::acos(1 - e / r));
    n = (n + 1) / 2 * 2;
    return std::clamp(n, 4, 512);
}
} // namespace

void List::reset(float w, float h) {
    VtxBuffer.clear(), IdxBuffer.clear(), CmdBuffer.clear(), Gradients.clear();
    _VtxCurrentIdx = 0, gradient_ = -1;
    full_ = Vec4{0, 0, w, h};
    clips_.assign(1, full_);
    texs_.assign(1, nullptr);
    CmdBuffer.push_back(Cmd{full_, nullptr, 0, 0});
}
void List::set_full_clip(float w, float h) {
    full_ = Vec4{0, 0, w, h};
    clips_.front() = full_;
}
void List::header() {
    Cmd& last = CmdBuffer.v.back();
    const Vec4& clip = clips_.back();
    Texture* tex = texs_.back();
    if (last.ElemCount == 0) {
        last.ClipRect = clip, last.tex = tex, last.gradient = gradient_;
        // (the one before: the same header again, as after a pop, joins it)
        if (CmdBuffer.Size >= 2) {
            Cmd& prev = CmdBuffer.v[(size_t)CmdBuffer.Size - 2];
            if (same(prev.ClipRect, clip) && prev.tex == tex && prev.gradient == gradient_ &&
                prev.IdxOffset + prev.ElemCount == last.IdxOffset)
                CmdBuffer.v.pop_back(), CmdBuffer.Size--;
        }
        return;
    }
    if (same(last.ClipRect, clip) && last.tex == tex && last.gradient == gradient_) return;
    CmdBuffer.push_back(Cmd{clip, tex, (uint32_t)IdxBuffer.Size, 0, gradient_, VtxBuffer.Size});
}
void List::PushClipRect(Vec2 a, Vec2 b, bool intersect) {
    Vec4 r{a.x, a.y, b.x, b.y};
    if (intersect && !clips_.empty()) {
        const Vec4& c = clips_.back();
        r.x = std::max(r.x, c.x), r.y = std::max(r.y, c.y), r.z = std::min(r.z, c.z), r.w = std::min(r.w, c.w);
    }
    r.z = std::max(r.x, r.z), r.w = std::max(r.y, r.w);
    clips_.push_back(r);
}
void List::PushClipRectFullScreen() { clips_.push_back(full_); }
void List::PopClipRect() {
    if (clips_.size() > 1) clips_.pop_back();
}
void List::PushTexture(Texture* tex) { texs_.push_back(tex); }
void List::PopTexture() {
    if (texs_.size() > 1) texs_.pop_back();
}
void List::PrimReserve(int idx, int vtx) {
    header();
    VtxBuffer.v.reserve(VtxBuffer.v.size() + (size_t)vtx);
    IdxBuffer.v.reserve(IdxBuffer.v.size() + (size_t)idx);
}
void List::append(const List& from) {
    const uint32_t base = _VtxCurrentIdx;
    const int vbase = VtxBuffer.Size, ibase = IdxBuffer.Size, gbase = Gradients.Size;
    VtxBuffer.v.insert(VtxBuffer.v.end(), from.VtxBuffer.v.begin(), from.VtxBuffer.v.begin() + from.VtxBuffer.Size);
    VtxBuffer.Size += from.VtxBuffer.Size, _VtxCurrentIdx += (uint32_t)from.VtxBuffer.Size;
    const int nidx = from.IdxBuffer.Size;
    if (nidx > 0) {
        const size_t old_n = IdxBuffer.v.size();
        IdxBuffer.v.resize(old_n + (size_t)nidx);
        const uint32_t* src = from.IdxBuffer.v.data();
        uint32_t* dst = IdxBuffer.v.data() + old_n;
        if (base == 0) std::memcpy(dst, src, (size_t)nidx * sizeof(uint32_t));
        else for (int i = 0; i < nidx; i++) dst[i] = src[i] + base;
        IdxBuffer.Size += nidx;
    }
    Gradients.v.insert(Gradients.v.end(), from.Gradients.v.begin(), from.Gradients.v.begin() + from.Gradients.Size);
    Gradients.Size += from.Gradients.Size;
    for (int i = 0; i < from.CmdBuffer.Size; i++) {
        Cmd c = from.CmdBuffer[i];
        if (!c.ElemCount) continue;   // (a header no primitive used: the next one's would have taken its place)
        c.IdxOffset += (uint32_t)ibase, c.VtxOffset += vbase;
        if (c.gradient >= 0) c.gradient += gbase;
        Cmd& last = CmdBuffer.v.back();
        if (last.ElemCount == 0) {   // (header()'s way: the empty one taken, and joined to the one before when the same)
            last = c;
            if (CmdBuffer.Size >= 2) {
                Cmd& prev = CmdBuffer.v[(size_t)CmdBuffer.Size - 2];
                if (same(prev.ClipRect, c.ClipRect) && prev.tex == c.tex && prev.gradient == c.gradient &&
                    prev.IdxOffset + prev.ElemCount == c.IdxOffset)
                    prev.ElemCount += c.ElemCount, CmdBuffer.v.pop_back(), CmdBuffer.Size--;
            }
            continue;
        }
        if (same(last.ClipRect, c.ClipRect) && last.tex == c.tex && last.gradient == c.gradient &&
            last.IdxOffset + last.ElemCount == c.IdxOffset) {
            last.ElemCount += c.ElemCount;
            continue;
        }
        CmdBuffer.push_back(c);
    }
}

void List::AddShadow(const Vec2* pts, int n, Vec2 centre, Vec2 half_size, const float radii[4], float sigma,
                     const float colour[4]) {
    if (n < 3 || !(half_size.x >= 0) || !(half_size.y >= 0) || !(colour[3] > 0)) return;
    Gradient g;
    for (int k = 0; k < 4; k++) g.centre[k] = colour[k];
    g.outer[0] = half_size.x, g.outer[1] = half_size.y, g.outer[2] = std::max(sigma, 0.0f), g.outer[3] = 0;
    for (int k = 0; k < 4; k++) g.radii[k] = std::max(radii[k], 0.0f);
    g.shadow = true;
    gradient_ = Gradients.Size;
    Gradients.push_back(g);
    const int first = VtxBuffer.Size;
    AddConvexPolyFilled(pts, n, rgba(255, 255, 255));
    for (int i = first; i < VtxBuffer.Size; i++) {   // (the place from the rect's middle, px: moved with the vertex after)
        Vertex& v = VtxBuffer[i];
        v.uv = Vec2(v.pos.x - centre.x, v.pos.y - centre.y);
    }
    gradient_ = -1;
}

void List::AddShadowAround(const Vec2* hole, const Vec2* outer, int n, Vec2 centre, Vec2 half_size, const float radii[4],
                           float sigma, const float colour[4]) {
    if (n < 3 || !(half_size.x >= 0) || !(half_size.y >= 0) || !(colour[3] > 0)) return;
    Gradient g;
    for (int k = 0; k < 4; k++) g.centre[k] = colour[k];
    g.outer[0] = half_size.x, g.outer[1] = half_size.y, g.outer[2] = std::max(sigma, 0.0f), g.outer[3] = 0;
    for (int k = 0; k < 4; k++) g.radii[k] = std::max(radii[k], 0.0f);
    g.shadow = true;
    gradient_ = Gradients.Size;
    Gradients.push_back(g);
    PrimReserve(n * 6, n * 2);
    const uint32_t base = (uint32_t)_VtxCurrentIdx;
    const Col white = rgba(255, 255, 255);
    for (int i = 0; i < n; i++)   // (each vertex's uv: the place from the rect's middle, px, as AddShadow's)
        for (const Vec2& p : {hole[i], outer[i]}) PrimWriteVtx(p, Vec2(p.x - centre.x, p.y - centre.y), white);
    for (int i = 0; i < n; i++) {
        const uint32_t a = base + (uint32_t)i * 2, b = base + (uint32_t)((i + 1) % n) * 2;
        PrimWriteIdx(a), PrimWriteIdx(b), PrimWriteIdx(b + 1);
        PrimWriteIdx(a), PrimWriteIdx(b + 1), PrimWriteIdx(a + 1);
    }
    gradient_ = -1;
}

void List::AddGradient(const Vec2* pts, int n, Vec2 centre, Vec2 radius, const Gradient& g) {
    if (n < 3 || !(radius.x > 0) || !(radius.y > 0)) return;
    gradient_ = Gradients.Size;
    Gradients.push_back(g);
    const int first = VtxBuffer.Size;
    AddConvexPolyFilled(pts, n, rgba(255, 255, 255));
    for (int i = first; i < VtxBuffer.Size; i++) {   // (the place from the centre, in radii: moved with the vertex after)
        Vertex& v = VtxBuffer[i];
        v.uv = Vec2((v.pos.x - centre.x) / radius.x, (v.pos.y - centre.y) / radius.y);
    }
    gradient_ = -1;
}

void List::AddConvexPolyFilled(const Vec2* pts, int n, Col col) {
    if (n < 3 || !(col & kAlphaMask)) return;
    const Vec2 uv = white_uv();
    const Col clear = col & ~kAlphaMask;
    PrimReserve((n - 2) * 3 + n * 6, n * 2);
    const uint32_t inner = _VtxCurrentIdx, outer = inner + 1;
    for (int i = 2; i < n; i++) PrimWriteIdx(inner), PrimWriteIdx(inner + ((uint32_t)(i - 1) << 1)), PrimWriteIdx(inner + ((uint32_t)i << 1));
    thread_local std::vector<Vec2> normals;   // (scratch: each painting thread its own)
    normals.resize((size_t)n);
    for (int i0 = n - 1, i1 = 0; i1 < n; i0 = i1++) {
        float dx = pts[i1].x - pts[i0].x, dy = pts[i1].y - pts[i0].y;
        const float d2 = dx * dx + dy * dy;
        if (d2 > 0) { const float k = 1.0f / std::sqrt(d2); dx *= k, dy *= k; }
        normals[(size_t)i0] = Vec2(dy, -dx);
    }
    for (int i0 = n - 1, i1 = 0; i1 < n; i0 = i1++) {
        float mx = (normals[(size_t)i0].x + normals[(size_t)i1].x) * 0.5f, my = (normals[(size_t)i0].y + normals[(size_t)i1].y) * 0.5f;
        const float d2 = mx * mx + my * my;
        if (d2 > 0.000001f) { const float k = std::min(1.0f / d2, 100.0f); mx *= k, my *= k; }
        mx *= 0.5f, my *= 0.5f;   // (a pixel's fringe, half each side of the edge)
        PrimWriteVtx(Vec2(pts[i1].x - mx, pts[i1].y - my), uv, col);
        PrimWriteVtx(Vec2(pts[i1].x + mx, pts[i1].y + my), uv, clear);
        const uint32_t a = (uint32_t)i1 << 1, b = (uint32_t)i0 << 1;
        PrimWriteIdx(inner + a), PrimWriteIdx(inner + b), PrimWriteIdx(outer + b);
        PrimWriteIdx(outer + b), PrimWriteIdx(outer + a), PrimWriteIdx(inner + a);
    }
}

void List::AddPolyline(const Vec2* pts, int n, Col col, int closed, float thickness) {
    if (n < 2 || !(col & kAlphaMask)) return;
    const Vec2 uv = white_uv();
    const Col clear = col & ~kAlphaMask;
    const int count = closed ? n : n - 1;
    thickness = std::max(thickness, 1.0f);
    const bool thick = thickness > 1.0f;
    thread_local std::vector<Vec2> normals, tmp;   // (scratch: each painting thread its own)
    normals.resize((size_t)n), tmp.resize((size_t)n * 4);
    for (int i1 = 0; i1 < count; i1++) {
        const int i2 = i1 + 1 == n ? 0 : i1 + 1;
        float dx = pts[i2].x - pts[i1].x, dy = pts[i2].y - pts[i1].y;
        const float d2 = dx * dx + dy * dy;
        if (d2 > 0) { const float k = 1.0f / std::sqrt(d2); dx *= k, dy *= k; }
        normals[(size_t)i1] = Vec2(dy, -dx);
    }
    if (!closed) normals[(size_t)n - 1] = normals[(size_t)n - 2];
    const float half_in = thick ? (thickness - 1.0f) * 0.5f : 0.0f;
    const float half_out = thick ? half_in + 1.0f : 1.0f;
    const int per = thick ? 4 : 3;
    auto put = [&](int i, Vec2 d) {   // (a point's edges, d its averaged normal)
        Vec2* o = &tmp[(size_t)i * 4];
        if (thick) o[0] = pts[i] + d * half_out, o[1] = pts[i] + d * half_in, o[2] = pts[i] - d * half_in, o[3] = pts[i] - d * half_out;
        else o[0] = pts[i] + d * half_out, o[1] = pts[i] - d * half_out;
    };
    if (!closed) put(0, normals[0]), put(n - 1, normals[(size_t)n - 1]);
    PrimReserve(count * (thick ? 18 : 12), n * per);
    const uint32_t base = _VtxCurrentIdx;
    uint32_t idx1 = base;
    for (int i1 = 0; i1 < count; i1++) {
        const int i2 = i1 + 1 == n ? 0 : i1 + 1;
        const uint32_t idx2 = i1 + 1 == n ? base : idx1 + (uint32_t)per;
        float mx = (normals[(size_t)i1].x + normals[(size_t)i2].x) * 0.5f, my = (normals[(size_t)i1].y + normals[(size_t)i2].y) * 0.5f;
        const float d2 = mx * mx + my * my;
        if (d2 > 0.000001f) { const float k = std::min(1.0f / d2, 100.0f); mx *= k, my *= k; }
        if (closed || i2 != n - 1) put(i2, Vec2(mx, my));
        if (thick) {
            const uint32_t q[18] = {idx2 + 1, idx1 + 1, idx1 + 2, idx1 + 2, idx2 + 2, idx2 + 1, idx2 + 1, idx1 + 1, idx1 + 0,
                                    idx1 + 0, idx2 + 0, idx2 + 1, idx2 + 2, idx1 + 2, idx1 + 3, idx1 + 3, idx2 + 3, idx2 + 2};
            for (uint32_t i : q) PrimWriteIdx(i);
        } else {
            const uint32_t q[12] = {idx2 + 0, idx1 + 0, idx1 + 2, idx1 + 2, idx2 + 2, idx2 + 0,
                                    idx2 + 1, idx1 + 1, idx1 + 0, idx1 + 0, idx2 + 0, idx2 + 1};
            for (uint32_t i : q) PrimWriteIdx(i);
        }
        idx1 = idx2;
    }
    for (int i = 0; i < n; i++) {
        const Vec2* o = &tmp[(size_t)i * 4];
        if (thick) {
            PrimWriteVtx(o[0], uv, clear), PrimWriteVtx(o[1], uv, col), PrimWriteVtx(o[2], uv, col), PrimWriteVtx(o[3], uv, clear);
        } else {   // (the centre, then either edge's fringe)
            PrimWriteVtx(pts[i], uv, col), PrimWriteVtx(o[0], uv, clear), PrimWriteVtx(o[1], uv, clear);
        }
    }
}

void List::AddLine(Vec2 a, Vec2 b, Col col, float thickness) {
    const Vec2 p[2] = {a + Vec2(0.5f, 0.5f), b + Vec2(0.5f, 0.5f)};
    AddPolyline(p, 2, col, 0, thickness);
}
void List::path_arc(Vec2 c, float r, float a0, float a1, int n) {
    if (r < 0.5f) { path_.push_back(c); return; }
    for (int i = 0; i <= n; i++) {
        const float a = a0 + (a1 - a0) * (float)i / (float)n;
        path_.push_back(Vec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r));
    }
}
void List::path_rect(Vec2 a, Vec2 b, float rounding) {
    path_.clear();
    if (rounding >= 0.5f) {
        rounding = std::min(rounding, std::fabs(b.x - a.x) * 0.5f - 1.0f);
        rounding = std::min(rounding, std::fabs(b.y - a.y) * 0.5f - 1.0f);
    }
    if (rounding < 0.5f) {
        path_ = {a, Vec2(b.x, a.y), b, Vec2(a.x, b.y)};
        return;
    }
    const int n = std::max(circle_segments(rounding) / 4, 1);
    constexpr float kPi = 3.14159265f;
    path_arc(Vec2(a.x + rounding, a.y + rounding), rounding, kPi, kPi * 1.5f, n);
    path_arc(Vec2(b.x - rounding, a.y + rounding), rounding, kPi * 1.5f, kPi * 2.0f, n);
    path_arc(Vec2(b.x - rounding, b.y - rounding), rounding, 0, kPi * 0.5f, n);
    path_arc(Vec2(a.x + rounding, b.y - rounding), rounding, kPi * 0.5f, kPi, n);
}
void List::AddRect(Vec2 a, Vec2 b, Col col, float rounding, float thickness, int) {
    if (!(col & kAlphaMask)) return;
    path_rect(a + Vec2(0.5f, 0.5f), b - Vec2(0.5f, 0.5f), rounding);
    AddPolyline(path_.data(), (int)path_.size(), col, 1, thickness);
}
void List::AddRectFilled(Vec2 a, Vec2 b, Col col, float rounding) {
    if (!(col & kAlphaMask)) return;
    if (rounding < 0.5f) {   // (a plain quad, no fringe: its edges on whole pixels as drawn)
        const Vec2 uv = white_uv();
        PrimReserve(6, 4);
        const uint32_t i = _VtxCurrentIdx;
        PrimWriteVtx(a, uv, col), PrimWriteVtx(Vec2(b.x, a.y), uv, col), PrimWriteVtx(b, uv, col), PrimWriteVtx(Vec2(a.x, b.y), uv, col);
        PrimWriteIdx(i), PrimWriteIdx(i + 1), PrimWriteIdx(i + 2), PrimWriteIdx(i), PrimWriteIdx(i + 2), PrimWriteIdx(i + 3);
        return;
    }
    path_rect(a, b, rounding);
    AddConvexPolyFilled(path_.data(), (int)path_.size(), col);
}
void List::AddRectFilledMultiColor(Vec2 a, Vec2 b, Col tl, Col tr, Col br, Col bl) {
    if (!((tl | tr | br | bl) & kAlphaMask)) return;
    const Vec2 uv = white_uv();
    PrimReserve(6, 4);
    const uint32_t i = _VtxCurrentIdx;
    PrimWriteIdx(i), PrimWriteIdx(i + 1), PrimWriteIdx(i + 2), PrimWriteIdx(i), PrimWriteIdx(i + 2), PrimWriteIdx(i + 3);
    PrimWriteVtx(a, uv, tl), PrimWriteVtx(Vec2(b.x, a.y), uv, tr), PrimWriteVtx(b, uv, br), PrimWriteVtx(Vec2(a.x, b.y), uv, bl);
}
void List::AddTriangleFilled(Vec2 a, Vec2 b, Vec2 c, Col col) {
    const Vec2 p[3] = {a, b, c};
    AddConvexPolyFilled(p, 3, col);
}
void List::AddQuadFilled(Vec2 a, Vec2 b, Vec2 c, Vec2 d, Col col) {
    const Vec2 p[4] = {a, b, c, d};
    AddConvexPolyFilled(p, 4, col);
}
void List::AddCircle(Vec2 m, float r, Col col, int segments, float thickness) {
    if (!(col & kAlphaMask) || r < 0.5f) return;
    const int n = segments > 2 ? segments : circle_segments(r);
    path_.clear();
    for (int i = 0; i < n; i++) {
        const float a = 6.2831853f * (float)i / (float)n;
        path_.push_back(Vec2(m.x + std::cos(a) * (r - 0.5f), m.y + std::sin(a) * (r - 0.5f)));
    }
    AddPolyline(path_.data(), n, col, 1, thickness);
}
void List::AddCircleFilled(Vec2 m, float r, Col col, int segments) {
    if (!(col & kAlphaMask) || r < 0.5f) return;
    const int n = segments > 2 ? segments : circle_segments(r);
    path_.clear();
    for (int i = 0; i < n; i++) {
        const float a = 6.2831853f * (float)i / (float)n;
        path_.push_back(Vec2(m.x + std::cos(a) * r, m.y + std::sin(a) * r));
    }
    AddConvexPolyFilled(path_.data(), n, col);
}
void List::AddImage(Texture* tex, Vec2 a, Vec2 b, Vec2 uv0, Vec2 uv1, Col col) {
    if (!(col & kAlphaMask) || !tex) return;
    PushTexture(tex);
    PrimReserve(6, 4);
    const uint32_t i = _VtxCurrentIdx;
    PrimWriteVtx(a, uv0, col), PrimWriteVtx(Vec2(b.x, a.y), Vec2(uv1.x, uv0.y), col), PrimWriteVtx(b, uv1, col),
        PrimWriteVtx(Vec2(a.x, b.y), Vec2(uv0.x, uv1.y), col);
    PrimWriteIdx(i), PrimWriteIdx(i + 1), PrimWriteIdx(i + 2), PrimWriteIdx(i), PrimWriteIdx(i + 2), PrimWriteIdx(i + 3);
    PopTexture();
}
void List::AddText(Font* font, float px, Vec2 p, Col col, const char* t, const char* end, float wrap) {
    if (!font || !font->ok() || !t || !(col & kAlphaMask)) return;
    if (!end) end = t + strlen(t);
    PushTexture(nullptr);   // (the glyph atlas)
    header();
    const float x0 = std::floor(p.x);
    float x = x0, y = std::floor(p.y);
    const float base = font->ascent(px);
    const char* line_end = wrap > 0 ? font->CalcWordWrapPosition(px, t, end, wrap) : nullptr;
    for (const char* q = t; q < end;) {
        if (line_end && q >= line_end) {
            x = x0, y += px;
            while (q < end && (*q == ' ' || *q == '\t')) q++;
            if (q < end && *q == '\n') q++;
            line_end = font->CalcWordWrapPosition(px, q, end, wrap);
            continue;
        }
        const uint32_t c = utf8_next(q, end);
        if (c == '\n') {
            x = x0, y += px;
            if (wrap > 0) line_end = font->CalcWordWrapPosition(px, q, end, wrap);
            continue;
        }
        if (c == '\r') continue;
        const Glyph& g = font->impl->glyph(px, c);
        if (g.visible) {
            const float gx = std::round(x) + g.x0, gy = y + base + g.y0, gx1 = std::round(x) + g.x1, gy1 = y + base + g.y1;
            PrimReserve(6, 4);
            const uint32_t i = _VtxCurrentIdx;
            PrimWriteVtx(Vec2(gx, gy), Vec2(g.u0, g.v0), col), PrimWriteVtx(Vec2(gx1, gy), Vec2(g.u1, g.v0), col);
            PrimWriteVtx(Vec2(gx1, gy1), Vec2(g.u1, g.v1), col), PrimWriteVtx(Vec2(gx, gy1), Vec2(g.u0, g.v1), col);
            PrimWriteIdx(i), PrimWriteIdx(i + 1), PrimWriteIdx(i + 2), PrimWriteIdx(i), PrimWriteIdx(i + 2), PrimWriteIdx(i + 3);
        }
        x += g.advance;
    }
    PopTexture();
}

void shade_linear_uv(List& l, int v0, Vec2 a, Vec2 b, Vec2 uv0, Vec2 uv1) {
    const float sx = b.x != a.x ? (uv1.x - uv0.x) / (b.x - a.x) : 0, sy = b.y != a.y ? (uv1.y - uv0.y) / (b.y - a.y) : 0;
    for (int i = v0; i < l.VtxBuffer.Size; i++) {
        Vertex& v = l.VtxBuffer[i];
        // (clamped, as AddImageRounded's: a fringe point past the box samples its edge)
        v.uv = Vec2(std::clamp(uv0.x + (v.pos.x - a.x) * sx, std::min(uv0.x, uv1.x), std::max(uv0.x, uv1.x)),
                    std::clamp(uv0.y + (v.pos.y - a.y) * sy, std::min(uv0.y, uv1.y), std::max(uv0.y, uv1.y)));
    }
}
Vec2 white_uv() { return Vec2(1.0f / kAtlas, 1.0f / kAtlas); }

} // namespace mkwvk::paint

namespace mkwvk::ui {
namespace {
using namespace paint;

bool tried = false, ready = false;
VkFormat pipeline_format = VK_FORMAT_UNDEFINED;   // (the format the target is drawn in: the window images' views')
bool srgb_target = false;   // (those views are sRGB: the window's surface lists only sRGB formats and has no UNORM view of them)
Fonts fonts_;
int64_t presents = 0;   // (frames recorded: when a texture or a staging buffer let go can be destroyed)
List frame;

// ---- the game's own menu font, from the player's game files, in memory (vk_game_font.h) ----
/// The reader opened on the game's RomFS: the host's (romfs_read: the .nup's index or a romfs folder)
bool open_game_files(game_font::Reader& reader) {
    if (!host || !host->romfs_read) return false;
    return reader.open([](const std::string& rel, std::vector<unsigned char>& out) {
        size_t n = 0;
        uint8_t* b = host->romfs_read(rel.c_str(), &n, 256u << 20);
        if (!b) return false;
        out.assign(b, b + n);
        host->romfs_free(b);
        return !out.empty();
    });
}
std::vector<std::vector<unsigned char>> font_data;   // (the fonts' bytes read: stb_truetype reads them for the process's life)
const std::vector<unsigned char>* keep(std::vector<unsigned char> bytes) {
    if (bytes.size() < 12) return nullptr;
    font_data.push_back(std::move(bytes));
    return &font_data.back();
}
Font* game_font(game_font::Reader& reader, const char* name) {
    const std::vector<unsigned char>* b = keep(reader.read(name));
    if (!b) return nullptr;
    Font* f = new Font(b->data(), b->size());
    if (f->ok()) return f;
    delete f;
    return nullptr;
}
/// The fonts: the game's own when its files have them (all three or none, so the menu never mixes the two), else Libertinus
void load_fonts() {
    font_data.reserve(64);   // (never moved: the faces point into them)
    const char* off = getenv("RX_VK_UI_GAME_FONT");   // (0: Libertinus whatever the game's files have)
    Font* body = nullptr;
    Font* strong = nullptr;
    Font* heading = nullptr;
    if (!(off && *off == '0')) {
        static game_font::Reader reader;
        if (open_game_files(reader)) {
            body = game_font(reader, "ClarimoUDPE-Regular");
            strong = body ? game_font(reader, "ClarimoUDPE-DemiBold") : nullptr;
            heading = strong ? game_font(reader, "CetraDisplayPro-Medium") : nullptr;
        }
    }
    if (body && strong && heading) {
        logf("vk: paint: the game's own menu font, from its files");
    } else {
        delete body;
        delete strong;
        delete heading;
        body = new Font(longshot_font_body, longshot_font_body_size);
        strong = new Font(longshot_font_strong, longshot_font_strong_size);
        heading = new Font(longshot_font_heading, longshot_font_heading_size);
        logf("vk: paint: the bundled font (Libertinus): the game's files have no menu font");
    }
    fonts_ = {body, strong, heading};
}

// ---- the letters of the menu's language that the fonts above lack: other fonts merged into them ----
// The menu's fonts draw Latin letters (the game's Clarimo and Cetra) or Latin, Greek and Cyrillic (Libertinus). A language of
// another script gets fonts merged into all three for its letters: first the game's own font for that script, from the
// player's files (as the menu font is), then the system's, for what a game font left out (Japanese takes the system's
// alone: the game's is a subset). A glyph is looked up in the merged fonts in that order and rasterized when first drawn, so
// a font merged in costs its file's bytes in memory and nothing more until its letters are drawn. Merged once a language,
// when the menu is first drawn in it (begin)
struct ScriptFonts {
    const char* lang;            // (vk_lang.h lang_code)
    const char* game[2];         // (the game's fonts by name: vk_game_font.h read_script)
    const char* system[6];       // (the system's, by path: Windows' own folder, then Linux's usual places: Debian and
                                 // Ubuntu, Arch, Fedora's two package layouts)
};
#define CJK_LINUX "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", \
                  "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc",                                       \
                  "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc"
constexpr ScriptFonts kScriptFonts[] = {
    // (Japanese: the system's alone. The game's UDShinGo is a subset of the kanji its own text uses)
    {"ja", {nullptr, nullptr}, {"%WINDIR%\\Fonts\\YuGothM.ttc", "%WINDIR%\\Fonts\\meiryo.ttc", CJK_LINUX}},
    {"zh-Hans", {"FZLTHB", nullptr}, {"%WINDIR%\\Fonts\\msyh.ttc", nullptr, CJK_LINUX}},
    {"zh-Hant", {"DFPT_C8", nullptr}, {"%WINDIR%\\Fonts\\msjh.ttc", nullptr, CJK_LINUX}},
    {"ko", {"AsiaKKRST-L", nullptr}, {"%WINDIR%\\Fonts\\malgun.ttf", nullptr, CJK_LINUX}},
    // (every other language: Latin letters with their accents and Cyrillic, which the game's Latin fonts may not all have)
    {"*", {nullptr, nullptr},
     {"%WINDIR%\\Fonts\\segoeui.ttf", nullptr, "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
      "/usr/share/fonts/TTF/DejaVuSans.ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf"}},
};
#undef CJK_LINUX
std::string expand(const char* path) {
    std::string p(path);
    if (p.rfind("%WINDIR%", 0) == 0) {
#ifdef _WIN32
        const char* w = getenv("WINDIR");
        p = std::string(w && *w ? w : "C:\\Windows") + p.substr(8);
#else
        return "";
#endif
    }
    return p;
}
void merge(std::vector<unsigned char> bytes) {
    const std::vector<unsigned char>* b = keep(std::move(bytes));
    if (!b) return;
    for (Font* dst : {fonts_.body, fonts_.strong, fonts_.heading})
        if (dst) dst->merge(b->data(), b->size());
}
void script_fonts(const char* lang) {
    static std::vector<std::string> done;
    const char* key = lang;
    bool known = false;
    for (const auto& f : kScriptFonts) known |= !strcmp(f.lang, lang);
    if (!known) key = "*";
    if (!strcmp(lang, "en") || std::find(done.begin(), done.end(), key) != done.end()) return;
    done.emplace_back(key);
    for (const auto& f : kScriptFonts) {
        if (strcmp(f.lang, key)) continue;
        std::string merged;
        static game_font::Reader reader;
        static bool opened = false, open = false;
        if (!opened) opened = true, open = open_game_files(reader);
        for (const char* g : f.game)
            if (g && open) {
                std::vector<unsigned char> b = reader.read_script(g);
                if (!b.empty()) merged += std::string(merged.empty() ? "" : ", ") + g, merge(std::move(b));
            }
        static std::vector<std::string> system_merged;   // (Linux's one CJK file serves four scripts: its bytes held once)
        for (const char* sp : f.system) {
            const std::string path = sp ? expand(sp) : "";
            if (path.empty()) continue;
            if (std::find(system_merged.begin(), system_merged.end(), path) != system_merged.end()) {
                merged += std::string(merged.empty() ? "" : ", ") + path + " (already merged)";
                break;
            }
            std::vector<unsigned char> b;
            if (!game_font::read_file(path, b)) continue;
            merged += std::string(merged.empty() ? "" : ", ") + path, merge(std::move(b));
            system_merged.push_back(path);
            break;   // (one system font a script)
        }
        logf("vk: paint: the letters of %s: %s", lang, merged.empty() ? "no font of them found (they may show as ?)" : merged.c_str());
    }
}
/// The languages' names the Language rows showed (vk_lang.h names_shown_since) that the fonts lack a letter of: that
/// language's fonts merged in as for a menu in it, so an English menu draws 日本語 and Русский rather than ???
void name_fonts() {
    for (const auto& [code, name] : i18n::names_shown_since()) {
        bool missing = false;
        const char* end = name.c_str() + name.size();
        for (const char* p = name.c_str(); p < end && !missing;) {
            const uint32_t c = utf8_next(p, end);
            for (Font* f : {fonts_.body, fonts_.strong}) missing |= f && !f->has(c);
        }
        if (missing) script_fonts(code.c_str());
    }
}

// ---- the GPU's side: textures, the pipeline, the vertex buffers ----
uint64_t retired_value() { return dev.offscreen ? vk_retirement_value() : 0; }
uint64_t capture_until = 0;   // (a paired capture also uses the painter's textures on the replay timeline)
struct Dead {   // (no longer used by anything recorded after `at`: gone once the frames in flight then are done)
    int64_t at;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation buf_alloc = nullptr;
    uint64_t value = retired_value();   // (with no window: the timeline value past its last use)
    uint64_t replay_read = 0;            // (also sampled by a game recording, independently of presentation)
};
std::vector<Dead> dead;
// doc: docs/dev/reference/architecture.md#frame-generations-presents (rule 4: what a copy reads lives through the slots)
// (in a window, what a present's copy used is let go this many presents later. present_image waits for a frame slot's last
// copy before the overlays record into it, so at present M the copies up to M less its slots are done: 3 slots, and while
// frame generation's sets are on the game's timeline a slot per frame of two sets, up to kPresentSlotsMax (present_slots_for);
// one more as a spare, as the vertex buffers (kRing). A fixed 4 would, at frame generation 3x and up (6 to 8 slots, a set's
// copies on the GPU behind the game's next frame), let the staging buffers and an old texture go while copies could still
// read them: a lost device)
constexpr int64_t kFramesLater = kPresentSlotsMax + 1;
VkDescriptorPool pool = VK_NULL_HANDLE;
VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE, gradient_frag = VK_NULL_HANDLE;
VkSampler sampler = VK_NULL_HANDLE;
// Different owners: the presenter draws the lists, replay draws the finished pause surface under pause_body_mu.
enum class Conversion : int { None, SrgbToLinear, PqToLinear, PqToSrgb, LinearToSrgb, SrgbToPq, LinearToPq, RescalePq };   // paint.frag
struct PipelineEntry {
    VkPipeline pipe = VK_NULL_HANDLE;
    int64_t attempt = -1;
};
std::map<std::pair<int, int>, PipelineEntry> pipes, premultiplied_pipes;
int64_t pause_frame = 0;
std::vector<Texture*> live;        // (made and not given back: uploaded at record)
int users = 0;                     // (user textures among them)

void reap(bool all) {
    if (capture_until) {
        if (!all && vk_timeline_completed() < capture_until) return;
        capture_until = 0;
    }
    for (size_t i = 0; i < dead.size();) {
        Dead& d = dead[i];
        if (!all && (presents - d.at < kFramesLater || (dev.offscreen && (!d.value || vk_timeline_completed() < d.value))
                     || (d.replay_read && vk_timeline_completed() < d.replay_read))) {
            i++;
            continue;
        }
        if (d.set) vkFreeDescriptorSets(dev.device, pool, 1, &d.set);
        if (d.view) vkDestroyImageView(dev.device, d.view, nullptr);
        if (d.image) destroy_image(d.image, d.alloc);
        if (d.buf) destroy_buffer(d.buf, d.buf_alloc);
        dead[i] = dead.back();
        dead.pop_back();
    }
}
/// The format the overlays draw into: the window images' views, or headless the shots' RGBA (vk_replay.cpp RX_VK_SHOT_MENU)
VkFormat target_format() { return dev.offscreen ? VK_FORMAT_R8G8B8A8_UNORM : dev.swap_view_format; }
bool is_srgb(VkFormat f) {
    return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}
float srgb_to_linear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
/// A colour (sRGB) in linear light, for an sRGB window image that encodes it again
Col linear_of(Col c) {
    static unsigned char lut[256];
    if (!lut[255])
        for (int i = 0; i < 256; i++) lut[i] = (unsigned char)(srgb_to_linear(i / 255.0f) * 255.0f + 0.5f);
    return (c & kAlphaMask) | (Col)lut[c & 0xFF] | (Col)lut[c >> 8 & 0xFF] << 8 | (Col)lut[c >> 16 & 0xFF] << 16;
}
/// (an HDR10 window image: ST 2084 (PQ) code values in Rec. 2020, framegen_hdr's) an sRGB colour as HDR10 shows it at the
/// paper white of the Insert menu's HDR rows: decoded, its primaries to Rec. 2020, its white at paper white nits, PQ coded
Col hdr10_of(Col c, float white) {
    static float lin[256];
    static unsigned char pq[4097];
    static float pq_white = -1;
    if (pq_white != white) {
        pq_white = white;
        for (int i = 0; i < 256; i++) lin[i] = srgb_to_linear(i / 255.0f);
        for (int i = 0; i <= 4096; i++) {   // (linear light, 1 the paper white, to the 8-bit PQ code)
            const float y = std::pow(i / 4096.0f * white / 10000.0f, 0.1593017578125f);
            const float e = std::pow((0.8359375f + 18.8515625f * y) / (1 + 18.6875f * y), 78.84375f);
            pq[i] = (unsigned char)std::clamp((int)(e * 255.0f + 0.5f), 0, 255);
        }
    }
    const float r = lin[c & 0xFF], g = lin[c >> 8 & 0xFF], b = lin[c >> 16 & 0xFF];
    auto code = [&](float v) { return (Col)pq[std::clamp((int)(v * 4096.0f + 0.5f), 0, 4096)]; };
    return (c & kAlphaMask) | code(0.6274f * r + 0.3293f * g + 0.0433f * b) | code(0.0691f * r + 0.9195f * g + 0.0114f * b) << 8 |
           code(0.0164f * r + 0.0880f * g + 0.8956f * b) << 16;
}
/// What a list's colour is written as for this frame's target: corrected for the Colour vision mode, then linear (sRGB
/// target) or HDR10 (an HDR10 one)
struct Colours {
    int mode = 0;
    bool srgb = srgb_target;
    bool hdr = false;
    float white = 200;
    struct Entry { Col original = kAlphaMask, corrected = 0; };
    Entry palette[128];   // (the overlays reuse a small palette across many vertices; alpha is apart from the correction)
    Col operator()(Col c) {
        if (colour_vision::enabled(mode)) {
            const Col rgb = c & ~kAlphaMask;
            const Col r = rgb & 255, g = rgb >> 8 & 255, b = rgb >> 16 & 255;
            if (!(r == g && g == b)) {
                Entry& e = palette[(11 * r + 37 * g + 53 * b) % 128];
                if (e.original != rgb) {
                    const auto o = colour_vision::correct_srgb({r / 255.0f, g / 255.0f, b / 255.0f}, mode);
                    e = {rgb, (Col)(o[0] * 255.0f + 0.5f) | (Col)(o[1] * 255.0f + 0.5f) << 8 | (Col)(o[2] * 255.0f + 0.5f) << 16};
                }
                c = (c & kAlphaMask) | e.corrected;
            }
        }
        if (srgb) return linear_of(c);
        if (hdr) return hdr10_of(c, white);
        return c;
    }
    /// A tint multiplying an already HDR10-encoded colour texture, relative to paper white
    Col image_tint(Col c) {
        c = (*this)(c);
        const Col white_code = hdr10_of(~kAlphaMask, white) & 255;
        auto factor = [&](Col v) { return std::min((v * 255 + white_code / 2) / white_code, Col(255)); };
        return (c & kAlphaMask) | factor(c & 255) | factor(c >> 8 & 255) << 8 | factor(c >> 16 & 255) << 16;
    }
    /// paint_gradient.frag's push constants for g on an image of format: its colours corrected, and what the shader makes of
    /// them (an sRGB view's linear light, HDR10 at the paper white) with the image's step to dither by
    std::array<float, 12> gradient(const Gradient& g, VkFormat format) const {
        std::array<float, 12> p{};
        const bool ten = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
        if (g.shadow) {   // (one colour, made the target's here; its geometry and corners in the rest: the shader's layout)
            std::array<float, 3> rgb{g.centre[0], g.centre[1], g.centre[2]};
            if (colour_vision::enabled(mode)) {
                const auto o = colour_vision::correct_srgb({rgb[0], rgb[1], rgb[2]}, mode);
                rgb = {o[0], o[1], o[2]};
            }
            auto byte = [](float v) { return (Col)std::clamp((int)(v * 255.0f + 0.5f), 0, 255); };
            Col c = byte(rgb[0]) | byte(rgb[1]) << 8 | byte(rgb[2]) << 16 | kAlphaMask;
            if (srgb) c = linear_of(c);
            else if (hdr) c = hdr10_of(c, white);
            p[0] = (c & 0xFF) / 255.0f, p[1] = (c >> 8 & 0xFF) / 255.0f, p[2] = (c >> 16 & 0xFF) / 255.0f, p[3] = g.centre[3];
            p[4] = g.outer[0], p[5] = g.outer[1], p[6] = g.outer[2], p[7] = g.radii[0];
            p[8] = g.radii[1], p[9] = g.radii[2], p[10] = 1.0f / (ten ? 1023.0f : 255.0f), p[11] = 1.0f + g.radii[3];
            return p;
        }
        for (int k = 0; k < 2; k++) {
            const float* c = k ? g.outer : g.centre;
            std::array<float, 3> rgb{c[0], c[1], c[2]};
            if (colour_vision::enabled(mode)) {
                const auto o = colour_vision::correct_srgb({rgb[0], rgb[1], rgb[2]}, mode);
                rgb = {o[0], o[1], o[2]};
            }
            p[k * 4] = rgb[0], p[k * 4 + 1] = rgb[1], p[k * 4 + 2] = rgb[2], p[k * 4 + 3] = c[3];
        }
        p[8] = srgb ? 1.0f : hdr ? 2.0f : 0.0f, p[9] = white, p[10] = 1.0f / (ten ? 1023.0f : 255.0f);
        return p;
    }
};
void layout(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
            VkAccessFlags2 src, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst) {
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage, b.srcAccessMask = src;
    b.dstStageMask = dst_stage, b.dstAccessMask = dst;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo d{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.imageMemoryBarrierCount = 1, d.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cmd, &d);
}
/// tex's pixels in rect (x, y, w, h), in its image's format, into dst
void pixels(const Texture& tex, int x, int y, int w, int h, unsigned char* dst) {
    const int bpp = tex.bpp();
    for (int row = 0; row < h; row++) {
        const unsigned char* src = tex.pixels.data() + ((size_t)(y + row) * tex.w + x) * bpp;
        unsigned char* out = dst + (size_t)row * w * bpp;
        if (tex.pq_white > 0) {   // (a colour image, as HDR10 shows it)
            for (int i = 0; i < w; i++) {
                Col c;
                memcpy(&c, src + i * 4, 4);
                c = hdr10_of(c, tex.pq_white);
                memcpy(out + i * 4, &c, 4);
            }
        } else {
            memcpy(out, src, (size_t)w * bpp);
        }
    }
}
/// tex's descriptor set, made and written; false: none to be had now (the pool spent, as by sets of released textures
/// that still wait their kFramesLater presents): its draws are left out, the others drawn, and it is asked again next frame
bool give_set(Texture& tex) {
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = pool, ai.descriptorSetCount = 1, ai.pSetLayouts = &set_layout;
    if (vkAllocateDescriptorSets(dev.device, &ai, &tex.set) != VK_SUCCESS) {
        tex.set = VK_NULL_HANDLE;
        static bool told = false;
        if (!told) told = true, logf("vk: paint: no descriptor set for a texture (the pool is spent): its draws wait for one");
        return false;
    }
    VkDescriptorImageInfo ii{sampler, tex.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = tex.set, w.descriptorCount = 1, w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, w.pImageInfo = &ii;
    vkUpdateDescriptorSets(dev.device, 1, &w, 0, nullptr);
    return true;
}

/// tex made on the GPU (its whole) or its changed rects copied in, on cmd. False: it could not be (nothing recorded)
bool upload(VkCommandBuffer cmd, Texture& tex) {
    const bool create = !tex.up;
    if (!create && tex.image && !tex.set) give_set(tex);   // (none at its creation: tried again)
    if (!create && tex.updates.empty()) return true;
    std::vector<Texture::Rect> rects;
    if (create) rects.push_back({0, 0, tex.w, tex.h});
    else rects.swap(tex.updates);
    const int bpp = tex.bpp();
    uint64_t size = 0;
    for (const auto& r : rects) size += ((uint64_t)r.w * r.h * bpp + 3) & ~3ull;
    // (the staging buffer first, then the image: a failure leaves nothing behind, and the texture is tried again)
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation buf_alloc = nullptr;
    void* map = nullptr;
    if (!size || !create_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, buf, buf_alloc, &map)) {
        if (!create) tex.updates.insert(tex.updates.end(), rects.begin(), rects.end());
        return false;
    }
    if (create) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        // (an sRGB window image without a UNORM view blends in linear light: a colour image sampled as sRGB to match, the
        // lists' colours made linear in record. Coverage is the same either way)
        ci.format = tex.format == Format::kAlpha8 ? VK_FORMAT_R8_UNORM : srgb_target ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        // A later screenshot can target SDR even when this image was made for HDR. Keep dirty rects in one encoding.
        tex.srgb = ci.format == VK_FORMAT_R8G8B8A8_SRGB;
        tex.pq_white = dev.hdr && ci.format == VK_FORMAT_R8G8B8A8_UNORM ? (float)std::clamp(settings_now().hdr_paper_white, 80, 400) : 0;
        ci.extent = {(uint32_t)tex.w, (uint32_t)tex.h, 1};
        ci.mipLevels = ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool ok = create_image(ci, tex.image, tex.alloc);
        if (ok) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = tex.image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = ci.format;
            if (tex.format == Format::kAlpha8)   // (white, its coverage as alpha)
                vi.components = {VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R};
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ok = vkCreateImageView(dev.device, &vi, nullptr, &tex.view) == VK_SUCCESS;
        }
        if (ok) give_set(tex);   // (none: the image is still uploaded, only its draws wait)
        if (!ok) {   // (nothing recorded uses them yet)
            if (tex.view) vkDestroyImageView(dev.device, tex.view, nullptr);
            if (tex.image) destroy_image(tex.image, tex.alloc);
            tex.set = VK_NULL_HANDLE, tex.view = VK_NULL_HANDLE, tex.image = VK_NULL_HANDLE, tex.alloc = nullptr;
            destroy_buffer(buf, buf_alloc);
            return false;
        }
    }
    std::vector<VkBufferImageCopy> copies;
    uint64_t at = 0;
    for (const auto& r : rects) {
        pixels(tex, r.x, r.y, r.w, r.h, (unsigned char*)map + at);
        VkBufferImageCopy c{};
        c.bufferOffset = at;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageOffset = {r.x, r.y, 0};
        c.imageExtent = {(uint32_t)r.w, (uint32_t)r.h, 1};
        copies.push_back(c);
        at += ((uint64_t)r.w * r.h * bpp + 3) & ~3ull;   // (each copy's offset a multiple of 4, as the texel blocks ask)
    }
    // Sequential-write host memory need not be coherent; publish every packed rectangle before GPU use.
    flush_mapped(buf_alloc, at);
    layout(cmd, tex.image, create ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_COPY_BIT,
           VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(cmd, buf, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)copies.size(), copies.data());
    layout(cmd, tex.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
           VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    Dead d{presents};
    d.buf = buf, d.buf_alloc = buf_alloc;
    dead.push_back(d);   // (the staging buffer: let go once the presents in flight are done, kFramesLater)
    tex.up = true;
    if (!tex.kept) tex.pixels.clear(), tex.pixels.shrink_to_fit();   // (its pixels are the GPU's now)
    return true;
}

VkPipeline pipeline_for(VkFormat format, bool gradient, bool premultiplied = false, Conversion decode = Conversion::None) {
    const std::pair<int, int> key{(int)format, (gradient ? 1 : 0) | ((int)decode << 1)};
    auto& cache = premultiplied ? premultiplied_pipes : pipes;
    PipelineEntry& entry = cache[key];
    if (entry.pipe) return entry.pipe;
    const int64_t frame_number = premultiplied ? pause_frame : presents;
    if (entry.attempt == frame_number) return VK_NULL_HANDLE;
    const bool first = entry.attempt < 0;
    entry.attempt = frame_number;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main"};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                 gradient ? gradient_frag : frag, "main"};
    const int constants[] = {(int)decode, premultiplied ? 1 : 0};
    const VkSpecializationMapEntry entries[] = {{0, 0, sizeof(int)}, {1, sizeof(int), sizeof(int)}};
    const VkSpecializationInfo specialization{2, entries, sizeof constants, constants};
    if (decode != Conversion::None) stages[1].pSpecializationInfo = &specialization;
    const VkVertexInputBindingDescription bind{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[3] = {{0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, pos)},
                                                        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)},
                                                        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(Vertex, col)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1, vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = 3, vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL, rs.cullMode = VK_CULL_MODE_NONE, rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba{};
    ba.blendEnable = VK_TRUE;
    ba.srcColorBlendFactor = premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    ba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    ba.colorBlendOp = VK_BLEND_OP_ADD;
    ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    ba.alphaBlendOp = VK_BLEND_OP_ADD;
    ba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1, cb.pAttachments = &ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2, ds.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = 1, ri.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.pNext = &ri;
    gi.stageCount = 2, gi.pStages = stages;
    gi.pVertexInputState = &vi, gi.pInputAssemblyState = &ia, gi.pViewportState = &vp, gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms, gi.pColorBlendState = &cb, gi.pDynamicState = &ds, gi.layout = pipe_layout;
    {
        IntelDriverGate gate;
        if (extern_guarded_graphics(VK_NULL_HANDLE, &gi, &pipe) != VK_SUCCESS) pipe = VK_NULL_HANDLE;
    }
    if (!pipe && first)
        logf("vk: paint: its %spipeline for format %d was not made, retrying next frame",
             gradient ? "gradient " : premultiplied ? "pause " : "", (int)format);
    entry.pipe = pipe;
    return pipe;
}

// Rotate by present, not by draw. The number of active pop-outs and offscreen lists varies every frame.
constexpr int kRing = kPresentSlotsMax + 1;
struct Ring {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    void* map = nullptr;
    uint64_t size = 0;
    uint64_t value = 0;   // (with no window: the timeline value past its last use, retired_value)
};
struct FrameBuffers {
    size_t used = 0;
    std::deque<Ring> buffers;
} ring[kRing], capture_buffers;
FrameBuffers* current_buffers = nullptr;

void start_lists(bool live_frame) {
    // shot_ask_record owns only one paired capture at a time, independently of the window's frame slots.
    current_buffers = live_frame ? &ring[presents % kRing] : &capture_buffers;
    current_buffers->used = 0;
}

Ring& next_vertices() {
    FrameBuffers& slot = *current_buffers;
    if (slot.used == slot.buffers.size()) slot.buffers.emplace_back();
    return slot.buffers[slot.used++];
}

// Uploaded RGBA images can outlive a swapchain or a change of paper white. Convert their samples before tinting
// whenever the target differs, including an SDR screenshot. Coverage and matching images keep the plain pipeline.
VkPipeline image_pipeline(VkCommandBuffer cmd, VkFormat format, VkPipeline plain, const Texture& tex, const Colours& colours) {
    if (tex.format == Format::kAlpha8) return plain;
    const float target_white = colours.hdr ? colours.white : 0;
    if (tex.pq_white == target_white && tex.srgb == colours.srgb) return plain;
    Conversion conversion;
    float white = 0;
    if (target_white > 0) {
        if (tex.pq_white > 0) {
            conversion = Conversion::RescalePq;
            white = target_white / tex.pq_white;
        } else {
            conversion = tex.srgb ? Conversion::LinearToPq : Conversion::SrgbToPq;
            white = target_white;
        }
    } else if (tex.pq_white > 0) {
        conversion = colours.srgb ? Conversion::PqToLinear : Conversion::PqToSrgb;
        white = tex.pq_white;
    } else {
        conversion = colours.srgb ? Conversion::SrgbToLinear : Conversion::LinearToSrgb;
    }
    if (white > 0) vkCmdPushConstants(cmd, pipe_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 16, sizeof white, &white);
    return pipeline_for(format, false, false, conversion);
}

/// list drawn on cmd inside a w x h render pass of format: its vertices and indices into the next buffer of the ring, their
/// colours made the target's
bool draw(VkCommandBuffer cmd, const List& list, uint32_t w, uint32_t h, VkFormat format, Colours& colours) {
    if (!list.IdxBuffer.Size || !list.VtxBuffer.Size) return false;
    VkPipeline pipe = pipeline_for(format, false);
    if (!pipe) return false;
    Ring& r = next_vertices();
    const uint64_t vbytes = (uint64_t)list.VtxBuffer.Size * sizeof(Vertex), ibytes = (uint64_t)list.IdxBuffer.Size * 4;
    // (with no window nothing paces the ring by presents: a buffer the GPU may still read, by the timeline, is let go as
    // the Dead list's are and a new one made, never written over)
    const bool busy = dev.offscreen && r.buf && r.value && vk_timeline_completed() < r.value;
    if (busy || r.size < vbytes + ibytes) {
        if (r.buf) {
            Dead d{presents};
            d.buf = r.buf, d.buf_alloc = r.alloc;
            if (r.value) d.value = std::max(d.value, r.value);
            dead.push_back(d);
        }
        r = Ring{};
        const uint64_t want = std::max<uint64_t>((vbytes + ibytes) * 3 / 2, 256u << 10);
        if (!create_buffer(want, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, true, r.buf, r.alloc, &r.map)) {
            r = Ring{};
            return false;
        }
        r.size = want;
    }
    Vertex* vout = (Vertex*)r.map;
    for (int i = 0; i < list.CmdBuffer.Size; i++) {
        const Cmd& c = list.CmdBuffer[i];
        const int end = i + 1 < list.CmdBuffer.Size ? list.CmdBuffer[i + 1].VtxOffset : list.VtxBuffer.Size;
        const bool hdr_image = colours.hdr && c.tex && c.tex->format == Format::kRgba8;
        for (int v = c.VtxOffset; v < end; v++) {
            vout[v] = list.VtxBuffer[v];
            // HDR colour samples carry paper white after conversion. Their tints are factors. Coverage textures still get
            // their RGB from the vertex.
            vout[v].col = hdr_image ? colours.image_tint(vout[v].col) : colours(vout[v].col);
        }
    }
    memcpy((char*)r.map + vbytes, list.IdxBuffer.v.data(), ibytes);
    flush_mapped(r.alloc, vbytes + ibytes);
    r.value = retired_value();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    const VkDeviceSize zero = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &r.buf, &zero);
    vkCmdBindIndexBuffer(cmd, r.buf, vbytes, VK_INDEX_TYPE_UINT32);
    const VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    const float pc[4] = {2.0f / (float)w, 2.0f / (float)h, -1.0f, -1.0f};
    vkCmdPushConstants(cmd, pipe_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof pc, pc);
    vkCmdPushConstants(cmd, pipe_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 16, sizeof colours.white, &colours.white);
    VkDescriptorSet bound = VK_NULL_HANDLE;
    VkPipeline bound_pipe = pipe;
    bool drew = false;
    for (int i = 0; i < list.CmdBuffer.Size; i++) {
        const Cmd& c = list.CmdBuffer[i];
        if (!c.ElemCount) continue;
        const Texture* tex = c.tex ? c.tex : &atlas_tex;
        if (!tex->set) continue;
        const float x0 = std::max(c.ClipRect.x, 0.0f), y0 = std::max(c.ClipRect.y, 0.0f);
        const float x1 = std::min(c.ClipRect.z, (float)w), y1 = std::min(c.ClipRect.w, (float)h);
        if (x1 <= x0 || y1 <= y0) continue;
        const VkRect2D sc{{(int32_t)x0, (int32_t)y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
        const VkPipeline use = c.gradient >= 0 ? pipeline_for(format, true)
            : image_pipeline(cmd, format, pipe, *tex, colours);
        if (!use) continue;
        if (use != bound_pipe) bound_pipe = use, vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, use);
        if (c.gradient >= 0) {
            const auto p = colours.gradient(list.Gradients[c.gradient], format);
            vkCmdPushConstants(cmd, pipe_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 16, (uint32_t)sizeof p, p.data());
        }
        vkCmdSetScissor(cmd, 0, 1, &sc);
        if (tex->set != bound)
            bound = tex->set, vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout, 0, 1, &bound, 0, nullptr);
        vkCmdDrawIndexed(cmd, c.ElemCount, 1, c.IdxOffset, 0, 0);
        drew = true;
    }
    return drew;
}

bool init() {
    tried = true;
    if (!dev.device || (!dev.offscreen && (dev.swap_views.empty() || !dev.swap_views[0]))) {
        logf("vk: paint: no views of the window's images (the surface does not allow drawing into them): no overlays");
        return false;
    }
    // (the live textures' sets, and as many again for each present a released one's set waits, kFramesLater: a mod that
    // swaps all its textures every frame still finds one. Past that, give_set leaves out only that texture's draws)
    constexpr uint32_t kSets = (uint32_t)((16 + kUserTextures) * (1 + kFramesLater));
    const VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = kSets, pi.poolSizeCount = 1, pi.pPoolSizes = &ps;
    const VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 1, li.pBindings = &b;
    // (the vertex's place; the gradient's colours and target, paint_gradient.frag)
    const VkPushConstantRange pr[2] = {{VK_SHADER_STAGE_VERTEX_BIT, 0, 16}, {VK_SHADER_STAGE_FRAGMENT_BIT, 16, 48}};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1, pli.pSetLayouts = &set_layout, pli.pushConstantRangeCount = 2, pli.pPushConstantRanges = pr;
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.minLod = -1000, si.maxLod = 1000, si.maxAnisotropy = 1.0f;
    bool ok = vkCreateDescriptorPool(dev.device, &pi, nullptr, &pool) == VK_SUCCESS &&
              vkCreateDescriptorSetLayout(dev.device, &li, nullptr, &set_layout) == VK_SUCCESS &&
              vkCreatePipelineLayout(dev.device, &pli, nullptr, &pipe_layout) == VK_SUCCESS &&
              vkCreateSampler(dev.device, &si, nullptr, &sampler) == VK_SUCCESS;
    for (const auto& [spv, out] : {std::pair{BUILTIN_SPV(PAINT_VERT_SPV), &vert}, std::pair{BUILTIN_SPV(PAINT_FRAG_SPV), &frag},
                                   std::pair{BUILTIN_SPV(PAINT_GRADIENT_FRAG_SPV), &gradient_frag}}) {
        if (!ok) break;
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        mi.codeSize = spv.size, mi.pCode = spv.code;
        IntelDriverGate gate;
        ok = extern_guarded_shader_module(&mi, out) == VK_SUCCESS;
    }
    if (!ok) {
        logf("vk: paint: its descriptor pool, layouts, sampler or shaders were not made: no overlays");
        return false;
    }
    pipeline_format = target_format();
    srgb_target = is_srgb(pipeline_format);
    atlas_init();
    live.push_back(&atlas_tex);
    load_fonts();
    logf("vk: paint: the overlays on the window's images (format %d%s)", (int)pipeline_format,
         srgb_target ? ", sRGB: colours made linear" : "");
    return true;
}

Texture* make(int w, int h, Format format, bool kept) {
    if (!ready || w <= 0 || h <= 0 || users >= kUserTextures) return nullptr;
    Texture* t = new Texture;
    t->w = w, t->h = h, t->format = format, t->kept = kept;
    t->pixels.assign((size_t)w * h * t->bpp(), 0);
    live.push_back(t);
    users++;
    return t;
}

// (the frame's offscreen list (offscreen): drawn by record_to before the window's pass, or not at all)
struct Offscreen {
    const List* list = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t w = 0, h = 0;
    bool fresh = false;
};
Offscreen offscreen_next;
bool offscreen_was_drawn = false;
bool draw_offscreen(VkCommandBuffer cmd, const Offscreen& o, VkFormat format, Colours& colours) {
    // (after what read it: the world layer's draws, earlier on this queue, and the copy's barrier at the command buffer's start)
    layout(cmd, o.image, o.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = o.view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;   // (all of it, each frame: a cell not drawn now is nothing, never an old label)
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color = VkClearColorValue{{0.0f, 0.0f, 0.0f, 0.0f}};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {o.w, o.h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cmd, &ri);
    const bool painted = draw(cmd, *o.list, o.w, o.h, format, colours);
    vkCmdEndRendering(cmd);
    layout(cmd, o.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
           VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    return painted;
}

// The presenter owns the pending list. Recording workers read only the texture and its UVs.
struct PauseBody {
    const List* list = nullptr;
    uint32_t w = 0, h = 0;
    Vec2 uv0{}, uv1{};
    Vec4 back{};
    uint64_t display = 0;
};
PauseBody pause_body_next;
std::mutex pause_body_mu;
// A replay worker can already have recorded a binding while frame generation submits another present.
// Keep its pixels, UVs and encoding together until the replay timeline has passed that read.
struct PauseSurface {
    Texture tex;
    VkFormat format = VK_FORMAT_UNDEFINED;
    Vec2 uv0{}, uv1{};
    Vec4 back{};
    float white = 0;   // (zero for SDR, otherwise the paper white of this PQ surface)
    uint64_t display = 0;   // the visit whose pixels were painted, zero when hidden
    uint64_t replay_read = 0;
};
PauseSurface pause_current, pause_back;
bool pause_allocated = false;   // (presenter only, so the common hidden case needs no lock)
enum class PauseSubmit { Pending, Succeeded, Failed };
std::atomic<VkCommandBuffer> pause_pending{VK_NULL_HANDLE};
std::atomic<PauseSubmit> pause_submit_status{PauseSubmit::Pending};

void update_pause_publication() {
    const auto submitted = pause_submit_status.exchange(PauseSubmit::Pending, std::memory_order_acq_rel);
    if (submitted == PauseSubmit::Pending) return;
    pause_pending.store(VK_NULL_HANDLE, std::memory_order_release);
    if (submitted == PauseSubmit::Failed) {
        pause_current.display = 0;
        return;
    }
    pause_back.tex.up = true;
    std::swap(pause_current, pause_back);
}

// Only the presenter retires an image, once its writer has submitted. Its last game read can outlive that present.
void retire_pause_surface(PauseSurface& surface) {
    if (!surface.tex.image) return;
    Dead old{presents};
    old.image = surface.tex.image, old.alloc = surface.tex.alloc;
    old.view = surface.tex.view, old.set = surface.tex.set;
    old.replay_read = surface.replay_read;
    dead.push_back(old);
    surface = {};
}

void hide_pause_surface() {
    if (!pause_allocated) return;
    std::lock_guard lk(pause_body_mu);
    update_pause_publication();
    retire_pause_surface(pause_current);
    // A previously queued copy can finish later. Hide it now and retire it on the next present after submission.
    pause_back.display = 0;
    if (pause_pending.load(std::memory_order_relaxed)) return;
    retire_pause_surface(pause_back);
    pause_allocated = false;
}

void paint_pause_surface(VkCommandBuffer cmd, const PauseBody& body) {
    std::lock_guard lk(pause_body_mu);
    update_pause_publication();
    if (pause_pending.load(std::memory_order_relaxed)) return;
    ++pause_frame;
    const VkFormat format = srgb_target ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    for (auto* surface : {&pause_current, &pause_back}) {
        if (surface->tex.w != (int)body.w || surface->tex.h != (int)body.h || surface->format != format)
            retire_pause_surface(*surface);
    }
    // Drop a repaint instead of waiting for replay or growing the pool when it falls behind.
    if (pause_back.replay_read && vk_timeline_completed() < pause_back.replay_read) return;
    pause_back.replay_read = 0;
    Texture& tex = pause_back.tex;
    if (!tex.image) {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.imageType = VK_IMAGE_TYPE_2D, ic.format = format, ic.extent = {body.w, body.h, 1};
        ic.mipLevels = 1, ic.arrayLayers = 1, ic.samples = VK_SAMPLE_COUNT_1_BIT, ic.tiling = VK_IMAGE_TILING_OPTIMAL;
        ic.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (!create_image(ic, tex.image, tex.alloc)) {
            tex = {};
            pause_current.display = 0;
            return;
        }
        VkImageViewCreateInfo vc{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vc.image = tex.image, vc.viewType = VK_IMAGE_VIEW_TYPE_2D, vc.format = format;
        vc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(dev.device, &vc, nullptr, &tex.view) != VK_SUCCESS) {
            destroy_image(tex.image, tex.alloc);
            tex = {};
            pause_current.display = 0;
            return;
        }
        tex.w = (int)body.w, tex.h = (int)body.h, pause_back.format = format;
        pause_allocated = true;
    }
    if (!tex.set && !give_set(tex)) {
        pause_current.display = 0;
        return;
    }
    Colours plain;
    // Text, shapes, gradients and any cached RGBA images use the same paper white.
    plain.hdr = dev.hdr && !srgb_target;
    plain.white = (float)std::clamp(settings_now().hdr_paper_white, 80, 400);
    pause_back.white = plain.hdr ? plain.white : 0;
    const bool painted = draw_offscreen(cmd, {body.list, tex.image, tex.view, body.w, body.h, !tex.up}, format, plain);
    pause_back.display = painted ? body.display : 0;
    pause_back.uv0 = body.uv0, pause_back.uv1 = body.uv1, pause_back.back = body.back;
    pause_pending.store(cmd, std::memory_order_release);
}

// (the pop-out windows' pictures (popout): each drawn into an image of its own, copied to a buffer in cached host memory,
// read as soon as the present's fence signals. There can be kPresentSlotsMax copies in flight, plus a completed one
// waiting for the next UI tick to collect it. The present marks its old reads done before resetting a reused fence.)
constexpr int kPopReads = kPresentSlotsMax + 1;
VkFence pop_fence = VK_NULL_HANDLE;
struct Popout {
    const List* list = nullptr;   // (this frame's ask)
    int64_t shown_at = -1;        // (never show an older copy that finishes late)
    uint32_t w = 0, h = 0;
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    uint32_t iw = 0, ih = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool fresh = true;   // (its layout UNDEFINED: never drawn)
    struct Read {
        VkBuffer buf = VK_NULL_HANDLE;
        VmaAllocation alloc = nullptr;
        void* map = nullptr;
        uint64_t size = 0;
        int64_t at = -1;   // (the present it was copied at; -1 free)
        uint32_t w = 0, h = 0;
        VkFence fence = VK_NULL_HANDLE;   // (null after its submission has completed)
    } reads[kPopReads];
};
std::unordered_map<uint64_t, Popout> popouts_;

void popout_let_go(Popout& p, bool buffers) {
    Dead d{presents};
    d.image = p.image, d.alloc = p.alloc, d.view = p.view;
    if (p.image) dead.push_back(d);
    p.image = VK_NULL_HANDLE, p.alloc = nullptr, p.view = VK_NULL_HANDLE, p.iw = p.ih = 0, p.fresh = true;
    for (Popout::Read& r : p.reads)
        if (buffers && r.buf) {
            Dead b{presents};
            b.buf = r.buf, b.buf_alloc = r.alloc;
            dead.push_back(b);
            r = Popout::Read{};
        }
}

/// p's image at w x h of format: made again when its size or format changed
bool popout_image(Popout& p, uint32_t w, uint32_t h, VkFormat format) {
    if (p.image && p.iw == w && p.ih == h && p.format == format) return true;
    popout_let_go(p, false);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = format;
    ci.extent = {w, h, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!create_image(ci, p.image, p.alloc)) return p.image = VK_NULL_HANDLE, p.alloc = nullptr, false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = p.image, vi.viewType = VK_IMAGE_VIEW_TYPE_2D, vi.format = format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(dev.device, &vi, nullptr, &p.view) != VK_SUCCESS) {
        destroy_image(p.image, p.alloc);
        p.image = VK_NULL_HANDLE, p.alloc = nullptr, p.view = VK_NULL_HANDLE;
        return false;
    }
    p.iw = w, p.ih = h, p.format = format, p.fresh = true;
    return true;
}

/// p's list drawn into its image and copied into a free read-back buffer (false: none free, or nothing made: asked again)
bool draw_popout(VkCommandBuffer cmd, Popout& p, Colours& colours) {
    Popout::Read* r = nullptr;
    for (Popout::Read& x : p.reads)
        if (x.at < 0) r = &x;
    // (BGRA, as the host's windows take it: the window image's encoding, so the textures sampled as there read the same)
    const VkFormat format = srgb_target ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM;
    if (!r || !popout_image(p, p.w, p.h, format)) return false;
    const uint64_t size = (uint64_t)p.w * p.h * 4;
    if (r->size < size) {
        if (r->buf) {
            Dead b{presents};
            b.buf = r->buf, b.buf_alloc = r->alloc;
            dead.push_back(b);
        }
        *r = Popout::Read{};
        if (!create_buffer_cached(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, r->buf, r->alloc, &r->map)) return *r = Popout::Read{}, false;
        r->size = size;
    }
    layout(cmd, p.image, p.fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, 0,
           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = p.view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;   // (nothing: what the window leaves out, its rounded corners, stays see-through)
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    ca.clearValue.color = VkClearColorValue{{0.0f, 0.0f, 0.0f, 0.0f}};
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {p.w, p.h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cmd, &ri);
    draw(cmd, *p.list, p.w, p.h, format, colours);
    vkCmdEndRendering(cmd);
    layout(cmd, p.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
           VK_ACCESS_2_TRANSFER_READ_BIT);
    p.fresh = false;
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {p.w, p.h, 1};
    vkCmdCopyImageToBuffer(cmd, p.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r->buf, 1, &region);
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};   // (the copy seen by the CPU's read)
    mb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dep.memoryBarrierCount = 1, dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &dep);
    r->at = presents, r->w = p.w, r->h = p.h, r->fence = pop_fence;
    return true;
}

} // namespace

void popout(uint64_t key, List* list, uint32_t w, uint32_t h) {
    if (!list || !w || !h || dev.offscreen) return;
    Popout& p = popouts_[key];
    p.list = list, p.w = w, p.h = h;
}

void popouts_collect(void (*show)(uint64_t, const void*, uint32_t, uint32_t, uint32_t)) {
    for (auto& [key, p] : popouts_) {
        Popout::Read* newest = nullptr;   // (the newest done one alone is shown: an older one done too is let go unread)
        for (Popout::Read& r : p.reads) {
            if (r.at < 0) continue;
            if (r.fence && vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, 0) == VK_SUCCESS) r.fence = VK_NULL_HANDLE;
            if (!r.fence && (!newest || r.at > newest->at)) newest = &r;
        }
        if (!newest) continue;
        if (newest->at > p.shown_at) {
            invalidate_mapped(newest->alloc, (uint64_t)newest->w * newest->h * 4);
            if (show) show(key, newest->map, newest->w, newest->h, newest->w * 4);
            p.shown_at = newest->at;
        }
        for (Popout::Read& r : p.reads)
            if (r.at >= 0 && !r.fence) r.at = -1;
    }
}

void popouts_fence_done(VkFence fence) {
    for (auto& [key, p] : popouts_)
        for (Popout::Read& r : p.reads)
            if (r.at >= 0 && r.fence == fence) r.fence = VK_NULL_HANDLE;
}

void popouts_fence(VkFence fence) { pop_fence = fence; }

void popout_forget(uint64_t key) {
    const auto it = popouts_.find(key);
    if (it == popouts_.end()) return;
    popout_let_go(it->second, true);
    popouts_.erase(it);
}

VkFormat overlay_format() { return ready ? pipeline_format : VK_FORMAT_UNDEFINED; }
void offscreen(List* list, VkImage image, VkImageView view, uint32_t w, uint32_t h, bool fresh) {
    offscreen_next = Offscreen{list, image, view, w, h, fresh};
}
bool offscreen_drawn() { return offscreen_was_drawn; }

void pause_body(const List* list, uint32_t w, uint32_t h, const float picture[4], Vec4 back, uint64_t display) {
    if (!w || !h) return;
    pause_body_next = {list, w, h,
                       {picture[0] / (float)w, picture[1] / (float)h},
                       {(picture[0] + picture[2]) / (float)w, (picture[1] + picture[3]) / (float)h}, back, display};
}

void pause_body_submitted(const VkSubmitInfo2& submit, bool ok) {
    const VkCommandBuffer pending = pause_pending.load(std::memory_order_acquire);
    if (!pending) return;
    for (uint32_t i = 0; i < submit.commandBufferInfoCount; ++i) {
        if (submit.pCommandBufferInfos[i].commandBuffer != pending) continue;
        pause_submit_status.store(ok ? PauseSubmit::Succeeded : PauseSubmit::Failed, std::memory_order_release);
        return;
    }
}

PauseBinding pause_binding(VkFormat format, uint64_t value, uint64_t display) {
    std::lock_guard lk(pause_body_mu);
    update_pause_publication();
    if (!display || pause_current.display != display) return {};
    const bool linear_target = is_srgb(format) || format == VK_FORMAT_B10G11R11_UFLOAT_PACK32
        || format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_R32G32B32A32_SFLOAT;
    Conversion decode = Conversion::None;
    if (pause_current.white > 0) {
        const bool native_pq = format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && present_native_pq.load(std::memory_order_relaxed);
        if (!native_pq) decode = linear_target ? Conversion::PqToLinear : Conversion::PqToSrgb;
    } else if (linear_target != is_srgb(pause_current.format)) {
        // An sRGB image view supplies linear samples. A UNORM scene expects display-encoded RGB.
        decode = linear_target ? Conversion::SrgbToLinear : Conversion::LinearToSrgb;
    }
    const VkPipeline pipe = pipeline_for(format, false, true, decode);
    if (!pipe) return {};
    pause_current.replay_read = std::max({pause_current.replay_read, value, vk_retirement_value()});
    return {pipe, pipe_layout, pause_current.tex.set, pause_current.uv0, pause_current.uv1, pause_current.white,
            pause_current.back};
}

bool begin(uint32_t w, uint32_t h) {
    if (!tried) ready = init();
    if (!ready || (!dev.offscreen && dev.swap_views.empty())) return false;
    if (target_format() != pipeline_format) {   // (a new swapchain of another format: create_swapchain waited for the device)
        pipeline_format = target_format();
        srgb_target = is_srgb(pipeline_format);
        logf("vk: paint: the window's images are now format %d%s", (int)pipeline_format, srgb_target ? " (sRGB)" : "");
    }
    script_fonts(i18n::lang_code());   // (the menu's language's letters: merged in once, before the frame)
    name_fonts();   // (and those of the languages' names last frame's Language rows showed: the frame after, ? until then)
    frame.reset((float)w, (float)h);
    return true;
}
List* frame_list() { return &frame; }
const Fonts& fonts() { return fonts_; }

Texture* user_texture(int w, int h, const unsigned char* rgba) {
    if (!rgba) return nullptr;
    Texture* t = make(w, h, Format::kRgba8, false);
    if (t) memcpy(t->pixels.data(), rgba, (size_t)w * h * 4);
    return t;
}
Texture* user_texture_kept(int w, int h, Format format) { return make(w, h, format, true); }

void user_texture_update(Texture* tex, int x, int y, int w, int h, const unsigned char* bytes) {
    if (!tex || !tex->kept || w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > tex->w || y + h > tex->h || !bytes) return;
    const int bpp = tex->bpp();
    for (int row = 0; row < h; row++)
        memcpy(tex->pixels.data() + ((size_t)(y + row) * tex->w + x) * bpp, bytes + (size_t)row * w * bpp, (size_t)w * bpp);
    mark(*tex, x, y, w, h);   // (not up yet: its creation copies it whole)
}

void user_texture_release(Texture* tex) {
    if (!tex || tex == &atlas_tex) return;
    const auto it = std::find(live.begin(), live.end(), tex);
    if (it == live.end()) return;
    live.erase(it);
    users--;
    if (tex->image) {
        Dead d{presents};
        d.image = tex->image, d.alloc = tex->alloc, d.view = tex->view, d.set = tex->set;
        dead.push_back(d);
    }
    delete tex;
}

void idle() {
    if (!ready) return;
    hide_pause_surface();
    presents++;
    reap(false);   // (staging buffers and old textures let go while nothing shows too)
}

static bool record_target(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h,
                          int mode, VkFormat format, bool hdr, bool live_frame) {
    const Offscreen off = offscreen_next;   // (asked for in this frame: drawn below, or not at all)
    offscreen_next = Offscreen{};
    offscreen_was_drawn = false;
    // A separate capture must leave the live frame's pending body and published texture alone.
    const PauseBody body = pause_body_next;
    if (live_frame) pause_body_next = {};
    // A window capture has no present fence. Counting it could recycle a live frame's buffers too soon.
    if (live_frame || dev.offscreen) presents++;
    reap(false);
    if (!ready || !image || !view) {
        if (live_frame) hide_pause_surface();
        return false;
    }
    if (!live_frame) capture_until = vk_retirement_value();
    start_lists(live_frame);
    bool textures_ok = true;   // (a texture that could not be made has no descriptor: draws that sample it must not be recorded)
    for (Texture* t : live) textures_ok &= upload(cmd, *t);
    if (!textures_ok) {   // (this frame's overlays left out; the texture is tried again next frame)
        static bool told = false;
        if (!told) told = true, logf("vk: paint: a texture could not be made (out of memory?): the overlays wait for it");
        if (live_frame) hide_pause_surface();
        return false;
    }
    Colours colours;
    colours.srgb = is_srgb(format);
    colours.mode = mode, colours.hdr = hdr, colours.white = (float)std::clamp(settings_now().hdr_paper_white, 80, 400);
    if (off.list && off.image && off.view && off.w && off.h && off.list->IdxBuffer.Size) {   // (its glyphs and images are up)
        Colours plain;   // (the labels: linear for an sRGB target alone; the scene's own passes after the world layer
                         // apply the Colour vision mode and HDR10 to them)
        offscreen_was_drawn = draw_offscreen(cmd, off, pipeline_format, plain);
    }
    if (live_frame) {
        if (body.list && body.list->IdxBuffer.Size && body.w && body.h) paint_pause_surface(cmd, body);
        else hide_pause_surface();
        // The pop-out windows use the same Colour vision mode as the window's overlays.
        for (auto& [key, p] : popouts_) {
            if (!p.list) continue;
            Colours pc;
            pc.mode = mode;
            if (!p.list->IdxBuffer.Size || draw_popout(cmd, p, pc)) p.list = nullptr;   // (else asked again next frame)
        }
    }
    layout(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
           VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
           VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    ca.imageView = view;
    ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {w, h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &ca;
    vkCmdBeginRendering(cmd, &ri);
    const bool drew = draw(cmd, frame, w, h, format, colours);
    vkCmdEndRendering(cmd);
    layout(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
           VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    return drew;
}

void record_to(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h, int mode) {
    (void)record_target(cmd, image, view, w, h, mode, pipeline_format, dev.hdr && !srgb_target, true);
}

bool record_capture(VkCommandBuffer cmd, VkImage image, VkImageView view, uint32_t w, uint32_t h, int mode) {
    return record_target(cmd, image, view, w, h, mode, VK_FORMAT_R8G8B8A8_UNORM, false, false);
}

void record(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h, int mode) {
    const bool has = index < dev.swap_views.size() && dev.swap_views[index];
    record_to(cmd, has ? dev.swap_images[index] : VK_NULL_HANDLE, has ? dev.swap_views[index] : VK_NULL_HANDLE, w, h, mode);
}

} // namespace mkwvk::ui
