// present_image_free's world, included once per platform side (no include guard): the engine and the present.
Device dev;
int64_t fps_clock() { return 0; }
template<class... T> void logf(const char*, T...) {}
bool present_thread_drain() { return true; }
bool invalidate_lost_surface(VkResult) { return true; }
bool swapchain_made_ready() { return present_thread_drain(); }
void retire_swapchain() {}
bool create_swapchain(uint32_t, uint32_t) { return true; }
int lost_reports = 0;
[[noreturn]] void device_lost() { ++lost_reports; throw Lost{}; }

// ---- the presentation engine: an acquire hands an image back at once; its semaphore and fence are signaled when the engine
// lets it go (AMD's driver on Windows). `shown`: whether the engine lets images go (the window seen) ----
constexpr int kImages = 4;
bool shown = true;
int next_image = 0, acquires = 0, problems = 0;
bool fence_lost = false;   // (a wait on a fence reports the device lost)
struct Pending { int image = -1; VkSemaphore semaphore = 0; VkFence fence = 0; };
std::vector<Pending> pending;      // (images handed back, not let go yet)
std::vector<VkSemaphore> signaled_semaphores;
std::vector<VkFence> signaled_fences, in_use_fences, made_fences;
uint64_t next_fence = 500;
void problem(const char* what) { ++problems; FAIL_CHECK((std::string(PLATFORM) + ": " + what)); }
void let_go(const Pending& p) {
  if (p.semaphore) signaled_semaphores.push_back(p.semaphore);
  if (p.fence) { signaled_fences.push_back(p.fence); drop(in_use_fences, p.fence); }
}
void engine_lets_go() {   // (the window seen again: every image handed back is let go)
  for (const Pending& p : pending) let_go(p);
  pending.clear();
}
VkResult vkAcquireNextImageKHR(int, VkSwapchainKHR, uint64_t, VkSemaphore semaphore, VkFence fence, uint32_t* index) {
  ++acquires;
  if (!semaphore && !fence) problem("an acquire with neither a semaphore nor a fence");
  if (fence && (has(in_use_fences, fence) || has(signaled_fences, fence)))
    problem("the acquire's fence is signaled or still in use (VUID-vkAcquireNextImageKHR-fence-01287)");
  const Pending p{next_image, semaphore, fence};
  *index = (uint32_t)next_image;
  next_image = (next_image + 1) % kImages;
  if (shown) let_go(p);
  else {
    if (fence) in_use_fences.push_back(fence);
    pending.push_back(p);
  }
  return VK_SUCCESS;
}
VkResult vkWaitForFences(int, uint32_t n, const VkFence* fences, int, uint64_t) {
  if (fence_lost) return VK_ERROR_DEVICE_LOST;
  for (uint32_t i = 0; i < n; i++)
    if (fences[i] != 13 && !has(signaled_fences, fences[i])) return VK_TIMEOUT;   // (13: the frame slot's own, done)
  return VK_SUCCESS;
}
VkResult vkResetFences(int, uint32_t n, const VkFence* fences) {
  for (uint32_t i = 0; i < n; i++) {
    if (has(in_use_fences, fences[i])) problem("a fence reset while the presentation engine may still signal it");
    drop(signaled_fences, fences[i]);
  }
  return VK_SUCCESS;
}
VkResult vkCreateFence(int, const VkFenceCreateInfo*, void*, VkFence* out) { *out = ++next_fence; made_fences.push_back(*out); return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VkResult vkCreateSemaphore(int, const VkSemaphoreCreateInfo*, void*, VkSemaphore*) { return VK_ERROR_DEVICE_LOST; }
void vkDestroyFence(int, VkFence, void*) {}
#include "cut/free_helpers.inc"

// ---- a present: the acquire, then (when it goes on) the copy's submission, read as the queue would run it ----
int submits = 0, copied_into = -1;
bool queue_held = false;   // (a submission waits on the GPU for a semaphore nothing has signaled: the replay's queue stops there)
void present(Frame& f) {
  const int64_t fence_t0 = 0;
  (void)fence_t0;
#include "cut/free_acquire.inc"
#include "cut/free_submit.inc"
  ++submits, copied_into = (int)index;
  for (uint32_t i = 0; i < si.waitSemaphoreInfoCount; i++) {
    const VkSemaphore s = si.pWaitSemaphoreInfos[i].semaphore;
    if (has(signaled_semaphores, s)) drop(signaled_semaphores, s);   // (a binary semaphore's wait takes its signal)
    else queue_held = true;
  }
}

int run() {
  Frame f;
  { VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; if (vkCreateFence(dev.device, &fi, nullptr, &acquire_fence) != VK_SUCCESS) return 1; }
  // 1. the window seen: each present acquires once and copies, and nothing waits
  for (int i = 0; i < 6; i++) present(f);
  if (acquires != 6 || submits != 6 || queue_held) problem("a present with the window seen did not copy at once");
  // 2. the window behind another one: the engine keeps the next image
  shown = false;
  const int image = next_image;
  present(f);
  if (queue_held)
    problem("the copy waits on the GPU, on the replay's queue, for an image the system has not given back: every submission "
        "after it waits too, and the GPU hang watch ends the game (#1376)");
  if (submits != 6) problem("a copy was submitted into an image the system has not given back");
  if (!queue_held) {
    const int a = acquires;
    for (int i = 0; i < 5; i++) present(f);
    if (acquires != a) problem("another image acquired while one is held (the swapchain has only so many to spare)");
    if (submits != 6 || queue_held) problem("a held image was copied into before the system gave it back");
    // 3. the window seen again: the held image is the next one copied into
    shown = true;
    engine_lets_go();
    present(f);
    if (submits != 7 || copied_into != image || queue_held) problem("the held image was not copied into once given back");
    if (acquires != a) problem("an acquire before the held image was used");
    present(f);
    if (submits != 8 || acquires != a + 1 || queue_held) problem("the next present after the held image did not go on");
    // 4. the swapchain made again while an image is held: its fence may never be signaled; the next acquire takes another
    shown = false;
    present(f);
    dev.swapchain_generation++, dev.swapchain++, next_image = 0;
    pending.clear();   // (the old swapchain's images: never given back)
    shown = true;
    const int s = submits;
    present(f);
    if (submits != s + 1 || queue_held) problem("no copy after the swapchain was made again while an image was held");
    present(f);
    if (submits != s + 2) problem("the second present on the new swapchain did not copy");
    // 5. a lost device while the image is waited for: reported
    fence_lost = true;
    bool thrown = false;
    try { present(f); } catch (const Lost&) { thrown = true; }
    if (!thrown || lost_reports != 1) problem("a lost device in the image's wait was not reported");
    fence_lost = false;
  }
  if (problems) return 1;
  std::printf("PASS (%s): an image the system keeps holds no work on the queue; held, given back, copied; fence reuse and "
        "a swapchain made again; device loss reported\n", PLATFORM);
  return 0;
}
