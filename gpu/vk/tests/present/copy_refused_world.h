// present_copy_refused's world, included once per platform side (no include guard): the queue, the engine and the present.
constexpr VkResult VK_ERROR_OUT_OF_HOST_MEMORY = -1, VK_ERROR_OUT_OF_DEVICE_MEMORY = -2, VK_ERROR_UNKNOWN = -13;
Device dev;
int64_t now_ns = 0;
int64_t fps_clock() { return now_ns; }
int refused_lines = 0;
template<class... T> void logf(const char* f, T...) { if (std::strstr(f, "refused")) ++refused_lines; }
int problems = 0;
void problem(const char* what) { if (++problems <= 12) FAIL_CHECK((std::string(PLATFORM) + ": " + what)); }
struct Frozen {};
[[noreturn]] void device_lost(const char* = nullptr) { throw Lost{}; }   // (the report, then the process ends)
std::string fatal_why;
[[noreturn]] void replay_fatal(const char* why) { fatal_why = why ? why : ""; throw Lost{}; }
bool present_thread_drain() { return true; }
bool invalidate_lost_surface(VkResult) { return true; }
bool swapchain_made_ready() { return true; }
void retire_swapchain() {}
bool create_swapchain(uint32_t, uint32_t) { return true; }

// ---- the queue and the presentation engine. A fence or a semaphore is signalled once its submit or acquire is made (the
// GPU and the engine are done by the next look). An acquire hands the next image not acquired back at once ----
constexpr int kImages = 4;
std::vector<VkFence> signaled;          // (fences signalled)
std::vector<VkFence> in_flight;         // (fences of copies submitted, signalled once a wait looks at them: the GPU's time)
std::vector<VkSemaphore> sem_signaled;  // (binary semaphores signalled and not waited for yet)
bool acquired[kImages];
int next_image = 0, copies = 0, shown_frames = 0;
VkResult refuse_with = VK_SUCCESS;   // (the next copy refused on every try with it)
uint64_t next_handle = 500;
VkResult vkCreateSemaphore(int, const VkSemaphoreCreateInfo*, void*, VkSemaphore* made) { *made = ++next_handle; return VK_SUCCESS; }
void vkDestroySemaphore(int, VkSemaphore s, void*) { drop(sem_signaled, s); }
VkResult vkCreateFence(int, const VkFenceCreateInfo*, void*, VkFence* made) { *made = ++next_handle; return VK_SUCCESS; }
void vkDestroyFence(int, VkFence, void*) {}
VkResult vkWaitForFences(int, uint32_t, const VkFence* f, int, uint64_t timeout) {
  if (has(in_flight, *f)) drop(in_flight, *f), signaled.push_back(*f);
  if (has(signaled, *f)) return VK_SUCCESS;
  if (timeout == UINT64_MAX) {
    problem("a wait without end for the fence of a copy that was never submitted: the game frozen, with no report");
    throw Frozen{};
  }
  now_ns += (int64_t)timeout;
  return VK_TIMEOUT;
}
VkResult vkResetFences(int, uint32_t, const VkFence* f) {
  if (has(in_flight, *f)) problem("a fence reset while its copy may still run (VUID-vkResetFences-pFences-01123)");
  drop(in_flight, *f);
  drop(signaled, *f);
  return VK_SUCCESS;
}
VkResult vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VkResult vkAcquireNextImageKHR(int, VkSwapchainKHR, uint64_t, VkSemaphore sem, VkFence fence, uint32_t* index) {
  if (!fence || has(signaled, fence)) problem("the acquire's fence is signaled (VUID-vkAcquireNextImageKHR-fence-01287)");
  if (sem && has(sem_signaled, sem))
    problem("the acquire's semaphore still has a signal nothing waited for (VUID-vkAcquireNextImageKHR-semaphore-01286)");
  int i = 0;
  while (i < kImages && acquired[(next_image + i) % kImages]) i++;
  if (i == kImages) {
    problem("every image of the swapchain acquired and none presented: the images of refused copies never given back");
    throw Frozen{};
  }
  *index = (uint32_t)((next_image + i) % kImages);
  next_image = (int)(*index + 1) % kImages;
  acquired[*index] = true;
  signaled.push_back(fence);
  if (sem) sem_signaled.push_back(sem);
  return VK_SUCCESS;
}
/// (vk_replay.cpp's, made by the GPU: the model's) its tries, refused on every one when refuse_with says so. A refused
/// submit changes nothing: its waits, signals and fence untouched
VkResult submit_or_retry(const VkSubmitInfo2& si, VkFence fence) {
  if (const VkResult r = refuse_with) {
    refuse_with = VK_SUCCESS;
    return r;
  }
  for (uint32_t i = 0; i < si.waitSemaphoreInfoCount; i++) {
    const VkSemaphore s = si.pWaitSemaphoreInfos[i].semaphore;
    if (!has(sem_signaled, s)) problem("a copy waits for a semaphore nothing signals");
    drop(sem_signaled, s);
  }
  for (uint32_t i = 0; i < si.signalSemaphoreInfoCount; i++) {
    const VkSemaphore s = si.pSignalSemaphoreInfos[i].semaphore;
    if (has(sem_signaled, s)) problem("a copy signals a semaphore whose signal nothing waited for");
    sem_signaled.push_back(s);
  }
  if (has(signaled, fence) || has(in_flight, fence))
    problem("a copy submitted with its fence signaled or in use (VUID-vkQueueSubmit2-fence-04894)");
  in_flight.push_back(fence);
  copies++;
  return VK_SUCCESS;
}
// (RX_VK_ASYNC_DLSS off: no frame's tail held, the copy submitted at once)
bool frame_tail_open = false;
VkResult frame_tail_submit(const VkSubmitInfo2& si, VkFence fence, bool, bool) { return submit_or_retry(si, fence); }
// (frame generation's present ahead, NVIDIA Reflex, AMD Anti-Lag 2, DLSS-G: none here)
struct PendingPresent { bool used = false; uint32_t index = 0; VkFence done = 0; VkSwapchainKHR swapchain = 0;
  uint64_t reflex_frame = 0, antilag_frame = 0, swapchain_generation = 0; };
