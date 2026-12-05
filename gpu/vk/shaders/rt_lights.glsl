// The lantern lights for the ray tracing passes: the light grid's buffer (rt_light_grid.h has the layout and the C++ of this arithmetic, vk_rt_lights.cpp uploads it,
// docs/dev/reference/ray-tracing.md, Lantern lights). A light is a sphere in the game's lamp units (rt_lights_policy.h GpuLight): the game's lit programs weigh a sphere lamp the same way;
// or, with an area, a glowing surface (a pane) that lights both its sides.
// Included by a compute shader (glslang: GL_GOOGLE_include_directive) that defines RT_LIGHTS_SET and RT_GRID_BINDING before the include.
//
// Which lights reach a surface depends on where the surface is: a pixel finds the cell of its world position and walks that cell's lights. The buffer's words: 0 the table's size
// (buckets, a power of 2; 0: no grid), 1 the light count, 2 the index count, 3 the cell size (a float's bits), 4 the table's first word, 5 the index list's first word, 6 the most
// probes a look-up takes; the lights from word 8, 12 words each; a bucket is 4 words: cx & 0xffff | (cy & 0xffff) << 16, cz & 0xffff | 0x10000, the first index, the count.
layout(std430, set = RT_LIGHTS_SET, binding = RT_GRID_BINDING) readonly buffer RtGrid { uint rt_grid[]; };

struct RtLight {
    vec3 position;
    float inv_range;   // (one over the range: the window is clamp(1 - (d * inv_range)^4)^2)
    vec3 colour;
    float inv_radius;  // (a sphere: one over its radius; an area light: one over the distance its shadow rays stop short of it)
    vec3 normal;       // (an area light's: the surface's unit normal)
    float area;        // (0: a sphere; else the surface's area in square metres)
};

/// The lights' record i (the grid's numbers)
RtLight rt_grid_light(uint i) {
    const uint w = 8u + i * 12u;
    RtLight l;
    l.position = vec3(uintBitsToFloat(rt_grid[w]), uintBitsToFloat(rt_grid[w + 1u]), uintBitsToFloat(rt_grid[w + 2u]));
    l.inv_range = uintBitsToFloat(rt_grid[w + 3u]);
    l.colour = vec3(uintBitsToFloat(rt_grid[w + 4u]), uintBitsToFloat(rt_grid[w + 5u]), uintBitsToFloat(rt_grid[w + 6u]));
    l.inv_radius = uintBitsToFloat(rt_grid[w + 7u]);
    l.normal = vec3(uintBitsToFloat(rt_grid[w + 8u]), uintBitsToFloat(rt_grid[w + 9u]), uintBitsToFloat(rt_grid[w + 10u]));
    l.area = uintBitsToFloat(rt_grid[w + 11u]);
    return l;
}

// The attenuation the light's colour is multiplied with, at distance d from it; cos_e: the cosine between an area light's normal and the way from the light to the point (rt_lights_policy.h attenuation)
float rt_light_attenuation(RtLight l, float d, float cos_e) {
    const float x = d * l.inv_range;
    float win = clamp(1.0 - x * x * x * x, 0.0, 1.0);
    win *= win;
    if (l.area > 0.0) return win * abs(cos_e) * l.area / (3.14159265 * d * d + l.area);
    const float m = max(d * l.inv_radius, 1.0);
    return win / (m * m);
}

// The light's incident light at `position`: colour * attenuation, and the unit vector to the light (zero at its own place) and the distance
vec3 rt_light_incident(RtLight l, vec3 position, out vec3 to_light, out float d) {
    const vec3 v = l.position - position;
    d = length(v);
    to_light = d > 0.0 ? v / d : vec3(0.0);
    return l.colour * rt_light_attenuation(l, d, -dot(l.normal, to_light));
}

// The light's diffuse light at `position` of normal `normal` (unit length): colour * attenuation * max(N . L, 0) / pi. Multiply with the surface's albedo for the diffuse term;
// a light that is shadowed at the point is multiplied with its visibility by the caller
vec3 rt_light_radiance(RtLight l, vec3 position, vec3 normal) {
    vec3 to_light;
    float d;
    const vec3 c = rt_light_incident(l, position, to_light, d);
    return c * (max(dot(normal, to_light), 0.0) * 0.31830988618);
}

/// rt_light_grid.h hash_cell: the same wrapping 32-bit arithmetic
uint rt_grid_hash(ivec3 c) {
    uint h = uint(c.x) * 73856093u ^ uint(c.y) * 19349663u ^ uint(c.z) * 83492791u;
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    return h;
}

/// The lights of the cell holding the world position p: x the first word of its indices in rt_grid, y how many (0: none). rt_light_grid.h find()
uvec2 rt_grid_cell(vec3 p) {
    const uint size = rt_grid[0];
    if (size == 0u) return uvec2(0u);
    const float inv_cell = 1.0 / uintBitsToFloat(rt_grid[3]);
    const ivec3 c = ivec3(floor(p * inv_cell));
    const uint lo = (uint(c.x) & 0xffffu) | (uint(c.y) & 0xffffu) << 16;
    const uint hi = (uint(c.z) & 0xffffu) | 0x10000u;
    uint at = rt_grid_hash(c) & (size - 1u);
    for (uint probe = 0u; probe < rt_grid[6]; probe++) {
        const uint b = rt_grid[4] + at * 4u;
        if (rt_grid[b + 1u] == 0u) return uvec2(0u);
        if (rt_grid[b] == lo && rt_grid[b + 1u] == hi) return uvec2(rt_grid[5] + rt_grid[b + 2u], rt_grid[b + 3u]);
        at = (at + 1u) & (size - 1u);
    }
    return uvec2(0u);
}
