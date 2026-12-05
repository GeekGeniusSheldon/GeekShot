#version 460
#extension GL_EXT_ray_query : require
#extension GL_KHR_shader_subgroup_quad : require   // (neighbours share their rays: rt_refl_main)
#extension GL_KHR_shader_subgroup_ballot : require   // (and only live ones: which of the quad's lanes are here)
#ifdef FULL   // (the build for a device with both: rt::scene_cuts() and rt::scene_position_fetch(); vk_rt_refl.cpp picks)
#define OMM
#define FETCH
#endif
// (ALPHA, FETCH: -DALPHA -DFETCH for a device with position fetch and no micromaps: the cut-outs are cut by their baked bits in the
// ray's loop, rt_alpha.glsl, rt::scene_alpha(); ALPHA alone where it has no position fetch either)
#ifdef OMM
#extension GL_EXT_opacity_micromap : require   // (the scene's cutouts and foliage are cut by the game's alpha in the structure
                                               //  itself: only for a shader that declares this, with the flag on each ray)
#define RAYS (gl_RayFlagsOpaqueEXT | gl_RayFlagsForceOpacityMicromap2StateEXT)
#else
#define RAYS RT_FLAGS(gl_RayFlagsOpaqueEXT)
#endif
#ifdef FETCH
#extension GL_EXT_ray_tracing_position_fetch : require   // (a hit's three corners: its own normal, to light it by)
#endif
#extension GL_GOOGLE_include_directive : require   // (rt_lights.glsl, and rt_alpha.glsl for the ALPHA builds)
// Ray-traced reflections (vk_rt_refl.cpp, RX_VK_RT bit 8): the function that stands in for the game's specular
// environment lookup. It is not a program of its own: rt_refl_spirv.h links everything here but main() into the fragment
// modules of the game's lit programs, and calls rt_refl_main() right after their lookup
//     specular = textureLod(cube, (r.x, r.y, -r.z) / max|r|, roughness * L[388])
// with the lookup's result, its direction and that roughness in the three rt_refl_in_* globals; what rt_refl_out holds after
// is used in the result's place. The game goes on to decode it (rgb * pow(a, k) * s) and to weigh it by its environment
// BRDF, the material's F0, the light mask's occlusion and the area's scale, as it did the cube's: so the result here is the
// radiance along the reflection vector, over s, with a = 1.
//
// One ray along the lookup's own vector (the shading normal's, normal map and all), from the pixel's place in the world:
//   1. a ray query against the scene's top level (the solid world and the characters);
//   2. a march against the frame before's depth up to that hit, for what the structure lacks (grass, leaves, anything
//      drawn by a mesh shader) and the screen has;
//   3. the hit's colour: the frame before's lit picture where the hit was on screen then at the depth it has (a blurrier
//      level the wider the roughness's cone is at the hit); else the instance's mean albedo lit by the sun (one shadow ray)
//      and the ambient; nothing found: the game's own lookup, so the sky stays.
// A fixed direction a pixel: no noise, so no history to keep and nothing to lag. Past rf.tune.y of roughness no ray at all.
// (rf.count.x > 1: that many rays spread over the cone instead, their mean; noisy, for the upscaler's history to even out.)
// The set's number below (7) is a placeholder: rt_refl_spirv.h writes the program's free set over it.
layout(set = 7, binding = 0, std140, row_major) uniform ReflFrame {
    mat4 inv_view_proj;    // (this frame's, as drawn: gl_FragCoord to the world)
    mat4 prev_view_proj;   // (the world to the kept picture's clip space: the frame before's camera, as drawn)
    vec4 eye;              // (xyz: the camera; w: 1 for a draw into the scene's colour, 0 anything else: the lookup is the game's)
    vec4 size;             // (the scene's size, and 1 / it)
    vec4 sun;              // (xyz: towards the sun; w: 1 when the sun lights this scene)
    vec4 sun_light;        // (rgb: the sun's share of the scene's mean light on a hit lit flat, for one facing it; w: the kept picture,
                           //  0 not usable, 1 for its light level only, 2 its colours too: screen-space hits)
    vec4 ambient;          // (rgb: the ambient's share of it; w: 1 = a top level's hit on a material that lights itself takes its
                           //  colour from the kept picture where it is on it, as with screen-space hits; see rt_refl_trace)
    vec4 decode;           // (x: s, y: k of the game's decode rgb * pow(a, k) * s; z: the roughness limit of a program with a
                           //  material F0, where a rough reflection still weighs; w: the roughness from which such a pixel takes count.y rays)
    vec4 tune;             // (x: strength, y: the roughness past which the lookup is the game's, z: the ray's length, w: the cone's width)
    vec4 march;            // (x: steps at most, 0 no march; y: a surface's thickness as a share of its depth; z: texels a step;
                           //  w: texels of the kept picture a world unit covers at depth 1)
    ivec4 flags;           // (x: the debug picture, 0 none; y: the rays' instance mask; z: the frame's number; w: the dither, see rt_refl_main)
    ivec4 count;           // (x: rays a pixel: 1 is the vector itself, more are spread over the roughness's cone; y: rays of a rough
                           //  pixel of a program with a material F0; z: 1 = every ray marches, 0 = only one the top level misses;
                           //  w: neighbours share, 0 no, 1 pairs side by side, 2 the 2 x 2 quad: see rt_refl_main)
    vec4 near;             // (x: metres, y: metres a metre of the pixel's distance: a top level's hit nearer than x + y * distance
                           //  fades to the game's lookup; z: the scale of a hit's emission; w: a top level's hit lit flat is no brighter
                           //  than this times the kept picture around it, 0 no bound)
    vec4 sheen;            // (a gem's sphere map traced instead, rt_refl_sheen: x the gain, 0 none; y the map's tint; z the share)
    vec4 lamp;             // (the lantern lights' highlight, rt_refl_highlight: x the gain, 0 none (also when the grid is not bound this frame); y the most radiance it adds,
                           //  over the decode's s; z the share of a light's own highlight the shadow ray may take away when it is blocked, 1 all; w: the most shadow rays a pixel)
} rf;
layout(set = 7, binding = 1) uniform accelerationStructureEXT rt_refl_tlas;
layout(set = 7, binding = 2) uniform sampler2D rt_refl_color;   // (the frame before's lit picture, its levels blurrier)
layout(set = 7, binding = 3) uniform sampler2D rt_refl_depth;   // (the frame before's depth as a distance along the view, world units)
layout(set = 7, binding = 4, std430) readonly buffer ReflMaterials { vec4 m[]; } rt_refl_materials;
// (binding 8: the lantern lights' grid, vk_rt_lights.cpp: the same buffer the lights' pass reads. A null descriptor where there is none: rf.lamp.x is 0 then and nothing is read)
#define RT_LIGHTS_SET 7
#define RT_GRID_BINDING 8
#include "rt_lights.glsl"
#ifdef ALPHA
layout(set = 7, binding = 6, std430) readonly buffer AlphaTable { uvec4 rec[]; } rt_alpha_table;
layout(set = 7, binding = 7, std430) readonly buffer AlphaBits { uint w[]; } rt_alpha_bits;
#include "rt_alpha.glsl"
#else
#define RT_FLAGS(flags) (flags)   // (rt_alpha.glsl is for the ALPHA builds: the other builds are what they were)
#define RT_PROCEED(q) while (rayQueryProceedEXT(q)) {}
#endif
#ifdef VIEWS
// (RX_VK_RT_DEBUG's pictures: a second build of this file, linked only when one is asked for at the start. A store is a side
// effect, and with one in the shader the driver runs it for hidden pixels too: measured, the frame was half again as slow.
// The linker gives that build early fragment tests, so that what is stored is the visible pixel's)
layout(set = 7, binding = 5, rgba16f) uniform writeonly image2D rt_refl_debug;
#define SHOW(when, value) if (when) imageStore(rt_refl_debug, texel, value)
#else
#define SHOW(when, value)
#endif

