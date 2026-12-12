// RX_VK_SYNC_WATCH_EVENT's read (vk_replay.cpp sync_watch_event_on, cut, with the real longshot_env.h): unset on; empty,
// 0, off, false, no off; 1, on, 2 on; read once (the variable changed after the first read changes nothing).
#include "self_run.h"
#include "gpu/vk/compat/longshot_env.h"
static void logf(const char*, ...) {}
#include "cut/swe_switch.inc"
static int run_case(const char* want) {
  const bool first = sync_watch_event_on();
  ScopedEnv flip("RX_VK_SYNC_WATCH_EVENT", *want == '1' ? "0" : "1");
  return first == (*want == '1') && sync_watch_event_on() == first ? 0 : 1;
}
TEST_CASE("the switch read once") {
  const struct { const char* value; const char* want; } cases[] = {{nullptr, "1"}, {"", "0"}, {"0", "0"}, {"off", "0"}, {"false", "0"},
                                                                   {"no", "0"}, {"1", "1"}, {"on", "1"}, {"2", "1"}};
  for (const auto& c : cases) {
    ScopedEnv e("RX_VK_SYNC_WATCH_EVENT", c.value);
    const char* shown = c.value ? c.value : "(unset)";
    CHECK_MESSAGE(run_self(c.want).status == 0, shown);
  }
}
LS_SELF_MAIN(run_case)