PendingPresent* present_defer_into = nullptr;
uint64_t reflex_present_frame = 0, antilag_present_frame = 0;
void reflex_submit_ends() {}
const void* reflex_submit_id(const void*, uint64_t) { return nullptr; }
bool async_on() { return false; }
bool dlssg_active() { return false; }
void dlssg_hold(int64_t, int64_t) {}
void dlssg_before_present(bool) {}
int64_t present_shown_at = 0, present_shown_wait = 0;
bool present_acquire_ahead = false;
bool acquire_ahead_wanted() { return false; }
VkFence present_copy_done = VK_NULL_HANDLE;
struct { VkFence copy_fence = VK_NULL_HANDLE; } probe;
bool framelog_on() { return false; }
struct LogSlot { bool used = false; };
LogSlot log_slots[8];
/// The image's present, by the presenter or at once: it waits for the copy's semaphore, and gives the image back
bool present_out(uint32_t index, std::unique_lock<QueueLock>&, OutputTrialSource = {}, bool = false) {
  if (!has(sem_signaled, dev.swap_rendered[index]))
    problem("an image presented whose copy was never submitted: its present waits for a semaphore nothing signals");
  drop(sem_signaled, dev.swap_rendered[index]);
  if (!acquired[index]) problem("an image presented that is not acquired");
  acquired[index] = false;
  shown_frames++;
  return true;
}
#include "cut/free_helpers.inc"

uint32_t frame_index = 0;
void present_image(Frame* frames, VkImage src) {
  const uint32_t slot = frame_index % 3;   // (3 slots: frame generation off)
  Frame& f = frames[slot];
  const int log_slot = (int)slot;
  frame_index = (slot + 1) % 3;
  const OutputTrialSource trial;
  const bool preview_path = false;
  const int64_t fence_t0 = 0;
#include "cut/copy_wait.inc"
#include "cut/free_acquire.inc"
#include "cut/free_submit.inc"
  std::unique_lock qk(dev.present_mu);
#include "cut/copy_after.inc"
}

