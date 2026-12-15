// RX_VK_PRESENT_PROBE's world (present_probe, present_probe_retirement): the renderer's stand-ins and a made-up GPU (a
// copy's timestamp written as it is recorded, the probe's own as they are submitted; its thread can be held at its fences).
#pragma once
#define VK_NO_PROTOTYPES
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include <vulkan/vulkan.h>
#include "std_all.h"
#include <condition_variable>

// (stand-ins for the renderer's)
std::mutex out_mu;
void logf(const char* fmt, ...) {
  std::lock_guard lk(out_mu);
  va_list ap;
  va_start(ap, fmt);
  std::printf("LOG ");
  std::vprintf(fmt, ap);
  std::printf("\n");
  std::fflush(stdout);
  va_end(ap);
}
int64_t gtl_now() { return (int64_t)std::chrono::steady_clock::now().time_since_epoch().count(); }
std::atomic<int> vk_calls{0}, presents{0}, submits{0};
[[noreturn]] void device_lost(const char* = nullptr) {
  std::printf("LOST\nCALLS %d PRESENTS %d SUBMITS %d\n", vk_calls.load(), presents.load(), submits.load());
  std::fflush(stdout);
  std::_Exit(3);
}
template <class H> H handle(uintptr_t v) { return reinterpret_cast<H>(v); }
// (probe_retirement: the create that fails, counted from 1; the handles made and destroyed, a destroy only once idle)
int fail_at = -1, creates = 0, waits = 0, flushes = 0;
bool tracking = false, idle_ok = false;
std::set<uintptr_t> live, destroyed;
bool fail_create() { return ++creates == fail_at; }
template <class H> void made(H h) { if (tracking && !live.insert((uintptr_t)h).second) std::abort(); }
template <class H> void gone(H h) { if (!idle_ok || !live.erase((uintptr_t)h) || !destroyed.insert((uintptr_t)h).second) std::abort(); }
struct Dev {
  VkDevice device = handle<VkDevice>(0x10);
  VkPhysicalDevice physical = handle<VkPhysicalDevice>(0x20);
  uint32_t queue_family = 0, present_family = 0;
  bool present_queue_supported = false, host_query_reset = true;
  VkQueue queue = handle<VkQueue>(0x30), present_queue = VK_NULL_HANDLE;
  VkQueue headset_queue = VK_NULL_HANDLE;   // (probe_retirement: the headset session's own queue, its runtime stalled on it)
  VkPhysicalDeviceProperties props{};
  std::mutex present_queue_mu, presenter_queue_mu;
} dev;
struct PendingPresent { int unused = 0; };

