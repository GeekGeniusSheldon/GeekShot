// The render thread's waits summed for RX_VK_RT_HOME's guard (rt_pin.cpp): the real FpsRtWait, fps_rt_wait_sum and
// fps_rt_waited cut from vk_fps.h/.cpp: once asked, with the Breakdown off, by kind, kind -1 not in the lane, one thread only.
#include "check.h"
#include "std_all.h"
namespace mkwvk {
namespace fps_stats {
enum RenderPart { kRtWork, kRtGpu, kRtIdle, kRtParts };
}
namespace fs = fps_stats;
static int64_t now_ns = 1000;
static bool breakdown = false;
static int clock_reads = 0;
static int64_t fps_clock() { clock_reads++; return now_ns; }
static bool fps_breakdown_on() { return breakdown; }
#include "cut/fps_rt_wait_decl.inc"
;
std::atomic<int64_t> rt_wait[fs::kRtParts];
std::atomic<bool> rt_running{false};
#include "cut/fps_rt_wait.inc"
}   // namespace mkwvk
using namespace mkwvk;
static void wait_ms(int kind, int ms) {
    FpsRtWait w(kind);
    now_ns += ms * 1000000ll;
}
TEST_CASE("the render thread's waits summed for RX_VK_RT_HOME's guard") {
    wait_ms(fs::kRtIdle, 5);
    CHECK_MESSAGE(fps_rt_waited() == 0, "before the render thread: nothing summed");
    fps_render_thread();
    wait_ms(fs::kRtIdle, 5);
    CHECK_MESSAGE(fps_rt_waited() == 0, "the render thread, the sum not asked for: nothing summed");
    breakdown = true;
    const int reads = clock_reads;
    wait_ms(-1, 1);   // (the guard's own kind, the Breakdown on, the guard's sum off: nothing timed)
    CHECK_MESSAGE((clock_reads == reads && rt_wait[fs::kRtWork].load() == 0), "kind -1 with the guard's sum off: no clock read");
    breakdown = false;
    fps_rt_wait_sum();
    wait_ms(fs::kRtIdle, 5);
    CHECK_MESSAGE((fps_rt_waited() == 5000000 && rt_wait[fs::kRtIdle].load() == 0), "asked, the Breakdown off: 5 ms summed, the lane untouched");
    breakdown = true;
    wait_ms(fs::kRtGpu, 3);
    CHECK_MESSAGE((fps_rt_waited() == 8000000 && rt_wait[fs::kRtGpu].load() == 3000000), "the Breakdown on: summed and the lane's too");
    CHECK_MESSAGE((fps_rt_waited(fs::kRtIdle) == 5000000 && fps_rt_waited(fs::kRtGpu) == 3000000 && fps_rt_waited(fs::kRtWork) == 0),
          "by kind: 5 ms for jobs, 3 ms for slots");
    wait_ms(-1, 4);   // (the present's fence: the guard's wait alone)
    CHECK_MESSAGE((fps_rt_waited() == 12000000 && fps_rt_waited(fs::kRtIdle) == 5000000 && fps_rt_waited(fs::kRtGpu) == 3000000 &&
          rt_wait[fs::kRtWork].load() == 0 && rt_wait[fs::kRtGpu].load() == 3000000 && rt_wait[fs::kRtIdle].load() == 0),
          "kind -1: summed in all, not by kind, not in the lane");
    int64_t other = -1;
    std::thread t([&] { fps_rt_wait_sum(); wait_ms(fs::kRtIdle, 7); other = fps_rt_waited(); });
    t.join();
    CHECK_MESSAGE((other == 0 && fps_rt_waited() == 12000000), "another thread: nothing summed there, the render thread's sum unchanged");
}
