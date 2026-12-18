// #1449: a flow-map water's slide in the motion image (vk_temporal.cpp flow_phase_step; vk_temporal.h CaptureFlow). The
// game moves a layer's texture along the flow map by fract(rate x time): the phase's step from one frame to the next is
// rate x the time's step, modulo one cycle (a whole cycle is the cross-fade back where it was), the nearer way round. The
// river has two such layers, its ripples and its foam, each with a rate of its own.
// Also the push constants of shaders/dlss_flow.vert and .frag against FlowPush, the river's two sides (each draw culled
// as the game culls it) and the light rule (the slide by the surface's share of a pixel's light, from the scene's colour
// before the water's draws and after them: vk_temporal.h temporal_flow_under).
#include "check.h"
#include "source_text.h"
#include "capture_push.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "cut/capture_flow_phase_step.inc"
#include "cut/capture_flow_light_ready.inc"
#include "cut/capture_taken_already.inc"
#include "cut/capture_stale.inc"
#include "cut/capture_corners.inc"
#include "cut/capture_device_fit.inc"
#include "cut/capture_flow_push.inc"
;

// (stand-ins for capture_stages_unfit: a program's stages, each with what its translation says it writes)
struct Written {
    bool is_written;
};
struct StageInfo {
    bool stores_global_memory = false;
    std::vector<Written> storage_buffers_descriptors, image_buffer_descriptors, image_descriptors;
};
struct Stage {
    int nvn_stage;   // (0 vertex, 1 fragment, 2 to 4 tessellation and geometry)
    StageInfo info;
};
struct Program {
    std::vector<Stage> stages;
};
#include "cut/capture_stages_unfit.inc"

TEST_CASE("a flow layer's phase step is its rate x the time's step, the same when the time starts again") {
    // (Zora's River's ripples: rate 80, the time moves 1/1800 a frame at 30 fps)
    const float frame = 1.0f / 1800.0f;
    CHECK(flow_phase_step(80, 0.4f + frame, 0.4f) == doctest::Approx(80.0 / 1800.0).epsilon(2e-3));
    const float usual = flow_phase_step(80, 0.4f + frame, 0.4f);
    // (the time is a cycle of 1: 0.9998 to 0.00036 is the same step on, and the rate is a whole number, so the phase
    // goes on where it was. A step back was once taken for a reset and gave no slide for that frame)
    CHECK(flow_phase_step(80, 0.9998f + frame - 1.0f, 0.9998f) == doctest::Approx(usual).epsilon(2e-2));
    CHECK_MESSAGE((flow_phase_step(80, 0.9998f + frame - 1.0f, 0.9998f) > 0.03f), "the slide goes on when the time starts again");
    // (another layer of the same water, another rate: the foam's)
    CHECK(flow_phase_step(30, 0.4f + frame, 0.4f) == doctest::Approx(30.0 / 1800.0).epsilon(2e-3));
    // (a step of more than half a cycle is the cross-fade the nearer way round: 0.8 of a cycle on is 0.2 back)
    CHECK(flow_phase_step(80, 0.41f, 0.4f) == doctest::Approx(-0.2).epsilon(2e-2));
    CHECK(flow_phase_step(80, 0.4f, 0.4f + frame) == doctest::Approx(-usual).epsilon(2e-3));
}

