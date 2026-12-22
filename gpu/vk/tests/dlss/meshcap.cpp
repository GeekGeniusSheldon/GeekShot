// #1449: the mesh capture (gpu/vk/dlss_meshcap.h; mesh_capture_spirv.h; vk_temporal.cpp meshcap_motion). A mesh program
// whose corners move by its own rule each frame (the decorative short blades) is drawn twice more after the game's draw,
// run A with this frame's c4 and c5 and run B with the frame before's, into an arena whose layout the draw recording,
// the patched modules and the upscale's shaders all take from dlss_meshcap.h. Here: that layout, the runs' parameters,
// the upscale's push constants against its shaders, and the places the chain and the draw recording hang it on.
#include "check.h"
#include "source_text.h"
#include "capture_push.h"
#include "dlss_meshcap.h"
#include "mesh_capture_spirv.h"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace dlss_meshcap;

TEST_CASE("the arena: the draw arguments, two counters, the trash, the map, run A's slots, run B's slots, in that order") {
    const Layout l = layout(4096, 8192);
    CHECK(kInstances == kDrawArgs + 1);  // (the draw's instance count, written by the count pass)
    CHECK(kCounterA != kInstances);      // (run A's counter is not it: it can pass max_slots)
    CHECK(kCounterA >= kStats + kStatWords);
    CHECK(kCounterA < kTrash);
    CHECK(kCounterB > kDrawArgs + 3);    // (run B's is past the draw arguments)
    CHECK(kCounterB < kTrash);
    CHECK(l.map == kTrash + kTrashWords);
    CHECK(l.slots_a == l.map + 4096 * kMeshPerTask);
    CHECK(l.slots_b == l.slots_a + 8192 * kSlotWordsA);
    CHECK(l.words == (uint64_t)l.slots_b + 8192ull * kSlotWordsB);
    CHECK(kSlotWordsA == 4 + 96 * 4 + 96);
    CHECK(kSlotWordsB == 4 + 96 * 4);
    CHECK(kVerticesPerSlot == 288);
    CHECK(kLayout.words * 4 < (64ull << 20));
    // (a workgroup with no slot writes its header, corners and indices from the trash's start: they stay in it)
    CHECK(kTrash + kSlotWordsA <= kTrash + kTrashWords);
    CHECK(mesh_capture_spirv::kSlotHead == kHead);
    CHECK(mesh_capture_spirv::kCorners == kCorners);
    CHECK(mesh_capture_spirv::kMeshPerTask == kMeshPerTask);
}

TEST_CASE("the runs' parameters: run A counts in the draw arguments and keeps the indices, run B writes the map") {
    const Params a = params(kLayout, false), b = params(kLayout, true);
    CHECK(a.run == 0);
    CHECK(b.run == 1);
    CHECK(a.counter == kCounterA);
    CHECK(b.counter == kCounterB);
    CHECK(a.slots_at == kLayout.slots_a);
    CHECK(b.slots_at == kLayout.slots_b);
    CHECK(a.slot_words == kSlotWordsA);
    CHECK(b.slot_words == kSlotWordsB);
    CHECK(a.map_write == 0);
    CHECK(b.map_write == 1);
    CHECK(a.map_at == kLayout.map);
    CHECK(a.trash == kTrash);
    CHECK(a.max_slots == kLayout.max_slots);
    CHECK(a.max_tasks == kLayout.max_tasks);
    // (the patch reads them as nine words in this order: mesh_capture_spirv.h's kRun ... kTrash)
    CHECK(offsetof(Params, run) == 0);
    CHECK(offsetof(Params, max_slots) == 4);
    CHECK(offsetof(Params, max_tasks) == 8);
    CHECK(offsetof(Params, slots_at) == 12);
    CHECK(offsetof(Params, slot_words) == 16);
    CHECK(offsetof(Params, counter) == 20);
    CHECK(offsetof(Params, map_write) == 24);
    CHECK(offsetof(Params, map_at) == 28);
    CHECK(offsetof(Params, trash) == 32);
    const std::string patch = read_repo_file("gpu/vk/mesh_capture_spirv.h");
    CHECK(src_has(patch, "enum { kRun, kMaxSlots, kMaxTasks, kSlotsAt, kSlotWords, kCounter, kMapWrite, kMapAt, kTrash };"));
}