Frame frames[3];
bool frozen = false, lost = false;
void present() {
  if (frozen || lost) return;
  now_ns += 16000000;
  try {
    present_image(frames, 1);
  } catch (const Frozen&) {
    frozen = true;
  } catch (const Lost&) {
    lost = true;
  }
}
/// n presents, each copied and shown
void expect_shown(int n, const char* what) {
  const int was = shown_frames;
  for (int i = 0; i < n; i++) present();
  if (!frozen && shown_frames != was + n) problem(what);
}
/// a present whose copy is refused on every try: the game ends with a report, its image not presented
void expect_ended(VkResult refused, const char* what) {
  const int was = shown_frames, lines = refused_lines;
  refuse_with = refused;
  present();
  if (!lost) problem(what);
  if (shown_frames != was) problem("a refused copy's image presented");
  if (lost && refused_lines == lines) problem("the game ended over a refused copy without a log line saying so");
  if (lost) {
    // (the code closed by ")" or ",": "VkResult -1" alone is also found in "VkResult -13")
    char code[32], code_end[32];
    std::snprintf(code, sizeof code, "(VkResult %d)", (int)refused);
    std::snprintf(code_end, sizeof code_end, "(VkResult %d,", (int)refused);
    if (fatal_why.find(code) == std::string::npos && fatal_why.find(code_end) == std::string::npos)
      problem("the fatal's reason does not name the VkResult");
    const bool host = fatal_why.find("out of host memory") != std::string::npos;
    const bool device = fatal_why.find("out of graphics memory") != std::string::npos;
    if (host != (refused == VK_ERROR_OUT_OF_HOST_MEMORY) || device != (refused == VK_ERROR_OUT_OF_DEVICE_MEMORY))
      problem("the fatal's reason names out of memory wrongly for this refusal");
    if (fatal_why.find("out of memory") != std::string::npos || fatal_why.find("RAM") != std::string::npos)
      problem("the fatal's reason gives a memory diagnosis the crash summary would read as the PC's RAM");
  }
}

int run(int mode) {
  dev = Device();
  signaled.clear(), in_flight.clear(), sem_signaled.clear();
  std::fill(acquired, acquired + kImages, false);
  next_image = copies = shown_frames = problems = refused_lines = 0;
  frame_index = 0, frozen = lost = false, now_ns = 0, refuse_with = VK_SUCCESS, fatal_why.clear();
  dev.props.vendorID = 0x10de;   // (NVIDIA's: on Windows the acquire signals a semaphore too)
  for (int i = 0; i < 3; i++) {
    frames[i] = Frame();
    frames[i].done = 101 + (uint64_t)i;
    signaled.push_back(frames[i].done);   // (made signaled: vk_replay.cpp's VK_FENCE_CREATE_SIGNALED_BIT)
  }
  { VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; if (vkCreateFence(dev.device, &fi, nullptr, &acquire_fence) != VK_SUCCESS) return 1; }
  expect_shown(6, "before any refusal: not one frame shown each present");
  {   // frame generation's present ahead: a copy made handed to present_commit
    PendingPresent p;
    present_defer_into = &p;
    present();
    present_defer_into = nullptr;
    if (!p.used) problem("a copy made not handed to present_commit (present ahead)");
    else {
      std::unique_lock qk(dev.present_mu);
      present_out(p.index, qk);
    }
  }
  expect_shown(4, "not one frame shown each present");
  const VkResult refused = mode == 1 ? VK_ERROR_OUT_OF_HOST_MEMORY : mode == 2 ? VK_ERROR_UNKNOWN : VK_ERROR_OUT_OF_DEVICE_MEMORY;
  PendingPresent ahead;
  if (mode == 3) present_defer_into = &ahead;   // (frame generation's present ahead: the refused copy's)
  expect_ended(refused, "a copy refused on every try: the game neither shows it nor ends with a report");
  present_defer_into = nullptr;
  if (ahead.used) problem("a refused copy handed to present_commit (frame generation's present ahead)");
  for (int i = 0; i < 3; i++) present();   // (only where the game went on: the refused copy's slot again)
  if (frozen) problem("the game frozen");
  return problems ? 1 : 0;
}
