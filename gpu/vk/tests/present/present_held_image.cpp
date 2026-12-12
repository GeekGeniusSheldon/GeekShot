// A window's image held and never given back makes the swapchain again, so the picture does not freeze for good (#1482),
// the old one let go first (#2727: AMD's vkCreateSwapchainKHR waited 20 s for it): present_image's acquire (vk_replay.cpp)
// on a clock-driven engine, each _WIN32 side: a self-ended hold left alone, remakes kept apart, a failed one retried.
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
#include "held_image_world.h"
#undef PLATFORM
}  // namespace win
#ifndef LS_HOST_WIN
#undef _WIN32
namespace lin {
#define PLATFORM "Linux"
#include "held_image_world.h"
#undef PLATFORM
}  // namespace lin
#endif

TEST_CASE("a held image never let go makes the swapchain again (#1482), without its old one (#2727), kept apart, retried") {
  CHECK(win::run() == 0);
#ifndef LS_HOST_WIN
  CHECK(lin::run() == 0);
#endif
}