TEST_CASE("a flow layer that does not slide: a time that stands, no rate, a time that is not a number") {
    CHECK(flow_phase_step(80, 0.4f, 0.4f) == 0.0f);
    CHECK(flow_phase_step(0, 0.5f, 0.4f) == 0.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (const float bad : {nan, inf, -inf}) {
        CAPTURE(bad);
        CHECK(flow_phase_step(80, bad, 0.4f) == 0.0f);
        CHECK(flow_phase_step(80, 0.4f, bad) == 0.0f);
        CHECK(flow_phase_step(bad, 0.5f, 0.4f) == 0.0f);
    }
}

TEST_CASE("the flow shaders' push constants are FlowPush's, and the foam layer is what the chain and the shader say") {
    // (std430: the two addresses, a vec2 at 16, a uint, five floats from 28, a uint, two floats; 64 with the tail's padding)
    CHECK(offsetof(FlowPush, now) == 0u);
    CHECK(offsetof(FlowPush, then) == 8u);
    CHECK(offsetof(FlowPush, jitter_then) == 16u);
    CHECK(offsetof(FlowPush, tolerance) == 24u);
    CHECK(offsetof(FlowPush, k) == 28u);
    CHECK(offsetof(FlowPush, foam_k) == 32u);
    CHECK(offsetof(FlowPush, foam_phase) == 36u);
    CHECK(offsetof(FlowPush, foam_reach) == 40u);
    CHECK(offsetof(FlowPush, foam_scale) == 44u);
    CHECK(offsetof(FlowPush, face) == 48u);
    CHECK(offsetof(FlowPush, share_lo) == 52u);
    CHECK(offsetof(FlowPush, share_hi) == 56u);
    CHECK(sizeof(FlowPush) == 64u);
    const std::vector<std::string> want = {"uint64_t now",    "uint64_t then",    "vec2 jitter_then", "uint tolerance",
                                           "float k",         "float foam_k",     "float foam_phase", "float foam_reach",
                                           "float foam_scale", "uint face",       "float share_lo",   "float share_hi"};
    for (const char* name : {"dlss_flow.vert", "dlss_flow.frag"}) {
        CAPTURE(name);
        CHECK(declarations(read_repo_file(std::string("gpu/vk/shaders/") + name), "uniform P {", "} pc;") == want);
    }
    // the chain: both layers' steps from the same two times; a water with no foam layer pushes a scale of 0 (FlowPush's
    // start) and the flow map at the mask's binding, and the shader then leaves every pixel the ripples' slide
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "const float dphase = flow_phase_step(c.fl.rate, c.fl.time, then_time);"));
    CHECK(src_has(chain, "dfoam = flow_phase_step(c.fl.foam_rate, c.fl.time, then_time);"));
    CHECK(src_has(chain, "f.foam = c.fl.foam.imageView ? c.fl.foam : c.fl.map"));
    const std::string frag = read_repo_file("gpu/vk/shaders/dlss_flow.frag");
    CHECK(src_has(frag, "if (pc.foam_scale != 0.0) {"));
    CHECK(src_has(frag, "slide = mix(slide, foam_slide, clamp(foam * 2.0, 0.0, 1.0));"));
    CHECK(src_has(frag, "px -= slide;"));
    // the mask is looked up before the first discard: its lookups take derivatives
    CHECK(src_at(frag, "textureGrad(foam_mask,") < src_at(frag, "discard;"));
    // the draw reads the foam's values with the ripples', and a foam it cannot read leaves the capture the ripples' alone
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "f.foam = *foam, f.foam_strength = fa, f.foam_rate = std::nearbyint(fb / fa * 0.4f), f.foam_scale = fs;"));
    CHECK(src_has(draw, "{0xffbbbce750243eb1ull, 19, 9, 81, 11, 76, 11, 78, 20, 11, 77, 11, 79, 11, 57},"));
}

TEST_CASE("the river's two sides: both programs are known and captured, and the side the game culls writes no motion") {
    // (the same meshes drawn twice with the corners in the other order, each with its material's own values: a pass with
    // no culling wrote the hidden side's values over the shown side's, a slide three times too large in the dark part)
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(draw, "{0xf308ffc6713fa5eaull, 19, 9, 81, 11, 76, 11, 78, 20, 11, 77, 11, 79, 11, 57},"));
    CHECK(src_has(chain, "ffbbbce750243eb1,f308ffc6713fa5ea\";"));
    CHECK(src_has(draw, "f.face = (s.poly.front == NVN_FRONT_FACE_CCW ? 0u : 1u) |"));
    CHECK(src_has(chain, "f.push.face = c.fl.face;"));
    const std::string frag = read_repo_file("gpu/vk/shaders/dlss_flow.frag");
    CHECK(src_has(frag, "const bool front = gl_FrontFacing == ((pc.face & 1u) == 0u);"));
    CHECK(src_has(frag, "if (front ? (pc.face & 2u) != 0u : (pc.face & 4u) != 0u) discard;"));
}

