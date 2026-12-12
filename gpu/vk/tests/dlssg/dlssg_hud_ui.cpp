// The HUD alone for DLSS Frame Generation's UI recomposition (shaders/fg_hud_ui.comp, #1075, RX_VK_DLSS_FG_UIR=1): NGX lays
// the UI back over each frame it makes as ui + (1 - ui.a) * hudless, so hud_ui (compiled as C++ over a GLSL shim) gives
// nothing where there is no HUD, the presented pixel opaque where the HUD's see-through T is not known, and alpha 1 - T
// with ui + T * hudless the presented frame where it is; the packed SDR layer reads T back to within its step. Its main and
// its unpack_layer (fg_hud_composite.comp's) are checked in their scope; its recipe is in wiring.toml.
#include "std_all.h"
#include <initializer_list>
#include "check.h"
struct vec3 {
    float r, g, b;
    vec3() : r(0), g(0), b(0) {}
    explicit vec3(float v) : r(v), g(v), b(v) {}
    vec3(float x, float y, float z) : r(x), g(y), b(z) {}
};
struct vec4 {
    vec3 rgb;
    float a;
    vec4() : rgb(), a(0) {}
    explicit vec4(float v) : rgb(v), a(v) {}
    vec4(float x, float y, float z, float w) : rgb(x, y, z), a(w) {}
    vec4(vec3 v, float w) : rgb(v), a(w) {}
};
static vec3 operator+(vec3 a, vec3 b) { return {a.r + b.r, a.g + b.g, a.b + b.b}; }
static vec3 operator-(vec3 a, vec3 b) { return {a.r - b.r, a.g - b.g, a.b - b.b}; }
static vec3 operator*(float s, vec3 a) { return {s * a.r, s * a.g, s * a.b}; }
static vec3 operator*(vec3 a, vec3 b) { return {a.r * b.r, a.g * b.g, a.b * b.b}; }
static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static vec3 clamp(vec3 v, float lo, float hi) { return {clamp(v.r, lo, hi), clamp(v.g, lo, hi), clamp(v.b, lo, hi)}; }
static vec3 sqrt(vec3 v) { return {std::sqrt(v.r), std::sqrt(v.g), std::sqrt(v.b)}; }
#include "cut/hud_ui_unpack_layer.inc"
#include "cut/hud_ui_hud_ui.inc"
#include "cut/hud_ui_pack_layer.inc"
static void need(bool ok, const char* what, double a, double b) { CHECK_MESSAGE(ok, what, " (", a, " against ", b, ")"); }
static float far(vec3 a, vec3 b) { return std::fmax(std::fabs(a.r - b.r), std::fmax(std::fabs(a.g - b.g), std::fabs(a.b - b.b))); }

TEST_CASE("hud_ui: nothing without a HUD, the frame where T is not known, 1 - T and the frame back where it is") {
    const vec3 shown{0.62f, 0.48f, 0.31f}, hudless{0.20f, 0.35f, 0.50f};
    // (no HUD: nothing, whatever the layer says)
    for (const float t : {-1.0f, 0.0f, 0.5f, 1.0f}) {
        const vec4 u = hud_ui(shown, shown, false, t);
        need(u.a == 0 && u.rgb.r == 0 && u.rgb.g == 0 && u.rgb.b == 0, "no HUD: the UI is not empty", u.a, 0);
    }
    // (the HUD, T not known yet: the frame as presented, opaque)
    {
        const vec4 u = hud_ui(shown, hudless, true, -1.0f);
        need(u.a == 1 && far(u.rgb, shown) == 0, "T unknown: the UI is not the presented pixel, opaque", u.a, 1);
    }
    // (T known: alpha 1 - T, and NGX's recomposition of this frame's HUD-less colour gives the frame back)
    for (const float t : {0.0f, 0.25f, 0.6f, 0.9f, 1.0f}) {
        const vec3 b{0.30f * (1 - t), 0.10f * (1 - t), 0.05f * (1 - t)};   // (the HUD's own colour, B: dimmer as it fades)
        const vec3 presented = b + t * hudless;
        const vec4 u = hud_ui(presented, hudless, true, t);
        need(std::fabs(u.a - (1 - t)) < 1e-6f, "T known: the UI's alpha is not 1 - T", u.a, 1 - t);
        need(far(u.rgb + (1 - u.a) * hudless, presented) < 1e-6f, "ui + (1 - a) * hudless is not the presented frame",
             far(u.rgb + (1 - u.a) * hudless, presented), 0);
        need(far(u.rgb, b) < 1e-6f, "the UI's colour is not the HUD's own (B, premultiplied)", far(u.rgb, b), 0);
    }
    // (out of range: T past 1 is 1 (alpha 0), a colour below 0 is 0)
    {
        const vec4 u = hud_ui(vec3(0.1f), vec3(0.5f), true, 1.5f);
        need(u.a == 0 && u.rgb.r == 0, "T past 1, or a colour below 0, is not clamped", u.a, 0);
    }
    // (the packed SDR layer, read back: T to within a step of its 254, and an unknown one unknown)
    for (int i = 0; i <= 20; i++) {
        const float t = i / 20.0f;
        const vec4 p = pack_layer(vec4(vec3(0.3f), t));
        const vec4 q(std::round(p.rgb.r * 255) / 255, std::round(p.rgb.g * 255) / 255, std::round(p.rgb.b * 255) / 255,
                     std::round(p.a * 255) / 255);   // (as the RGBA8 image keeps it)
        const vec4 l = unpack_layer(q);
        need(std::fabs(l.a - t) <= 0.5f / 254 + 1e-6f, "the packed layer's T read back", l.a, t);
    }
    need(unpack_layer(pack_layer(vec4(vec3(0.3f), -1.0f))).a < 0, "an unknown T packed is read back as known", 0, 0);
    need(unpack_layer(vec4(0, 0, 0, 1)).a == 1, "no HUD in the packed layer is not T = 1", 0, 1);
}
