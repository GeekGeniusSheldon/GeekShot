// RX_VK_READBACK_EARLY (vk_memory.cpp, vk_replay.cpp): a CPU read of GPU results written in place waits for its last
// writer's part, which ends right after it. Seven programs, one per RE_<part>: the pages' notes, invalidate's early choice,
// the diagnostic's target, the recording's open/close, the release probe, RX_VK_LOG_EARLY_CHECK and the writers' spans.
#if defined(RE_MEMORY)
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
constexpr uint64_t kPageShift = 12, kChunkPages = 16, kPages = 1024;
#include "readback_early.h"   // (and its rule; with compat/longshot_env.h's env_on)
#include "page_marks.h"   // (wb_ever, which wb_pages_note marks: invalidate_quick)
using mkwvk::PageMarks;
static void logf(const char*, ...) {}
static struct { struct { char deviceName[256]; } props; } dev = {{""}};   // (the device's name: not asked; the pools' mirror is)
static bool replay_render_thread_on() { return false; }
namespace {
bool mirror_on() { return std::getenv("TEST_EARLY_MIRRORS") != nullptr; }   // (a discrete card's pools: the default is off)
}  // namespace
constexpr uint32_t kRbWriterUb = 0x10000, kRbWriterWb = 0x10001;
struct RbWriter {
  uint64_t value = 0, part = 0, work = 0, key = 0;
  uint32_t what = 0;
};
bool rb_writers_on();
bool readback_early_on();
static void early_check_gpu_write(uint64_t, uint64_t, uint64_t, uint64_t, int) {}   // (RX_VK_LOG_EARLY_CHECK: below)
uint64_t memory_in_place_writer_part(uint64_t guest, uint64_t size, uint64_t whole);
void memory_rb_waited(uint64_t guest, uint64_t size);
bool memory_rb_waited_range(uint64_t guest, uint64_t size);
bool memory_split_wanted();
bool memory_readback_early_active();
namespace {
#include "cut/re_pages.inc"
#include "cut/re_rec_part.inc"
}  // namespace
#include "cut/re_writers.inc"
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
constexpr uint64_t P = 4096;
constexpr uint32_t kDispatch = 27, kCopy = 6;   // (any op but the uniform updates)
static void write(uint64_t lo, uint64_t hi, uint64_t value, uint64_t rec, uint32_t what) {   // (as note_direct_write)
  mem_rec_part = rec;
  memory_writer_note(what, 0);
  early_in_place_write(lo, hi, value);
  if (hi - lo <= (1u << 20)) wb_pages_note(lo, hi, value, 0);
}
int main(int argc, char** argv) {
  const bool on = argc > 1 && !std::strcmp(argv[1], "on");
  check(readback_early_on() == on, "the switch is read");
  write(1 * P, 1 * P + 64, 10, 5, kDispatch);
  check(!memory_readback_early_active(), "idle before a read of pages written in place waited");
  check(memory_in_place_writer_part(1 * P, 64, 10) == 0, "before any read waited: nothing kept");
  check(!memory_split_wanted(), "and no split asked for");
  memory_rb_waited(1 * P, 0x3980);   // (pages 1-4)
  check(memory_rb_waited_range(1 * P + 100, 8) == on, "a range whose read waited is known");
  check(memory_readback_early_active() == on, "and the tracking in use");
  check(!memory_rb_waited_range(9 * P, 8), "another is not");
  write(1 * P, 1 * P + 0x3980, 11, 7, kDispatch);
  check(memory_in_place_writer_part(1 * P, 0x3980, 11) == (on ? 7u : 0u), "a write in place to it keeps its part");
  check(memory_split_wanted() == on, "and asks for its part to end");
  check(!memory_split_wanted(), "once");
  check(memory_in_place_writer_part(1 * P, 0x3980, 12) == 0, "a newer write it did not see: the whole submission");
  write(2 * P, 2 * P + 64, 11, 8, kCopy);
  check(memory_in_place_writer_part(1 * P, 0x3980, 11) == (on ? 8u : 0u), "the latest part of the submission's writes to its pages");
  check(memory_split_wanted() == on, "a copy asks for its part to end too");
  write(9 * P, 10 * P, 12, 9, kDispatch);
  check(!memory_split_wanted(), "a write elsewhere asks for no split");
  check(memory_in_place_writer_part(9 * P, 64, 12) == 0, "and keeps nothing");
  write(0, 320 * P, 13, 10, kDispatch);   // (1.25 MiB: past note_direct_write's 1 MB for the plain wait, kept here whatever its size)
  check(memory_split_wanted() == on, "a write over 1 MB over it asks for its part to end");
  check(memory_in_place_writer_part(1 * P, 0x3980, 11) == 0,
      "and the read of what the plain wait knows (11) no longer finds 11's write there: the whole submission");
  write(1 * P, 1 * P + 64, 14, 11, kRbWriterUb);
  check(memory_in_place_writer_part(1 * P, 64, 14) == (on ? 11u : 0u), "the uniform updates' write keeps its part");
  check(!memory_split_wanted(), "but asks for no split: written at their part's end already");
  // (a range widened over a page that the same submission wrote before: that write was not seen)
  memory_rb_waited(20 * P, 64);
  write(20 * P, 20 * P + 64, 15, 12, kDispatch);
  write(21 * P, 21 * P + 64, 15, 13, kDispatch);   // (page 21: no range of it yet)
  (void)memory_split_wanted();
  memory_rb_waited(20 * P, 2 * P);
  check(memory_in_place_writer_part(20 * P, 2 * P, 15) == 0, "a range widened over a page its submission wrote unseen: the whole submission");
  check(memory_in_place_writer_part(20 * P, 64, 15) == (on ? 12u : 0u), "its first page alone: that page's part");
  write(21 * P, 21 * P + 64, 15, 14, kDispatch);
  check(memory_in_place_writer_part(20 * P, 2 * P, 15) == (on ? 14u : 0u), "seen once written again: the later part");
  (void)memory_split_wanted();
  // (two ranges of one page: a write of the page's other bytes in a later part is seen, for the page)
  memory_rb_waited(30 * P, 64);
  write(30 * P, 30 * P + 64, 16, 15, kDispatch);
  check(memory_split_wanted() == on, "a write of the bytes read asks for its part to end");
  write(30 * P + 128, 30 * P + 192, 16, 16, kDispatch);
  check(!memory_split_wanted(), "a write of the page's other bytes asks for no split");
  check(memory_in_place_writer_part(30 * P, 64, 16) == (on ? 16u : 0u), "but is the page's newest writer: its part");
  memory_rb_waited(30 * P + 128, 64);
  check(memory_in_place_writer_part(30 * P + 128, 64, 16) == (on ? 16u : 0u), "and for a second range of the page");
  write(31 * P, 31 * P + 64, 16, 17, kDispatch);   // (page 31: in no range)
  check(memory_in_place_writer_part(30 * P, 2 * P, 16) == 0, "a range reaching past it into a page written unseen: the whole submission");
  // (a write over 1 MiB later in the same submission: noted in early_pages but not in wb_pages, note_direct_write. zeldaootr's
  // and mooki's reviews of https://git.magicbean.dev/MagicBeanDev/Longshot/pulls/303)
  memory_rb_waited(400 * P, 4 * P);
  write(400 * P, 400 * P + 64, 50, 20, kDispatch);
  write(401 * P, 401 * P + 300 * P, 50, 30, kDispatch);
  (void)memory_split_wanted();
  check(memory_in_place_writer_part(400 * P, 4 * P, 50) == (on ? 30u : 0u), "a later write over 1 MiB of the same submission: its part");
  memory_rb_waited(800 * P, 2 * P);
  write(801 * P, 801 * P + 64, 60, 40, kDispatch);     // (B: submission 60, a small binding)
  write(800 * P, 800 * P + 64, 61, 41, kDispatch);     // (A: submission 61, part 41)
  write(801 * P, 801 * P + 320 * P, 61, 42, kDispatch);  // (B again in 61's part 42, over 1 MiB: wb_pages still says 60)
  (void)memory_split_wanted();
  check(memory_in_place_writer_part(800 * P, 2 * P, 61) == (on ? 42u : 0u), "a small write, then a large one of the other page: the large one's part");
  for (uint64_t r = 0; r < 64; r++) memory_rb_waited((100 + 2 * r) * P, 64);   // (64 more ranges: the first is let go)
  check(!memory_rb_waited_range(1 * P + 100, 8), "the oldest range let go");
  check(memory_in_place_writer_part(1 * P, 64, 14) == 0, "with its pages");
  check(memory_rb_waited_range(226 * P, 8) == on, "the newest kept");
  return failures ? 1 : 0;
}
#endif
#if defined(RE_CHOICE)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
static uint64_t done_value;
static uint64_t completed() { return done_value; }
static bool early_on = true, late_rule = false;   // (late_rule: RX_VK_READBACK_LATE names the range)
static int checks_added;   // (RX_VK_LOG_EARLY_CHECK: a read let go early is checked)
static bool early_check_on() { return true; }
static void early_check_read(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, bool) { checks_added++; }
static bool readback_early_on() { return early_on; }
static uint64_t writer_part;
static int writer_asks, recorded_waits, writer_asked_after_recorded;
static bool recorded_ok = true;   // (the writer's submission recorded to its end within the wait's 250 ms)
static bool early_recorded_wait(uint64_t, double* ms) { recorded_waits++, *ms = recorded_ok ? 0 : 250; return recorded_ok; }
static uint64_t memory_in_place_writer_part(uint64_t, uint64_t, uint64_t) {
  writer_asks++, writer_asked_after_recorded += recorded_waits == writer_asks;
  return early_on ? writer_part : 0;
}
static int waited_marks;
static void memory_rb_waited(uint64_t, uint64_t) { waited_marks++; }
static uint64_t waited_part;
static bool part_known = true;
static bool wait_recorded_part(uint64_t part, uint64_t, int* ok) {
  if (!part_known) return false;
  waited_part = part, *ok = 1;
  return true;
}
struct Host { uint64_t gpu_guest(uint64_t g) const { return g; } };
static Host host_v;
static Host* host = &host_v;
static std::atomic<int64_t> st_early_waits{0}, st_early_ns{0}, st_early_whole{0};
static std::atomic<int64_t> st_early_rec{0}, st_early_rec_ns{0}, st_early_rec_late{0};
static const bool unforced = true;
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
/// (v: the range's newest write-back value; part: a mirror's part; whole: the newest in-place value) -> waited early, for which part
static bool choose(uint64_t v, uint64_t part, uint64_t whole) {
  const uint64_t gpu = 0x1000, size = 0x3980;
  bool w = false;
  waited_part = 0;
  const bool pending = v > completed(), late = pending && late_rule;
  #include "cut/re_early.inc"
  (void)w;
  return early_done;
}
int main() {
  done_value = 10;
  writer_part = 40;
  check(choose(12, 0, 12) && waited_part == 40, "a page written in place: its writer's part");
  check(choose(12, 44, 12) && waited_part == 44, "with a newer mirror part too: the newer part");
  check(choose(12, 30, 12) && waited_part == 40, "with an older mirror part: the writer's");
  check(!choose(12, 41, 9) && waited_part == 0, "only mirrored pages pending: the usual choice");
  writer_part = 0;
  check(!choose(12, 0, 12), "the writer not known: the whole submission");
  writer_part = 40;
  part_known = false;
  check(!choose(12, 0, 12), "the part not found: the whole submission");
  part_known = true;
  check(!choose(9, 0, 9), "done already: no wait");
  check(writer_asks == recorded_waits && writer_asked_after_recorded == writer_asks,
      "the writer's part is asked for only once its submission is recorded to its end");
  recorded_ok = false;
  const int asks = writer_asks;
  check(!choose(12, 0, 12) && waited_part == 0 && writer_asks == asks,
      "its submission still recorded after the wait's 250 ms: the whole submission, no writer asked for");
  check(st_early_rec == 1 && st_early_rec_ns == 250000000 && st_early_rec_late == 1,
      "the wait for the recording counted, and that it ran past its 250 ms");
  recorded_ok = true;
  late_rule = true;
  check(!choose(12, 0, 12) && waited_part == 0, "a range RX_VK_READBACK_LATE reads late: no wait, not marked");
  late_rule = false;
  early_on = false;
  check(!choose(12, 0, 12), "off: the usual choice");
  check(st_early_waits == 3 && st_early_whole == 3, "counted");
  check(checks_added == st_early_waits, "every read let go early is checked, no other");
  check(waited_marks == 6, "each read with a page written in place pending marked its pages (not one of mirrored pages only)");
  return failures ? 1 : 0;
}
#endif
#if defined(RE_DIAGNOSTIC)
#include <algorithm>
#include <cstdint>
#include <cstdio>
struct RbDiag { bool snap = false; };
static int waits = 0;
static uint64_t waited_value = 0;
static bool succeeds = true;
static bool readback_wait_value(uint64_t value) { ++waits; waited_value = value; return succeeds; }
#include "cut/re_diag_target.inc"
#include "cut/re_diag_finish.inc"
int main() {
  if (rb_diag_early_part(20, 30, true) != 30 || rb_diag_early_part(40, 30, true) != 40 ||
    rb_diag_early_part(0, 30, true) || rb_diag_early_part(20, 30, false)) return 1;
  RbDiag d{true};
  rb_diag_finish(d, 123);
  if (!d.snap || waits != 1 || waited_value != 123) return 2;
  succeeds = false;
  rb_diag_finish(d, 124);
  if (d.snap || waits != 2 || waited_value != 124) return 3;
  rb_diag_finish(d, 125);
  if (d.snap || waits != 2) return 4;
  std::puts("ok: diagnostic uses the early target and requires the whole submission before comparing");
}
#endif
#if defined(RE_RECORDED)
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include "compat/longshot_env.h"
static void logf(const char*, ...) {}
static std::mutex rec_map_mu;
static std::condition_variable rec_map_cv;
static bool rb_writers_on() { return true; }
static bool readback_early_on() { return true; }
static uint64_t closed_value;
#include "cut/re_rec_open.inc"
#include "cut/re_rec_close.inc"
void rb_release_close(uint64_t value) { closed_value = value; }
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
int main() {
  double ms = -1;
  check(early_recorded_wait(7, &ms) && ms == 0, "no recording open: no wait");
  rec_open(7);
  check(early_recorded_wait(8, &ms) && ms == 0, "another submission's recording open: no wait");
  std::thread t([] { std::this_thread::sleep_for(std::chrono::milliseconds(40)); rec_close(); });
  const bool done = early_recorded_wait(7, &ms);
  t.join();
  check(done && ms >= 30 && ms < 240, "its own submission's recording open: waits until it is finished");
  check(closed_value == 7, "and the release probe is told which recording finished");
  rec_open(9);
  check(!early_recorded_wait(9, &ms) && ms >= 240, "a recording not finished within 250 ms: false (the whole submission)");
  rec_close();
  check(early_recorded_wait(9, &ms) && ms == 0, "finished since: no wait");
  return failures ? 1 : 0;
}
#endif
#if defined(RE_PROBE)
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
struct RbWriter { uint64_t value = 0, part = 0, work = 0, key = 0; uint32_t what = 0; };
static RbWriter newest;   // (the diagnostics' record of the range: its newest writer)
static bool memory_rb_writers(uint64_t, uint64_t, RbWriter& first, RbWriter& last, int* pages) {
  first = last = newest, *pages = 1;
  return newest.value != 0;
}
struct Host { uint64_t gpu_guest(uint64_t g) const { return g; } };
static Host host_v;
static Host* host = &host_v;
static std::atomic<uint64_t> rec_open_tag{0};
static std::string logged;
static void logf(const char* f, ...) {
  char b[1024];
  va_list ap;
  va_start(ap, f);
  std::vsnprintf(b, sizeof b, f, ap);
  va_end(ap);
  logged += b, logged += "\n";
}
#include "cut/re_probe.inc"
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
int main() {
  const uint64_t A = 0x1000, N = 0x3980;
  rec_open_tag = 20;
  newest = {20, 5, 100};                     // (the first writers of submission 20 recorded)
  rb_release_note(A, N, 20, true, true);             // (this thread let go at them)
  std::thread([&] { rb_release_note(A, N, 20, true, true); }).join();   // (another thread too, never reading it again)
  newest = {20, 8, 160};                     // (a writer of the range recorded after both)
  rb_release_note(A, N, 20, true, true);             // (this thread reads it again: let go at that writer)
  rb_release_note(A, N, 19, true, false);            // (a read whose record names another submission: not counted)
  rb_release_close(20);
  rec_open_tag = 0;
  rb_release_note(A, N, 20, false, false);           // (and once more after, done: no release, a read again)
  newest = {30, 12, 300};                    // (submission 30, its recording finished before its reads)
  for (int i = 0; i < 3; i++) rb_release_note(0x9000, 0x40, 30, true, true);
  rb_release_report();
  check(logged.empty(), "a release is reported an interval after its recording finished, not at once");
  rb_release_report();
  check(logged.find("size 0x3980: 3 let go before their writer's submission was done (3 by the early wait), 3 of them while it "
            "was still recorded; 2 before a writer of the range recorded later in it (2 by the early wait), 1 of those the "
            "thread's last read of the range for it") != std::string::npos, "counted");
  check(logged.find("size 0x40: 3 let go before their writer's submission was done (3 by the early wait), 0 of them while it was "
            "still recorded; 0 before a writer") != std::string::npos,
      "a read let go once its writer's recording had finished: counted as such, at once, before no later writer");
  std::printf("%s", logged.c_str());
  logged.clear();
  rb_release_report();
  check(logged.empty(), "and let go");
  return failures ? 1 : 0;
}
#endif
#if defined(RE_CHECK)
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>
static bool early_check_on() { return true; }
static int reaps;
static void ec_reap() { reaps++; }
#include "cut/re_ec_compare.inc"
#include "cut/re_ec_struct.inc"
static std::mutex ec_mu;
static std::deque<std::unique_ptr<EarlyCheck>> ec_pending;
#include "cut/re_ec_cpu_pages.inc"
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
int main() {
  const uint64_t g = 0x10000ff0;   // (a range across pages 0x10000-0x10003, as 0x3980 bytes from +0xff0)
  std::vector<uint8_t> a(0x3980, 7), b = a;
  EcDiff d = ec_compare(a.data(), b.data(), g, 0x3980, 0);
  check(!d.words_gpu && !d.words_cpu, "unchanged: nothing");
  b[0x20] = 1, b[0x21] = 2;      // (one word on the range's page 1: guest 0x10001010)
  b[0x2000] = 9;           // (page 3)
  d = ec_compare(a.data(), b.data(), g, 0x3980, 0);
  check(d.words_gpu == 2 && d.first_gpu == 0x20 && !d.words_cpu, "changed where the CPU wrote no page: the GPU's, with the first offset");
  d = ec_compare(a.data(), b.data(), g, 0x3980, 1u << 1);
  check(d.words_gpu == 1 && d.words_cpu == 1 && d.first_gpu == 0x2000, "a word on a page the CPU wrote: the CPU's");
  std::vector<uint8_t> c(6, 0), e2 = c;
  e2[5] = 1;
  d = ec_compare(c.data(), e2.data(), 0x5000, 6, 0);
  check(d.words_gpu == 1, "a size not a multiple of 4: its last bytes compared");
  std::vector<uint8_t> u(8, 0), u2 = u;
  u2[3] = 1;   // (guest 0x1ffe + 3 = 0x2001: the word at +0 runs from page 1 into page 2)
  d = ec_compare(u.data(), u2.data(), 0x1ffe, 8, 1u << 1);
  check(d.words_cpu == 1 && !d.words_gpu, "a word across a page's end: the CPU's when it wrote either page");
  const uint32_t pages[] = {0x10003, 0x9999, 0x10000};
  check(ec_pages_hit(g, 0x3980, pages, 3) == ((1u << 0) | (1u << 3)), "the collected pages of the range, as bits");

  ec_pending.push_back(std::make_unique<EarlyCheck>());
  EarlyCheck& x = *ec_pending.back();
  x.guest = g, x.size = 0x3980;
  const uint32_t p1[] = {0x10001};
  early_check_cpu_pages(p1, 1, false, 0);
  check(x.cpu1 == 2 && !x.cpu2, "a capture's pages before sm: the first interval's");
  early_check_cpu_pages(nullptr, 0, true, 5);
  check(!x.closed1, "a full collection before sm is taken closes nothing");
  x.stage = 1, x.gen_m = 5;
  const uint32_t p2[] = {0x10002};
  early_check_cpu_pages(p2, 1, true, 5);
  check(!x.closed1 && x.cpu1 == 6 && x.cpu2 == 4, "one begun before sm was taken: both intervals', the first still open");
  early_check_cpu_pages(nullptr, 0, true, 6);
  check(!x.closed1, "the first full collection begun after sm does not close it yet (a mark published late)");
  early_check_cpu_pages(nullptr, 0, true, 7);
  check(x.closed1 && !x.closed2, "the second closes the first interval");
  const uint32_t p3[] = {0x10000};
  early_check_cpu_pages(p3, 1, false, 0);
  check(x.cpu1 == 6 && x.cpu2 == 5, "then pages count for the second only");
  x.stage = 2, x.gen_2 = 8;
  early_check_cpu_pages(nullptr, 0, true, 8);
  check(!x.closed2, "one begun before s2 does not close the second");
  early_check_cpu_pages(nullptr, 0, true, 9);
  check(!x.closed2, "nor the first begun after it");
  const int reaps_before = reaps;
  early_check_cpu_pages(nullptr, 0, true, 10);
  check(x.closed2 && reaps == reaps_before + 1, "the second does; the done ones are reaped at each report");
  return failures ? 1 : 0;
}
#endif
#if defined(RE_SPAN)
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
static uint64_t work;   // (draws and dispatches recorded so far)
static uint64_t memory_work_count() { return work; }
static bool rb_writers_on() { return true; }
struct Recording { uint64_t value = 0, part = 0; };
static Recording rec_v;
static Recording* rec_cur = nullptr;
static std::mutex replay_mu;
static bool burst_open = false;
static uint64_t burst_value = 0, ev_looked = 0;
static bool ev_looked_any = false;
static std::atomic<uint64_t> ev_cpu_settled{0};
static int finished;
static uint64_t finished_value;
static void finish_recording(uint64_t v) { rec_cur = nullptr, finished++, finished_value = v; }
#include "cut/re_spans.inc"
#include "cut/re_burst_end.inc"
static int failures;
static void check(bool ok, const char* what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}
int main() {
  rec_v = {20, 5}, rec_cur = &rec_v, work = 100, burst_open = true, burst_value = 20;
  rb_span_begin(20, 5);
  work = 130, rec_v.part = 6;   // (the writer)
  work = 150, rec_v.part = 7;   // (work after it, in a later part)
  burst_end();
  const SubSpan& s = rb_spans[20];
  check(finished == 1 && finished_value == 20, "the burst's recording finished at its end");
  check(s.first_part == 5 && s.last_part == 7 && s.w0 == 100 && s.w1 == 150,
      "and its span closed there: the last part and the submission's work, not the writer's");
  return failures ? 1 : 0;
}
#endif
