// Acquire ahead (#1458, #1763, #3464): the presenter asks for the window's next image right after its present, and #1376's
// hang stays impossible. present_image's acquire, copy and hand-over, the presenter (vk_replay.cpp) and present_pace.h on a
// model engine (AMD-like and NVIDIA-like), each _WIN32 side, under the policy off/on with acquire_ahead unset, Off and On.
#include "self_run.h"
#include "model_swap.h"
#include "gpu/vk/present_pace.h"
namespace present_pace = mkwvk::present_pace;
#ifdef _WIN32
#define LS_HOST_WIN 1
#endif
namespace win {
#ifndef _WIN32
#define _WIN32 1
#endif
#define PLATFORM "Windows"
#include "acquire_ahead_world.h"
#undef PLATFORM
}  // namespace win
#ifndef LS_HOST_WIN
#undef _WIN32
namespace lin {
#define PLATFORM "Linux"
#include "acquire_ahead_world.h"
#undef PLATFORM
}  // namespace lin
#endif

static int run_case(const char* side) {
#ifndef LS_HOST_WIN
  if (!std::strcmp(side, "lin")) return lin::run();
#endif
  return !std::strcmp(side, "win") ? win::run() : 2;
}

TEST_CASE("acquire ahead under every policy and setting, both sides; NVIDIA-like") {
  ScopedEnv nv("MODEL_NVIDIA", nullptr);
  for (const char* side : {"win", "lin"}) {
#ifdef LS_HOST_WIN
    if (!std::strcmp(side, "lin")) continue;
#endif
    for (const char* def : {"0", "1"})   // (the policy's default: off, which no driver has now; on, every driver's)
      for (const char* setting : {(const char*)nullptr, "1", "2"}) {   // (acquire_ahead: unset, Off, On)
        ScopedEnv d("MODEL_DEFAULT_ON", def), s("MODEL_SETTING", setting);
        CAPTURE(side);
        CAPTURE(def);
        CAPTURE(setting ? setting : "unset");
        const SelfRun r = run_self(side);
        CHECK_MESSAGE(r.status == 0, r.out);
      }
  }
  ScopedEnv on("MODEL_NVIDIA", "1"), d("MODEL_DEFAULT_ON", "1"), s("MODEL_SETTING", nullptr);
  const SelfRun r = run_self("win");
  CHECK_MESSAGE(r.status == 0, r.out);
}

LS_SELF_MAIN(run_case)
