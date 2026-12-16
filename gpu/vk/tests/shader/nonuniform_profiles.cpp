// The renderer's profile (make_profile, vk_shader.cpp; cut) indexes storage image, uniform texel buffer and storage texel
// buffer arrays nonuniformly exactly where the GPU has the feature (textures always), the translator's stamp keeps GPUs that
// differ apart, and the device is created with the features it reports. (The back end's decorations for each profile:
// gpu/vk/tests/recompiler/image_arrays.cpp.)
#include "check.h"
#include "settings_stand_in.h"
#include "source_text.h"

#include "std_all.h"
#include <regex>
#include "shader_recompiler/profile.h"
#include "shader_recompiler/stage.h"

// What make_profile and storage_binding_align read of the renderer (vk_internal.h's dev): a GPU with 32 lanes, no float add of
// its own, NVIDIA's gather, 16-byte storage buffer offsets, f16 shaders; the nonuniform indexing features set per device below
constexpr uint32_t VK_SHADER_STAGE_ALL = 0x7fffffff;
constexpr uint32_t VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_MOLTENVK = 14;
#define VK_MAKE_VERSION(major, minor, patch) ((((uint32_t)(major)) << 22U) | (((uint32_t)(minor)) << 12U) | ((uint32_t)(patch)))
using VkBool32 = uint32_t;
using VkShaderStageFlags = uint32_t;
constexpr VkBool32 VK_FALSE = 0;
constexpr uint32_t VK_SHADER_STAGE_VERTEX_BIT = 0x1, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT = 0x2,
                   VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT = 0x4, VK_SHADER_STAGE_GEOMETRY_BIT = 0x8,
                   VK_SHADER_STAGE_FRAGMENT_BIT = 0x10, VK_SHADER_STAGE_COMPUTE_BIT = 0x20, VK_SHADER_STAGE_TASK_BIT_EXT = 0x40,
                   VK_SHADER_STAGE_MESH_BIT_EXT = 0x80;
enum VkShaderFloatControlsIndependence { VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_32_BIT_ONLY = 0,
                                         VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL = 1, VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE = 2 };
struct {
    uint32_t subgroup_max = 32, driver_id = 0;
    bool float_atomic_add = false;
    struct {
        bool shaderFloat16 = true;
        VkBool32 shaderBufferInt64Atomics = 1;
        bool shaderStorageImageArrayNonUniformIndexing = false, shaderUniformTexelBufferArrayNonUniformIndexing = false,
             shaderStorageTexelBufferArrayNonUniformIndexing = false;
    } vk12;
    // (driverVersion: make_profile's RADV mesh workaround, need_mesh_num_workgroups, reads it)
    struct { uint32_t driverVersion = 0; struct { uint64_t minStorageBufferOffsetAlignment = 16; } limits; } props;
    // (device_policy.h's fields make_profile reads: no long warp path, no fragment shuffle fallback, no gather offset)
    struct { bool warp64 = false, frag_shuffle_fallback = false, gather_offset = false; } policy;
    struct {
        VkShaderFloatControlsIndependence denormBehaviorIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL,
                                          roundingModeIndependence = VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL;
        VkBool32 shaderSignedZeroInfNanPreserveFloat16 = 1, shaderSignedZeroInfNanPreserveFloat32 = 1,
                 shaderDenormPreserveFloat32 = 1, shaderDenormFlushToZeroFloat32 = 1;
    } float_controls;
    VkShaderStageFlags subgroup_stages = 0xff;
    bool mesh_shader = true;   // (native task and mesh shaders: translator_stamp counts their subgroup stages)
} dev;

#include "cut/nonuniform_binding_align.inc"
using Shader::Stage;
static bool texel_codecs_on() { return false; }   // (vk_shader.cpp: no carrier codecs in this check)
#include "cut/nonuniform_profile.inc"
const Shader::Profile* current_profile = nullptr;
const Shader::Profile& profile() { return *current_profile; }
static std::string stamp_word() {
    std::string words;
    const auto add = [&words](const void* data, size_t bytes) {
        for (size_t i = 0; i < bytes / 4; ++i) {
            char hex[16];
            std::snprintf(hex, sizeof hex, "%s%08x", words.empty() ? "" : ",", static_cast<const uint32_t*>(data)[i]);
            words += hex;
        }
    };
#include "cut/nonuniform_stamp.inc"
    return words.empty() ? "-" : words;
}

TEST_CASE("each GPU's features, its profile and its stamp") {
    struct Device { const char* name; bool storage_image, uniform_texel_buffer, storage_texel_buffer; };
    std::set<std::string> stamps;
    for (const Device& d : {Device{"none", false, false, false}, {"storage-image", true, false, false},
                            {"uniform-texel-buffer", false, true, false}, {"storage-texel-buffer", false, false, true},
                            {"all", true, true, true}}) {
        CAPTURE(d.name);
        dev.vk12.shaderStorageImageArrayNonUniformIndexing = d.storage_image;
        dev.vk12.shaderUniformTexelBufferArrayNonUniformIndexing = d.uniform_texel_buffer;
        dev.vk12.shaderStorageTexelBufferArrayNonUniformIndexing = d.storage_texel_buffer;
        const Shader::Profile p = make_profile();
        current_profile = &p;
        CHECK(p.support_sampled_image_array_nonuniform_indexing);
        CHECK(p.support_storage_image_array_nonuniform_indexing == d.storage_image);
        CHECK(p.support_uniform_texel_buffer_array_nonuniform_indexing == d.uniform_texel_buffer);
        CHECK(p.support_storage_texel_buffer_array_nonuniform_indexing == d.storage_texel_buffer);
        const std::string word = stamp_word();
        // (nothing for a GPU with all three: their caches stay; a word of its own for each GPU without one)
        CHECK((word == "-") == (std::string(d.name) == "all"));
        CHECK(stamps.insert(word).second);
    }
}
