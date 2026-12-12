// The 32-lane subgroup pin (vk_draw.cpp pin_subgroup and pin_compute's call, cut) only where requiredSubgroupSize 32 times
// maxComputeWorkgroupSubgroups covers the workgroup (VUID-VkPipelineShaderStageCreateInfo-pNext-02756; no minimum in the spec).
#include <array>
#include "std_all.h"
#include "check.h"
#include "src_rules.h"
using VkShaderStageFlags = uint32_t;
using VkShaderStageFlagBits = uint32_t;
constexpr uint32_t VK_SHADER_STAGE_VERTEX_BIT = 1, VK_SHADER_STAGE_FRAGMENT_BIT = 16, VK_SHADER_STAGE_COMPUTE_BIT = 32,
                   VK_SHADER_STAGE_TASK_BIT_EXT = 64, VK_SHADER_STAGE_MESH_BIT_EXT = 128;
constexpr uint32_t VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT = 2;
constexpr int VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO = 1000225001;
struct VkPipelineShaderStageRequiredSubgroupSizeCreateInfo {
    int sType;
    void* pNext = nullptr;
    uint32_t requiredSubgroupSize = 0;
};
struct VkPipelineShaderStageCreateInfo {
    int sType = 0;
    const void* pNext = nullptr;
    uint32_t flags = 0;
    VkShaderStageFlagBits stage = 0;
};
struct VkComputePipelineCreateInfo {
    VkPipelineShaderStageCreateInfo stage;
};
struct {
    VkShaderStageFlags sg32_stages = 0;
    uint32_t max_workgroup_subgroups = 0;
    struct { bool computeFullSubgroups = true; } vk13;
    struct { struct { uint64_t minStorageBufferOffsetAlignment = 16; } limits; } props;
} dev;
struct Program {
    std::array<uint32_t, 3> workgroup{1, 1, 1};
};
#include "cut/subgroup_internal.inc"
#include "cut/pin_subgroup.inc"
static bool compute_pin_needed(const Program&) { return true; }   // (pin_compute's gate: its call is what is checked)
void call_0(Program& p, VkComputePipelineCreateInfo& ci) {
    auto& st = ci.stage;
#include "cut/pin_compute_call.inc"
}
using Call = void (*)(Program&, VkComputePipelineCreateInfo&);
const Call calls[] = {call_0};

/// A compute pipeline of this workgroup through each of the source's calls: pinned (with full subgroups or not) or left alone
void compute(const char* where, uint32_t x, uint32_t y, uint32_t z, bool pinned, bool full) {
    for (Call call : calls) {
        Program q;
        q.workgroup = {x, y, z};
        VkComputePipelineCreateInfo ci{};
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        CAPTURE(where);
        call(q, ci);
        CHECK((ci.stage.pNext != nullptr) == pinned);
        if (pinned) CHECK(static_cast<const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo*>(ci.stage.pNext)->requiredSubgroupSize == 32);
        CHECK(((ci.stage.flags & VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT) != 0) == full);
    }
}

/// A stage made without its workgroup (the graphics pipelines' stages and the mesh fallback's compute stages: pin_subgroup(si))
void stage(const char* where, VkShaderStageFlagBits bit, bool pinned) {
    VkPipelineShaderStageCreateInfo si{};
    si.stage = bit;
    CAPTURE(where);
    pin_subgroup(si);
    CHECK((si.pNext != nullptr) == pinned);
    CHECK(si.flags == 0);
}

TEST_CASE("a 32-lane pin only where 32-lane subgroups cover the workgroup (maxComputeWorkgroupSubgroups)") {
    dev.sg32_stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT;
    // 16 subgroups of 32 lanes: 512 invocations at most
    dev.max_workgroup_subgroups = 16;
    compute("1024 x 1 x 1, 16 subgroups", 1024, 1, 1, false, false);
    compute("32 x 8 x 4, 16 subgroups", 32, 8, 4, false, false);
    compute("512 x 1 x 1, 16 subgroups", 512, 1, 1, true, true);
    compute("64 x 4 x 2, 16 subgroups", 64, 4, 2, true, true);
    compute("48 x 1 x 1, 16 subgroups", 48, 1, 1, true, false);
    stage("mesh, 16 subgroups", VK_SHADER_STAGE_MESH_BIT_EXT, true);
    stage("task, 16 subgroups", VK_SHADER_STAGE_TASK_BIT_EXT, true);
    stage("fallback compute, 16 subgroups", VK_SHADER_STAGE_COMPUTE_BIT, true);
    stage("fragment not pinnable, 16 subgroups", VK_SHADER_STAGE_FRAGMENT_BIT, false);
    // one subgroup: 32 invocations; a task or mesh workgroup has up to 63 threads (a 6-bit field)
    dev.max_workgroup_subgroups = 1;
    stage("mesh, 1 subgroup", VK_SHADER_STAGE_MESH_BIT_EXT, false);
    stage("task, 1 subgroup", VK_SHADER_STAGE_TASK_BIT_EXT, false);
    stage("fallback compute, 1 subgroup", VK_SHADER_STAGE_COMPUTE_BIT, false);
    compute("32 x 1 x 1, 1 subgroup", 32, 1, 1, true, true);
    compute("16 x 2 x 2, 1 subgroup", 16, 2, 2, false, false);
    dev.sg32_stages |= VK_SHADER_STAGE_FRAGMENT_BIT;
    stage("fragment, 1 subgroup (no workgroup)", VK_SHADER_STAGE_FRAGMENT_BIT, true);
    // 32 subgroups: the guest's 1024 invocations
    dev.max_workgroup_subgroups = 32;
    compute("1024 x 1 x 1, 32 subgroups", 1024, 1, 1, true, true);
    CHECK(src_count(read_repo_file("gpu/vk/vk_draw.cpp"), "pin_subgroup(si);") == 2);
    src_lacks(read_repo_file("gpu/vk/vk_shader.cpp"), {"EmitSPIRV(profile_pinned(), rt, t->program, bindings)"});
    src_has_all(read_repo_file("gpu/vk/vk_main.cpp"), {"sc.maxComputeWorkgroupSubgroups"});
}
