// present_held_image's world, included once per platform side (no include guard): a clock, the engine and the present.
Device dev;
VkResult vkCreateSemaphore(int, const VkSemaphoreCreateInfo*, void*, VkSemaphore*) { return VK_ERROR_DEVICE_LOST; }
void vkDestroyFence(int, VkFence, void*) {}
constexpr int64_t kMs = 1000000;
int64_t now_ns = 0;   // (the model's clock: the frames and the waits move it)
int64_t fps_clock() { return now_ns; }
int remake_lines = 0;
template<class... T> void logf(const char* f, T...) {
  if (std::strstr(f, "the swapchain made again")) ++remake_lines;
}
int problems = 0;
void problem(const char* what) { if (++problems <= 12) FAIL_CHECK((std::string(PLATFORM) + ": " + what)); }
bool drained = false;   // (present_thread_drain since the last acquire)
bool present_thread_drain() { drained = true; return true; }
bool invalidate_lost_surface(VkResult) { return true; }
[[noreturn]] void device_lost() { throw Lost{}; }

// ---- the presentation engine: an acquire hands an image back at once; its fence is signaled when the engine lets the image
// go. shown: the window seen, images let go at once. Hidden: kept until engine_lets_go, or never (#1482: only another image
// shown would let it go, and none is) ----
constexpr int kImages = 4;
bool shown = true;
int next_image = 0, submits = 0, remakes = 0, remake_tries = 0;
bool remake_fails = false;   // (create_swapchain makes none: a window with no size)
std::vector<VkFence> signaled, in_use;
uint64_t next_fence = 500;
void engine_lets_go() { for (VkFence f : in_use) signaled.push_back(f); in_use.clear(); }
bool readiness_fails_once = false;
bool swapchain_made_ready() {   // (a busy presenter can finish between two readiness checks)
  if (readiness_fails_once) { readiness_fails_once = false; return false; }
  return drained;
}
VkSwapchainKHR chains = 1;   // (the swapchains made so far)
void retire_swapchain() {   // (vk_main.cpp: the device idle, the chain destroyed; its held image with it)
  if (!dev.present_mu.held) problem("the swapchain let go without the queue's lock");
  if (!drained) problem("the swapchain let go with the presenter not drained first");
  if (dev.swapchain) dev.swapchain = VK_NULL_HANDLE, dev.swapchain_generation++;
}
bool create_swapchain(uint32_t, uint32_t) {
  ++remake_tries;
  if (!swapchain_made_ready()) return false;
  if (!drained) problem("the swapchain made again with the presenter not drained first");
  if (!dev.present_mu.held) problem("the swapchain made again without the queue's lock");
  // (#2727: AMD's Windows driver, given a swapchain with an image held as oldSwapchain, did not return from
  // vkCreateSwapchainKHR for 20 s, or ever: the queue's lock held all that time, the recorder and the game stopped)
  if (dev.swapchain)
    problem("the swapchain made again for a held image with the old one as oldSwapchain (its image still held: AMD's "
        "vkCreateSwapchainKHR waited 20 s for it, #2727)");
  if (remake_fails) return false;
  ++remakes;
  dev.swapchain_generation++, dev.swapchain = ++chains, next_image = 0;
  in_use.clear();   // (the old swapchain's images: never let go, their fences never signaled)
  return true;
}
VkResult vkAcquireNextImageKHR(int, VkSwapchainKHR sc, uint64_t, VkSemaphore, VkFence fence, uint32_t* index) {
  drained = false;
  if (sc != dev.swapchain) problem("an acquire on a swapchain made again since");
  if (!fence || has(in_use, fence) || has(signaled, fence))
    problem("the acquire's fence is signaled or still in use (VUID-vkAcquireNextImageKHR-fence-01287)");
  *index = (uint32_t)next_image;
  next_image = (next_image + 1) % kImages;
  if (shown) signaled.push_back(fence);
  else in_use.push_back(fence);
  return VK_SUCCESS;
}
VkResult vkWaitForFences(int, uint32_t, const VkFence* f, int, uint64_t timeout) {
  if (*f == 13 || has(signaled, *f)) return VK_SUCCESS;   // (13: the frame slot's own, done)
  if (timeout == UINT64_MAX) { problem("a wait without end on an image not let go"); return VK_TIMEOUT; }
  now_ns += (int64_t)timeout;
  return VK_TIMEOUT;
}
VkResult vkResetFences(int, uint32_t, const VkFence* f) {
  if (*f == 13) return VK_SUCCESS;
  if (has(in_use, *f)) problem("a fence reset while the presentation engine may still signal it");
  drop(signaled, *f);
  return VK_SUCCESS;
}
VkResult vkCreateFence(int, const VkFenceCreateInfo*, void*, VkFence* made) { *made = ++next_fence; return VK_SUCCESS; }
VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
#include "cut/held_helpers.inc"

