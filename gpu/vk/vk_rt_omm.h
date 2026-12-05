// VK_EXT_opacity_micromap as vk_rt_scene.cpp uses it. The Vulkan headers this renderer builds with are older
// than the extension, so what is used of it is declared here, with the registry's names, values and layouts (vulkan_core.h
// of a current SDK). When the headers have it, theirs are used.
#pragma once

#include "vk_loader.h"

#ifndef VK_EXT_opacity_micromap
#define VK_EXT_opacity_micromap 1
VK_DEFINE_NON_DISPATCHABLE_HANDLE(VkMicromapEXT)
#define VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME "VK_EXT_opacity_micromap"
#define VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT ((VkStructureType)1000396000)
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT ((VkStructureType)1000396005)
#define VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT ((VkStructureType)1000396007)
#define VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT ((VkStructureType)1000396008)
#define VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT ((VkStructureType)1000396009)
#define VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT ((VkBufferUsageFlags)0x00800000)
#define VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT ((VkBufferUsageFlags)0x01000000)
#define VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT 0
#define VK_BUILD_MICROMAP_MODE_BUILD_EXT 0
#define VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT 0x00000001
#define VK_BUILD_MICROMAP_PREFER_FAST_BUILD_BIT_EXT 0x00000002
#define VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT 1

typedef struct VkMicromapUsageEXT {
    uint32_t count;
    uint32_t subdivisionLevel;
    uint32_t format;
} VkMicromapUsageEXT;

typedef struct VkMicromapBuildInfoEXT {
    VkStructureType sType;
    const void* pNext;
    uint32_t type;    // (VkMicromapTypeEXT)
    VkFlags flags;    // (VkBuildMicromapFlagsEXT)
    uint32_t mode;    // (VkBuildMicromapModeEXT)
    VkMicromapEXT dstMicromap;
    uint32_t usageCountsCount;
    const VkMicromapUsageEXT* pUsageCounts;
    const VkMicromapUsageEXT* const* ppUsageCounts;
    VkDeviceOrHostAddressConstKHR data;
    VkDeviceOrHostAddressKHR scratchData;
    VkDeviceOrHostAddressConstKHR triangleArray;
    VkDeviceSize triangleArrayStride;
} VkMicromapBuildInfoEXT;

typedef struct VkMicromapCreateInfoEXT {
    VkStructureType sType;
    const void* pNext;
    VkFlags createFlags;
    VkBuffer buffer;
    VkDeviceSize offset;
    VkDeviceSize size;
    uint32_t type;
    VkDeviceAddress deviceAddress;
} VkMicromapCreateInfoEXT;

typedef struct VkPhysicalDeviceOpacityMicromapFeaturesEXT {
    VkStructureType sType;
    void* pNext;
    VkBool32 micromap;
    VkBool32 micromapCaptureReplay;
    VkBool32 micromapHostCommands;
} VkPhysicalDeviceOpacityMicromapFeaturesEXT;

typedef struct VkMicromapBuildSizesInfoEXT {
    VkStructureType sType;
    const void* pNext;
    VkDeviceSize micromapSize;
    VkDeviceSize buildScratchSize;
    VkBool32 discardable;
} VkMicromapBuildSizesInfoEXT;

typedef struct VkAccelerationStructureTrianglesOpacityMicromapEXT {
    VkStructureType sType;
    void* pNext;
    VkIndexType indexType;
    VkDeviceOrHostAddressConstKHR indexBuffer;
    VkDeviceSize indexStride;
    uint32_t baseTriangle;
    uint32_t usageCountsCount;
    const VkMicromapUsageEXT* pUsageCounts;
    const VkMicromapUsageEXT* const* ppUsageCounts;
    VkMicromapEXT micromap;
} VkAccelerationStructureTrianglesOpacityMicromapEXT;

typedef VkResult (VKAPI_PTR* PFN_vkCreateMicromapEXT)(VkDevice device, const VkMicromapCreateInfoEXT* pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator, VkMicromapEXT* pMicromap);
typedef void (VKAPI_PTR* PFN_vkDestroyMicromapEXT)(VkDevice device, VkMicromapEXT micromap, const VkAllocationCallbacks* pAllocator);
typedef void (VKAPI_PTR* PFN_vkCmdBuildMicromapsEXT)(VkCommandBuffer commandBuffer, uint32_t infoCount, const VkMicromapBuildInfoEXT* pInfos);
typedef void (VKAPI_PTR* PFN_vkGetMicromapBuildSizesEXT)(VkDevice device, VkAccelerationStructureBuildTypeKHR buildType,
                                                         const VkMicromapBuildInfoEXT* pBuildInfo, VkMicromapBuildSizesInfoEXT* pSizeInfo);
#endif

#ifndef VK_KHR_ray_tracing_position_fetch
#define VK_KHR_ray_tracing_position_fetch 1
#define VK_KHR_RAY_TRACING_POSITION_FETCH_EXTENSION_NAME "VK_KHR_ray_tracing_position_fetch"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_POSITION_FETCH_FEATURES_KHR ((VkStructureType)1000481000)
#define VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_KHR 0x00000800
typedef struct VkPhysicalDeviceRayTracingPositionFetchFeaturesKHR {
    VkStructureType sType;
    void* pNext;
    VkBool32 rayTracingPositionFetch;
} VkPhysicalDeviceRayTracingPositionFetchFeaturesKHR;
#endif
