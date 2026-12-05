// What the mask part's passes share (vk_rt_mask.cpp): the frame's parameters and the screen's geometry.
// Included by rt_ao_trace.comp, rt_ao_temporal.comp and rt_ao_apply.comp (glslang: GL_GOOGLE_include_directive).
// The game's clip space: depth from -1 to 1 (NVN's default), y up, the picture's rows top down (shaders/dlss_prep.comp).
layout(binding = 0, std140, row_major) uniform RtMaskParams {
    mat4 inv_view_proj;    // (clip to world, this frame as drawn: its jitter in it)
    mat4 view_proj;        // (world to clip)
    mat4 prev_view_proj;   // (world to the frame before's clip, as that frame was drawn)
    vec4 eye;              // (xyz: the camera; w: the AO's depth march after a ray query's miss, its length in m)
    vec4 sun;              // (xyz: towards the sun, unit; w: 1 when known)
    vec4 depth_ab;         // (x, y: the projection's [2][2] and [2][3]: view depth = y / (ndc z + x); z, w: 1 / size)
    ivec4 size_frame;      // (x, y: the scene's size; z: the frame's number; w: flags, kFlag*)
    vec4 ao;               // (x: radius, m; y: strength; z: power; w: rays)
    vec4 ao2;              // (x: distance falloff's exponent; y: bias, m per m of view depth; z: steps (depth march); w: thickness, m)
    vec4 shadow;           // (x: the sun's angular radius, radians; y: distance, m; z: rays; w: bias scale)
    vec4 shadow2;          // (x, y, z: unused; w: normal offset scale)
    vec4 temporal;         // (x: frames kept at most; y: depth tolerance, relative; z, w: unused)
    ivec4 mode;            // (x: the debug picture, kDebug*; y: unused; z: the rays' instance masks, ao | shadow << 8;
                           // w: how much of the traced shadow is let into a replaced channel, / 256)
    ivec4 chan;            // (what is written into the mask's r, g, b, a: kChan*)
    vec4 extra;            // (x: a traced ray's start lifted off the surface, m; y: what a marched hit weighs after a ray query's miss;
                           // z: the view depth past which there is no AO, m; w: a back face nearer the ray's start than
                           // this is not a hit, m)
    vec4 extra2;           // (x: the cards' and the foliage's query starts this far along the sun's ray, m; y: and this per m of view depth;
                           // z: the sun gate's sums take texels nearer than this, m; w: unused)
    vec4 extra3;           // (z: the AO's deep occlusion deepened, o + z o^2; w: scene texels each way to one of the pass's, 0 or 1
                           // the scene's size: depth_texel; x, y: unused)
} u;

// (a channel of the mask: left as the game made it, the AO or the sun's visibility in its place, or the darker of the two)
const int kChanKeep = 0, kChanAO = 1, kChanShadow = 3, kChanMinShadow = 4, kChanOneGated = 7;

const int kFlagAO = 1, kFlagShadow = 2, kFlagHistory = 4, kFlagTlas = 8;
const int kDebugNone = 0, kDebugWorld = 1, kDebugNormal = 2, kDebugAO = 3, kDebugShadow = 4, kDebugDepth = 5, kDebugR = 6,
          kDebugG = 7, kDebugB = 8, kDebugA = 9, kDebugCount = 10, kDebugAORaw = 11, kDebugShadowRaw = 12,
          kDebugSunCmp = 13, kDebugSunCmp2 = 14;

/// The AO's rays are traced for one texel of each 2 x 2 block a frame, another one each frame (all four in four frames): which
/// one this frame
ivec2 quarter_texel() {
    const int phase = u.size_frame.z & 3;
    return ivec2(phase == 1 || phase == 2 ? 1 : 0, phase == 1 || phase == 3 ? 1 : 0);
}

/// The depth buffer's texel under one of the pass's: the pass may run at a fraction of the scene's size (extra3.w scene texels
/// each way to one of its: 2 for the AO's Medium and Low steps, vk_rt_mask.cpp ao_quality; 0 or 1 the scene's size)
ivec2 depth_texel(ivec2 p, ivec2 depth_size) {
    const int s = max(int(u.extra3.w), 1);
    return min(p * s + (s >> 1), depth_size - 1);
}

vec2 texel_uv(vec2 texel) { return (texel + 0.5) * u.depth_ab.zw; }
/// A view depth (metres) back to the depth buffer's value
float buffer_depth(float z) { return (u.depth_ab.y / z - u.depth_ab.x) * 0.5 + 0.5; }
/// A texel (its centre) and its depth, to the world
vec3 world_of(vec2 texel, float depth) {
    const vec2 uv = texel_uv(texel);
    const vec4 w = u.inv_view_proj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth * 2.0 - 1.0, 1.0);
    return w.xyz / w.w;
}
/// The depth buffer's value as the distance along the view's axis, metres
float view_depth(float depth) { return u.depth_ab.y / (depth * 2.0 - 1.0 + u.depth_ab.x); }
/// A world point on the screen: xy the texel (fractional, centres at .5), z its view depth (<= 0: behind the camera)
vec3 screen_of(mat4 vp, vec3 world) {
    const vec4 c = vp * vec4(world, 1.0);
    if (c.w <= 1e-6) return vec3(0.0, 0.0, -1.0);
    const vec2 ndc = c.xy / c.w;
    return vec3((ndc.x * 0.5 + 0.5) * float(u.size_frame.x), (0.5 - ndc.y * 0.5) * float(u.size_frame.y), c.w);
}

/// A unit vector as two numbers and back (octahedral)
vec2 oct_encode(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    const vec2 s = vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return n.z >= 0.0 ? n.xy : (1.0 - abs(n.yx)) * s;
}
vec3 oct_decode(vec2 e) {
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}
