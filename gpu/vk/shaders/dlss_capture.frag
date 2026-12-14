#version 450
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) The motion capture (dlss_capture.vert): where the captured draw is what the scene shows (its depth within
// pc.tolerance steps of the scene's: the same positions the game drew, so a tight gate), the motion from where it is now (the
// pixel, the jitter taken off) to where it was, in render pixels as shaders/dlss_prep.comp and dlss_actor.frag make them
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;
layout(binding = 1) uniform sampler2D scene_depth;
layout(push_constant) uniform P {
    uint64_t now;
    uint64_t then;
    vec2 jitter_then;
    uint tolerance;
    uint pad;
} pc;
layout(location = 0) in vec4 before;
layout(location = 0) out vec2 motion;

void main() {
    const uint scene = floatBitsToUint(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    const uint here = floatBitsToUint(gl_FragCoord.z);
    if (max(scene, here) - min(scene, here) > pc.tolerance || before.w <= 1e-6) discard;
    const vec2 size = vec2(uintBitsToFloat(data.w[34]), uintBitsToFloat(data.w[35]));
    const vec2 jitter = vec2(uintBitsToFloat(data.w[32]), uintBitsToFloat(data.w[33]));
    const vec2 now = vec2(gl_FragCoord.x / size.x * 2.0 - 1.0, 1.0 - gl_FragCoord.y / size.y * 2.0) - jitter;
    const vec2 then = before.xy / before.w;
    const vec2 px = vec2(then.x - now.x, now.y - then.y) * 0.5 * size;
    if (!all(lessThan(abs(px), vec2(16384.0)))) discard;
    motion = px;
}