vec4 rt_refl_in_sample;
vec3 rt_refl_in_dir;
float rt_refl_in_rough;
float rt_refl_in_metal;   // (1: the program's environment BRDF takes F0 from the material (armour, water); 0: the fixed 0.04)
vec4 rt_refl_out;
vec4 rt_refl_in_mean;   // (rt_refl_sheen's: the sphere map's mean)
vec4 rt_refl_in_normal;   // (and the view-space normal's x and y halved, as the map's coordinate was made from them; w 1, or 0 not found)
// (rt_refl_sheen runs the lookup for a gem: no lantern highlight on that one, its own scale is the map's. No initializer: a
// global's is code in main(), which rt_refl_spirv.h leaves out, and read so it was undefined in the game's modules: the driver's
// optimizer then made what it liked of the program around the call, and the cut-outs drew white (castle-gate). rt_refl_main sets it)
bool rt_refl_gem;

// (interleaved gradient noise: a dither that the upscaler's own accumulation evens out)
float rt_refl_noise(vec2 p, int frame) {
    p += float(frame & 63) * 5.588238;
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

/// The kept picture at a place of the world, when it was on screen there at this depth. a: how much it is to be trusted.
/// A place up to a quarter of the picture past its edge takes the edge's own texel, trusted less the further out: what is
/// cut by the screen's edge mostly goes on as it is (a cliff, a wall), and a reflection that ended at the edge, or faded
/// to the flat answer inside it, drew a straight seam down the water (seen at Lake Hylia's right edge)
vec4 rt_refl_screen(vec3 p, float level) {
    const vec4 c = rf.prev_view_proj * vec4(p, 1.0);
    if (c.w <= 0.0) return vec4(0.0);
    const vec2 uv = vec2(c.x, -c.y) / c.w * 0.5 + 0.5;
    const vec2 past = max(max(-uv, uv - 1.0), vec2(0.0));
    const float out_by = max(past.x, past.y);
    if (out_by >= 0.25) return vec4(0.0);
    const vec2 on = clamp(uv, vec2(0.0), vec2(1.0));
    if (out_by == 0.0) {
        const float seen = textureLod(rt_refl_depth, on, 0.0).r;
        // (the same surface: within the thickness, and a little more the blurrier the level is, whose texels reach further)
        const float slack = max(c.w * rf.march.y, 0.05) * (1.0 + 0.5 * level);
        if (abs(seen - c.w) > slack) return vec4(0.0);
    }
    return vec4(textureLod(rt_refl_color, on, level).rgb, 1.0 - out_by * 4.0);
}

/// The light a middle surface of the scene has: the kept picture's mean over a middle albedo (0.3). The game's light
/// values are not in the picture's units (the scene's colour is pre-exposed; the sun's colour in the light block read 12.7
/// where the lit lake is 0.05), so a hit that is not on the picture is lit by the picture's own level: right in any exposure
vec3 rt_refl_level() {
    vec3 m = textureLod(rt_refl_color, vec2(0.5), 16.0).rgb * 2.0;
    m += textureLod(rt_refl_color, vec2(0.25, 0.3), 16.0).rgb + textureLod(rt_refl_color, vec2(0.75, 0.3), 16.0).rgb;
    m += textureLod(rt_refl_color, vec2(0.25, 0.7), 16.0).rgb + textureLod(rt_refl_color, vec2(0.75, 0.7), 16.0).rgb;
    return m / (6.0 * 0.3);
}

/// The march against the kept depth from o along d up to t_end: the distance of the first place the ray goes behind what
/// the screen showed, or -1; at: where on the picture. A ray that leaves the picture by its left or right side goes on
/// along that side's last column, as if the world went on past the edge as it is there (a cliff cut by the screen's edge
/// is still a cliff a little further): without it the reflection ends in a straight seam a few per cent inside the picture
float rt_refl_march(vec3 o, vec3 d, float t_end, float dither, out vec2 at) {
    at = vec2(0.0);
    vec4 a = rf.prev_view_proj * vec4(o, 1.0);
    vec4 b = rf.prev_view_proj * vec4(o + d * t_end, 1.0);
    const float near = 0.05;
    if (a.w < near) return -1.0;
    if (b.w < near) {   // (the ray goes behind the kept camera: cut where it crosses its near plane)
        const float k = (a.w - near) / (a.w - b.w);
        b = mix(a, b, k), t_end *= k;
    }
    const vec2 sa = vec2(a.x, -a.y) / a.w * 0.5 + 0.5, sb = vec2(b.x, -b.y) / b.w * 0.5 + 0.5;
    const vec2 span = (sb - sa) * vec2(textureSize(rt_refl_depth, 0));
    const float texels = max(abs(span.x), abs(span.y));
    const int steps = int(clamp(texels / max(rf.march.z, 1.0), 4.0, rf.march.x));
    // (along the screen the ray's 1 / w is a straight line)
    const float ka = 1.0 / a.w, kb = 1.0 / b.w;
    float last = 0.0;
    for (int i = 0; i < steps; i++) {
        const float s = (float(i) + dither) / float(steps);
        vec2 uv = mix(sa, sb, s);
        if (uv.y < 0.0 || uv.y > 1.0 || uv.x < -0.5 || uv.x > 1.5) return -1.0;
        uv.x = clamp(uv.x, 0.0, 1.0);
        const float w = 1.0 / mix(ka, kb, s);
        const float seen = textureLod(rt_refl_depth, uv, 0.0).r;
        const float behind = w - seen;
        if (behind > w * 0.002 && behind < max(seen * rf.march.y, 0.05) * 2.0 + w * 0.002) {
            // (between the last step and this one: halved four times)
            float lo = last, hi = s;
            for (int j = 0; j < 4; j++) {
                const float m = 0.5 * (lo + hi);
                vec2 um = mix(sa, sb, m);
                um.x = clamp(um.x, 0.0, 1.0);
                if (1.0 / mix(ka, kb, m) > textureLod(rt_refl_depth, um, 0.0).r) hi = m; else lo = m;
            }
            at = mix(sa, sb, hi);
            at.x = clamp(at.x, 0.0, 1.0);
            return t_end * (hi * kb) / mix(ka, kb, hi);   // (the ray's distance at the screen's share hi)
        }
        last = s;
    }
    return -1.0;
}

/// One ray from o along r: rgb the radiance found, a its share against the game's own lookup (0: nothing found).
/// kind: 0 nothing, 1 the top level's hit lit flat, 2 the march's hit lit flat, 3 the kept picture; t: the hit's distance
vec4 rt_refl_trace(vec3 o, vec3 r, float rough, float dither, out int kind, out float t) {
    const float reach = rf.tune.z;
    t = reach, kind = 0;
    uint record = 0;
    vec3 face = -r;   // (the hit's own normal, facing the ray; without position fetch: taken to face the ray)
    vec2 on_picture = vec2(0.0);
    rayQueryEXT q;
    rayQueryInitializeEXT(q, rt_refl_tlas, RAYS, uint(rf.flags.y), o, 0.0, r, reach);
    RT_PROCEED(q);
    if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        t = rayQueryGetIntersectionTEXT(q, true);
        record = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true));
        kind = 1;
