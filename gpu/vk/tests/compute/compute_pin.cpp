// Which game compute programs are held to 32 lanes (gpu/vk/compute_pin.h): on Mesa's Intel driver a pinned SIMD32 compile
// took minutes and gigabytes, so only programs that can tell their lanes keep it; and the programs too big for it are not
// built. The rule, and the source: every game compute pipeline pins through pin_compute, from the program's record.
#include "check.h"
#include "gpu/vk/compute_pin.h"
#include <cstdio>
using namespace compute_pin;
static Uses with(void (*set)(Uses&)) { Uses u; u.invocations = 128; set(u); return u; }
TEST_CASE("which compute programs keep their 32-lane pin, and which are too big") {
    const Mode lanes = mode_for(true, nullptr);
    CHECK_MESSAGE((lanes == Mode::Lanes), "Mesa's Intel driver: lanes by default");
    CHECK_MESSAGE((mode_for(false, nullptr) == Mode::All), "other drivers: every program pinned, as before");
    CHECK_MESSAGE((mode_for(false, "lanes") == Mode::Lanes && mode_for(true, "all") == Mode::All), "RX_VK_COMPUTE_PIN over the default");
    CHECK_MESSAGE((mode_for(true, "yes") == Mode::Lanes && mode_for(false, "") == Mode::All), "any other text: the default");
    Uses plain; plain.invocations = 128;
    CHECK_MESSAGE((!needed(lanes, true, plain)), "nothing that tells the lanes: not pinned");
    CHECK_MESSAGE((needed(Mode::All, true, plain)), "all: pinned");
    CHECK_MESSAGE((needed(lanes, false, plain)), "no stage to read: pinned");
    void (*flags[])(Uses&) = {[](Uses& u) { u.vote = true; }, [](Uses& u) { u.mask = true; },
                              [](Uses& u) { u.invocation_id = true; }, [](Uses& u) { u.shuffles = true; },
                              [](Uses& u) { u.quad_shuffles = true; }, [](Uses& u) { u.matrix = true; },
                              [](Uses& u) { u.fswzadd = true; }};
    for (auto set : flags) CHECK_MESSAGE((needed(lanes, true, with(set)) && sees_lanes_ops(with(set))), "a subgroup flag keeps the pin");
    Uses shared = plain; shared.shared_memory = 1536;
    CHECK_MESSAGE((!needed(lanes, true, shared)), "shared memory in a workgroup of 128: its barriers order it, not pinned");
    shared.invocations = 32;
    CHECK_MESSAGE((needed(lanes, true, shared)), "shared memory in one warp: pinned");
    shared.invocations = 8;
    CHECK_MESSAGE((needed(lanes, true, shared) && !sees_lanes_ops(shared)), "shared memory in less than a warp: pinned, for its memory");
    Uses one_warp = plain; one_warp.invocations = 32;
    CHECK_MESSAGE((!needed(lanes, true, one_warp)), "one warp without shared memory: not pinned");
    CHECK_MESSAGE((too_big(true, true, 12329, kIntelPhiLimit)), "045df6f2e27d05e6 (12,329 phis, pinned, Mesa Intel): not built");
    CHECK_MESSAGE((!too_big(true, true, 2643, kIntelPhiLimit)), "the biggest of the others (2,643 phis): built");
    CHECK_MESSAGE((!too_big(true, true, kIntelPhiLimit, kIntelPhiLimit)), "at the limit: built");
    CHECK_MESSAGE((!too_big(true, false, 12329, kIntelPhiLimit)), "at the lanes the driver chooses: built");
    CHECK_MESSAGE((!too_big(false, true, 12329, kIntelPhiLimit)), "another driver: built");
    CHECK_MESSAGE((!too_big(true, true, 80000, 0)), "limit 0: none left out");
    CHECK_MESSAGE((kIntelPhiLimit > 2643 * 2 && kIntelPhiLimit * 2 < 12329), "the limit sits between the measured programs");
}
#include "source_text.h"

