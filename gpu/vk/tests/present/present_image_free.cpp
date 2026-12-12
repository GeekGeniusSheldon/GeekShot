// A swapchain image the system has not given back holds no work on the replay's queue (#1376, #316, #1355): present_image's
// acquire and copy (vk_replay.cpp) against an engine that hands an image back before it lets it go (AMD's on Windows),
// each _WIN32 side compiled: no GPU wait for a held image, no second acquire, fences reused rightly, device loss reported.
#include "check.h"
#include "model_swap.h"
#ifdef _WIN32
#define LS_HOST_WIN 1
#endif
namespace win {
#ifndef _WIN32
#define _WIN32 1
#endif
#define PLATFORM "Windows"
#include "image_free_world.h"
#undef PLATFORM
}  // namespace win
#ifndef LS_HOST_WIN
#undef _WIN32
namespace lin {
#define PLATFORM "Linux"
#include "image_free_world.h"
#undef PLATFORM
}  // namespace lin
#endif

TEST_CASE("an image the system keeps holds no work on the queue; held, given back, copied; fences; device loss") {
  CHECK(win::run() == 0);
#ifndef LS_HOST_WIN
  CHECK(lin::run() == 0);
#endif
}