#ifdef FETCH
        vec3 corner[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(q, true, corner);
        const mat3 turn = mat3(rayQueryGetIntersectionObjectToWorldEXT(q, true));
        const vec3 cr = cross(turn * (corner[1] - corner[0]), turn * (corner[2] - corner[0]));
        if (dot(cr, cr) > 0.0) face = normalize(cr) * (dot(cr, r) > 0.0 ? -1.0 : 1.0);
#endif
    }
    const bool kept = rf.sun_light.w != 0.0;
    // (the march is for what the top level lacks. count.z 0: only for a ray the top level has no answer for, which is where
    // it matters and a third of the lookup's cost at Lake Hylia when every ray marched; 1: every ray, so that grass the
    // structure does not hold also stands in front of a wall it does)
    if (kept && rf.march.x > 0.0 && (kind == 0 || rf.count.z != 0)) {
        const float m = rt_refl_march(o, r, t, dither, on_picture);
        if (m >= 0.0) t = m, kind = 2;
    }
    if (kind == 0 || !kept) return vec4(0.0);   // (nothing found; or no kept picture to take a colour or a light level from)
    const vec3 at = o + r * t;
    // (the cone: its width at the hit, in texels of the kept picture as the kept camera saw it)
    const float width = 2.0 * t * rough * rough * rf.tune.w;
    const vec4 c = rf.prev_view_proj * vec4(at, 1.0);
    const float level = clamp(log2(max(width * rf.march.w / max(c.w, 0.05), 1.0)), 0.0, 8.0);
    // (a march's hit is on the picture where the march found it; a top level's where its place was drawn, at its depth.
    // Without screen-space hits a top level's hit still takes the picture's colour when its material lights itself: the
    // emissions' record by the same record, w 1 for a glow (a lantern's glass), 2 for a tinted program's own shading (a
    // rupee's gem); lit flat from the mean albedo either came out a fraction of what the game draws)
    const uint glow = 4096u + min(record, 4095u);
    const vec4 own_light = kind == 1 && uint(rt_refl_materials.m.length()) > glow ? rt_refl_materials.m[glow] : vec4(0.0);
    const bool self_lit = rf.ambient.w > 0.5 && own_light.w > 0.5 && (own_light.w > 1.5 || dot(own_light.rgb, vec3(1.0)) > 0.0);
    const vec4 seen = kind == 2 ? vec4(textureLod(rt_refl_color, on_picture, level).rgb, 1.0)
                    : rf.sun_light.w > 1.5 || self_lit ? rt_refl_screen(at, level) : vec4(0.0);
    vec3 light = seen.rgb;
    if (seen.a < 1.0) {
        // (not on the kept picture: the instance's mean albedo, lit; a march's hit has no instance: the picture's own mean)
        vec3 flat_light;
        if (kind == 1) {
            const vec3 albedo = rt_refl_materials.m[min(record, 4095u)].rgb;
            float sun = 0.0;
            if (rf.sun.w != 0.0) {
                rayQueryEXT s;
                rayQueryInitializeEXT(s, rt_refl_tlas, RAYS | gl_RayFlagsTerminateOnFirstHitEXT, 0x9fu,
                                      at + face * (0.01 + 0.002 * t), 0.0, rf.sun.xyz, 300.0);
                RT_PROCEED(s);
#ifdef FETCH
                const float facing = max(dot(face, rf.sun.xyz), 0.0);
#else
                const float facing = 0.5;   // (the facing of a surface whose normal is not known)
#endif
                if (facing > 0.0 && rayQueryGetIntersectionTypeEXT(s, true) == gl_RayQueryCommittedIntersectionNoneEXT) sun = facing;
            }
            // (the ambient: more from above than from below, as the game's hemisphere term)
            flat_light = albedo * rt_refl_level() * (rf.ambient.rgb * (0.75 + 0.25 * face.y) + rf.sun_light.rgb * sun);
            // (no brighter than near.w times the kept picture around the hit's place, at a coarse level: the whole picture's
            // mean is the light of a middle surface, and under a bright canopy or haze a sun-facing hit at a shaded water's
            // edge, a pebble a few centimetres off, came out white beside the dim pebbles the picture shows. The bound is on
            // the light the hit takes, not on its own: a lantern's glow over dark water stays a glow)
            const vec4 cl = rf.prev_view_proj * vec4(at, 1.0);
            if (rf.near.w > 0.0 && cl.w > 0.0) {
                const vec2 around_at = clamp(vec2(cl.x, -cl.y) / cl.w * 0.5 + 0.5, vec2(0.0), vec2(1.0));
                const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
                const float most = rf.near.w * max(dot(textureLod(rt_refl_color, around_at, 4.0).rgb, luma), 1e-5);
                const float own = dot(flat_light, luma);
                if (own > most) flat_light *= most / own;
            }
            // (its own light: the materials' second block, by the same record, where the scene has one (the buffer's length
            // says: 4096 records more); rgb in the albedo's scale, so lit by the same level; zero for a material not emissive)
            flat_light += own_light.rgb * rt_refl_level() * rf.near.z;
        } else {
            flat_light = rt_refl_level() * 0.3;
        }
        light = mix(flat_light, seen.rgb, seen.a);
    } else {
        kind = 3;
    }
    // (the ray's last fifth fades to the game's lookup: no edge where the reach ends; and a top level's hit right by the ray's
    // start too: the surface's own rims and seams, see rf.near)
    float share = 1.0 - smoothstep(0.8 * reach, reach, t);
    if (kind == 1) {
        const float near = rf.near.x + rf.near.y * distance(o, rf.eye.xyz);
        share *= smoothstep(0.5 * near, near, t);
    }
    return vec4(light, share);
}