void present(Frame& f) {
  const int64_t fence_t0 = 0;
  (void)fence_t0;
  // (present_image_with_trial's no-swapchain recovery, before the acquire section)
  if (!dev.swapchain) {
    present_thread_drain();
    std::lock_guard qk(dev.present_mu);
    if (!create_swapchain(dev.swap_extent.width, dev.swap_extent.height)) return;
  }
#include "cut/held_acquire.inc"
#include "cut/free_submit.inc"
  (void)si;
  ++submits;
}

Frame fr;
void step() { now_ns += 16 * kMs; present(fr); }   // (a frame of 16 ms, then its present)
/// Steps until a frame is copied or `limit_ns` of the clock has gone: the time it took (-1: none copied)
int64_t until_copied(int64_t limit_ns) {
  const int64_t t0 = now_ns;
  for (int s = submits; now_ns - t0 < limit_ns;) {
    step();
    if (submits != s) return now_ns - t0;
  }
  return -1;
}

int run() {
  // 1. the window seen: a copy each present, no swapchain made again
  for (int i = 0; i < 10; i++) step();
  if (submits != 10 || remake_tries) problem("the window seen: not one copy each present, or a swapchain made again");
  // 2. a hold the system ends itself: hidden 0.5 s, then the image let go
  shown = false;
  for (int64_t t0 = now_ns; now_ns - t0 < 500 * kMs;) step();
  shown = true;
  engine_lets_go();
  if (until_copied(100 * kMs) < 0) problem("the held image let go: no copy after it");
  if (remake_tries) problem("a hold the system ended itself within a second made the swapchain again");
  // 3. #1482: hidden (Alt+Tab), then seen again, the held image never let go
  shown = false;
  const int64_t hold_t0 = now_ns;
  step();
  const int s3 = submits;
  shown = true;   // (in front again: new images let go at once, the held one never)
  const int64_t took = until_copied(3000 * kMs);
  if (took < 0)
    problem("the window seen again, its held image never let go: no frame copied in 3 s, the picture frozen until the "
        "swapchain is made again by hand (F11, #1482)");
  else {
    if (now_ns - hold_t0 > 1500 * kMs) problem("the swapchain made again more than 1.5 s after the hold began");
    if (remakes != 1) problem("not one swapchain made again for the hold");
    if (!remake_lines) problem("the swapchain made again for a hold without a log line saying so");
    const int s = submits;
    for (int i = 0; i < 10; i++) step();
    if (submits != s + 10) problem("after the swapchain was made again: not one copy each present");
  }
  (void)s3;
  // 4. hidden 20 s: a few remakes, further apart; then seen again, frames shown within 5 s
  shown = false;
  const int r4 = remakes, t4 = remake_tries;
  for (int64_t t0 = now_ns; now_ns - t0 < 20000 * kMs;) step();
  const int made = remakes - r4;
  if (remake_tries - t4 > 7) problem("the window hidden 20 s: the swapchain made again more than 7 times (not kept apart)");
  if (made < 3) problem("the window hidden 20 s: the swapchain made again fewer than 3 times");
  shown = true;
  if (until_copied(5000 * kMs) < 0) problem("the window seen again after 20 s hidden: no frame in 5 s");
  for (int i = 0; i < 5; i++) step();
  // 5. A busy presenter keeps the held chain; after a failed remake, each present retries until creation succeeds.
  shown = false;
  remake_fails = true;
  const int t5 = remake_tries;
  readiness_fails_once = true;
  for (int64_t t0 = now_ns; readiness_fails_once && now_ns - t0 < 5000 * kMs;) step();
  if (readiness_fails_once) problem("a held image never let go: no readiness check in 5 s");
  if (remake_tries != t5 || !dev.swapchain) problem("a busy presenter did not keep the held swapchain");
  for (int64_t t0 = now_ns; remake_tries == t5 && now_ns - t0 < 5000 * kMs;) step();
  if (remake_tries != t5 + 1 || dev.swapchain) problem("a failed remake did not leave the swapchain gone");
  const int t5_failed = remake_tries;
  for (int i = 0; i < 3; i++) step();
  if (remake_tries != t5_failed + 3 || dev.swapchain) problem("a missing swapchain was not retried each present");
  remake_fails = false;
  shown = true;
  step();
  if (!dev.swapchain || remake_tries != t5_failed + 4) problem("a missing swapchain was not restored on retry");
  if (until_copied(100 * kMs) < 0) problem("after recovery from a failed remake: no frame copied");
  if (problems) return 1;
  std::printf("PASS (%s): a hold the system ends itself left as it is; a held image never let go makes the swapchain again "
        "within 1.5 s, frames copied after it; remakes kept apart while hidden; a busy presenter keeps the chain; "
        "a failed remake is retried each present until recovery\n", PLATFORM);
  return 0;
}
