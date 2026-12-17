#version 450
// (longshot, #1449) The simulated turf's motion, its draw (vk_temporal.cpp turf_motion; dlss_turf.glsl): each blade of a
// pool drawn again into the motion image, three vertices a triangle, no vertex buffer. A blade's corners are made twice
// from its record (dlss_turf_shape.glsl): with this frame's direction, camera and turf block, and with the frame
// before's, its direction found in that frame's table by the blade's root. This frame's go through this frame's
// camera as the game drew with it (the jitter in it), the frame before's through that frame's without its jitter, as
// dlss_actor.vert's. A blade that is not in the frame before's table, or is out of reach, draws nothing: its pixels
// keep the motion under them.
#extension GL_GOOGLE_include_directive : require
#include "dlss_turf.glsl"
#include "dlss_turf_shape.glsl"

layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;     // (the cameras' block, as actor motion's)
layout(std430, binding = 2) readonly buffer Records { uint w[]; } rec;   // (the pool's records)
layout(std430, binding = 3) readonly buffer Header { uint w[]; } head;   // (its header in the game's buffer: the count)
layout(std430, binding = 4) readonly buffer Then { uint w[]; } then;     // (the frame before's table)
layout(location = 0) out vec4 before;
layout(location = 1) out vec2 outline;

float f(uint i) { return uintBitsToFloat(data.w[i]); }
vec4 f4(uint i) { return vec4(f(i), f(i + 1u), f(i + 2u), f(i + 3u)); }
mat4 camera(uint at) {   // (row major in the buffer)
    return transpose(mat4(f4(at), f4(at + 4u), f4(at + 8u), f4(at + 12u)));
}

void main() {
    gl_Position = vec4(0.0, 0.0, 0.0, -1.0);   // (nothing: its triangle dropped)
    before = vec4(0.0);
    outline = vec2(0.0);
    const uint per = pc.type == 1u ? 12u : 3u;
    const uint i = uint(gl_VertexIndex) / per, vertex = uint(gl_VertexIndex) % per;
    if (i >= min(head.w[pc.count_at], pc.capacity)) return;
    const uint r = (pc.records_at >> 2) + i * 12u;
    const vec3 root = uintBitsToFloat(uvec3(rec.w[r + 4u], rec.w[r + 5u], rec.w[r + 6u]));
    const float len = uintBitsToFloat(rec.w[r + 7u]);
    const vec3 lean = uintBitsToFloat(uvec3(rec.w[r + 8u], rec.w[r + 9u], rec.w[r + 10u]));
    if (any(isnan(root)) || any(isinf(root))) return;
    if (pc.reach > 0.0 && distance(root, pc.eye_now) > pc.reach) return;
    uint slot, tag;
    turf_key(root, pc.type, slot, tag);
    vec3 leant = vec3(0.0);
    bool found = false;
    const uint mask = turf_slots() - 1u;
    for (uint k = 0u; k < kProbes && !found; k++) {
        const uint s = ((slot + k) & mask) * 4u;
        const uint t = then.w[s];
        if (t == 0u) break;
        if ((t & kTagBits) != tag) continue;
        if ((t & kShared) != 0u) break;   // (two blades had this tag: its direction may be the other's)
        leant = uintBitsToFloat(uvec3(then.w[s + 1u], then.w[s + 2u], then.w[s + 3u]));
        found = true;
    }
    if (!found) return;
    TurfFrame now_frame, then_frame;
    now_frame.eye = pc.eye_now, now_frame.origin = pc.origin_now, now_frame.shape = pc.shape_now;
    now_frame.unfaded = pc.flat_now != 0u;
    then_frame.eye = pc.eye_then, then_frame.origin = pc.origin_then, then_frame.shape = pc.shape_then;
    then_frame.unfaded = pc.flat_then != 0u;
    TurfCorner here, there;
    if (pc.type == 1u) {
        const uint c = turf_ribbon_corner(vertex);
        here = turf_ribbon(c, root, len, lean, now_frame);
        there = turf_ribbon(c, root, len, leant, then_frame);
    } else {
        here = turf_blade(vertex, root, len, lean, now_frame);
        there = turf_blade(vertex, root, len, leant, then_frame);
    }
    const vec4 clip = camera(0u) * vec4(here.at, 1.0);
    before = camera(16u) * vec4(there.at, 1.0);
    outline = here.uv;
    // (the game's clip space: y up, depth -1 to 1; Vulkan's: y down, depth 0 to 1)
    gl_Position = vec4(clip.x, -clip.y, (clip.z + clip.w) * 0.5, clip.w);
}
