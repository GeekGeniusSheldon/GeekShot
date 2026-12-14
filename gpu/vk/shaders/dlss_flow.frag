#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) A flow-map water's motion (dlss_flow.vert). The surface is drawn after the solid scene: a pixel is the
// surface's where the surface is not behind the scene's depth (within pc.tolerance steps; the game's depth is 0 at the
// near plane; Zora's River is in that depth, by a depth pass of its own), and something in front of the water keeps its
// own. The motion is the surface's, from where it is now to where it was (as dlss_capture.frag), less the
// ripples' slide: the game moves the ripple normal map's UV along the flow map's direction (its texel x 2 - 1 at the flow
// UV) by pc.k a frame (-strength x rate x the time's step, vk_temporal.h CaptureFlow), and that step in UV is turned into
// pixels through the inverse of the UV's screen derivatives.
// The water's second layer, its foam (the pale streaks), slides along the same flow at a speed of its own, in a UV of
// its own (pc.foam_k a frame in uv_foam). A pixel has one motion: the foam mask is looked up as the game looks it up now
// (its two phases, cross-faded), and where it shows foam the slide is the foam's, elsewhere the ripples'. pc.foam_scale
// 0: no foam layer.
// The water is clear, and the slide is the surface's light's alone: a pixel that shows what is under the water (the
// riverbed, the plants) must keep the surface's own motion, or frame generation moves the plants with the ripples. So
// the slide is written by the surface's share of the pixel's light, from the scene's colour before the water's draws
// and after them (vk_temporal.h temporal_flow_under).
// The game draws the water's two sides as two draws with the same corners in the other order, each culled to its side
// and with values of its own: the side the game culls writes nothing (pc.face)
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;
layout(binding = 1) uniform sampler2D scene_depth;
layout(binding = 2) uniform sampler2D flow_map;
layout(binding = 3) uniform sampler2D foam_mask;
layout(binding = 4) uniform sampler2D scene_under;   // (the scene's colour before the water's draws, a quarter size)
layout(binding = 5) uniform sampler2D scene_over;    // (and after them)
layout(push_constant) uniform P {
    uint64_t now;
    uint64_t then;
    vec2 jitter_then;
    uint tolerance;
    float k;
    float foam_k;
    float foam_phase;
    float foam_reach;
    float foam_scale;
    uint face;             // (bit 0: the game's front face is clockwise; bit 1: it culls front faces; bit 2: back faces)
    float share_lo;        // (the slide's ramp over the surface's share of the pixel's light: none at share_lo, all
    float share_hi;        // of it at share_hi; share_hi 0: the two pictures are not read, no ramp)
} pc;
layout(location = 0) in vec4 before;
layout(location = 1) in vec2 uv_ripple;
layout(location = 2) in vec2 uv_flow;
layout(location = 3) in vec2 uv_foam;
layout(location = 0) out vec2 motion;

void main() {
    // (the derivatives first, in uniform control flow: every pixel of the quad takes them)
    const mat2 j = mat2(dFdx(uv_ripple), dFdy(uv_ripple));   // (columns: the UV's change a pixel right, a pixel down)
    const mat2 jf = mat2(dFdx(uv_foam), dFdy(uv_foam));
    const vec2 flow = texture(flow_map, uv_flow).xy * 2.0 - 1.0;
    // (the foam mask, its red channel, at this frame's two phases, cross-faded as the game's: the surface's own
    // derivatives for both lookups)
    const vec2 foam_at = uv_foam * pc.foam_scale, foam_off = flow * pc.foam_reach;
    const vec2 fdx = jf[0] * pc.foam_scale, fdy = jf[1] * pc.foam_scale;
    // (no foam layer, pc.foam_scale 0: the mask's binding holds a stand-in, and it is not read)
    const float foam = pc.foam_scale != 0.0
                           ? mix(textureGrad(foam_mask, foam_at + foam_off * pc.foam_phase, fdx, fdy).r,
                                 textureGrad(foam_mask, foam_at + foam_off * fract(pc.foam_phase + 0.5), fdx, fdy).r,
                                 abs(pc.foam_phase - 0.5) * 2.0)
                           : 0.0;
    const uint scene = floatBitsToUint(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    const uint here = floatBitsToUint(gl_FragCoord.z);
    if ((here > scene && here - scene > pc.tolerance) || before.w <= 1e-6) discard;
    // (the side the game culls writes nothing: the river's underside is a draw of its own with other values. This
    // pass draws with y turned over on an upright viewport, as the game's turned-over viewport: the same winding)
    const bool front = gl_FrontFacing == ((pc.face & 1u) == 0u);
    if (front ? (pc.face & 2u) != 0u : (pc.face & 4u) != 0u) discard;
    const vec2 size = vec2(uintBitsToFloat(data.w[34]), uintBitsToFloat(data.w[35]));
    const vec2 jitter = vec2(uintBitsToFloat(data.w[32]), uintBitsToFloat(data.w[33]));
    const vec2 now = vec2(gl_FragCoord.x / size.x * 2.0 - 1.0, 1.0 - gl_FragCoord.y / size.y * 2.0) - jitter;
    const vec2 then = before.xy / before.w;
    vec2 px = vec2(then.x - now.x, now.y - then.y) * 0.5 * size;
    // (the ripples' step this frame, in UV, and in pixels: where a ripple is now, it was that many pixels back)
    const float det = determinant(j);
    vec2 slide = abs(det) > 1e-14 ? inverse(j) * (flow * pc.k) : vec2(0.0);
    if (pc.foam_scale != 0.0) {   // (the foam's step the same way, where the mask shows foam: half its range is all foam)
        const float detf = determinant(jf);
        const vec2 foam_slide = abs(detf) > 1e-14 ? inverse(jf) * (flow * pc.foam_k) : slide;
        slide = mix(slide, foam_slide, clamp(foam * 2.0, 0.0, 1.0));
    }
    if (pc.share_hi > 0.0) {
        // (clear water: a pixel shows what is under the water, which does not slide, or the surface's own light, which
        // does. The surface's share of the pixel's light, from the scene's colour before the water's draws and after
        // them (linear light, vk_temporal.h temporal_flow_under): the slide by that share, over a ramp)
        const vec3 kLuma = vec3(0.2126, 0.7152, 0.0722);
        const vec2 at = gl_FragCoord.xy / size;
        const float under = dot(textureLod(scene_under, at, 0.0).rgb, kLuma);
        const float over = dot(textureLod(scene_over, at, 0.0).rgb, kLuma);
        const float share = over > 1e-6 ? clamp(1.0 - under / over, 0.0, 1.0) : 0.0;
        slide *= smoothstep(pc.share_lo, pc.share_hi, share);
    }
    px -= slide;
    if (!all(lessThan(abs(px), vec2(16384.0)))) discard;
    motion = px;
}
