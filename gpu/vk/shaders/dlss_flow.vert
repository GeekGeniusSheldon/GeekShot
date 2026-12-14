#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) A flow-map water's motion (vk_temporal.cpp capture_motion, vk_temporal.h CaptureFlow): its captured
// triangles drawn again into the motion image. Each corner is 64 bytes in the capture: its clip position as the game's
// vertex stage made it (as dlss_capture.vert reads it: the game's clip space, y up, the depth Vulkan's), then its outputs
// at Locations 6, 8 and 10 (the ripples' UV, the flow map's UV and the foam mask's UV, xy). This frame's position is
// drawn, the frame before's goes to the fragment stage with that frame's jitter taken off, and the three UVs are
// interpolated for the flow.
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;   // (the cameras' block: the fragment stage's)
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Corners { vec4 c[]; };
layout(push_constant) uniform P {
    uint64_t now;          // (this frame's corners)
    uint64_t then;         // (the frame before's, the same corners)
    vec2 jitter_then;      // (the frame before's jitter, in the game's clip space)
    uint tolerance;        // (the fragment stage's)
    float k;               // (the fragment stage's, and the four after it)
    float foam_k;
    float foam_phase;
    float foam_reach;
    float foam_scale;
    uint face;             // (bit 0: the game's front face is clockwise; bit 1: it culls front faces; bit 2: back faces)
    float share_lo;        // (the fragment stage's, and the one after it)
    float share_hi;
} pc;
layout(location = 0) out vec4 before;
layout(location = 1) out vec2 uv_ripple;
layout(location = 2) out vec2 uv_flow;
layout(location = 3) out vec2 uv_foam;

void main() {
    const uint at = uint(gl_VertexIndex) * 4u;
    const vec4 c = Corners(pc.now).c[at];
    uv_ripple = Corners(pc.now).c[at + 1u].xy;
    uv_flow = Corners(pc.now).c[at + 2u].xy;
    uv_foam = Corners(pc.now).c[at + 3u].xy;
    const vec4 b = Corners(pc.then).c[at];
    before = vec4(b.xy - pc.jitter_then * b.w, b.z, b.w);
    gl_Position = vec4(c.x, -c.y, c.z, c.w);
}
