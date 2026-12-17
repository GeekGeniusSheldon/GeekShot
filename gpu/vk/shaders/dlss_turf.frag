#version 450
// (longshot, #1449) The simulated turf's motion (dlss_turf.vert): where the blade is what the scene shows (inside the
// outline the game's fragment stage cuts it to, its depth within pc.tolerance steps of the scene's), the motion from
// where it is now (the pixel, the jitter taken off) to where it was, in render pixels as shaders/dlss_prep.comp and
// dlss_actor.frag make them. With RX_VK_DLSS_TURF=show (pc.mode bit 0) every such pixel gets one fixed motion instead
#extension GL_GOOGLE_include_directive : require
#include "dlss_turf.glsl"

layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;
layout(binding = 1) uniform sampler2D scene_depth;
layout(location = 0) in vec4 before;
layout(location = 1) in vec2 outline;
layout(location = 0) out vec2 motion;

void main() {
    const uint scene = floatBitsToUint(texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r);
    const uint here = floatBitsToUint(gl_FragCoord.z);
    if (max(scene, here) - min(scene, here) > pc.tolerance || before.w <= 1e-6) discard;
    if (pc.cut > 0.0) {   // (the outline: widest in the middle of the triangle, a point at the tip)
        const vec2 q = abs(clamp(outline, 0.0, 1.0) * 2.0 - 1.0);
        const vec3 k = pc.type == 1u ? vec3(1.226, 2.078, 0.253) : vec3(0.376, 2.674, 0.209);
        if (clamp((k.x - k.x * q.x) * (k.y - 2.0 * q.y) + k.z, 0.0, 1.0) < pc.cut) discard;
    }
    const vec2 size = vec2(uintBitsToFloat(data.w[34]), uintBitsToFloat(data.w[35]));
    const vec2 jitter = vec2(uintBitsToFloat(data.w[32]), uintBitsToFloat(data.w[33]));
    const vec2 now = vec2(gl_FragCoord.x / size.x * 2.0 - 1.0, 1.0 - gl_FragCoord.y / size.y * 2.0) - jitter;
    const vec2 then = before.xy / before.w;
    const vec2 px = vec2(then.x - now.x, now.y - then.y) * 0.5 * size;
    if (!all(lessThan(abs(px), vec2(16384.0)))) discard;
    motion = (pc.mode & 1u) != 0u ? vec2(48.0, 0.0) : px;
}