// (the made-up GPU: a copy's commands run as they are recorded, the probe's own when they are submitted)
struct Query { uint64_t value = 0; bool avail = false; };
std::mutex gpu_mu;
std::condition_variable gate_cv;
bool gate_open = true;     // (the probe's thread held at its fences while false)
Query queries[512];
std::map<VkCommandBuffer, std::vector<std::pair<int, uint32_t>>> recorded;   // (0 a reset, 1 a timestamp; the query)
std::map<VkFence, bool> signalled;
uint64_t tick = 5000000, next_copy = 0;
int late_ms = 0;       // (a copy run this long after it is recorded, its reset with it; -1 never)
std::atomic<int> host_resets{0};
bool probes_unread = false;  // (the probe's own two queries' results not given)
int unsignalled = -1;    // (the submit, counted from 1, whose fence is never signalled)
int refused = -1;      // (the submit, counted from 1, the driver refuses with refusal: nothing run, nothing signalled)
VkResult refusal = VK_SUCCESS, present_result = VK_SUCCESS;
const VkCommandBuffer COPY_CMD = handle<VkCommandBuffer>(0x7000);
void run_op(int kind, uint32_t q, uint64_t value) {
  if (kind == 0) queries[q].avail = false;
  else queries[q].value = value, queries[q].avail = true;
}
void op(VkCommandBuffer cb, int kind, uint32_t q) {
  std::unique_lock lk(gpu_mu);
  if (cb != COPY_CMD) { recorded[cb].push_back({kind, q}); return; }
  if (late_ms) {   // (the copy run later: its reset and its timestamp both then)
    if (kind == 0 || late_ms < 0) return;
    const uint64_t value = next_copy;
    const int ms = late_ms;
    std::thread([q, value, ms] {
      std::this_thread::sleep_for(std::chrono::milliseconds(ms));
      std::lock_guard lk(gpu_mu);
      run_op(0, q, value);
      run_op(1, q, value);
    }).detach();
    return;
  }
  run_op(kind, q, next_copy);
}
namespace vkx {
void vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t* n, VkQueueFamilyProperties* p) {
  ++vk_calls;
  if (p) {   // (0 the replay's; 1 a compute family, the Present queue row's)
    p[0] = {};
    p[0].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    p[0].queueCount = 1;
    p[0].timestampValidBits = 64;
    p[1] = p[0];
    p[1].queueFlags = VK_QUEUE_COMPUTE_BIT;
  }
  *n = 2;
}
VkResult vkCreateQueryPool(VkDevice, const VkQueryPoolCreateInfo* ci, const VkAllocationCallbacks*, VkQueryPool* out) {
  ++vk_calls;
  if (ci->queryCount > 512) return VK_ERROR_OUT_OF_HOST_MEMORY;
  if (fail_create()) { *out = handle<VkQueryPool>(0xbad1); return VK_ERROR_OUT_OF_HOST_MEMORY; }
  *out = handle<VkQueryPool>(0x100);
  made(*out);
  return VK_SUCCESS;
}
VkResult vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* out) {
  ++vk_calls;
  if (fail_create()) { *out = handle<VkCommandPool>(0xbad2); return VK_ERROR_OUT_OF_HOST_MEMORY; }
  *out = handle<VkCommandPool>(0x200);
  made(*out);
  return VK_SUCCESS;
}
VkResult vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
  static uintptr_t n = 0x1000;
  ++vk_calls;
  if (fail_create()) return VK_ERROR_OUT_OF_HOST_MEMORY;
  *out = handle<VkCommandBuffer>(n += 16);
  return VK_SUCCESS;
}
VkResult vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { ++vk_calls; return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer) { ++vk_calls; return VK_SUCCESS; }
void vkCmdResetQueryPool(VkCommandBuffer cb, VkQueryPool, uint32_t first, uint32_t count) {
  ++vk_calls;
  for (uint32_t i = 0; i < count; i++) op(cb, 0, first + i);
}
void vkCmdWriteTimestamp2(VkCommandBuffer cb, VkPipelineStageFlags2, VkQueryPool, uint32_t q) { ++vk_calls; op(cb, 1, q); }
void vkResetQueryPool(VkDevice, VkQueryPool, uint32_t first, uint32_t count) {   // (from the CPU: at once)
  ++vk_calls, ++host_resets;
  std::lock_guard lk(gpu_mu);
  for (uint32_t i = 0; i < count; i++) run_op(0, first + i, 0);
}
VkResult vkCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* out) {
  static uintptr_t n = 0x3000;
  ++vk_calls;
  if (fail_create()) { *out = handle<VkFence>(0xbad3); return VK_ERROR_OUT_OF_HOST_MEMORY; }
  *out = handle<VkFence>(n += 16);
  made(*out);
  return VK_SUCCESS;
}
VkResult vkQueueSubmit2(VkQueue, uint32_t, const VkSubmitInfo2* si, VkFence f) {
  ++vk_calls;
  const int n = ++submits;
  if (n == refused) return refusal;
  std::lock_guard lk(gpu_mu);
  for (const auto& [kind, q] : recorded[si->pCommandBufferInfos[0].commandBuffer]) run_op(kind, q, ++tick);
  if (n != unsignalled) signalled[f] = true;
  return VK_SUCCESS;
}
VkResult vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR*) { ++vk_calls, ++presents; return present_result; }
VkResult vkWaitForFences(VkDevice, uint32_t, const VkFence* f, VkBool32, uint64_t timeout) {
  ++vk_calls;
  if (*f == handle<VkFence>(0x9000)) return VK_SUCCESS;   // (the copy's fence, read at the present's call and return: done)
  std::unique_lock lk(gpu_mu);
  gate_cv.wait(lk, [] { return gate_open; });
  if (signalled[*f]) return VK_SUCCESS;
  lk.unlock();   // (not signalled: the whole timeout waited, as a driver does)
  std::this_thread::sleep_for(std::chrono::nanoseconds(timeout));
  lk.lock();
  return signalled[*f] ? VK_SUCCESS : VK_TIMEOUT;
}
VkResult vkResetFences(VkDevice, uint32_t n, const VkFence* f) {
  ++vk_calls;
  std::lock_guard lk(gpu_mu);
  for (uint32_t i = 0; i < n; i++) signalled[f[i]] = false;
  return VK_SUCCESS;
}
VkResult vkGetQueryPoolResults(VkDevice, VkQueryPool, uint32_t first, uint32_t count, size_t, void* data, VkDeviceSize stride,
                 VkQueryResultFlags flags) {
  ++vk_calls;
  std::lock_guard lk(gpu_mu);
  if (probes_unread && first < 64) return VK_NOT_READY;
  bool all = true;
  for (uint32_t i = 0; i < count; i++) {
    const Query& q = queries[first + i];
    uint64_t* at = (uint64_t*)((char*)data + i * stride);
    if (q.avail) at[0] = q.value;
    if (flags & VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) at[1] = q.avail;
    all = all && q.avail;
  }
  return all ? VK_SUCCESS : VK_NOT_READY;
}
// (with a headset session's queue whose runtime is stalled: a wait for the whole device, or for that queue, never ends)
VkResult vkDeviceWaitIdle(VkDevice) {
  if (dev.headset_queue) std::abort();
  ++waits;
  return idle_ok ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}
VkResult vkQueueWaitIdle(VkQueue q) {
  if (q != dev.queue && q != dev.present_queue) std::abort();
  ++waits;
  return idle_ok ? VK_SUCCESS : VK_ERROR_DEVICE_LOST;
}
void vkDestroyFence(VkDevice, VkFence h, const VkAllocationCallbacks*) { gone(h); }
void vkDestroyCommandPool(VkDevice, VkCommandPool h, const VkAllocationCallbacks*) { gone(h); }
void vkDestroyQueryPool(VkDevice, VkQueryPool h, const VkAllocationCallbacks*) { gone(h); }
}  // namespace vkx
using namespace vkx;
void queue_flush_locked() { ++flushes; }
void present_gate_release_locked() {}   // (the present gate, #3298: none made here)
struct QueueCall { explicit QueueCall(const char*) {} };   // (vk_internal.h: a long hold's line names the call)
