// The renderer's own compute pipelines are made without the driver's optimizer where it refuses them with it (#1874: Intel's
// A580 answered -13 for optimized builds, and the GPU ASTC decoder, the typed upscale helper and others were never made):
// texture_compute_pipeline and extern_guarded_compute (cut) against an A580-like driver, one that makes the optimized
// build (kept alone) and one that refuses all (an error, no pipeline).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include "check.h"
#include "source_text.h"

#include "std_all.h"

struct IntelDriverGate { IntelDriverGate() {} };
template <class... A> static void logf(const char*, A...) {}
// (the driver: 0 refuses an optimized compute build with VK_ERROR_UNKNOWN, as Intel's on the A580; 1 makes every build;
// 2 refuses every build)
static int driver = 0, asks = 0, plain_asks = 0;
static VkResult ask(const VkComputePipelineCreateInfo* ci, VkPipeline* pl) {
    asks++;
    const bool plain = (ci->flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT) != 0;
    plain_asks += plain;
    if (driver == 2 || (driver == 0 && !plain)) return *pl = VK_NULL_HANDLE, VK_ERROR_UNKNOWN;
    *pl = (VkPipeline)(uintptr_t)(plain ? 0x2 : 0x1);
    return VK_SUCCESS;
}
static VkResult guarded_compute(VkPipelineCache, const VkComputePipelineCreateInfo* ci, VkPipeline* pl) { return ask(ci, pl); }
// (the pipeline cache's path: the driver's answer as well, through the play cache)
static VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out) { return ask(ci, out); }
#include "cut/pipe_builtin_compute.inc"
#include "cut/pipe_texture_compute.inc"

TEST_CASE("the renderer's own compute pipelines are made without the optimizer where the driver refuses them with it") {
    for (bool texture : {false, true})
        for (int d : {0, 1, 2}) {
            CAPTURE(texture ? "texture_compute_pipeline" : "extern_guarded_compute");
            CAPTURE(d);
            driver = d, asks = 0, plain_asks = 0;
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            VkPipeline out = (VkPipeline)(uintptr_t)0x99;
            const VkResult r = texture ? texture_compute_pipeline(ci, out) : extern_guarded_compute(VK_NULL_HANDLE, &ci, &out);
            CAPTURE(asks);
            CAPTURE(plain_asks);
            if (d == 0) CHECK_MESSAGE((r == VK_SUCCESS && out == (VkPipeline)(uintptr_t)0x2), "a driver that refuses only the optimized build is left with no pipeline");
            if (d == 1) CHECK_MESSAGE((r == VK_SUCCESS && out == (VkPipeline)(uintptr_t)0x1 && !plain_asks), "a driver that makes the optimized build does not keep it alone");
            if (d == 2) CHECK_MESSAGE((r != VK_SUCCESS && out == VK_NULL_HANDLE), "a driver that refuses every build is said to have made one");
        }
}

TEST_CASE("the typed upscale helper and the ASTC decoder go through it, and say why they failed") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), tex = read_repo_file("gpu/vk/vk_texture.cpp");
    CHECK_MESSAGE(src_has(src_block(draw, "const char* keys, bool temporal) {"), "texture_compute_pipeline(ci, pipe)"),
                  "the typed upscale helper asks the driver for its pipeline itself, once, with the optimizer");
    const std::string astc = src_block(tex, "bool astc_ready() {");
    CHECK_MESSAGE((src_has(astc, "ASTC decoder") && src_has(astc, "(int)r")), "the GPU ASTC decoder's pipeline can fail with nothing in the log");
}
