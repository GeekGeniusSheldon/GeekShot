// The stage subgroup widths (vk_shader.cpp make_profile/profile, vk_internal.h pins_32/storage_binding_align), the
// 32-lane partitions, AMD's fragment shuffle fallback (emit_spirv_warp.cpp) and the translation cache's stamp, per device.
// Each device runs in a fresh process (fork): the real profiles are cached once for the selected GPU.
#include "check.h"

#include "std_all.h"
#include <cassert>
#include <unistd.h>
#include <sys/wait.h>
#include "shader_recompiler/profile.h"
#include "shader_recompiler/stage.h"

enum VkShaderStageFlagBits : uint32_t {
    VK_SHADER_STAGE_VERTEX_BIT = 1,
    VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT = 2,
    VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT = 4,
    VK_SHADER_STAGE_GEOMETRY_BIT = 8,
    VK_SHADER_STAGE_FRAGMENT_BIT = 16,
    VK_SHADER_STAGE_COMPUTE_BIT = 32,
    VK_SHADER_STAGE_TASK_BIT_EXT = 64,
    VK_SHADER_STAGE_MESH_BIT_EXT = 128,
    VK_SHADER_STAGE_ALL_GRAPHICS = 31,
    VK_SHADER_STAGE_ALL = 0x7fffffff,
};
using VkShaderStageFlags = uint32_t;
using VkBool32 = uint32_t;
constexpr VkBool32 VK_FALSE = 0;
enum VkShaderFloatControlsIndependence { VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL = 1, VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE = 2 };
constexpr uint32_t VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_MESA_RADV = 3;
constexpr uint32_t VK_DRIVER_ID_MOLTENVK = 14;   // (make_profile reads it: on Apple, Profile::materialize_image_reads; the MSL nesting bound, MoltenVK's driver only)
#define VK_MAKE_VERSION(major, minor, patch) ((((uint32_t)(major)) << 22U) | (((uint32_t)(minor)) << 12U) | ((uint32_t)(patch)))
constexpr uint32_t VK_DRIVER_ID_MESA_KOSMICKRISP = 28;   // (make_profile reads it: on Apple, Profile::materialize_image_reads too)
struct {
    uint32_t sg32_stages = 0, subgroup_size = 32, subgroup_max = 32, driver_id = 0;
    uint32_t max_workgroup_subgroups = 32;   // (pins_32: 32-lane subgroups cover the 64 invocations profile_pinned assumes)
    VkShaderStageFlags subgroup_stages = 0xff;   // (make_profile: subgroups in every stage, float modes and 64-bit atomics on)
    struct {
        VkShaderFloatControlsIndependence denormBehaviorIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL,
                                          roundingModeIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL;
        VkBool32 shaderSignedZeroInfNanPreserveFloat16 = 1, shaderSignedZeroInfNanPreserveFloat32 = 1,
                 shaderDenormPreserveFloat32 = 1, shaderDenormFlushToZeroFloat32 = 1;
    } float_controls;
    struct {
        bool shaderFloat16 = true;   // (k10: f16 lowered where the GPU has none; here it has)
        // (make_profile: storage image and texel buffer arrays indexed nonuniformly where the GPU can)
        bool shaderStorageImageArrayNonUniformIndexing = true, shaderUniformTexelBufferArrayNonUniformIndexing = true,
             shaderStorageTexelBufferArrayNonUniformIndexing = true;
        VkBool32 shaderBufferInt64Atomics = 1;
    } vk12;
    bool float_atomic_add = false;
    bool null_descriptor = false;   // (vk_internal.h: make_profile reads it on Apple, Profile::emulate_null_descriptors)
    // (driverVersion: make_profile's RADV mesh workaround, need_mesh_num_workgroups, reads it)
    struct { uint32_t driverVersion = 0; struct { uint64_t minStorageBufferOffsetAlignment = 16; } limits; } props;
    // (device_policy.h, as make_profile reads it: the long warp path where a subgroup can have more than 32 lanes, the
    // fragment shuffles' fallback on AMD's Windows driver, the gather offset. main() fills the first two by those rules,
    // which gpu/vk/tests/device/device_policy.cpp holds device_policy() to)
    struct { bool warp64 = false, frag_shuffle_fallback = false, gather_offset = false; } policy;
} dev;
bool texel_codecs_on() { return false; }   // (make_profile asks: a GPU that views every texel buffer format)
bool table_loops_on() { return false; }   // (make_profile asks on Apple: GmLoop's table loops, MoltenVK and KosmicKrisp)
// (make_profile asks on Apple: LocalMemBuffer's loop-zeroed local memory, MoltenVK; local_zero_loop_wanted's rule without its switch)
bool local_zero_loop_on() { return dev.driver_id == VK_DRIVER_ID_MOLTENVK; }
// (the frag_shuffle_fallback setting as the game sets it from RX_VK_FRAG_SHUFFLE_FALLBACK: 0 Auto, an off word Off (1), else On (2))
struct { int frag_shuffle_fallback = 0; } settings;
const auto& settings_start() {
    const char* e = getenv("RX_VK_FRAG_SHUFFLE_FALLBACK");
    settings.frag_shuffle_fallback = !e ? 0 : e[0] == '0' ? 1 : 2;
    return settings;
}

