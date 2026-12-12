// vk_draw.cpp's typed_upscale (cut) with Vulkan spies: a format change resets the history and takes the other typed
// pipeline, old history images retire only after 120 presents, spatial/movie history stays apart, and a refused
// format or scene dispatches nothing. Push bits: 1 the history bound, 2 FXAA (the gameplay stand-in's alone).
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "check.h"
#include "std_all.h"
#include "gpu/vk/shaders/taau_upscale_comp_spv.h"
#include "gpu/vk/shaders/taau_upscale_rgba_comp_spv.h"
using VmaAllocation = void*;
struct Texture { uint32_t width = 128, height = 64; VkFormat format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; };
struct { bool push_descriptor = true; VkDevice device = nullptr; } dev;
template <class T> T handle(uintptr_t n) { return reinterpret_cast<T>(n); }
uintptr_t next_handle = 100;
uint64_t frame = 10;
bool tone = true;
unsigned shader_creates = 0, images = 0, retired = 0, dispatches = 0, disturbed = 0;
uint32_t push_bits = 0;
VkFormat history_format = VK_FORMAT_UNDEFINED;
VkPipeline bound = nullptr;
bool scene_rgba16f() { return tone; }
bool env_on(const char* name) { return !strcmp(name, "RX_VK_TAAU_CLAMP"); }
uint64_t texture_frame_no() { return frame; }
struct IntelDriverGate {};
struct BuiltinSpv { const uint32_t* code; size_t size; };
#define BUILTIN_SPV(words) BuiltinSpv{words, sizeof words}
VkResult vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo*, const VkAllocationCallbacks*, VkDescriptorSetLayout* p) {
  *p = handle<VkDescriptorSetLayout>(++next_handle);
  return VK_SUCCESS;
}
VkResult vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* p) {
  *p = handle<VkPipelineLayout>(++next_handle);
  return VK_SUCCESS;
}
VkResult guarded_shader_module(const VkShaderModuleCreateInfo* info, VkShaderModule* p) {
  ++shader_creates;
  REQUIRE(info->pCode == (shader_creates == 1 ? TAAU_UPSCALE_COMP_SPV : TAAU_UPSCALE_RGBA_COMP_SPV));
  *p = handle<VkShaderModule>(++next_handle);
  return VK_SUCCESS;
}
VkResult texture_compute_pipeline(const VkComputePipelineCreateInfo&, VkPipeline& p) { p = handle<VkPipeline>(++next_handle); return VK_SUCCESS; }
void vkDestroyShaderModule(VkDevice, VkShaderModule, const VkAllocationCallbacks*) {}
VkResult vkCreateSampler(VkDevice, const VkSamplerCreateInfo*, const VkAllocationCallbacks*, VkSampler* p) { *p = handle<VkSampler>(++next_handle); return VK_SUCCESS; }
void vkDestroyImageView(VkDevice, VkImageView, const VkAllocationCallbacks*) {}
void destroy_image(VkImage, VmaAllocation) { ++retired; }
bool create_image(const VkImageCreateInfo& info, VkImage& image, VmaAllocation& mem) {
  ++images, history_format = info.format;
  REQUIRE((info.extent.width == 128 && info.extent.height == 64));
  image = handle<VkImage>(++next_handle), mem = handle<void*>(++next_handle);
  return true;
}
VkResult vkCreateImageView(VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*, VkImageView* p) {
  REQUIRE(info->format == history_format);
  *p = handle<VkImageView>(++next_handle);
  return VK_SUCCESS;
}
void vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) {}
void vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline pipe) { bound = pipe; }
void VKAPI_CALL push(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t count, const VkWriteDescriptorSet* w) {
  REQUIRE((count == 3 && w[0].pImageInfo->imageView == handle<VkImageView>(31) && w[1].pImageInfo->imageView == handle<VkImageView>(32)));
  REQUIRE(w[2].pImageInfo->imageView != nullptr);
}
PFN_vkCmdPushDescriptorSetKHR vkCmdPushDescriptorSetKHR = push;
void vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t bytes, const void* p) {
  REQUIRE(bytes == 12);
  push_bits = static_cast<const uint32_t*>(p)[2];
}
void vkCmdDispatch(VkCommandBuffer, uint32_t x, uint32_t y, uint32_t z) { REQUIRE((x == 16 && y == 8 && z == 1)); ++dispatches; }
void descriptors_disturbed() { ++disturbed; }
template <class... T> void logf(const char*, T...) {}
template <class... T> void probe_image(T...) {}
#include "cut/taau_typed_upscale.inc"

TEST_CASE("typed_upscale: format changes reset and retire history; FXAA only for the temporal call") {
  Texture out;
  auto run = [&](bool temporal = true) { return typed_upscale(nullptr, handle<VkImageView>(31), handle<VkImageView>(32), &out, 0, 1, "test", temporal); };
  CHECK((run() && push_bits == 2 && images == 1));
  const VkPipeline packed = bound;
  ++frame;
  CHECK((run() && push_bits == 3 && images == 1));
  out.format = VK_FORMAT_R16G16B16A16_SFLOAT, ++frame;
  CHECK((run() && push_bits == 2 && images == 2 && shader_creates == 2 && bound != packed));
  const VkPipeline rgba = bound;
  ++frame;
  CHECK((run() && push_bits == 3 && bound == rgba));
  out.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32, ++frame;
  CHECK((run() && push_bits == 2 && images == 3 && shader_creates == 2 && bound == packed && retired == 0));
  frame = 200;   // (the in-flight images retire after 120 presents)
  CHECK((run() && push_bits == 2 && retired == 2));
  CHECK((run(false) && push_bits == 0 && images == 4));   // (spatial/movie history apart, no FXAA)
  const unsigned before = dispatches;
  out.format = VK_FORMAT_R16G16B16A16_SFLOAT;
  CHECK_FALSE(run(false));
  tone = false;
  CHECK_FALSE(run());
  tone = true, out.format = VK_FORMAT_R8G8B8A8_UNORM;
  CHECK_FALSE(run());
  CHECK((dispatches == before && disturbed == dispatches && shader_creates == 2));
}
