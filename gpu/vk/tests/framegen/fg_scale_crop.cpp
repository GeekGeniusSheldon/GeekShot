// framegen_scale (vk_framegen.cpp, cut) samples a cropped picture directly, the crop in its 32-byte push constants (no
// blit or copy into scale.cropped, SDR or PQ, menu sides too); output effects alone (the CRT filter) still crop.
// temporal_target_format (vk_temporal.cpp, cut): B10G11R11 for SDR FSR 3.1 with storage support only.
#include "check.h"
#include "source_text.h"
#include "std_all.h"
#include <initializer_list>
#include <utility>
#include "vk_present_rect.h"
#include "gpu/vk/upscaler_rows.h"
using mkwvk::PresentSourceRect;
using mkwvk::present_source_rect;
namespace ur = mkwvk::upscaler_rows;
using VkImage = uint64_t;
using VkImageView = uint64_t;
using VkSampler = uint64_t;
using VkCommandBuffer = int;
using VkDescriptorType = int;
using VkImageUsageFlags = int;
using VkFormat = int;
constexpr uint64_t VK_NULL_HANDLE = 0;
constexpr int VK_SUCCESS = 0, VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO = 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER = 2,
              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE = 3, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE = 4, VK_FILTER_LINEAR = 5, VK_FILTER_NEAREST = 6,
              VK_FORMAT_R8G8B8A8_UNORM = 7, VK_IMAGE_LAYOUT_GENERAL = 8, VK_IMAGE_ASPECT_COLOR_BIT = 9, VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 10,
              VK_IMAGE_USAGE_SAMPLED_BIT = 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT = 2, VK_IMAGE_USAGE_STORAGE_BIT = 4,
              VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 8, VK_FORMAT_B10G11R11_UFLOAT_PACK32 = 122, VK_FORMAT_R16G16B16A16_SFLOAT = 97;
const uint32_t FG_SCALE_COMP_SPV[] = {123}, FG_SCALE_PQ_COMP_SPV[] = {456};
#define BUILTIN_SPV_ARGS(words) words, sizeof words
struct Img { VkImage image = 0; VkImageView view = 0; };
struct Pipe { uint64_t set = 0, layout = 0, pipe = 0; };
struct VkSamplerCreateInfo { int sType, addressModeU = 0, addressModeV = 0, addressModeW = 0; float maxLod = 0; int magFilter = 0, minFilter = 0; };
struct Offset { int x = 0, y = 0, z = 0; };
struct Layers { int aspect = 0, level = 0, first = 0, count = 0; };
struct VkImageBlit { Layers srcSubresource, dstSubresource; Offset srcOffsets[2], dstOffsets[2]; };
struct Extent { uint32_t width = 0, height = 0, depth = 0; };
struct VkImageCopy { Layers srcSubresource; Offset srcOffset; Layers dstSubresource; Offset dstOffset; Extent extent; };
struct { int upscale = 0, framegen = 0; } opts;
struct LsSettings { int unused = 0; } now_settings;
const LsSettings& settings_now() { return now_settings; }
constexpr int MKWVK_FX_STAGE_SDR = 1;
bool output_fx = false;   // (the mods' output effects, the CRT filter's among them)
int fx_present(bool) { return 0; }
bool fx_output_any(int, int) { return output_fx; }
bool dlssg_active() { return false; }
namespace headset { bool on() { return false; } }
int framegen_running() { return opts.framegen; }
struct SpyMutex { void lock() {} void unlock() {} };
struct { bool push_descriptor = true, offscreen = false; int device = 1; SpyMutex present_mu; } dev;
struct { bool failed = false; } fg;
bool vkCmdPushDescriptorSetKHR = true;
int blits = 0, copies = 0, dispatches = 0, crt_calls = 0;
uint32_t last_push_bytes = 0, last_pipe_push = 0;
int last_crop[4] = {-1, -1, -1, -1};
VkImageView last_sampled_view = 0, crt_source = 0;
uint64_t next_handle = 100;
bool make_pipe(Pipe& p, const uint32_t* code, size_t, std::initializer_list<int>, uint32_t push) {
  last_pipe_push = push, p.set = 1, p.layout = 2, p.pipe = code == FG_SCALE_PQ_COMP_SPV ? 5 : 3;
  return true;
}
int vkCreateSampler(int, const VkSamplerCreateInfo*, void*, VkSampler* out) { return *out = 4, VK_SUCCESS; }
void vkDestroyPipeline(int, uint64_t, void*) {}
void vkDestroyPipelineLayout(int, uint64_t, void*) {}
void vkDestroyDescriptorSetLayout(int, uint64_t, void*) {}
void device_wait_idle_locked() {}
void drop_img(Img& i) { i = {}; }
bool make_img(Img& i, uint32_t, uint32_t, int, int) { return i.image = ++next_handle, i.view = ++next_handle, true; }
void to_general(int, VkImage) {}
void full_barrier(int) {}
void vkCmdBlitImage(int, VkImage, int, VkImage, int, int, const VkImageBlit*, int) { ++blits; }
void vkCmdCopyImage(int, VkImage, int, VkImage, int, int, const VkImageCopy*) { ++copies; }
void pass(int, const Pipe&, std::initializer_list<std::pair<VkImageView, VkSampler>> b, uint32_t, uint32_t, const void* data, uint32_t bytes) {
  ++dispatches, last_push_bytes = bytes, last_sampled_view = b.begin()->first;
  if (bytes >= 32) memcpy(last_crop, (const char*)data + 16, sizeof last_crop);
}
void logf(const char*, ...) {}
VkImage output_stage(int, VkImageView src, uint32_t, uint32_t, uint32_t, uint32_t, bool) { return ++crt_calls, crt_source = src, 98; }
#include "cut/fgs_drop_pipe.inc"
#include "cut/fgs_scale_state.inc"
scale;
#include "cut/fgs_wide_sides.inc"
std::atomic<WideSides> wide_now;
#include "cut/fgs_fns.inc"
#include "cut/fgs_temporal_format.inc"
static void reset() {
  scale = {}, opts = {}, now_settings = {}, wide_now = WideSides{}, output_fx = false;
  blits = copies = dispatches = crt_calls = 0, last_push_bytes = last_pipe_push = 0, last_sampled_view = crt_source = 0;
  for (int& v : last_crop) v = -1;
}
static bool crop_is(int x, int y, int w, int h) { return last_crop[0] == x && last_crop[1] == y && last_crop[2] == w && last_crop[3] == h; }