TEST_CASE("every game compute pipeline pins through the rule, from the program's record") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string needed = src_block(draw, "bool compute_pin_needed(const Program& p) {");
    CHECK(src_has(needed, "dev.driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA"));
    CHECK(src_has(needed, "setting_word(settings_start().compute_pin, {nullptr, \"all\", \"lanes\"})"));
    CHECK(src_has(needed, "compute_program_uses(p, p.stages[0])"));
    const std::string uses = src_block(draw, "compute_pin::Uses compute_stage_uses(const Stage& st, uint32_t shared_memory) {");
    for (const char* flag : {"uses_subgroup_vote", "uses_subgroup_mask", "uses_subgroup_invocation_id", "uses_subgroup_shuffles",
                             "uses_quad_shuffles", "uses_cooperative_matrix", "uses_fswzadd"}) {
        CAPTURE(flag);
        CHECK(src_has(uses, std::string("st.info.") + flag));
    }
    CHECK(src_has(src_block(draw, "compute_pin::Uses compute_program_uses("), "p.workgroup[0] * p.workgroup[1] * p.workgroup[2]"));
    CHECK(src_has(src_block(draw, "void pin_compute(VkPipelineShaderStageCreateInfo& st, const Program& p) {"),
                  "if (compute_pin_needed(p)) pin_subgroup(st, p.workgroup[0], uint64_t(p.workgroup[0]) * p.workgroup[1] * p.workgroup[2]);"));
    const std::string info = src_block(draw, "VkComputePipelineCreateInfo compute_pipeline_info(const Program& q, bool noopt) {");
    CHECK(src_has(info, "pin_compute(ci.stage, q);"));
    CHECK(!src_has(info, "pin_subgroup("));
    CHECK_MESSAGE(!src_has(draw, "pin_subgroup(ci.stage"), "a compute pipeline pinned with pin_subgroup directly");
    const std::string prepare = src_block(draw, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background, bool refresh_states) {");
    CHECK(src_has(prepare, "const VkComputePipelineCreateInfo ci = compute_pipeline_info(p, true);"));
    CHECK_MESSAGE(!src_has(needed, "spirv"), "the pin reads the SPIR-V");
    CHECK_MESSAGE(!src_has(uses, "spirv"), "the pin reads the SPIR-V");
    // (programs too big for Mesa Intel's compiler held to 32 lanes: refused at the turn, before the gate)
    CHECK(src_has(src_block(draw, "void compute_describe(const Program& p, const Stage& st) {"), "compute_described.phis = st.phis;"));
    const std::string refused = src_block(draw, "bool compute_refused(const ComputeDescribed& d, bool pinned) {");
    for (const char* needle : {"if (d.fallback ||",
                               "compute_pin::too_big(dev.driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, pinned, d.phis, limit)",
                               "setting_number(settings_start().compute_phi_limit, 1)", "fallback_size::parse_limit(e, v)"}) {
        CAPTURE(needle);
        CHECK(src_has(refused, needle));
    }
    // (Mesa Intel's spilling rate: set before the instance, on Linux, never over the player's own value)
    const std::string main_src = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string rate = "setenv(\"shader_spilling_rate\", \"2\", 0);";
    CHECK(src_count(main_src, rate) == 1);
    const size_t r = src_at(main_src, rate);
    CHECK(r < src_at(main_src, "vkCreateInstance(&ci, nullptr, &dev.instance)"));
    CHECK_MESSAGE(main_src.rfind("#ifndef _WIN32", r) > main_src.rfind("#endif", r), "the spilling rate is set outside the Linux build");
    const std::string turn = src_block(draw, "struct ComputeTurn {");
    const std::string refuse = "if (gate && compute_refused(compute_described, compute_pinned(ci))) gate = nullptr, stopped = true;";
    CHECK(src_at(turn, refuse) < src_at(turn, "gate->enter("));
    CHECK(src_has(src_block(draw, "VkResult cached_compute("), "if (!turn.ok()) return *pl = VK_NULL_HANDLE,"));
    CHECK(src_has(prepare, "if (turn.ok()) {\n                const Tagged tagged(compute_tag(p));"));   // (longshot: warm_variant's compile, through the worker caches)
}
