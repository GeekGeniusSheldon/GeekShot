// (tests/test_gpu_clock_device.cpp) What gpu/vk/vk_gpu_clock.cpp reads of the renderer, made up: the device and its DRM
// properties (the few Vulkan types it uses, as the Vulkan headers define them), the log, the render thread's decision. The
// test copies vk_gpu_clock.cpp beside this file so that its #include "vk_internal.h" finds it, not the renderer's.
#pragma once

#include <cstdint>

typedef struct VkPhysicalDevice_T* VkPhysicalDevice;
typedef uint32_t VkBool32;
enum VkStructureType {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 = 1000059001,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT = 1000353000,
};
enum VkPhysicalDeviceType {
    VK_PHYSICAL_DEVICE_TYPE_OTHER = 0,
    VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1,
    VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2,
};
struct VkPhysicalDeviceProperties {
    uint32_t apiVersion, driverVersion, vendorID, deviceID;
    VkPhysicalDeviceType deviceType;
    char deviceName[256];
};
struct VkPhysicalDeviceProperties2 {
    VkStructureType sType;
    void* pNext;
    VkPhysicalDeviceProperties properties;
};
struct VkPhysicalDeviceDrmPropertiesEXT {
    VkStructureType sType;
    void* pNext;
    VkBool32 hasPrimary, hasRender;
    int64_t primaryMajor, primaryMinor, renderMajor, renderMinor;
};
void vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical, VkPhysicalDeviceProperties2* p);

namespace mkwvk {
struct DevicePolicy {
    bool gpu_clock_adapt = false;
};
struct Device {
    VkPhysicalDevice physical = nullptr;
    VkPhysicalDeviceProperties props{};
    DevicePolicy policy;
};
extern Device dev;
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
bool replay_render_thread_on();
} // namespace mkwvk
