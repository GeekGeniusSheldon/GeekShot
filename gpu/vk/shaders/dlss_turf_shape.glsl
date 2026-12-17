// (longshot, #1449) The simulated turf's motion: where a blade's corners are (dlss_turf.vert). Longshot's own text of what
// the game's two kinds of turf draw do with a pool record: the root, the length and the direction the blade leans in,
// with the camera's place and four words of the turf block. A blade bends over under its own weight: its spine is three
// steps of a third of its length, each along the direction with a part of the weight taken off its height, and the
// corners are set off the spine by a width that grows with the distance from the block's origin (a far blade stays about
// a pixel wide).
// Written in the part of GLSL that is C++ too, so the checks run this file as it is (gpu/vk/tests/dlss/turf.cpp): no
// swizzles, no out parameters, no array constructors.

// What a frame gives every blade
struct TurfFrame {
    vec3 eye;       // (the camera's place)
    vec3 origin;    // (the turf block's origin)
    vec3 shape;     // (x: the width a unit of distance from the origin; y, z: the fade's two terms)
    bool unfaded;   // (the block's flag: no fade)
};
struct TurfCorner {
    vec3 at;    // (in the world)
    vec2 uv;    // (the outline's coordinates, for the game's cut: dlss_turf.frag)
};

// The direction with the weight `g` taken off its height
vec3 turf_lean(vec3 a, float g) { return normalize(a - vec3(0.0, g, 0.0)); }
// A direction's part on the ground, of length 1 (x, z)
vec2 turf_level(vec3 n) { return vec2(n.x, n.z) * inversesqrt(n.x * n.x + n.z * n.z); }
// At right angles to `n` in the upright plane through `h`
vec3 turf_over(vec3 n, vec2 h) { return vec3(-n.y * h.x, n.x * h.x + n.z * h.y, -n.y * h.y); }
// At right angles to `h` on the ground
vec3 turf_side(vec2 h) { return vec3(-h.y, 0.0, h.x); }
// How far the blade's fade has gone at this root: 0 near the origin, 1 far from it
float turf_fade(vec3 root, TurfFrame f) {
    const vec3 d = f.origin - root;
    return f.unfaded ? 0.0 : clamp(1.0 + f.shape.z - f.shape.y / dot(d, d), 0.0, 1.0);
}
float turf_width(vec3 root, TurfFrame f) {
    const vec3 d = f.origin - root;
    return max(sqrt(dot(d, d)) * 0.5 * f.shape.x, 0.02);
}

// A blade of three corners (c: 0 the low one, 1 the middle one, 2 the tip): one triangle around the bent spine, which
// the game's fragment stage cuts to the blade's outline. Its first step shrinks to nothing as the fade goes
TurfCorner turf_blade(uint c, vec3 root, float len, vec3 a, TurfFrame f) {
    const vec3 n1 = turf_lean(a, 0.116241902), n2 = turf_lean(a, 0.244), n3 = turf_lean(a, 0.36024189);
    const vec3 n4 = turf_lean(a, 0.488), n5 = turf_lean(a, 0.604241908), n6 = turf_lean(a, 0.732);
    const float s = len / 3.0;
    const float h = (1.0 - turf_fade(root, f)) * s;
    const float w = turf_width(root, f);
    const vec3 v = normalize(f.eye - root);
    const vec2 h1 = turf_level(n1), h3 = turf_level(n3), h5 = turf_level(n5);
    const vec3 p1 = n1 * h, p2 = p1 + n3 * s, p3 = p2 + n5 * s;
    // (the two low corners go to the side the camera sees, by how far the blade is turned from it)
    const vec3 u3 = turf_over(n4, h3);
    const float turn = v.z * h3.x - v.x * h3.y;
    const float e = w * (1.0 - abs(turn)) * (turn >= 0.0 ? 1.0 : -1.0) * (dot(v, u3) >= 0.0 ? 1.0 : -1.0);
    TurfCorner o;
    if (c == 0u) {
        const float facing = dot(v, n3);
        o.at = root + p1 + turf_over(n2, h1) * (w * clamp(facing * facing, 0.0, 1.0)) + turf_side(h1) * e;
        o.uv = vec2(1.0, 0.8);
    } else if (c == 1u) {
        o.at = root + p2 + u3 * w - turf_side(h3) * e;
        o.uv = vec2(0.0, 0.5);
    } else {
        o.at = root + p3 + turf_over(n6, h5) * 0.001;
        o.uv = vec2(0.5, 0.0);
    }
    return o;
}

// A ribbon of six corners (c: 0 the root, 1 and 2 a third up, 3 and 4 two thirds up, 5 the tip), four triangles. The
// whole blade shortens by a third as the fade goes, and its two pairs turn from across the spine to along the direction
TurfCorner turf_ribbon(uint c, vec3 root, float len, vec3 a, TurfFrame f) {
    const vec3 n1 = turf_lean(a, 0.116241902), n2 = turf_lean(a, 0.244), n3 = turf_lean(a, 0.36024189);
    const vec3 n4 = turf_lean(a, 0.488), n5 = turf_lean(a, 0.604241908);
    const float gone = turf_fade(root, f);
    const float s = len * (1.0 - 0.334 * gone) / 3.0;
    const float w = turf_width(root, f);
    const vec3 v = normalize(f.eye - root);
    const vec2 h1 = turf_level(n1), h3 = turf_level(n3);
    const vec3 p1 = n1 * s, p2 = p1 + n3 * s, p3 = p2 + n5 * s;
    const float turn = v.z * h3.x - v.x * h3.y;
    const float e = (turn >= 0.0 ? -1.0 : 1.0) * 0.2 * w * turn * turn;
    TurfCorner o;
    if (c == 0u) {
        o.at = root;
        o.uv = vec2(0.5, 1.0);
    } else if (c == 1u || c == 2u) {
        const vec3 u1 = turf_over(n2, h1);
        const vec3 off = turf_side(h3) * w + normalize(mix(u1, a, gone)) * e;
        o.at = root + p1 + (c == 1u ? off : -off);
        o.uv = vec2(c == 1u ? 0.0 : 1.0, 0.667);
    } else if (c == 3u || c == 4u) {
        const vec3 u3 = turf_over(n4, h3);
        const vec3 off = turf_side(h3) * (0.7 * w) + normalize(mix(u3, a, gone)) * e;
        o.at = root + p2 + (c == 3u ? off : -off);
        o.uv = vec2(c == 3u ? 0.142 : 0.858, 0.334);
    } else {
        o.at = root + p3;
        o.uv = vec2(0.5, 0.0);
    }
    return o;
}

// The ribbon's four triangles, by the corner of each of its twelve vertices
uint turf_ribbon_corner(uint vertex) {
    return vertex == 0u ? 0u : vertex == 1u ? 1u : vertex == 2u ? 2u
         : vertex == 3u ? 1u : vertex == 4u ? 3u : vertex == 5u ? 4u
         : vertex == 6u ? 1u : vertex == 7u ? 4u : vertex == 8u ? 2u
         : vertex == 9u ? 3u : vertex == 10u ? 5u : 4u;
}
