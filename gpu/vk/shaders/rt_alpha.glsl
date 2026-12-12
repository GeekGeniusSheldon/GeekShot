// The alpha test of a ray against the scene's top level, for a device with no opacity micromaps (vk_rt_hit.cpp, rt_hit_math.h).
// Included by every shader that traces the top level (rt_ao_trace.comp, rt_gi_trace.comp, rt_scene_debug.comp, rt_refl_lookup.frag),
// which, when built with -DALPHA, declare before it
//     rt_alpha_table: a buffer `AlphaTable { uvec4 rec[]; }`, a record an instance of the top level, by the instance's number
//                     (rayQueryGetIntersectionInstanceIdEXT): x the first word of its bits, y their level (0: none), z its triangles
//     rt_alpha_bits:  a buffer `AlphaBits { uint w[]; }`, the bits: a triangle's 4^level micro-triangles, one bit each (set: opaque)
// An instance with bits is not opaque to a ray (vk_rt_scene.cpp gives it FORCE_NO_OPAQUE; the rays here have no Opaque flag), so
// the ray query offers each triangle it meets as a candidate, and RT_PROCEED confirms it where its bits say so and passes it over
// where they do not. Every candidate is either confirmed or passed over, so the loop ends: rayQueryProceedEXT never returns the
// same candidate twice; and past kAlphaCap candidates the rest are all confirmed, so no ray looks at more than that many.
// A shader not built with ALPHA does not include this: it defines RT_FLAGS (the flags as they are) and RT_PROCEED (a loop that takes no
// candidate) itself, so that it is what it was.

#ifdef ALPHA
const uint kAlphaCap = 64u;

/// The micro-triangle of the bird curve a point (barycentrics u, v of the triangle's corners 1 and 2) is in: a line for line copy
/// of rt_hit::micro_of (gpu/vk/rt_hit_math.h), which gpu/vk/tests/rt/rt_hit.cpp proves against the bake's centre_of by exhaustion
uint rt_alpha_micro(vec2 bary, uint level) {
    const uint n = 1u << level;
    const vec2 p = vec2(bary.x > 0.0 ? min(bary.x, 1.0) : 0.0, bary.y > 0.0 ? min(bary.y, 1.0) : 0.0) * float(n);
    uint cx = min(uint(p.x), n - 1u);
    const uint cy = min(uint(p.y), n - 1u);
    cx = min(cx, n - 1u - cy);
    const bool up = (p.x - float(cx)) + (p.y - float(cy)) <= 1.0 || cx + cy == n - 1u;
    const uint iw = n - 1u - cx - cy - (up ? 0u : 1u);
    uint fxh = 0u, fyh = 0u, index = 0u;
    for (int k = int(level) - 1; k >= 0; k--) {
        const uint sel = fxh | (fyh << 1) | (((cx >> k) & 1u) << 2) | (((cy >> k) & 1u) << 3) | (((iw >> k) & 1u) << 4);
        const uint d = ((sel < 16u ? 0x800f0205u : 0x5020f008u) >> (2u * (sel & 15u))) & 3u;
        fxh ^= d & 1u;
        fyh ^= (d & ~(d >> 1)) & 1u;
        index |= d << (2 * k);
    }
    return index;
}

/// Whether a candidate triangle is solid: the instance's number, the triangle's, the point's barycentrics, the candidates seen before
bool rt_alpha_solid(uint instance, uint prim, vec2 bary, uint seen) {
    if (seen >= kAlphaCap || instance >= uint(rt_alpha_table.rec.length())) return true;
    const uvec4 r = rt_alpha_table.rec[instance];
    if (r.y < 3u || r.y > 5u || prim >= r.z) return true;
    const uint micro = rt_alpha_micro(bary, r.y);
    const uint at = r.x + prim * (1u << (2u * r.y - 5u)) + (micro >> 5);
    if (at >= uint(rt_alpha_bits.w.length())) return true;
    return ((rt_alpha_bits.w[at] >> (micro & 31u)) & 1u) != 0u;
}

#define RT_FLAGS(flags) ((flags) & ~gl_RayFlagsOpaqueEXT)
#define RT_PROCEED(q) \
    for (uint rt_seen = 0u; rayQueryProceedEXT(q);) { \
        if (rt_alpha_solid(uint(rayQueryGetIntersectionInstanceIdEXT(q, false)), uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false)), \
                           rayQueryGetIntersectionBarycentricsEXT(q, false), rt_seen++)) \
            rayQueryConfirmIntersectionEXT(q); \
    }
#endif