TEST_CASE("the light rule reads its two pictures only when both are this frame's") {
    CHECK(flow_light_ready(true, 7, 7, 7));
    CHECK_FALSE(flow_light_ready(false, 7, 7, 7));   // (a picture was not made)
    CHECK_FALSE(flow_light_ready(true, 6, 7, 7));    // (the one under the water is an earlier frame's)
    CHECK_FALSE(flow_light_ready(true, 7, 6, 7));    // (no draw came after the water's this frame: the one over it is old)
    CHECK_FALSE(flow_light_ready(true, 6, 6, 7));    // (the river was not drawn this frame)
    CHECK_FALSE(flow_light_ready(true, 0, 0, 0));    // (nothing kept yet)
}

TEST_CASE("the light rule: the slide by the surface's share of the light, none without this frame's pictures") {
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    // the chain: the ramp, and no slide at all when the pictures are not this frame's (the shader then reads neither)
    CHECK(src_has(chain, "constexpr float kFlowShareLo = 0.45f, kFlowShareHi = 0.55f;"));
    CHECK(src_has(chain, "f.push.share_lo = kFlowShareLo, f.push.share_hi = kFlowShareHi;"));
    CHECK(src_has(chain, "if (!light || !c.fl.lit) f.push.k = f.push.foam_k = 0.0f, f.push.share_lo = f.push.share_hi = 0.0f;"));
    // a water drawn into another target than the pictures' has no slide; the pictures are read only for a draw that has one
    CHECK(src_has(read_repo_file("gpu/vk/vk_draw.cpp"), "if (is_flow) flow.lit = at.n && at.color[0] && temporal_flow_lit(at.color[0], at.color_level[0], at.color_layer[0]);"));
    CHECK(src_has(chain, "const bool read = f.push.share_hi > 0.0f;"));
    // the copy is a linear blit: asked of the device for the target's format before it is recorded
    CHECK(src_at(chain, "!flow_light_blit(color->format) ?") < src_at(chain, "vkCmdBlitImage(cmd, color->image, color->layout, to.image"));
    // the two pictures are of one target, the second only after the first of the same frame
    CHECK(src_has(chain, "if (s.flow_under_frame != texture_frame_no() || !s.flow_tex || s.flow_gen != texture_destroy_generation()) return;"));
    CHECK(src_has(chain, "if (flow_light_keep(cmd, s.flow_over, s.flow_tex, s.flow_level, s.flow_layer)) s.flow_over_frame = s.flow_under_frame;"));
    // the shader: the share from the two pictures' luma, the ramp on both layers' slide, before the slide is taken off
    const std::string frag = read_repo_file("gpu/vk/shaders/dlss_flow.frag");
    CHECK(src_has(frag, "const float share = over > 1e-6 ? clamp(1.0 - under / over, 0.0, 1.0) : 0.0;"));
    CHECK(src_has(frag, "slide *= smoothstep(pc.share_lo, pc.share_hi, share);"));
    CHECK(src_at(frag, "slide = mix(slide, foam_slide,") < src_at(frag, "slide *= smoothstep("));
    CHECK(src_at(frag, "slide *= smoothstep(") < src_at(frag, "px -= slide;"));
    // the draw: the picture under the water before a flow water's draw, the one over it before the first other draw
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_at(draw, "temporal_flow_under(cmd, at.color[0], at.color_level[0], at.color_layer[0]))") < src_at(draw, "temporal_flow_over(cmd);"));
    // both before DLAA at the bloom's first draw: when the water's draws are the scene's last, that draw is the first other
    // one, and the upscale it starts must find the picture over the water
    CHECK(src_at(draw, "temporal_flow_over(cmd);") < src_at(draw, "temporal_pre_bloom(cmd, p.key"));
    // a picture that cannot be kept is not tried again at the frame's other draws (each try ends the pass)
    CHECK(src_has(chain, "if (s.flow_failed_frame == frame) return false;"));
}