using Shader::Stage;
using Id = uint32_t;
struct EmitContext {
    const Shader::Profile& profile;
    Stage stage;
    Id lane;
    Id U32[2]{};
    Id Const(Id value) { return value; }
    Id OpShiftRightLogical(Id, Id a, Id b) { return a >> b; }
    Id OpShiftLeftLogical(Id, Id a, Id b) { return a << b; }
    Id OpIAdd(Id, Id a, Id b) { return a + b; }
};
Id GetThreadId(const EmitContext& ctx) { return ctx.lane; }
#include "cut/subgroup_internal.inc"
#include "cut/subgroup_profiles.inc"
#include "cut/subgroup_warp.inc"

void check_stamp(uint32_t size, uint32_t pinned, bool workaround, bool forced) {
    bool added = false;
    const auto add = [&](const uint32_t* values, size_t bytes) {
        assert(bytes == 6 * sizeof(uint32_t));
        assert(values[0] == uint32_t(size > 32) && values[1] == size);
        assert(values[2] == uint32_t(workaround) && values[3] == pinned && values[4] == uint32_t(forced));
        // (the storage binding alignment the translation is built with: a cache of a 16-aligned GPU is no use on a 64-aligned one)
        assert(values[5] == uint32_t(storage_binding_align()));
        added = true;
    };
#include "cut/subgroup_stamp.inc"

    assert(added);
}

void check(const Shader::Profile& p, uint32_t size) {
    assert(p.max_subgroup_size == size);
    assert(p.warp_size_potentially_larger_than_guest == (size > 32));
}

static void run_case(const uint32_t* n) {
    const auto number = [&](int i) { return n[i - 1]; };
    dev.subgroup_size = number(1);
    dev.subgroup_max = number(2);
    dev.sg32_stages = number(3);
    dev.driver_id = number(4);
    dev.policy.warp64 = dev.subgroup_max > 32;
    dev.policy.frag_shuffle_fallback = dev.driver_id == VK_DRIVER_ID_AMD_PROPRIETARY;
    // (storage buffers bound and translated at 16 bytes at least: AMD's 4 made the 8- and 16-byte vector views inexact)
    for (const uint64_t device : {uint64_t{4}, uint64_t{16}, uint64_t{64}}) {
        dev.props.limits.minStorageBufferOffsetAlignment = device;
        assert(storage_binding_align() == std::max<uint64_t>(device, 16));
    }
    dev.props.limits.minStorageBufferOffsetAlignment = 4;
    check(profile(), number(5));
    assert(profile().min_ssbo_alignment == 16);
    // (msl_depth.h's bound on MoltenVK only, and in every stage's profile)
    assert(profile().bound_forwarded_depth == (dev.driver_id == VK_DRIVER_ID_MOLTENVK));
    assert(profile_pinned().bound_forwarded_depth == profile().bound_forwarded_depth);
    // (CompileGaps: msl_scope.h's bound on MoltenVK only, and in every stage's profile)
    assert(profile().bound_scope_nesting == (dev.driver_id == VK_DRIVER_ID_MOLTENVK));
    assert(profile_pinned().bound_scope_nesting == profile().bound_scope_nesting);
    assert(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT).bound_scope_nesting == profile().bound_scope_nesting);
    // (SubgroupVertex: one-lane warps in the stages Metal runs as vertex functions, VertexA and VertexB, tessellation evaluation
    // and geometry, on MoltenVK only where it does not list them; the device here lists every stage (subgroup_stages = 0xff), so
    // every driver keeps them all, and every stage's profile has it)
    const uint32_t vertex_functions = 1u << uint32_t(Stage::VertexA) | 1u << uint32_t(Stage::VertexB) |
                                      1u << uint32_t(Stage::TessellationEval) | 1u << uint32_t(Stage::Geometry);
    assert((profile().supported_subgroup_stages & vertex_functions) == vertex_functions);
    assert(profile_pinned().supported_subgroup_stages == profile().supported_subgroup_stages);
    assert(profile_graphics(VK_SHADER_STAGE_VERTEX_BIT).supported_subgroup_stages == profile().supported_subgroup_stages);
    assert(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT).bound_forwarded_depth == profile().bound_forwarded_depth);
    // (TexOrder's stored reads and image barriers on Apple, for MoltenVK and KosmicKrisp, and in every stage's profile)