TEST_CASE("the upscale's push constants are dlss_meshcap::Push's, and its slots are the arena's") {
    CHECK(offsetof(Push, reproject) == 0u);
    CHECK(offsetof(Push, arena) == 64u);
    CHECK(offsetof(Push, slots_a) == 72u);
    CHECK(offsetof(Push, slots_b) == 76u);
    CHECK(offsetof(Push, map) == 80u);
    CHECK(offsetof(Push, tolerance) == 84u);
    CHECK(offsetof(Push, show) == 88u);
    CHECK(sizeof(Push) == 96u);
    const std::vector<std::string> want = {"mat4 reproject", "uint64_t arena", "uint slots_a, slots_b, map, tolerance",
                                           "uint show", "float limit"};
    for (const char* name : {"dlss_meshcap.vert", "dlss_meshcap.frag"}) {
        CAPTURE(name);
        CHECK(declarations(read_repo_file(std::string("gpu/vk/shaders/") + name), "uniform P {", "} pc;") == want);
    }
    const std::string vert = read_repo_file("gpu/vk/shaders/dlss_meshcap.vert");
    // (the reprojection is written by rows, dlss_math.h reprojection: the shaders read it so, as dlss_prep.comp does. Read
    // by columns the moss's motion pointed to the wrong place: PM, 2026-12-13, "shifted to the wrong spot and stuck there")
    for (const char* name : {"dlss_meshcap.vert", "dlss_meshcap.frag", "dlss_prep.comp"}) {
        CAPTURE(name);
        CHECK(src_has(read_repo_file(std::string("gpu/vk/shaders/") + name), "layout(push_constant, row_major) uniform P {"));
    }
    CHECK(src_has(vert, "const uint kHead = 4u, kCorners = 96u, kSlotWordsA = kHead + kCorners * 5u, kSlotWordsB = kHead + kCorners * 4u;"));
    CHECK(kSlotWordsA == kHead + kCorners * 5);
    // (run B's corner back to the game's depth before the reprojection: the mesh stage wrote (z + w) / 2)
    CHECK(src_has(vert, "before = pc.reproject * vec4(then.xy, then.z * 2.0 - then.w, then.w);"));
    CHECK(src_has(vert, "gl_Position = vec4(now.x, -now.y, now.z, now.w);"));
}

TEST_CASE("the counts: after run B's counter, before the trash; their shader's push constants and words are the header's") {
    CHECK(kStats == kCounterB + 1);
    CHECK(kStats + kStatWords <= kTrash);
    CHECK(offsetof(CountPush, arena) == 0u);
    CHECK(offsetof(CountPush, slots_a) == 8u);
    CHECK(offsetof(CountPush, max_slots) == 20u);
    CHECK(offsetof(CountPush, half_w) == 24u);
    CHECK(offsetof(CountPush, limit) == 32u);
    CHECK(sizeof(CountPush) == 40u);
    const std::string count = read_repo_file("gpu/vk/shaders/dlss_meshcap_count.comp");
    CHECK(declarations(count, "uniform P {", "} pc;") ==
          std::vector<std::string>{"uint64_t arena", "uint slots_a, slots_b, map, max_slots", "float half_w, half_h", "float limit", "uint pad"});
    CHECK(src_has(count, "const uint kStats = 5u;"));
    CHECK(src_has(count, "const uint kInstances = 1u, kCounterA = 14u;"));
    CHECK(kInstances == 1u);
    CHECK(kCounterA == 14u);
    CHECK(src_has(count, "const uint kHead = 4u, kCorners = 96u, kSlotWordsA = kHead + kCorners * 5u, kSlotWordsB = kHead + kCorners * 4u;"));
}

TEST_CASE("the copies of c4 and c5 and their sets: a ring as long as the chain's other host rings") {
    // (the chain's host rings are six: what a frame wrote stays as it is while later() could still free it)
    CHECK(kRing == 6);
    // (a frame's slot, and the frame before's, which its run B reads: never the same, and the frame before's is the
    // slot that frame wrote)
    for (uint64_t f = 1; f < 40; f++) {
        CHECK(ring_of(f) < kRing);
        CHECK(ring_before(f) != ring_of(f));
        CHECK(ring_before(f) == ring_of(f - 1));
    }
    // (a slot is written again only kRing frames on: a frame that reads it is then that many frames old)
    for (uint64_t f = 0; f < 40; f++)
        for (uint64_t g = f + 1; g < f + kRing; g++) CHECK(ring_of(g) != ring_of(f));
    // (the chain keeps that many copies and sets, and takes the slots from here)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "VkDescriptorSet meshcap_sets[dlss_meshcap::kRing][2]{};"));
    CHECK(src_has(chain, "Upload meshcap_copies[dlss_meshcap::kRing];"));
    CHECK(src_has(chain, "constexpr uint32_t kSets = dlss_meshcap::kRing * 2;"));
    CHECK(src_has(chain, "const int ring = (int)dlss_meshcap::ring_of(frame), was = (int)dlss_meshcap::ring_before(frame), at = (int)(frame & 1);"));
}

