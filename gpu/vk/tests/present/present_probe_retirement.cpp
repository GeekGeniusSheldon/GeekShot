// RX_VK_PRESENT_PROBE's resources retired at the window's close (both paths: vk_main.cpp's and Streamline's), with any of
// its creates failing: kept while the idle wait fails, destroyed once after it succeeds, after presentation and the locks.
// With the headset session on a queue of its own and its runtime stalled there, the idle wait is the renderer's queues' alone
// (PRF-39): a wait for the whole device, or for that queue, would never end.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "model_probe.h"
#include "cut/present_probe.inc"
// (RX_VK_ASYNC_DLSS: no compute queue of DLSS's here, and no frame's tail held)
static VkQueue g_dlss_async_queue = VK_NULL_HANDLE;
struct FrameTail { uint64_t by_idle = 0; };
static VkResult frame_tail_flush(uint64_t FrameTail::*) { return VK_SUCCESS; }
#include "cut/present_probe_retire.inc"
void ordinary_close() {
#include "cut/present_probe_retire_ordinary.inc"
}
void streamline_close() {
#include "cut/present_probe_retire_streamline.inc"
}

static int run_case(const char* name) {   // ("<create that fails> <0 ordinary | 1 Streamline> <1: a stalled headset queue>")
  tracking = true;
  int streamline = 0, headset = 0;
  if (std::sscanf(name, "%d %d %d", &fail_at, &streamline, &headset) != 3) return 1;
  if (headset) dev.headset_queue = handle<VkQueue>(0x31);
  TempDir dir;
  ScopedEnv on("RX_VK_PRESENT_PROBE", (dir / "probe.csv").c_str());
  if (probe_ready(0) != (fail_at < 0)) return 2;
  const size_t made_count = live.size();
  if (fail_at < 0 && made_count != 2 + 2 * kProbeSlots) return 3;
  if (fail_at > 1 && made_count == 0) return 4;
  probe_close();
  if (probe.reader) return 5;
  auto close = streamline ? streamline_close : ordinary_close;
  close();   // (the idle wait fails: nothing destroyed)
  if (live.size() != made_count || !destroyed.empty()) return 6;
  if (made_count && (waits != 1 || flushes != 1)) return 7;
  idle_ok = true;
  close();
  if (!live.empty() || destroyed.size() != made_count || present_probe_has_resources()) return 8;
  const int after = waits;
  close();   // (again: nothing more)
  if (!live.empty() || destroyed.size() != made_count) return 9;
  if (!streamline && waits != after) return 10;
  return 0;
}

TEST_CASE("every create failing in turn, on both close paths") {   // (query pool, command pool, every command buffer and fence)
  for (int path : {0, 1})
    for (int failure = -1; failure <= 1 + 4 * 32; failure = failure < 0 ? 1 : failure + 1) {
      CAPTURE(path);
      CAPTURE(failure);
      CHECK(run_self(std::to_string(failure) + " " + std::to_string(path) + " 0").status == 0);
    }
}

TEST_CASE("the headset session's queue stalled: the close's idle wait is the renderer's queues'") {
  for (int path : {0, 1})
    for (int failure : {-1, 1}) {
      CAPTURE(path);
      CAPTURE(failure);
      CHECK(run_self(std::to_string(failure) + " " + std::to_string(path) + " 1").status == 0);
    }
}

TEST_CASE("the retirement follows the probe's close, presentation and the queue's locks") {
  const std::string close = src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void) {");
  const std::string sl = src_block(read_repo_file("gpu/vk/vk_dlssg.cpp"), "bool dlssg_shutdown() {\n");
  const size_t retire = close.find("present_probe_retire();"), sl_retire = sl.find("present_probe_retire();");
  REQUIRE(retire != std::string::npos);
  REQUIRE(sl_retire != std::string::npos);
  CHECK(src_at(close, "present_probe_close();") < src_at(close, "dlssg_shutdown()"));
  CHECK(src_at(close, "present_thread_drain()") < retire);
  CHECK(src_at(close, "qk.owns_lock()") < retire);
  CHECK(src_at(sl, "lock_within(dev.present_mu)") < sl_retire);
}

LS_SELF_MAIN(run_case)
