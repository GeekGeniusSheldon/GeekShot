// A sparse BC image (vk_texture.cpp create(), cut from its sparse flags to vkCreateImage, on stubbed Vulkan) is made with a
// usage the driver said it takes sparse, without COLOR_ATTACHMENT then STORAGE if refused; make_view's gate follows it.
#include "check.h"
#include "std_all.h"
typedef uint32_t VkFlags;
typedef VkFlags VkImageUsageFlags;
typedef int VkResult;
typedef int VkFormat;
typedef int VkImageType;
typedef int VkImageTiling;
typedef uint64_t VkImage;
typedef void* VkDevice;
typedef void* VkPhysicalDevice;
constexpr VkResult VK_SUCCESS = 0, VK_ERROR_FORMAT_NOT_SUPPORTED = -11;
constexpr VkFlags VK_IMAGE_USAGE_TRANSFER_SRC_BIT = 0x1, VK_IMAGE_USAGE_TRANSFER_DST_BIT = 0x2,
                  VK_IMAGE_USAGE_SAMPLED_BIT = 0x4, VK_IMAGE_USAGE_STORAGE_BIT = 0x8,
                  VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT = 0x10;
constexpr VkFlags VK_IMAGE_CREATE_SPARSE_BINDING_BIT = 0x1, VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT = 0x2;
constexpr VkFormat VK_FORMAT_R8G8B8A8_UNORM = 37, VK_FORMAT_BC7_UNORM_BLOCK = 145;
struct VkExtent3D { uint32_t width, height, depth; };
struct VkImageCreateInfo {
    VkFlags flags = 0;
    VkImageType imageType = 1;
    VkFormat format = 0;
    VkExtent3D extent{};
    uint32_t mipLevels = 1, arrayLayers = 1;
    VkFlags samples = 1;
    VkImageTiling tiling = 0;
    VkImageUsageFlags usage = 0;
};
struct VkImageFormatProperties {
    VkExtent3D maxExtent;
    uint32_t maxMipLevels, maxArrayLayers;
    VkFlags sampleCounts;
    uint64_t maxResourceSize;
};
struct Dev { VkDevice device = nullptr; VkPhysicalDevice physical = nullptr; } dev;
struct Tex { VkFormat format = 0; VkImageUsageFlags usage = 0; VkImage image = 0; } x;
bool is_bc(VkFormat f) { return f == VK_FORMAT_BC7_UNORM_BLOCK; }

VkImageUsageFlags refused;            // (usage bits the driver refuses with the sparse flags)
uint32_t max_layers = 2048;
std::vector<VkImageUsageFlags> asked; // (the usages vkGetPhysicalDeviceImageFormatProperties was asked with)
int made;
VkImageUsageFlags made_usage;
bool made_asked;                      // (vkCreateImage got a usage the format query accepted with its flags)
std::vector<VkImageUsageFlags> accepted;

VkResult vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling,
                                                  VkImageUsageFlags usage, VkFlags flags, VkImageFormatProperties* p) {
    asked.push_back(usage);
    if ((usage & refused) || !(flags & VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT)) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    *p = {{16384, 16384, 1}, 15, max_layers, 1, 1ull << 40};
    accepted.push_back(usage);
    return VK_SUCCESS;
}
VkResult vkCreateImage(VkDevice, const VkImageCreateInfo* ci, const void*, VkImage* img) {
    ++made, made_usage = ci->usage;
    made_asked = false;
    for (VkImageUsageFlags u : accepted) made_asked |= u == ci->usage;
    *img = 1;
    return VK_SUCCESS;
}

bool make(VkFormat format, VkImageUsageFlags usage, uint32_t layers) {
    x = {};
    x.format = format, x.usage = usage;
    asked.clear(), accepted.clear(), made = 0, made_usage = 0, made_asked = false;
    VkImageCreateInfo ci{};
    ci.format = format;
    ci.extent = {1024, 1024, 1};
    ci.mipLevels = 11, ci.arrayLayers = layers;
    ci.usage = usage;
    ci.flags |= VK_IMAGE_CREATE_SPARSE_BINDING_BIT | VK_IMAGE_CREATE_SPARSE_RESIDENCY_BIT;
#include "cut/sparse_bc_create.inc"

    return ok;
}

// (the usage gate of make_view, from vk_texture.cpp: a raw view asks for a usage the image must hold)
uint64_t view_made(VkImageUsageFlags usage) {
    const Tex* tex = &x;
    constexpr uint64_t VK_NULL_HANDLE = 0;
#include "cut/sparse_bc_view_gate.inc"
    return 1;
}

TEST_CASE("a sparse BC image is made with a usage the driver takes sparse, keeping its raw views when it can") {
    const VkImageUsageFlags base = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const VkImageUsageFlags storage = VK_IMAGE_USAGE_STORAGE_BIT, attach = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, raw = storage | attach;
    const struct { VkImageUsageFlags refused; VkImageUsageFlags made; } bc[] = {{0, base | raw}, {attach, base | storage}, {raw, base}};
    for (const auto& c : bc) {
        CAPTURE(c.refused);
        refused = c.refused;
        CHECK(make(VK_FORMAT_BC7_UNORM_BLOCK, base | raw, 64));
        CHECK((made == 1 && made_asked && made_usage == c.made && x.usage == c.made));
        CHECK((view_made(storage) != 0) == ((c.made & storage) != 0));
        CHECK((view_made(attach) != 0) == ((c.made & attach) != 0));
    }
    refused = storage;   // (uncompressed: refused, not made, its usage kept)
    CHECK(!make(VK_FORMAT_R8G8B8A8_UNORM, base | raw, 64));
    CHECK((made == 0 && x.usage == (base | raw)));
    refused = 0, max_layers = 32;   // (past the format's limits for its flags and usage)
    CHECK(!make(VK_FORMAT_BC7_UNORM_BLOCK, base | raw, 64));
    CHECK(made == 0);
}