void rt_refl_traced() {
    rt_refl_out = rt_refl_in_sample;
    // (the pixel's place, and the surface's own normal from its neighbours: before any branch, as derivatives must be)
    const vec2 uv = gl_FragCoord.xy * rf.size.zw;
    const vec4 h = rf.inv_view_proj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    const vec3 p = h.xyz / h.w;
    const vec3 face = cross(dFdx(p), dFdy(p));
    // (the angle between the view rays of two pixels side by side: how far apart a mirror's vectors are on a flat surface)
    const vec3 view_dir = normalize(p - rf.eye.xyz);
    const float pixel_angle = max(length(dFdx(view_dir)), length(dFdy(view_dir)));
    if (rf.eye.w == 0.0) return;
    const int view = rf.flags.x;
    const ivec2 texel = ivec2(gl_FragCoord.xy);
    const float rough = clamp(rt_refl_in_rough, 0.0, 1.0);
    SHOW(view == 2, vec4(vec3(rough), 1.0));
    // (the share of the traced answer: all of it up to 60 % of the limit, none at the limit)
    const bool metal = rt_refl_in_metal != 0.0;
    const float limit = metal ? max(rf.decode.z, rf.tune.y) : rf.tune.y;
    const float share = rf.tune.x * (1.0 - smoothstep(0.6 * limit, limit, rough));
    // (a pixel with nothing to trace goes on to the quad swaps below all the same, as dead: a lane that returned before them is
    // inactive in them, and what its neighbours read from it is undefined. Its answer is nothing, as a return left it)
    vec3 r = rt_refl_in_dir * vec3(1.0, 1.0, -1.0);
    const float rl = length(r);
    const bool dead = share <= 0.0 || !(h.w != 0.0) || !(rl > 0.0);
    SHOW(view == 3 && (share <= 0.0 || !(h.w != 0.0)), vec4(0.02, 0.02, 0.02, 1.0));
    r = dead ? vec3(0.0, 0.0, 1.0) : r / rl;
    const vec3 to_eye = rf.eye.xyz - p;
    const float far = length(to_eye);
    vec3 n = face;
    const float nl = length(n);
    if (nl > 0.0) {
        n /= nl;
        if (dot(n, to_eye) < 0.0) n = -n;
        // (a normal map may turn the vector into the surface it is on: kept just above it, as a mirror's cannot go below)
        const float below = dot(r, n);
        if (below < 0.02) r = normalize(r + n * (0.02 - below));
    } else {
        n = to_eye / max(far, 1e-6);
    }
    SHOW(view == 6, vec4(n * 0.5 + 0.5, 1.0));
    SHOW(view == 7, vec4(r * 0.5 + 0.5, 1.0));
    const vec3 o = p + n * (0.002 * far + 0.005);
    // (the dither of the march's start and of the cone's rays: 1, the default, a pattern fixed to the pixel, the same every
    // frame: nothing for an upscaler's history to even out, so nothing that shimmers without one; 2 moves it every frame)
    const float dither = rf.flags.w == 0 ? 0.5 : rt_refl_noise(gl_FragCoord.xy, rf.flags.w == 2 ? rf.flags.z : 0);

    int kind = 0;
    float t = 0.0;
    vec4 found;   // (rgb: the radiance times its share, a: the share)
    const int rays = clamp(metal && rough >= rf.decode.w ? max(rf.count.x, rf.count.y) : rf.count.x, 1, 16);
    // (NEIGHBOURS SHARE, rf.count.w: the quad's pixels see each other's values. A neighbour counts only when it is one
    // indeed (an inactive one's values are undefined: its place must be this pixel's next), takes as many rays, and is on
    // the same surface (its vector and distance close). One ray a pixel: the quad's first pixel (even x and y) traces and
    // the others take its answer, so a quarter of the rays (pairs: half); one that cannot take it traces its own. Several
    // rays (the material-F0 class's cone): each pixel traces its own and the answers of the quad are averaged, four times
    // the rays for the grain of the cone without one more traced). A pixel takes the first pixel's answer only when their
    // vectors are within two pixels' angle, or within half the lobe a rough surface blurs over anyway: the answer is then
    // off by no more than shows. A rippled or bumpy smooth surface turns its vectors far more than that from one pixel to the
    // next, and an answer taken there draws the quad as one block: a mosaic of 2 x 2 tiles over shallow water (mode 3: the
    // wide test that drew it, for comparison)
    const bool wide = rf.count.w == 3;
    const int share_mode = wide ? 2 : rf.count.w;
    const float take_by = wide ? 2.0 : max(2.0 * pixel_angle, 0.5 * rough * rough * rf.tune.w) + 1e-4;
    bool ok_h = false, ok_v = false, ok_d = false, take = false;
    const bool odd_x = (int(gl_FragCoord.x) & 1) != 0, odd_y = (int(gl_FragCoord.y) & 1) != 0;
    if (share_mode != 0) {
        // (LIVE NEIGHBOURS ONLY: a lane the game's own program let go before its lookup is inactive here, and what a swap reads
        // from it is undefined. The game's cut-outs do so: their alpha test is a demote and a return in main(), before the
        // lighting. Its stale registers can pass every test below as a neighbour on the same surface, and its "answer" is then
        // garbage. So a neighbour counts only when the quad's ballot says it is here; quad lanes are the subgroup's ids ^ 1, ^ 2, ^ 3)
        const uvec4 live = subgroupBallot(true);
        const uint lane = gl_SubgroupInvocationID;
        const bool live_h = subgroupBallotBitExtract(live, lane ^ 1u), live_v = subgroupBallotBitExtract(live, lane ^ 2u),
                   live_d = subgroupBallotBitExtract(live, lane ^ 3u);
        const vec4 me = vec4(gl_FragCoord.xy, far, dead ? -1.0 : float(rays));   // (w -1: a neighbour that is dead is no one to share with)
        const vec4 mh = subgroupQuadSwapHorizontal(me), mv = subgroupQuadSwapVertical(me), md = subgroupQuadSwapDiagonal(me);
        const vec3 rh = subgroupQuadSwapHorizontal(r), rv = subgroupQuadSwapVertical(r), rd = subgroupQuadSwapDiagonal(r);
        const float near = 0.03 * far + 0.05;
        ok_h = live_h && abs(abs(mh.x - me.x) - 1.0) < 0.5 && abs(mh.y - me.y) < 0.5 && mh.w == me.w && abs(mh.z - far) < near && dot(rh, r) > 0.95;
        ok_v = live_v && abs(mv.x - me.x) < 0.5 && abs(abs(mv.y - me.y) - 1.0) < 0.5 && mv.w == me.w && abs(mv.z - far) < near && dot(rv, r) > 0.95;
        ok_d = live_d && abs(abs(md.x - me.x) - 1.0) < 0.5 && abs(abs(md.y - me.y) - 1.0) < 0.5 && md.w == me.w && abs(md.z - far) < near && dot(rd, r) > 0.95;
        if (share_mode == 1) ok_v = ok_d = false;
        if (rays == 1) {
            const bool near_h = ok_h && length(rh - r) < take_by, near_v = ok_v && length(rv - r) < take_by, near_d = ok_d && length(rd - r) < take_by;
            take = share_mode == 1 ? odd_x && near_h
                                   : (odd_x && !odd_y && near_h) || (!odd_x && odd_y && near_v) || (odd_x && odd_y && near_d);
        }
    }
    if (take || dead) {
        found = vec4(0.0);
    } else if (rays == 1) {
        found = rt_refl_trace(o, r, rough, dither, kind, t);
        found.rgb *= found.a;
    } else {
        // (the cone's rays: a spiral over a disc across the vector, as wide as the roughness's lobe; each a mirror's)
        const vec3 side = normalize(cross(abs(r.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), r));
        const vec3 up = cross(r, side);
        found = vec4(0.0);
        for (int i = 0; i < rays; i++) {
            const float turn = 6.2831853 * (dither + float(i) * 0.61803399);
            const float out_by = sqrt((float(i) + 0.5) / float(rays)) * rough * rough * rf.tune.w;
            vec3 ri = normalize(r + (side * cos(turn) + up * sin(turn)) * out_by);
            if (nl > 0.0 && dot(ri, n) < 0.02) ri = normalize(ri + n * (0.02 - dot(ri, n)));
            int ki;
            float ti;
            const vec4 f = rt_refl_trace(o, ri, rough * 0.7, dither, ki, ti);   // (each still a narrower cone: the rays are few)
            found += vec4(f.rgb * f.a, f.a);
            if (i == 0) kind = ki, t = ti;
        }
        found /= float(rays);
    }
    if (share_mode != 0) {   // (the same for every pixel of a draw: the quad's pixels that got here are all in it)
        const vec4 fh = subgroupQuadSwapHorizontal(found), fv = subgroupQuadSwapVertical(found), fd = subgroupQuadSwapDiagonal(found);
        const vec2 kt = vec2(float(kind), t);
        const vec2 kh = subgroupQuadSwapHorizontal(kt), kv = subgroupQuadSwapVertical(kt), kd = subgroupQuadSwapDiagonal(kt);
        if (take) {
            const bool h = share_mode == 1 || (odd_x && !odd_y), v = !odd_x && odd_y;
            found = h ? fh : v ? fv : fd;
            const vec2 k = h ? kh : v ? kv : kd;
            kind = int(k.x), t = k.y;
        }
        // (the cone's several rays are not averaged over the quad: every pixel of a quad would have the same answer, a 2 x 2 block
        // that only a temporal upscaler's jitter hides, and without one it shows as a mosaic on rough metal)
    }
    const float w = share * found.a;
    SHOW(view == 1, vec4(found.rgb * share, 1.0));
    SHOW(view == 3, vec4(kind == 3 ? vec3(0.1, 0.7, 0.1) : kind == 1 ? vec3(0.9, 0.45, 0.05) : kind == 2 ? vec3(0.7, 0.7, 0.1) : vec3(0.05, 0.1, 0.6), 1.0));
    SHOW(view == 4, vec4(vec3(w), 1.0));
    SHOW(view == 5, vec4(vec3(kind == 0 ? 1.0 : t / rf.tune.z), 1.0));
    if (w <= 0.0) return;
    // (the game decodes rgb * pow(a, k) * s: its own lookup decoded here, the two mixed, and handed back over s with a = 1)
    const float s = rf.decode.x;
    if (!(s > 0.0)) return;
    const vec3 own = rt_refl_in_sample.rgb * pow(abs(rt_refl_in_sample.a), rf.decode.y) * s;
    rt_refl_out = vec4((own * (1.0 - w) + found.rgb * share) / s, 1.0);
}

