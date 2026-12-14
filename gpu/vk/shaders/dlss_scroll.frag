#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) A fragment-stage scroll's motion (dlss_scroll.vert; vk_temporal.h CaptureScroll). The surface is not in
// the scene's depth as dlss_capture.frag's test wants it (it is drawn after the solid scene, or in the lit pass's own depth
// target): a pixel is the surface's where the surface is not behind the scene's depth (within pc.tolerance steps; the
// game's depth is 0 at the near plane), as dlss_flow.frag's water, and something in front of it keeps its own. The motion
// is the surface's, from where it is now to where it was, plus the texture's slide on it: the game looks the texture up
// at UV + clock x speed, so the texel now at a surface point was, the frame before, at the point whose UV is pc.step
// further on (the clock's step x the speed), and that step is turned into pixels through the inverse of the UV's screen
// derivatives
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;
layout(binding = 1) uniform sampler2D scene_depth;
layout(push_constant) uniform P {
    uint64_t now;
    uint64_t then;
    vec2 jitter_then;
    uint tolerance;
    uint pad;
    vec2 step;
} pc;
layout(location = 0) in vec4 before;
layout(location = 1) in vec2 uv;
layout(location = 0) out vec2 motion;

void main() {
    // (the derivatives first, in uniform control flow: every pixel of the quad takes them)
    const mat2 j = mat2(dFdx(uv), dFdy(uv));   // (columns: the UV's change a pixel right, a pixel down)
    const uint scene = floatBitsToUint(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    const uint here = floatBitsToUint(gl_FragCoord.z);
    if ((here > scene && here - scene > pc.tolerance) || before.w <= 1e-6) discard;
    const vec2 size = vec2(uintBitsToFloat(data.w[34]), uintBitsToFloat(data.w[35]));
    const vec2 jitter = vec2(uintBitsToFloat(data.w[32]), uintBitsToFloat(data.w[33]));
    const vec2 now = vec2(gl_FragCoord.x / size.x * 2.0 - 1.0, 1.0 - gl_FragCoord.y / size.y * 2.0) - jitter;
    const vec2 then = before.xy / before.w;
    vec2 px = vec2(then.x - now.x, now.y - then.y) * 0.5 * size;
    const float det = determinant(j);
    if (abs(det) > 1e-14) px += inverse(j) * pc.step;
    if (!all(lessThan(abs(px), vec2(16384.0)))) discard;
    motion = px;
}