TEST_CASE("a cropped picture is sampled directly, its crop in the push constants") {
  const int crop169[] = {0, 80, 2560, 1440}, clipped[] = {2500, 1400, 100, 100};
  reset(), opts.upscale = 2;   // (Lanczos2, a 16:9 crop of a 16:10 picture)
  CHECK(framegen_scale(1, 12, 11, 2560, 1600, crop169, 2880, 1620, false));
  CHECK((blits == 0 && copies == 0 && last_sampled_view == 12));
  CHECK((last_push_bytes == 32 && last_pipe_push == 32 && !scale.cropped.image));
  CHECK(crop_is(0, 80, 2560, 1440));
  CHECK(framegen_scale(1, 12, 11, 2560, 1600, crop169, 2880, 1620, true));   // (native HDR PQ)
  CHECK((blits == 0 && copies == 0 && last_sampled_view == 12 && !scale.cropped.image));
  CHECK(crop_is(0, 80, 2560, 1440));
  CHECK(framegen_scale(1, 12, 11, 2560, 1440, clipped, 1920, 1080, false));   // (clipped to the picture)
  CHECK((blits == 0 && copies == 0 && last_sampled_view == 12));
  CHECK(crop_is(2500, 1400, 60, 40));
  reset(), wide_now = WideSides{0.25f, 1};   // (blurred ultrawide menu sides: both passes read the crop)
  CHECK(framegen_scale(1, 12, 11, 2560, 1600, crop169, 2880, 1620, false));
  CHECK((blits == 0 && copies == 0 && dispatches == 2 && last_sampled_view == 12 && !scale.cropped.image));
  CHECK(crop_is(0, 80, 2560, 1440));
  reset(), output_fx = true;   // (output effects alone: cropped into scale.cropped for output_stage)
  CHECK(framegen_scale(1, 12, 11, 2560, 1600, crop169, 2880, 1620, false) == 98);
  CHECK((blits == 1 && crt_calls == 1 && crt_source == scale.cropped.view));
}

TEST_CASE("the temporal targets are 32-bit for SDR FSR 3.1 with storage support, RGBA16F otherwise") {
  for (int mode = 0; mode < ur::kUpscalers; ++mode)
    for (bool hdr : {false, true})
      for (bool pre : {false, true})
        for (bool rgba : {false, true})
          for (int opt_hdr : {0, 1, 2})
            for (bool storage : {false, true}) {
              const bool packed = mode == ur::FSR3 && !hdr && !pre && !rgba && opt_hdr == 0 && storage;
              REQUIRE(temporal_target_format(mode, hdr, pre, rgba, opt_hdr, storage) ==
                      (packed ? VK_FORMAT_B10G11R11_UFLOAT_PACK32 : VK_FORMAT_R16G16B16A16_SFLOAT));
            }
  CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_temporal.cpp"), "bool packed_color_supported("),
                "dev.features.shaderStorageImageExtendedFormats"));
  CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_fsr3.cpp"), "bool chain_evaluate("), "VK_FORMAT_B10G11R11_UFLOAT_PACK32"));
}
