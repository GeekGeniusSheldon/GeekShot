// A block-compressed texture over storage render targets used is uploaded from memory (vk_texture.cpp texture_touch's
// decision, cut, gpu_owned_since stubbed): the GPU cannot render into ASTC, BC or ETC, so a boss's textures loaded there
// were drawn empty, all blue, for its first cutscene. Formats the GPU renders are skipped as before.
#define _CRT_SECURE_NO_WARNINGS
#include "gpu/vk/compat/longshot_env.h"
#include "check.h"
#include "std_all.h"
#include <initializer_list>
enum VkFormat { VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_BC1_RGB_UNORM_BLOCK = 131, VK_FORMAT_BC7_SRGB_BLOCK = 146,
                VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK = 147, VK_FORMAT_ASTC_4x4_UNORM_BLOCK = 157,
                VK_FORMAT_ASTC_12x12_SRGB_BLOCK = 184, VK_FORMAT_D32_SFLOAT = 126 };
struct Texture { bool uploaded = false, astc = false, bc = false; VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
                 uint64_t gpu = 0x1000, guest_size = 0x4000; uint32_t id = 1, width = 64, height = 64, layers = 1; int nvn_format = 0; };
static int logs;
static void logf(const char *, ...) { logs++; }
static uint32_t gpu_owned_since(uint64_t, uint64_t) { return 7; }   /* (render targets took this storage) */
static uint32_t decide(Texture *tex) {
#include "cut/tex_compressed_decision.inc"
    }
    return owned;
}
TEST_CASE("a compressed texture over render targets' storage is uploaded, other formats skipped as before") {
    Texture rgba, bc, bc_kept, astc_decoded, astc_raw, etc2, depth;
    bc.format = VK_FORMAT_BC1_RGB_UNORM_BLOCK;
    bc_kept.bc = true;              /* (ASTC decoded and kept as BC3) */
    astc_decoded.astc = true;       /* (ASTC decoded into RGBA8: its image format says nothing) */
    astc_raw.format = VK_FORMAT_ASTC_12x12_SRGB_BLOCK;
    etc2.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
    depth.format = VK_FORMAT_D32_SFLOAT;
    CHECK((decide(&rgba) == 7 && decide(&depth) == 7));   /* (formats the GPU renders: skipped as before) */
    for (Texture *t : {&bc, &bc_kept, &astc_decoded, &astc_raw, &etc2}) CHECK((decide(t) == 0u));
    Texture done = bc;
    done.uploaded = true;
    CHECK((decide(&done) == 0));
    CHECK((logs > 0));
}

#include "source_text.h"