/// The lantern lights' highlight on a glossy surface (rt::kLanterns with the reflections, vk_rt_refl.cpp lamp words): the specular light the lit programs give the lanterns' lights none of,
/// since they are not in the game's own lamp table. The result is radiance in the environment lookup's own terms (what a prefiltered cube would hold in the reflection's direction), which
/// the game weighs by its environment BRDF, the material's F0 and its occlusion as it does the cube's: so a light of the grid adds E * D(h) / 4 there, E the irradiance it gives
/// (pi times its colour times its attenuation, the units of the lights' diffuse pass, rt_di_policy.h kInjectScale), D the GGX lobe of the roughness (rt_lights_policy.h lobe: the same
/// arithmetic, with the light's size widening it so that a mirror shows the light's own disc, not a point), and nothing from a light that is behind the surface. The shading normal is
/// the half vector of the view and the reflection (the lookup's own vector is its reflection), so a normal map is in it. One shadow ray for each light that gives something, at most
/// rf.lamp.w a pixel: a light beyond that budget gives none. Returns the radiance
vec3 rt_refl_highlight(vec3 p, vec3 r, float rough) {
    vec3 total = vec3(0.0);
    const vec3 to_eye = rf.eye.xyz - p;
    const float far = length(to_eye);
    const vec3 half_v = r + to_eye / max(far, 1e-6);
    const float hl = length(half_v);
    if (!(hl > 1e-3)) return total;
    const vec3 n = half_v / hl;
    const uvec2 cell = rt_grid_cell(p);
    int rays = 0;
    for (uint j = 0u; j < min(cell.y, 24u); j++) {
        const RtLight l = rt_grid_light(rt_grid[cell.x + j]);
        vec3 to_light;
        float d;
        const vec3 e = rt_light_incident(l, p, to_light, d);
        const float rl = dot(r, to_light);
        const float nl = dot(n, to_light);
        if (!(d > 0.001) || !(rl > 0.0) || !(nl > -0.05) || dot(e, e) <= 0.0) continue;
        const float size = l.area > 0.0 ? sqrt(l.area * 0.31830988618) : 1.0 / l.inv_radius;
        // (the lobe: rt_lights_policy.h lobe)
        const float a = max(rough * rough, 0.02);
        const float w = clamp(a + 0.5 * size / max(d, 0.001), a, 1.0);
        const float c2 = clamp(0.5 * (1.0 + rl), 0.0, 1.0), w2 = w * w;
        const float k = c2 * (w2 - 1.0) + 1.0;
        const float lobe = 0.25 * (w2 / (3.14159265 * k * k)) * (a / w) * (a / w);
        vec3 radiance = e * (3.14159265 * lobe * smoothstep(-0.05, 0.1, nl));
        const float m = max(radiance.r, max(radiance.g, radiance.b));
        if (!(m > 0.002)) continue;
        // (the shadow ray, as rt_di.comp's: from a bias off the surface, to short of the light by its size and a margin)
        if (rays >= int(rf.lamp.w)) continue;
        rays++;
        const float stop = max(0.15, (l.area > 0.0 ? 1.0 / l.inv_radius : size) + 0.1);
        const float slant = 1.0 - clamp(nl, 0.0, 1.0);
        const float start = min(0.04 + 0.003 * far + 0.01 * d, 0.6) + 0.2 * slant * slant;
        const float end = min(d - stop, 100.0);
        if (end > start) {
            rayQueryEXT q;
            rayQueryInitializeEXT(q, rt_refl_tlas, RAYS | gl_RayFlagsTerminateOnFirstHitEXT, uint(rf.flags.y), p, start, to_light, end);
            RT_PROCEED(q);
            if (rayQueryGetIntersectionTypeEXT(q, true) != gl_RayQueryCommittedIntersectionNoneEXT) radiance *= (1.0 - rf.lamp.z);
        }
        total += radiance;
    }
    return total;
}

