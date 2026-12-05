// The lantern lights' arithmetic (gpu/vk/rt_lights_policy.h) on invented numbers: the window (1 - (d / range)^4)^2, a sphere's attenuation 1 / max(d / radius, 1)^2, the diffuse scale.
// tests/test_rt_emitters.py builds and runs this. No Vulkan, no game.
#include "../gpu/vk/rt_lights_policy.h"

#include <cmath>
#include <cstdio>

#define CHECK(name, condition) do { if (!(condition)) { std::fprintf(stderr, "FAIL %s at line %d\n", name, __LINE__); return 1; } } while (0)

namespace rl = mkwvk::rt_lights;

namespace {
bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); }
rl::GpuLight sphere(float x, float y, float z, float range, float radius) {
    rl::GpuLight g{};
    g.position[0] = x, g.position[1] = y, g.position[2] = z, g.colour[0] = 2.0f, g.colour[1] = 1.0f, g.colour[2] = 0.5f, g.inv_range = 1.0f / range, g.inv_radius = 1.0f / radius;
    return g;
}
}  // namespace

int main() {
    CHECK("the record is 48 bytes", sizeof(rl::GpuLight) == 48);
    CHECK("the window is 1 at the light and 0 at the range and beyond", rl::window(0.1f, 0.0f) == 1.0f && rl::window(0.1f, 10.0f) == 0.0f && rl::window(0.1f, 20.0f) == 0.0f);
    CHECK("the window's value", near(rl::window(0.1f, 5.0f), std::pow(1.0f - std::pow(0.5f, 4.0f), 2.0f)));
    CHECK("no step at the range: the window near it is tiny", rl::window(0.1f, 9.99f) < 1e-3f);
    const rl::GpuLight g = sphere(0, 4, 0, 30.0f, 0.15f);
    CHECK("inside the radius the attenuation is the window alone", near(rl::attenuation(g, 0.1f), rl::window(g.inv_range, 0.1f)));
    CHECK("beyond it, inverse square: 1 m and 2 m", near(rl::attenuation(g, 2.0f) / rl::attenuation(g, 1.0f), 0.25f * rl::window(g.inv_range, 2.0f) / rl::window(g.inv_range, 1.0f), 1e-4f));
    const float below[3] = {0, 0, 0}, above[3] = {0, 8, 0}, side[3] = {4, 4, 0};
    const float up[3] = {0, 1, 0}, down[3] = {0, -1, 0};
    float to_light[3];
    CHECK("the light is 4 m above: the way to it is up", rl::incident(g, below, to_light) > 0.0f && near(to_light[1], 1.0f) && near(to_light[0], 0.0f));
    CHECK("a surface facing it gets the attenuation over pi", near(rl::diffuse_scale(g, below, up), rl::attenuation(g, 4.0f) * 0.31830988618f));
    CHECK("a surface facing away gets none", rl::diffuse_scale(g, below, down) == 0.0f);
    CHECK("a surface at the side, facing up, gets cos 0 (the light is level with it)", near(rl::diffuse_scale(g, side, up), 0.0f));
    CHECK("a surface under the light facing down sees it from below", rl::diffuse_scale(g, above, down) > 0.0f);
    CHECK("at the light's own place there is no direction and no crash", near(rl::diffuse_scale(g, g.position, up), 0.0f));
    CHECK("beyond the range, none", rl::diffuse_scale(sphere(0, 4, 0, 3.0f, 0.15f), below, up) == 0.0f);
    // an area light (a glowing surface): L A |cos| / (pi d^2 + A), both sides, and the sphere's own arithmetic untouched
    rl::GpuLight pane = sphere(0, 4, 0, 30.0f, 0.2f);
    pane.normal[1] = -1.0f, pane.area = 2.0f;   // (a ceiling panel at 4 m, facing down)
    const float pi = 3.14159265f;
    CHECK("an area light's attenuation at the surface is the cosine alone", near(rl::attenuation(pane, 0.0f, 1.0f), 1.0f));
    CHECK("its far field is A cos / (pi d^2)", near(rl::attenuation(pane, 20.0f, 1.0f) / rl::window(pane.inv_range, 20.0f), 2.0f / (pi * 400.0f + 2.0f), 1e-4f));
    CHECK("it lights both its sides alike", near(rl::attenuation(pane, 3.0f, 0.5f), rl::attenuation(pane, 3.0f, -0.5f)));
    CHECK("it gives nothing edge on", rl::attenuation(pane, 3.0f, 0.0f) == 0.0f);
    CHECK("a point below it gets the area light's attenuation, with the cosine from its normal", near(rl::incident(pane, below, to_light), rl::attenuation(pane, 4.0f, 1.0f)));
    CHECK("a point above it too (the other side)", near(rl::incident(pane, above, to_light), rl::attenuation(pane, 4.0f, 1.0f)));
    CHECK("a sphere has no normal and keeps its own attenuation", near(rl::attenuation(g, 2.0f, 0.3f), rl::attenuation(g, 2.0f)));
    // the highlight's lobe: the mirror direction is the brightest, the lobe falls off the mirror and widens with the roughness; a bigger or nearer light widens it too
    CHECK("the lobe peaks on the mirror direction", rl::lobe(1.0f, 0.3f, 3.0f, 0.15f) > rl::lobe(0.9f, 0.3f, 3.0f, 0.15f) && rl::lobe(0.9f, 0.3f, 3.0f, 0.15f) > rl::lobe(0.5f, 0.3f, 3.0f, 0.15f));
    CHECK("a rougher surface has a lower and wider lobe", rl::lobe(1.0f, 0.8f, 3.0f, 0.15f) < rl::lobe(1.0f, 0.3f, 3.0f, 0.15f) && rl::lobe(0.7f, 0.8f, 3.0f, 0.15f) > rl::lobe(0.7f, 0.3f, 3.0f, 0.15f));
    CHECK("a mirror shows the light's disc, not a spike: finite and bounded", std::isfinite(rl::lobe(1.0f, 0.0f, 1.0f, 0.15f)) && rl::lobe(1.0f, 0.0f, 1.0f, 0.15f) < 1000.0f);
    CHECK("a nearer light is widened more", rl::lobe(1.0f, 0.1f, 0.5f, 0.15f) < rl::lobe(1.0f, 0.1f, 5.0f, 0.15f));
    CHECK("away from the mirror direction nothing: rl <= 0 is a lobe near zero", rl::lobe(-1.0f, 0.3f, 3.0f, 0.15f) < 1e-3f);
    CHECK("the lobe is a share of unit irradiance over the sphere of directions: it integrates to about 1 / (4 pi) times 4 pi for a rough one",
          [] {   // (the lobe over directions: D / 4 integrates over the sphere to the normalisation of GGX's D in half angle terms, here about 1 for a moderate roughness)
              double sum = 0.0;
              const int n = 4000;
              for (int i = 0; i < n; i++) {   // (rl = cos of the angle between the mirror direction and the light, in equal steps of the angle; solid angle 2 pi sin)
                  const double th = (i + 0.5) * 3.14159265358979 / n;
                  sum += static_cast<double>(rl::lobe(static_cast<float>(std::cos(th)), 0.5f, 3.0f, 0.0f)) * 2.0 * 3.14159265358979 * std::sin(th) * (3.14159265358979 / n);
              }
              return sum > 0.7 && sum < 1.3;
          }());
    std::puts("ok");
    return 0;
}