TEST_CASE("the upscale draws no more slots than the arena has, and reads nothing outside it (BeanBot F2)") {
    // (a workgroup counts in run A's counter whether a slot was left for it or not: the draw takes it held to max_slots)
    CHECK(instances(0, 8192) == 0u);
    CHECK(instances(300, 8192) == 300u);
    CHECK(instances(8192, 8192) == 8192u);
    CHECK(instances(20000, 8192) == 8192u);
    static_assert(instances(9000, kLayout.max_slots) == kLayout.max_slots);
    // (the count pass writes it from run A's counter, invocation 0 alone; it runs before the draw, with a barrier for
    // the draw's indirect read)
    const std::string count = read_repo_file("gpu/vk/shaders/dlss_meshcap_count.comp");
    CHECK(src_has(count, "const uint slots = min(a.w[kCounterA], pc.max_slots);"));
    CHECK(src_has(count, "if (i == 0u) a.w[kInstances] = slots;"));
    CHECK(src_has(count, "if (key >= pc.slots_a - pc.map) {"));
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    const size_t pass = src_at(chain, "vkCmdDispatch(cmd, (dlss_meshcap::kLayout.max_slots + 63) / 64, 1, 1);");
    const size_t barrier = chain.find("VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);", pass);
    const size_t draw = chain.find("vkCmdDrawIndirect(cmd, s.meshcap_arenas[at].buffer, dlss_meshcap::kDrawArgs * 4, 1,", pass);
    REQUIRE(pass != std::string::npos);
    CHECK(barrier < draw);
    CHECK(draw != std::string::npos);
    // (the upscale's shader bounds the instance, the key and the partner by the arena's layout)
    const std::string vert = read_repo_file("gpu/vk/shaders/dlss_meshcap.vert");
    CHECK(src_has(vert, "const uint max_slots = (pc.slots_b - pc.slots_a) / kSlotWordsA, map_size = pc.slots_a - pc.map;"));
    CHECK(src_has(vert, "if (uint(gl_InstanceIndex) >= max_slots) return;"));
    CHECK(src_has(vert, "if (tri >= min(primitives, kCorners) || key >= map_size) return;"));
    CHECK(src_has(vert, "if (b1 == 0u || b1 > max_slots) return;"));
    CHECK((kLayout.slots_b - kLayout.slots_a) / kSlotWordsA == kLayout.max_slots);
    CHECK(kLayout.slots_a - kLayout.map == kLayout.max_tasks * kMeshPerTask);
}

TEST_CASE("the runs are drawn only when the engine's history is the frame just before (BeanBot F6)") {
    CHECK(history_fits(true, 41, 42));
    CHECK(!history_fits(true, 40, 42));   // (an upscale left out: history two frames old, run B's constants one)
    CHECK(!history_fits(false, 41, 42));
    CHECK(!history_fits(true, 0, 1));
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (used && dlss_meshcap::history_fits(history, last, frame) && dlss_math::reprojection(cam.current, before, reproject)) {"));
}

TEST_CASE("the copies of c4 and c5 hold the default program's whole c4, at offsets a uniform buffer may take") {
    // (the game binds the short blades' c4 with 16,960 bytes; copies of 16 KB cut its last 576, read as zeros)
    CHECK(dlss_meshcap::kCopyBytes >= 16960u);
    CHECK(dlss_meshcap::kCopyBytes % 256u == 0);   // (c5's copy and the parameters follow it: 256-byte offsets)
    CHECK(dlss_meshcap::kCopyBytes <= 65536u);     // (the translator's own constant buffers are 64 KB ranges)
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "if (u.size > dlss_meshcap::kCopyBytes) {   // (the copy holds the first kCopyBytes: a read past them is of something else)"));
    // (and such a draw is not captured (BeanBot F21): the log, then out, before the copies are read)
    CHECK(src_has(draw, "(unsigned)dlss_meshcap::kCopyBytes);\n            return;\n        }\n        if (!u.addr || !n) return;"));
    // (the copies are bound as uniform blocks of kCopyBytes: a device that binds less gets no capture (the fresh review 2))
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (dev.props.limits.maxUniformBufferRange < dlss_meshcap::kCopyBytes) return no("));
}