/// Adds the highlight to what rt_refl_traced left in rt_refl_out (the game's own lookup, or the traced answer: both are decoded as rgb * pow(a, k) * s, so the addition is brought to that
/// scale). A pixel that is not of the scene's colour, a program with no roughness to speak of, or no grid bound: nothing
void rt_refl_lamps() {
    if (rf.eye.w == 0.0 || !(rf.lamp.x > 0.0)) return;
    const float s = rf.decode.x;
    const float scale = s * pow(abs(rt_refl_out.a), rf.decode.y);
    if (!(s > 0.0) || !(scale > 0.0)) return;
    const vec2 uv = gl_FragCoord.xy * rf.size.zw;
    const vec4 h = rf.inv_view_proj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    if (!(h.w != 0.0)) return;
    const vec3 r = rt_refl_in_dir * vec3(1.0, 1.0, -1.0);
    const float rl = length(r);
    if (!(rl > 0.0)) return;
    const vec3 add = rt_refl_highlight(h.xyz / h.w, r / rl, clamp(rt_refl_in_rough, 0.0, 1.0)) * rf.lamp.x;
    if (!(add.r >= 0.0 && add.g >= 0.0 && add.b >= 0.0)) return;   // (not a number: nothing)
    rt_refl_out.rgb += min(add / scale, vec3(rf.lamp.y));
}