#if defined(__APPLE__)
    assert(profile().materialize_image_reads ==
           (dev.driver_id == VK_DRIVER_ID_MOLTENVK || dev.driver_id == VK_DRIVER_ID_MESA_KOSMICKRISP));
#else
    assert(!profile().materialize_image_reads);
#endif
    assert(profile_pinned().materialize_image_reads == profile().materialize_image_reads);
    assert(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT).materialize_image_reads == profile().materialize_image_reads);
    // (LocalMemBuffer: local memory zeroed by a loop on Apple, for MoltenVK only, and in every stage's profile: the compute and
    // mesh-fallback programs' pinned one and the graphics stages')
#if defined(__APPLE__)
    assert(profile().zero_local_memory_by_loop == (dev.driver_id == VK_DRIVER_ID_MOLTENVK));
#else
    assert(!profile().zero_local_memory_by_loop);
#endif
    assert(profile_pinned().zero_local_memory_by_loop == profile().zero_local_memory_by_loop);
    for (const auto stage : {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_FRAGMENT_BIT, VK_SHADER_STAGE_TASK_BIT_EXT,
                             VK_SHADER_STAGE_MESH_BIT_EXT})
        assert(profile_graphics(stage).zero_local_memory_by_loop == profile().zero_local_memory_by_loop);
    check(profile_graphics(VK_SHADER_STAGE_VERTEX_BIT), number(6));
    check(profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT), number(7));
    check(profile_pinned(), number(8));
    check(profile_graphics(VK_SHADER_STAGE_TASK_BIT_EXT), number(9));
    check(profile_graphics(VK_SHADER_STAGE_MESH_BIT_EXT), number(10));
    const bool workaround = number(11) != 0;
    check_stamp(number(5), number(3), workaround, getenv("RX_VK_WARP64") != nullptr);
    const auto& fragment = profile_graphics(VK_SHADER_STAGE_FRAGMENT_BIT);
    const auto& compute = profile_pinned();
    EmitContext lo{fragment, Stage::Fragment, 31};
    EmitContext hi{fragment, Stage::Fragment, 32};
    EmitContext cs{compute, Stage::Compute, 31};
    assert(UseShuffleFallback(lo) == workaround && UseShuffleFallback(hi) == workaround);
    assert(!UseShuffleFallback(cs));
    assert(HostThreadId(lo, 7) == 7 && HostThreadId(cs, 7) == 7);
    assert(HostThreadId(hi, 7) == (number(7) > 32 ? 39 : 7));
}

// Inputs: default lanes, maximum lanes, pinned-stage mask, proprietary AMD driver.
// Expected widths: base, vertex, fragment, compute, task, mesh; then fragment workaround.
struct Case { uint32_t n[11]; const char* warp64; const char* frag; };
static const Case cases[] = {
    {{32, 32, 0, 0, 32, 32, 32, 32, 32, 32, 0}, nullptr, nullptr},
    {{64, 64, 32, 1, 64, 64, 64, 32, 64, 64, 1}, nullptr, nullptr},
    {{32, 64, 32, 1, 64, 64, 64, 32, 64, 64, 1}, nullptr, nullptr},
    {{32, 64, 0, 0, 64, 64, 64, 64, 64, 64, 0}, nullptr, nullptr},
    {{32, 64, 31, 1, 64, 32, 32, 64, 64, 64, 1}, nullptr, nullptr},
    {{64, 64, 240, 1, 64, 64, 32, 32, 32, 32, 1}, nullptr, nullptr},
    {{64, 64, 0, 0, 64, 64, 64, 64, 64, 64, 0}, nullptr, nullptr},
    {{64, 64, 32, 1, 32, 32, 32, 32, 32, 32, 1}, "0", nullptr},
    {{64, 64, 240, 1, 64, 64, 64, 32, 64, 64, 1}, "1", nullptr},
    {{64, 64, 32, 1, 64, 64, 64, 32, 64, 64, 0}, nullptr, "0"},
    {{64, 64, 32, 0, 64, 64, 64, 32, 64, 64, 1}, nullptr, "1"},
};

TEST_CASE("stage subgroup widths, 32-lane partitions, AMD fragment shuffles and cache identity, per device") {
    int k = 0;
    for (const Case& c : cases) {
        CAPTURE(k++);
        std::fflush(nullptr);
        const pid_t pid = fork();
        REQUIRE(pid >= 0);
        if (pid == 0) {
            if (c.warp64) setenv("RX_VK_WARP64", c.warp64, 1); else unsetenv("RX_VK_WARP64");
            if (c.frag) setenv("RX_VK_FRAG_SHUFFLE_FALLBACK", c.frag, 1); else unsetenv("RX_VK_FRAG_SHUFFLE_FALLBACK");
            run_case(c.n);
            _exit(0);
        }
        int status = 0;
        waitpid(pid, &status, 0);
        CHECK(WIFEXITED(status));
        CHECK(WEXITSTATUS(status) == 0);
    }
}