TEST_CASE("a frame's later draws of a captured program are counted in the status line (HumanBean's review)") {
    // (one program's draw is captured a frame; were the short blades drawn in more batches, the later ones would keep the
    // camera's motion: the status line says how many)
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "if (s.meshcap_taken_frame == frame) return s.meshcap_later++, false;"));
    CHECK(src_has(chain, "%llu later draws of a frame not captured "));
    CHECK(src_has(chain, "s.meshcap_dirty = s.meshcap_later = 0;"));
}

TEST_CASE("the review's corrections in the chain and the draw recording (BeanBot F1, F4, F7, F8 on #4044)") {
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp"), draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string make = src_block(chain, "bool make_meshcap(State& s) {");
    // (F1) the arena is a transfer source: its first words are copied out for the status line
    CHECK(src_has(make, "VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |"));
    CHECK(src_has(chain, "vkCmdCopyBuffer(cmd, s.meshcap_arenas[at].buffer, h.buffer, 1, &region);"));
    // (F8) a failure part way lets go of what was made: the arenas, the copies, the pool, the layouts, the pipelines
    const size_t no = src_at(make, "const auto no = [&](const char* why) {"), said = make.find("the captured programs keep the motion under them", no);
    REQUIRE(no != std::string::npos);
    for (const char* gone : {"if (a.buffer) destroy_buffer(a.buffer, a.memory), a = {};", "if (c.buffer) destroy_buffer(c.buffer, c.memory), c = {};",
                             "vkDestroyDescriptorPool(dev.device, s.meshcap_pool, nullptr)", "set(s.meshcap_set);",
                             "pipe(s.meshcap_draw), layout(s.meshcap_layout), set(s.meshcap_draw_set);",
                             "pipe(s.meshcap_count), layout(s.meshcap_count_layout), set(s.meshcap_count_set);"}) {
        const size_t at = make.find(gone, no);
        CHECK(at != std::string::npos);
        CHECK(at < said);
    }
    // (F4) the mesh patch is given the lanes a subgroup is known to hold: 32 where the stage is pinned, a fixed size, else 0
    const std::string lanes = src_block(draw, "static uint32_t mesh_capture_lanes() {");
    CHECK(src_has(lanes, "constexpr VkSubgroupFeatureFlags kNeeds = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT;"));
    CHECK(src_has(lanes, "if (!(dev.subgroup_stages & VK_SHADER_STAGE_MESH_BIT_EXT) || (dev.subgroup_ops & kNeeds) != kNeeds) return 0;"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_main.cpp"), "dev.subgroup_ops = sg.supportedOperations;"));
    CHECK(src_has(lanes, "if (pins_32(VK_SHADER_STAGE_MESH_BIT_EXT)) return 32;"));
    CHECK(src_has(draw, "mesh_capture_spirv::patch_mesh(code, patched, &no, mesh_capture_lanes())"));
    // (F7) a program translated in this run keeps its stages for its copy; one whose code is not to be had yet is
    // tried again, not refused for good
    const std::string variant = src_block(draw, "static Program* mesh_capture_variant(const Program& plain) {");
    CHECK(src_at(variant, "temporal_meshcap_stage_code(plain.key, plain.variant, k, code)") < src_at(variant, "program_cache_stage_code(plain, k, code)"));
    CHECK(src_at(variant, "retry_at[id] = frame + kRetry;") < src_at(variant, "std::unique_ptr<Program>& slot = made[id];"));
    CHECK(src_has(read_repo_file("gpu/vk/vk_rt_scene.cpp"),
                  "if (p.mesh && !p.fallback && spirv.size() == p.stages.size()) temporal_meshcap_translated(p.key, p.variant, spirv);"));
    CHECK(src_has(chain, "if (!temporal_meshcap_program(key)) return;"));
    // (and one read from the program cache keeps them too: a compressed record without the shader store has no place to
    // read them again (BeanBot F7, second review))
    const std::string cache = read_repo_file("gpu/vk/vk_progcache.cpp");
    const std::string read = src_block(cache, "void program_cache_read(");
    CHECK(src_has(read, "const bool keep_code = temporal_meshcap_program(key);"));
    CHECK(src_at(read, "if (keep_code) kept_code.push_back(spirv);") < src_at(read, "st.module = make_module(spirv, key, nullptr);"));
    CHECK(src_has(read, "if (keep_code && kept_code.size() == p->stages.size()) temporal_meshcap_translated(key, p->variant, kept_code);"));
    for (const char* stand_in : {"gpu/vk/tests/memory/model_progcache.h", "gpu/vk/tests/pipeline/state_list_give_back.cpp"})
        CHECK(src_has(read_repo_file(stand_in), "temporal_meshcap_translated(uint64_t, uint64_t, const std::vector<std::vector<uint32_t>>&) {}"));
}

TEST_CASE("the guard's limit: RX_VK_DLSS_MESHCAP_LIMIT in render pixels, else 6") {
    CHECK(limit_of(nullptr) == kLimit);
    CHECK(limit_of("") == kLimit);
    CHECK(limit_of("2.5") == 2.5f);
    CHECK(limit_of("0") == kLimit);
    CHECK(limit_of("-3") == kLimit);
    CHECK(limit_of("6px") == kLimit);
    CHECK(kLimit == 6.0f);
}

TEST_CASE("a program's runs: listed, native mesh shaders, one draw, into the scene's depth") {
    CHECK(wanted(true, false, true, true));
    CHECK(!wanted(false, false, true, true));
    CHECK(!wanted(true, true, true, true));    // (the compute fallback: no task or mesh stage to patch)
    CHECK(!wanted(true, false, false, true));  // (several draws: their tasks' numbers start again in each)
    CHECK(!wanted(true, false, true, false));
    CHECK(std::string(kDefault) == "8a8304edb7bdf4bf");
}

TEST_CASE("the chain and the draw recording hang the mesh capture where the others are") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "const int meshed = meshcap_motion(cmd, cam, previous, rw, rh, dview, motion, fg_last);"));
    // (each path gives the frame its history is from, as to turf_motion)
    // (in the engines' path, after the turf's: the first is frame generation's inputs' path)
    const size_t turf = src_at(chain, "const int turfed = turf_motion(cmd, cam, previous, rw, rh, dview, motion, seen);");
    CHECK(chain.find("const int meshed = meshcap_motion(cmd, cam, previous, rw, rh, dview, motion, seen);", turf) != std::string::npos);
    CHECK(src_has(chain, "if (show_motion && (actors || captured || turfed || meshed)) {"));
    // (both of the indirect mesh draws' calls are followed by the runs, by the game's own program and not its lit variant, which no
    // program cache has)
    CHECK(src_has(draw, "const Program& looked = lit_pipe && !seg ? *unlit : p;"));
    size_t n = 0;
    const std::string call = "mesh_capture_after(cmd, looked, s, at, topo, d, [&](VkCommandBuffer c) {";
    for (size_t at = draw.find(call); at != std::string::npos; at = draw.find(call, at + 1)) n++;
    CHECK(n == 2);
    // (the copy's layout has set 1 after the program's own, and only there: a copy with another set 1 is not drawn with)
    CHECK(src_has(draw, "if (rt_set_count == mesh_capture_spirv::kSet) rt_sets[rt_set_count++] = temporal_meshcap_set_layout();"));
    CHECK(mesh_capture_spirv::kSet == 1);
    // (a copy whose layout was not made lets its modules go)
    const size_t refused = src_at(draw, "its layout with set 1 not made");
    REQUIRE(refused != std::string::npos);
    const size_t let_go = draw.rfind("vkDestroyShaderModule(dev.device, st.module, nullptr), st.module = VK_NULL_HANDLE;", refused),
                 failed = draw.rfind("if (!v->layout || v->failed) {", refused);
    REQUIRE(let_go != std::string::npos);
    REQUIRE(failed != std::string::npos);
    CHECK(let_go > failed);
    // (run A before run B: B reads the frame before's c4 and c5)
    const size_t a = src_at(draw, "mesh_capture_spirv::kSet, 1, &a, 0, nullptr);"), b = src_at(draw, "mesh_capture_spirv::kSet, 1, &b, 0, nullptr);");
    REQUIRE(a != std::string::npos);
    CHECK(a < b);
}