TEST_CASE("a second upscale in one frame leaves the frame's captures what the next frame pairs with") {
    // (the engine evaluates a frame again after an evaluation that failed: nothing waits, the kept captures are this frame's)
    CHECK(capture_taken_already(true, 1, 7, 7));
    CHECK_FALSE(capture_taken_already(true, 1, 6, 7));    // (a frame with no captured draw: the kept ones are the frame before's)
    CHECK_FALSE(capture_taken_already(false, 1, 7, 7));   // (captures wait: they are taken)
    CHECK_FALSE(capture_taken_already(true, -1, 7, 7));   // (nothing kept yet)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_at(chain, "if (capture_taken_already(s.captures.empty(), s.captures_then.arena, s.captures_then.frame, texture_frame_no())) return 0;") <
          src_at(chain, "now.captures = std::move(s.captures);"));
}

TEST_CASE("captures of a frame with no upscale are not drawn as a later frame's") {
    // (frame 6 captured and did not upscale; frame 7 has no listed draw, so nothing dropped them before its upscale)
    CHECK(capture_stale(true, 6, 7));
    CHECK_FALSE(capture_stale(true, 7, 7));    // (this frame's)
    CHECK_FALSE(capture_stale(false, 6, 7));   // (none wait)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_at(chain, "if (capture_stale(!s.captures.empty(), s.captures_frame, texture_frame_no()))") <
          src_at(chain, "now.captures = std::move(s.captures);"));
}

TEST_CASE("a capture holds whole triangles for each instance, and no more corners than its room") {
    CHECK(capture_corners(654, 1) == 654u);
    CHECK(capture_corners(6, 3) == 18u);
    // (transform feedback leaves an incomplete triangle out, and the next instance's corners follow at once)
    CHECK(capture_corners(5, 2) == 6u);
    CHECK(capture_corners(2, 4) == 0u);
    CHECK(capture_corners(3, 0) == 3u);
    // (a product past 32 bits is not a small number of corners)
    CHECK(capture_corners(3 << 20, 1 << 12) == 0u);
    CHECK(capture_corners(3, 1431655766) == 0u);   // (3 x that is 2^32 + 2: 2 in 32 bits)
    CHECK(capture_corners(1 << 20, 1) == 1048575u);
    CHECK(capture_corners((1 << 20) + 3, 1) == 0u);
}

TEST_CASE("the capture does not need ray tracing: transform feedback is asked for and loaded apart from it") {
    const std::string scene = read_repo_file("gpu/vk/vk_rt_scene.cpp");
    const std::string ext = src_block(scene, "void scene_device_extensions(");
    CHECK(src_at(ext, "VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME") < src_at(ext, "if (const char* e = getenv(\"RX_VK_RT\"); e && atoi(e) == 0) return;"));
    const std::string feat = src_block(scene, "void scene_device_features(void**& tail) {");
    CHECK(src_at(feat, "if (xfb_asked) *tail = &f_xfb") < src_at(feat, "if (!asked) return;"));
    const std::string made = src_block(scene, "void scene_device_made() {");
    CHECK(src_at(made, "xfb_ok = vkCmdBindTransformFeedbackBuffersEXT && vkCmdBeginTransformFeedbackEXT && vkCmdEndTransformFeedbackEXT;") < src_at(made, "if (!asked) return;"));
    // (the captures are read by their buffer's address)
    CHECK(src_has(made, "if (xfb_asked && f_xfb.transformFeedback && dev.vk12.bufferDeviceAddress)"));
    // a listed program translated in this run keeps its vertex stage with ray tracing off too
    const std::string kept = src_block(scene, "void scene_program_translated(");
    CHECK(src_has(kept, "if (!tracing && !listed) return;"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_progcache.cpp"), "\n    rt::scene_program_translated(p, spirv);\n"));
}

TEST_CASE("the capture's pass is ordered after actor motion's, and only fit programs are drawn again") {
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    const std::string pass = src_block(chain, "int capture_motion(VkCommandBuffer cmd");
    CHECK(src_at(pass, "VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);") < src_at(pass, "vkCmdBeginRendering(cmd, &ri);"));
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "d.count >= 3 && corners && !unfit &&"));
}

