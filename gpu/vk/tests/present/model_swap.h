// The swapchain's Vulkan types and the renderer's stand-ins that present_image's acquire and copy need (present_image_free,
// present_held_image, present_acquire_ahead). Each check includes its own model (a "world") once per platform side.
#pragma once
#include "std_all.h"
#include <condition_variable>
#include <utility>
using VkResult = int;
using VkFence = uint64_t; using VkSemaphore = uint64_t; using VkSwapchainKHR = uint64_t; using VkCommandBuffer = uint64_t;
using VkCommandPool = uint64_t; using VkImage = uint64_t; using VkImageView = uint64_t; using VkFormat = int;
using VkPresentModeKHR = int;
constexpr uint64_t VK_NULL_HANDLE = 0;
constexpr VkResult VK_SUCCESS = 0, VK_NOT_READY = 1, VK_TIMEOUT = 2, VK_ERROR_DEVICE_LOST = -4,
    VK_ERROR_SURFACE_LOST_KHR = -1000000000, VK_SUBOPTIMAL_KHR = 1000001003, VK_ERROR_OUT_OF_DATE_KHR = -1000001004,
    VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT = -1000255000;   // (#3247: Exclusive fullscreen lost, Alt+Tab)
constexpr int VK_TRUE = 1, VK_STRUCTURE_TYPE_FENCE_CREATE_INFO = 8, VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO = 9,
    VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO = 1000314005, VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO = 1000314006,
    VK_STRUCTURE_TYPE_SUBMIT_INFO_2 = 1000314004;
constexpr VkPresentModeKHR VK_PRESENT_MODE_IMMEDIATE_KHR = 0, VK_PRESENT_MODE_MAILBOX_KHR = 1, VK_PRESENT_MODE_FIFO_KHR = 2;
constexpr uint64_t VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT = 0x10000;
struct VkFenceCreateInfo { int sType; const void* pNext = nullptr; int flags = 0; };
struct VkSemaphoreCreateInfo { int sType; };
struct VkSemaphoreSubmitInfo { int sType; const void* pNext = nullptr; VkSemaphore semaphore = 0; uint64_t value = 0;
  uint64_t stageMask = 0; uint32_t deviceIndex = 0; };
struct VkCommandBufferSubmitInfo { int sType; const void* pNext = nullptr; VkCommandBuffer commandBuffer = 0; uint32_t deviceMask = 0; };
struct VkSubmitInfo2 { int sType; const void* pNext = nullptr; int flags = 0; uint32_t waitSemaphoreInfoCount = 0;
  const VkSemaphoreSubmitInfo* pWaitSemaphoreInfos = nullptr; uint32_t commandBufferInfoCount = 0;
  const VkCommandBufferSubmitInfo* pCommandBufferInfos = nullptr; uint32_t signalSemaphoreInfoCount = 0;
  const VkSemaphoreSubmitInfo* pSignalSemaphoreInfos = nullptr; };
struct OutputTrialFrame { uint64_t generation{}; };
struct OutputTrialSource { uint64_t generation{}, native_generation{}; };
struct Extent { uint32_t width = 1920, height = 1080; };
struct QueueLock {   // (dev.present_mu, the queue's lock, and the swapchain's: whether each is held)
  bool held = false;
  void lock() { held = true; }
  void unlock() { held = false; }
  bool try_lock() { return held ? false : (held = true); }
};
enum class Sw { acquire_ahead };
struct Policy {   // (device_policy.h's acquire_ahead: the PC's default; by_switch: the acquire_ahead setting over it)
  bool acquire_ahead = false, by_switch = false;
  bool set(Sw) const { return by_switch; }
};
struct Device { int device = 1; VkSwapchainKHR swapchain = 1; uint64_t swapchain_generation = 0; Extent swap_extent;
  struct { uint32_t vendorID = 0; } props;
  std::vector<VkSemaphore> swap_rendered{901, 902, 903, 904}; QueueLock present_mu, presenter_queue_mu, present_queue_mu;
  VkPresentModeKHR swap_mode = VK_PRESENT_MODE_IMMEDIATE_KHR; Policy policy; };
struct Frame { VkCommandPool pool = 11; VkCommandBuffer cmd = 12; VkFence done = 13; VkSemaphore acquired = 0, retired_acquire = 0; };
namespace fps_stats { enum { kGpuWait, kPace }; }
namespace gpu_wait_stats { struct Exclude { Exclude() {} }; }   // (vk_work.h: a wait left out of the GPU wait counts)
struct PresentRect;   // (the helpers' declaration of vk_framegen.cpp's framegen_hudless_for_dlssg, #3202)
namespace ui { inline void popouts_fence_done(VkFence) {} }   // (vk_paint.cpp: the pop-outs' reads of the frame's fence, #3175)
struct FpsRtWait { explicit FpsRtWait(int) {} };   // (the render thread's own wait for RX_VK_RT_HOME=1's guard: nothing here)
struct PresentSettled { PresentSettled() {} };     // (RX_VK_PRESENT_SETTLED_WAITS: WSI/copy waits skip recorder settle)
inline void fps_wait(int, int64_t) {}
struct Lost {};
template <class T> bool has(const std::vector<T>& v, T x) { return std::find(v.begin(), v.end(), x) != v.end(); }
template <class T> void drop(std::vector<T>& v, T x) { auto it = std::find(v.begin(), v.end(), x); if (it != v.end()) v.erase(it); }