/// The lookup: what the lit programs' specular environment lookup is given
void rt_refl_run() {
    rt_refl_traced();
    if (!rt_refl_gem) rt_refl_lamps();
}
void rt_refl_main() {
    rt_refl_gem = false;
    rt_refl_run();
}

/// A gem's mirror (the rupees' program, a5ab9e9efb5f0553): its shine is no environment lookup but a sphere map, a texture
/// looked up where the view-space normal points, added to the lit sum as c5[106] x 30 x its colour. rt_refl_spirv.h calls
/// this right after that lookup with its texel in rt_refl_in_sample and the texture's mean (its last level) in
/// rt_refl_in_mean; what rt_refl_out holds after stands in for the texel. One ray, a mirror's (roughness 0), along the facet's
/// own reflection. Its normal is the one the program looks the map up by (its view-space normal, the gem's normal map in it,
/// before the material's turn: rt_refl_in_normal), so the reflection turns smoothly with the gem; where the linker did not
/// find it, the facet's normal from its neighbours' places (which jumps from one 2 x 2 quad to the next as the gem spins:
/// the noise a moving rupee had). The answer is brought to the
/// sphere map's scale: a hit of the scene's middle light (the kept picture's level times a middle albedo, rt_refl_level)
/// comes out as the map's mean, so the gem is as bright on the whole as the map drew it; nothing hit: the game's texel.
/// rf.sheen.x: that gain (0: the game's texel everywhere); y: how much the map's own colour tints the traced light; z: the
/// traced answer's share against the game's texel; w: a test's bits, 1 the normal's x turned over, 2 its y, 4 the facet's
/// normal from the neighbours instead
void rt_refl_sheen() {
    const vec4 texel = rt_refl_in_sample;
    const vec2 uv = gl_FragCoord.xy * rf.size.zw;
    const vec4 h = rf.inv_view_proj * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, gl_FragCoord.z * 2.0 - 1.0, 1.0);
    const vec3 p = h.xyz / h.w;
    vec3 n = cross(dFdx(p), dFdy(p));
    const vec3 to_eye = rf.eye.xyz - p;
    const int bits = int(rf.sheen.w);
    if (rt_refl_in_normal.w > 0.5 && (bits & 4) == 0) {
        // (the camera's axes in the world: where the screen's x and y go at one depth, and towards the eye)
        const vec4 c0 = rf.inv_view_proj * vec4(0.0, 0.0, 0.5, 1.0), cx = rf.inv_view_proj * vec4(1.0, 0.0, 0.5, 1.0);
        const vec4 cy = rf.inv_view_proj * vec4(0.0, 1.0, 0.5, 1.0);
        const vec3 o0 = c0.xyz / c0.w, right = normalize(cx.xyz / cx.w - o0), up = normalize(cy.xyz / cy.w - o0);
        vec3 back = normalize(cross(right, up));
        if (dot(back, rf.eye.xyz - o0) < 0.0) back = -back;
        vec2 v = vec2(2.0, -2.0) * rt_refl_in_normal.xy;   // (the map's v runs down: y up is its second component turned over)
        if ((bits & 1) != 0) v.x = -v.x;
        if ((bits & 2) != 0) v.y = -v.y;
        const float vl = dot(v, v);
        if (vl > 1.0) v *= inversesqrt(vl);
        n = right * v.x + up * v.y + back * sqrt(max(1.0 - dot(v, v), 0.0));
    }
    const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
    const float mean = dot(max(rt_refl_in_mean.rgb, vec3(0.0)), luma);
    const float level = dot(rt_refl_level(), luma) * 0.3;
    const float s = rf.decode.x;
    const float unit = rf.sheen.x * mean / max(level, 1e-6);   // (the scene's radiance to the map's scale)
    const float nl = length(n);
    if (nl > 0.0) n /= nl;
    if (dot(n, to_eye) < 0.0) n = -n;
    // (the reflection, z turned as the game's cube vectors are: rt_refl_main turns it back)
    const vec3 r = reflect(-normalize(to_eye), n);
    const bool usable = unit > 0.0 && s > 0.0 && nl > 0.0 && mean > 0.0 && level > 0.0 && rf.eye.w != 0.0 && h.w != 0.0;
    // (the map's own colour over the traced light, its mean's hue: a green map keeps a green gem green. The texel goes in
    // over the same scale and hue, so where nothing is hit the game's texel comes back as it was)
    const vec3 hue = clamp(mix(vec3(1.0), rt_refl_in_mean.rgb / max(mean, 1e-6), clamp(rf.sheen.y, 0.0, 1.0)), vec3(0.1), vec3(10.0));
    rt_refl_in_dir = r * vec3(1.0, 1.0, -1.0);
    rt_refl_in_rough = 0.0;
    rt_refl_in_metal = 0.0;
    rt_refl_in_sample = vec4(usable ? texel.rgb / (unit * s * hue) : vec3(0.0), 1.0);
    rt_refl_gem = true;
    rt_refl_run();
    rt_refl_gem = false;
    const vec3 traced = rt_refl_out.rgb * s * unit;
    rt_refl_out = usable ? vec4(mix(texel.rgb, traced * hue, clamp(rf.sheen.z, 0.0, 1.0)), texel.a) : texel;
}

void main() { rt_refl_main(); rt_refl_sheen(); }
