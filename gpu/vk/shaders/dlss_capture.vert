#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
// (longshot, #1449) The motion capture (vk_temporal.cpp capture_motion): a captured draw's triangles drawn again into the
// motion image. Its corners' clip positions as the game's own vertex stage made them, this frame's and the frame before's,
// captured by transform feedback at the draw (vk_draw.cpp, vk_rt.h xfb_capture_begin): 16 bytes a corner, corner i of a
// frame the same vertex as corner i of the other. The positions are the game's clip space as its vertex stage writes them:
// y up, the depth already Vulkan's (0 to w); this frame's are drawn as they are (y turned down, as dlss_actor.vert does),
// the frame before's go to the fragment stage with that frame's jitter taken off (in the game's clip space, as cam.jitter).
layout(std430, binding = 0) readonly buffer Data { uint w[]; } data;   // (the cameras' block: the fragment stage's jitter, size)
layout(buffer_reference, std430, buffer_reference_align = 16) readonly buffer Clips { vec4 c[]; };
layout(push_constant) uniform P {
    uint64_t now;          // (this frame's clip positions: a vec4 a corner)
    uint64_t then;         // (the frame before's, the same corners)
    vec2 jitter_then;      // (the frame before's jitter, in the game's clip space)
    uint tolerance;        // (the fragment stage's)
    uint pad;
} pc;
layout(location = 0) out vec4 before;

void main() {
    const vec4 c = Clips(pc.now).c[gl_VertexIndex];
    const vec4 b = Clips(pc.then).c[gl_VertexIndex];
    before = vec4(b.xy - pc.jitter_then * b.w, b.z, b.w);
    gl_Position = vec4(c.x, -c.y, c.z, c.w);
}