TEST_CASE("a program is drawn again for its capture only when the second draw changes nothing") {
    const auto why = [](std::vector<Stage> stages) {
        const char* w = capture_stages_unfit(Program{std::move(stages)});
        return std::string(w ? w : "");
    };
    const Stage vertex{0, {}}, fragment{1, {}};
    CHECK(why({vertex, fragment}) == "");
    CHECK(why({vertex}) == "");   // (a depth-only draw)
    // (nothing is rasterized in the second draw: what a fragment stage writes is written once)
    StageInfo writes;
    writes.stores_global_memory = true;
    writes.storage_buffers_descriptors = {{true}}, writes.image_buffer_descriptors = {{true}}, writes.image_descriptors = {{true}};
    CHECK(why({vertex, Stage{1, writes}}) == "");
    // (buffers and images a vertex stage only reads)
    StageInfo reads;
    reads.storage_buffers_descriptors = {{false}, {false}}, reads.image_buffer_descriptors = {{false}}, reads.image_descriptors = {{false}};
    CHECK(why({Stage{0, reads}, fragment}) == "");
    // each kind of write in the vertex stage would be made twice
    StageInfo by_address, storage, texels, image;
    by_address.stores_global_memory = true;
    storage.storage_buffers_descriptors = {{false}, {true}};
    texels.image_buffer_descriptors = {{true}};
    image.image_descriptors = {{false}, {true}};
    CHECK(why({Stage{0, by_address}, fragment}) == "its vertex stage writes memory by its address");
    CHECK(why({Stage{0, storage}, fragment}) == "its vertex stage writes a storage buffer");
    CHECK(why({Stage{0, texels}, fragment}) == "its vertex stage writes a texel buffer");
    CHECK(why({Stage{0, image}, fragment}) == "its vertex stage writes an image");
    // the stages after the vertex stage give other positions than its copy captures
    for (int nvn = 2; nvn <= 4; nvn++) CHECK(why({vertex, Stage{nvn, {}}, fragment}) == "a tessellation or geometry stage");
    // no vertex stage: no copy to capture with
    CHECK(why({fragment}) == "no vertex stage");
    CHECK(why({Stage{5, {}}}) == "no vertex stage");
    CHECK(why({}) == "no vertex stage");
}

TEST_CASE("no capture is recorded on a device that cannot draw it") {
    CHECK(capture_device_fit(true, true, true));
    CHECK_FALSE(capture_device_fit(false, true, true));   // (no transform feedback)
    CHECK_FALSE(capture_device_fit(true, false, true));   // (the corners are read by their buffer's address)
    CHECK_FALSE(capture_device_fit(true, true, false));   // (the addresses are 64-bit integers in the shaders)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(src_block(chain, "bool temporal_capture_on() {"),
                  "capture_device_fit(rt::xfb_available(), dev.vk12.bufferDeviceAddress, dev.features.shaderInt64);"));
    // (the pipelines that draw a capture are refused by the same two features)
    CHECK(src_has(src_block(chain, "bool make_actor_pipeline() {"), "if (!dev.vk12.bufferDeviceAddress || !f.features.shaderInt64) {"));
}
