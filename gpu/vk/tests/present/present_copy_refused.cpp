// A present's copy the driver refuses on every try is never dropped: the game ends with a report instead of freezing.
//
// present_image resets its frame slot's fence (f.done) and submits the copy into the window's image with it, through
// submit_or_retry. A copy refused on every try (for want of memory, three tries, or one with RX_VK_SUBMIT_RETRY=0) was
// dropped, and present_image went on as if it had been made: the image was presented, its present waiting for a semaphore
// nothing signals, and at the slot's next present, three presents later, vkWaitForFences(f.done, UINT64_MAX) waited for a
// fence nothing would signal any more. The render thread stopped there with present_image_mu held: no frame again, and no
// report (the GPU hang watch reads the timeline, which owed nothing).
//
// Dropping the copy is not safe either: its command buffer holds more than the copy (the overlays' uploads, the first layouts
// of the output images made for it, the pop-outs' reads), all counted as made once recorded. So a copy refused on every try
// ends the game with a report (replay_fatal), whose reason names the VkResult and, for a refusal for want of host or graphics
// memory, says which (the crash summary reads it: graphics memory is not the PC's RAM).
//
// present_image's slot fence wait, its acquire up to the command pool's reset, its copy's submit info and everything after
// the queue's lock is taken (the submit, frame generation's present ahead, the present) are cut out of vk_replay.cpp with the
// helpers before present_image, and compiled against a model of the queue (a submit's waits, signals and fence, the fence
// signalled once a wait looks at it; submit_or_retry's tries as one call, refused on every try when asked) and of a
// presentation engine that hands images back at once, each _WIN32 side. Checked, for a refusal for want of device memory,
// of host memory, and for another reason, and with frame generation's present ahead: the game ends with a report and a log
// line, the fatal's reason naming the VkResult and out of memory only where it was; the image not presented, the refused
// copy not handed to present_commit, no wait without end; the frames before it shown.
//
// Not modelled: submit_or_retry's tries themselves (submit_retry.cpp), the present gate, the presenter thread's hand-over,
// the frame log, what the command buffer holds besides the copy, and RX_VK_TEST_SUBMIT_REFUSE.
#include "check.h"
#include "model_swap.h"
#include "submit_retry.h"
#ifdef _WIN32
#define LS_HOST_WIN 1
#endif
namespace win {
#ifndef _WIN32
#define _WIN32 1
#endif
#define PLATFORM "Windows"
#include "copy_refused_world.h"
#undef PLATFORM
}  // namespace win
#ifndef LS_HOST_WIN
#undef _WIN32
namespace lin {
#define PLATFORM "Linux"
#include "copy_refused_world.h"
#undef PLATFORM
}  // namespace lin
#endif

TEST_CASE("a copy refused on every try ends the game with a report, never presented without it nor waited for without end") {
  for (int mode = 0; mode < 4; mode++) {   // device memory, host memory, another reason, device memory with present ahead
    CHECK(win::run(mode) == 0);
#ifndef LS_HOST_WIN
    CHECK(lin::run(mode) == 0);
#endif
  }
}
