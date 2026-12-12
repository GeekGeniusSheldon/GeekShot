// The lantern lights as the ray tracing passes read them (rt_emitters_policy.h makes them, rt_light_grid.h holds them, shaders/rt_lights.glsl reads them): the record, and the
// arithmetic that lights a point with one light, with no Vulkan in it, so that gpu/vk/tests/rt/rt_lights.cpp builds and runs it without the game.
//
// A light is a sphere in the game's lamp units: its colour is an irradiance at the sphere's radius, and the game's own lit programs weigh a sphere lamp the same way
// (window clamp(1 - (d / range)^4)^2, then 1 / max(d / radius, 1)^2). Or an AREA light, a glowing surface or a pane (area > 0): its colour is the surface's radiance, its record has the
// surface's normal and area, and it lights both sides (the winding of the game's meshes is not trusted): E / pi = L A |cos| / (pi d^2 + A), which is L at the surface itself and the far field
// L A |cos| / (pi d^2) from a distance. The game's own lamps are not lit here: the lit programs light them themselves (rt_lamp_match.h reads their table only to leave out a bulb that has one).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mkwvk::rt_lights {

/// One light as the shaders have it (shaders/rt_lights.glsl RtLight, 48 bytes, three groups of 16). A sphere has area 0 (and normal 0); an area light has its normal (unit) and area, and
/// inv_radius is one over the distance its shadow rays stop short of the surface (a pane is no sphere: its own glass is in the scene)
struct GpuLight {
    float position[3], inv_range;
    float colour[3], inv_radius;
    float normal[3], area;
};
static_assert(sizeof(GpuLight) == 48, "RtLight in rt_lights.glsl is 48 bytes");

/// The window clamp(1 - (d / range)^4)^2: 1 at the light, 0 from the range on
inline float window(float inv_range, float d) {
    const float x = d * inv_range, x2 = x * x;
    const float w = std::min(std::max(1.0f - x2 * x2, 0.0f), 1.0f);
    return w * w;
}
/// The attenuation of a light at distance d: its colour is multiplied with it. A sphere: the window over max(d / radius, 1)^2. An area light: the window times A |cos| / (pi d^2 + A), `cos_e`
/// the cosine between the surface's normal and the way from the light to the point (both sides light)
inline float attenuation(const GpuLight& g, float d, float cos_e = 1.0f) {
    if (g.area > 0.0f) return window(g.inv_range, d) * std::fabs(cos_e) * g.area / (3.14159265f * d * d + g.area);
    const float m = std::max(d * g.inv_radius, 1.0f);
    return window(g.inv_range, d) / (m * m);
}
/// The light's incident light at `p`: the attenuation (multiply with the colour), and the unit vector from the point to the light in `to_light` (zero at the light's own place)
inline float incident(const GpuLight& g, const float p[3], float to_light[3]) {
    const float v[3] = {g.position[0] - p[0], g.position[1] - p[1], g.position[2] - p[2]};
    const float d = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3; i++) to_light[i] = d > 0.0f ? v[i] / d : 0.0f;
    const float cos_e = -(g.normal[0] * to_light[0] + g.normal[1] * to_light[1] + g.normal[2] * to_light[2]);
    return attenuation(g, d, cos_e);
}
/// The mirror lobe of a light seen from a surface, for the highlight (shaders/rt_refl_lookup.frag rt_refl_highlight does the same arithmetic): with `rl` the cosine between the reflection
/// vector and the way to the light, `rough` the material's roughness (alpha = rough^2, at least kAlphaMin), `d` the distance and `size` the light's radius (a sphere's; an area light's of the
/// disc of its area): GGX's D at the half angle (cos^2 = (1 + rl) / 2), with alpha widened by the light's size over twice its distance (Karis) and the energy kept (alpha / alpha')^2, over 4: the
/// share of the radiance a mirror-direction environment lookup would hold for a point light of unit irradiance
constexpr float kAlphaMin = 0.02f;
inline float lobe(float rl, float rough, float d, float size) {
    const float a = std::max(rough * rough, kAlphaMin);
    const float w = std::min(std::max(a + 0.5f * size / std::max(d, 1e-3f), a), 1.0f);
    const float c2 = std::min(std::max(0.5f * (1.0f + rl), 0.0f), 1.0f), w2 = w * w;
    const float k = c2 * (w2 - 1.0f) + 1.0f;
    const float D = w2 / (3.14159265f * k * k);
    return 0.25f * D * (a / w) * (a / w);
}
/// The diffuse scale at a point with the normal `n` (unit): attenuation * max(n . to_light, 0) / pi. The light's colour times this times the surface's albedo is the diffuse term
/// of the light (without its shadow)
inline float diffuse_scale(const GpuLight& g, const float p[3], const float n[3]) {
    float to_light[3];
    const float a = incident(g, p, to_light);
    const float n_dot_l = std::max(n[0] * to_light[0] + n[1] * to_light[1] + n[2] * to_light[2], 0.0f);
    return a * n_dot_l * 0.31830988618f;
}

}  // namespace mkwvk::rt_lights
