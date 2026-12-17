#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) The mesh capture (vk_temporal.cpp meshcap_motion; gpu/vk/dlss_meshcap.h): a captured mesh program's
// triangles drawn again into the motion image, no vertex buffer: instance i is run A's slot i (a mesh workgroup of the
// game's draw with this frame's constants), vertex v its triangle v / 3's corner v % 3. The same workgroup of run B (the
// frame before's constants, this frame's camera and list) is found by the key in the map; a slot with no partner, or whose
// counts differ, draws nothing. The corners are the game's clip positions as its mesh stage wrote them: y up, z already
// Vulkan's ((z + w) / 2). A's are drawn as they are (y turned down); B's go back to the game's depth and through the
// reprojection (this frame's jittered clip space to the frame before's without its jitter) to where they were.
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;   // (the cameras' block: the fragment stage's jitter, size)
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Words { uint w[]; };
// (row major: dlss_math.h reprojection writes it by rows, as dlss_prep.comp takes it. Read by columns it was the
// transpose, and the moss got a motion to the wrong place, which the upscaler's history kept there)
layout(push_constant, row_major) uniform P {
    mat4 reproject;
    uint64_t arena;
    uint slots_a, slots_b, map, tolerance;
    uint show;
    float limit;
} pc;
layout(location = 0) out vec4 before;

const uint kHead = 4u, kCorners = 96u, kSlotWordsA = kHead + kCorners * 5u, kSlotWordsB = kHead + kCorners * 4u;

vec4 corner(Words a, uint at, uint c) {
    const uint q = at + kHead + c * 4u;
    return uintBitsToFloat(uvec4(a.w[q], a.w[q + 1u], a.w[q + 2u], a.w[q + 3u]));
}

void main() {
    gl_Position = vec4(0.0, 0.0, 0.0, -1.0);   // (nothing: its triangle dropped)
    before = vec4(0.0);
    Words a = Words(pc.arena);
    // (the arena's bounds, from its layout: max_slots slots of each run between slots_a and slots_b and after it, and
    // the map from map to slots_a. The count pass holds the instance count to max_slots; these keep every read inside
    // the arena whatever a slot holds)
    const uint max_slots = (pc.slots_b - pc.slots_a) / kSlotWordsA, map_size = pc.slots_a - pc.map;
    if (uint(gl_InstanceIndex) >= max_slots) return;
    const uint sa = pc.slots_a + uint(gl_InstanceIndex) * kSlotWordsA;
    const uint key = a.w[sa], vertices = a.w[sa + 1u], primitives = a.w[sa + 2u];
    const uint tri = uint(gl_VertexIndex) / 3u, k = uint(gl_VertexIndex) % 3u;
    if (tri >= min(primitives, kCorners) || key >= map_size) return;
    const uint b1 = a.w[pc.map + key];
    if (b1 == 0u || b1 > max_slots) return;
    const uint sb = pc.slots_b + (b1 - 1u) * kSlotWordsB;
    if (a.w[sb] != key || a.w[sb + 1u] != vertices || a.w[sb + 2u] != primitives) return;
    // (the guard: every corner of the triangle, so its three vertices decide alike: one that moved more than pc.limit
    // pixels between the runs, in this frame's clip space (the blade's own move), is a pairing of two blades, and the
    // triangle keeps the motion under it)
    const vec2 half_size = 0.5 * vec2(uintBitsToFloat(data.w[34]), uintBitsToFloat(data.w[35]));
    const uint packed = a.w[sa + kHead + kCorners * 4u + tri];
    for (uint j = 0u; j < 3u; j++) {
        const uint cj = (packed >> (8u * j)) & 255u;
        if (cj >= min(vertices, kCorners)) return;
        const vec4 p = corner(a, sa, cj), q = corner(a, sb, cj);
        if (p.w <= 1e-6 || q.w <= 1e-6 || length((p.xy / p.w - q.xy / q.w) * half_size) > pc.limit) return;
    }
    const uint c = (packed >> (8u * k)) & 255u;
    const vec4 now = corner(a, sa, c), then = corner(a, sb, c);
    before = pc.reproject * vec4(then.xy, then.z * 2.0 - then.w, then.w);
    gl_Position = vec4(now.x, -now.y, now.z, now.w);
}
