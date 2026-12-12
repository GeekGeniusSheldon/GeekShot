// (ubo_ssbo_fast check: the BufferRef ubo_ssbo_fast.h takes from vk_internal.h, without Vulkan)
#pragma once
#include <cstdint>
using VkBuffer = uint64_t;
using VkDeviceAddress = uint64_t;
constexpr uint64_t VK_NULL_HANDLE = 0;
struct BufferRef {
    VkBuffer buffer = VK_NULL_HANDLE;
    uint64_t offset = 0, size = 0;
    VkDeviceAddress address = 0;
    explicit operator bool() const { return buffer != VK_NULL_HANDLE; }
};
