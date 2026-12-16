// RX_VK_PRESENT_PROBE (vk_replay.cpp's probe block) on a made-up GPU, each case in a process of its own: a present's line
// reads its own copy's timestamp (held, full, reused, late, lost, copied again), the switch unset or behind costs nothing,
// the close writes what is queued and is bounded, a refused probe submit is handled, no hostQueryReset is said once.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run_all.h"
#include "source_text.h"
#include "model_probe.h"
#include "cut/present_probe.inc"

// (the copy's end, as present_image_with_trial stamps it)
void copy(uint32_t index, bool ahead, uint64_t id) {
  next_copy = 1000000 + id;
  PendingPresent pending;
  PendingPresent* present_defer_into = ahead ? &pending : nullptr;
  (void)present_defer_into;
  struct { VkCommandBuffer cmd; } f{COPY_CMD};
#include "cut/present_probe_stamp.inc"
  ;
}
// (a present of present_commit's, as present_out makes it: on the replay's queue, or the presents' own of another family)
VkResult present(uint32_t index, uint64_t set, int game = 0) {
  probe.copy_fence = handle<VkFence>(0x9000);
  probe.game = game, probe.set = set;
  VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
  const VkQueue queue = dev.present_queue_supported && dev.present_family != dev.queue_family ? dev.present_queue : dev.queue;
  const bool probed = probe_ready(probe_family());
  probe_note(probed);
  const VkResult res = probed ? probe_present(queue, pi, index, 0) : vkQueuePresentKHR(queue, &pi);
  probe.copy_fence = VK_NULL_HANDLE;
  probe.game = -1, probe.set = 0;
  return res;
}
void hold(bool held) {
  std::lock_guard lk(gpu_mu);
  gate_open = !held;
  gate_cv.notify_all();
}
// (the lines queued so far written: none left, every slot back)
bool idle() {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < until) {
    {
      std::lock_guard lk(probe.mu);
      if (probe.lines.empty() && probe.free.size() == (size_t)kProbeSlots) return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::printf("STUCK the probe's lines not written in 5 s\n");
  return false;
}
// (the run's end: what is in the file then, printed. game_end: as the game ends, through the window's close alone)
void finish(const char* path, bool game_end = false) {
  if (game_end) {
  probe_close();
    std::printf("READER %d\n", probe.reader ? 1 : 0);   // (its thread object still held after the close)
  } else {
  probe_close();
  }
  if (FILE* f = std::fopen(path, "r")) {
    char line[1024];
    while (std::fgets(line, sizeof line, f)) std::printf("ROW %s", line);
    std::fclose(f);
  } else {
    std::printf("NOFILE\n");
  }
  std::printf("CALLS %d PRESENTS %d SUBMITS %d\n", vk_calls.load(), presents.load(), submits.load());
  std::fflush(stdout);
  std::_Exit(0);   // (as the game's end: ExitProcess, _exit on Linux; no stdio flushed for the probe)
}
void finish_close_only() {
  probe_close();
}
void warm_up() {   // (the probe made, and its first set's lines written)
  copy(0, true, 1);
  present(0, 1, 0);
  copy(1, true, 2);
  present(1, 2, 1);
  idle();
}

static int run_case(const char* name) {
  const std::string c = name;
  const char* path = std::getenv("LS_PROBE_PATH");
  if (c != "unset") {
#ifdef _WIN32
    _putenv_s("RX_VK_PRESENT_PROBE", path);
#else
    setenv("RX_VK_PRESENT_PROBE", path, 1);
#endif
  }
  dev.props.limits.timestampPeriod = 1.0f;
  if (c == "own") {
    warm_up();
    hold(true);
    copy(0, true, 100);
    present(0, 100);
    for (int k = 0; k < 70; k++) {
      copy(k % 3, true, 200 + k);
      present(k % 3, 200 + k);
    }
    hold(false);
    idle();
  } else if (c == "full") {
    warm_up();
    hold(true);
    for (int k = 0; k < 32; k++) {
      copy(k % 3, true, 100 + k);
      present(k % 3, 100 + k);
    }
    for (int i = 10; i < 60; i++) copy(i, true, 400 + i);
    hold(false);
    idle();
    present(59, 459);   // (its copy had no query free)
    idle();
  } else if (c == "first") {   // (the first set presented ahead: both copies made before its first present)
    copy(0, true, 1);
    copy(1, true, 2);
    present(0, 1, 0);
    present(1, 2, 1);
    idle();
  } else if (c == "unset" || c == "behind") {   // (no switch; or copies not presented ahead, handed to the presenter thread)
    copy(0, c == "unset", 1);
    copy(1, c == "unset", 2);
    if (c == "unset") present(0, 1), present(1, 2);
  } else if (c == "unread") {
    warm_up();
    probes_unread = true;
    copy(0, true, 100);
    present(0, 100);
    idle();
  } else if (c == "reuse") {
    warm_up();
    for (int k = 0; k < 200; k++) {
      copy(k % 3, true, 100 + k);
      present(k % 3, 100 + k);
      idle();
    }
  } else if (c == "close") {   // (the game closed right after its last presents: their lines maybe still queued)
    warm_up();
    for (int k = 0; k < 3; k++) {
      copy(k % 3, true, 100 + k);
      present(k % 3, 100 + k);
    }
    finish(path, true);
  } else if (c == "stuck") {   // (a line whose fence is never signalled, queued at the close)
    warm_up();
    unsignalled = submits + 2;   // (the next present's second probe)
    copy(0, true, 100);
    present(0, 100);
    copy(1, true, 101);
    present(1, 101);
    finish(path, true);
  } else if (c == "stuck_taken") {   // (a line whose fence never signals, the reader already waiting on it at the close)
    warm_up();
    unsignalled = submits + 2;
    copy(0, true, 100);
    present(0, 100);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto t0 = std::chrono::steady_clock::now();
    finish_close_only();
    std::printf("CLOSE_MS %d\n", (int)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    finish(path, true);
  } else if (c == "close_first") {   // (the window closed before the first copy presented ahead)
    finish_close_only();
    copy(0, true, 1);
    present(0, 1);
    finish(path, true);
  } else if (c == "after") {   // (a present after the close: made, not probed)
    warm_up();
    finish_close_only();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));   // (past the 1 s (5 s in the game) between two of probe_note's lines)
    copy(0, true, 100);
    if (present(0, 100) != VK_SUCCESS) std::printf("PRESENT failed\n");
    finish(path, true);
  } else if (c.rfind("refused_", 0) == 0) {   // (refused_<lost|memory>_<before|after>: one of a present's two probes refused)
    warm_up();
    refused = submits + (c.find("_before") != std::string::npos ? 1 : 2);
    refusal = c.find("_lost_") != std::string::npos ? VK_ERROR_DEVICE_LOST : VK_ERROR_OUT_OF_HOST_MEMORY;
    present_result = VK_SUBOPTIMAL_KHR;   // (the present's own result, returned as it came)
    copy(0, true, 100);
    std::printf("RESULT %d\n", (int)present(0, 100));
    present_result = VK_SUCCESS;
    const int submitted = submits;
    copy(1, true, 101);   // (the probe off: no stamp, no probe's submit)
    std::printf("RESULT %d\n", (int)present(1, 101));
    std::printf("SUBMITS AFTER %d\n", submits - submitted);
    finish(path, true);
  } else if (c == "late") {
    warm_up();
    late_ms = 50;
    copy(0, true, 100);
    present(0, 100);
    idle();
  } else if (c == "lost_copy") {   // (a copy that never runs; then 70 presents, each read before the next copy)
    warm_up();
    late_ms = -1;
    copy(0, true, 100);
    present(0, 100);
    idle();
    late_ms = 0;
    for (int k = 0; k < 70; k++) {
      copy(k % 3, true, 200 + k);
      present(k % 3, 200 + k);
      idle();
    }
  } else if (c == "recopy") {   // (image 0 copied twice before its present)
    warm_up();
    copy(0, true, 100);
    copy(0, true, 101);
    present(0, 101);
    idle();
  } else if (c == "nohost_own" || c == "nohost_replay") {
    dev.host_query_reset = false;
    if (c == "nohost_own") dev.present_queue_supported = true, dev.present_queue = handle<VkQueue>(0x31), dev.present_family = 1;
    warm_up();
    copy(0, true, 100);
    present(0, 100);
    idle();
  } else {
    return 2;
  }
  finish(path);
  return 0;
}

// ---- the parent: each case run, its rows (the probe's file) and log lines read ----
#include <map>
#include <sstream>
constexpr long long COPY = 1000000;
struct Run {
  int code;
  std::vector<std::string> out, rows, logs;
  std::map<int, std::map<std::string, std::string>> sets;   // (the file's rows by their set)
  bool has(const std::string& line) const { return std::find(out.begin(), out.end(), line) != out.end(); }
  std::string line(const std::string& start) const {
    for (auto& l : out) if (l.rfind(start, 0) == 0) return l;
    return "";
  }
  std::vector<std::string> logs_with(const std::string& s) const {
    std::vector<std::string> v;
    for (auto& l : logs) if (l.find(s) != std::string::npos) v.push_back(l);
    return v;
  }
  std::string copy_ns(int set) const { auto it = sets.find(set); return it == sets.end() ? "(no row)" : it->second.at("gpu_copy_ns"); }
  std::vector<int> keys() const { std::vector<int> k; for (auto& [s, r] : sets) k.push_back(s); return k; }
  int own_from(int lo, int hi = 1 << 30) const {   // (rows in [lo, hi) with their own copy's timestamp; -1 if one is not)
    int n = 0;
    for (auto& [s, r] : sets) if (s >= lo && s < hi) { if (r.at("gpu_copy_ns") != std::to_string(COPY + s)) return -1; n++; }
    return n;
  }
};
static std::vector<std::string> split(const std::string& s, char c) {
  std::vector<std::string> v;
  std::stringstream in(s);
  for (std::string x; std::getline(in, x, c);) v.push_back(x);
  return v;
}
// (every case run once, all at once at the first ask: each is a process of its own, and some wait a second)
static const SelfRun& ran(const std::string& c) {
  static const char* const cases[] = {"own", "full", "first", "reuse", "late", "unset", "behind", "unread", "close", "stuck",
                                      "stuck_taken", "close_first", "after", "refused_lost_before", "refused_memory_before",
                                      "refused_lost_after", "refused_memory_after", "lost_copy", "recopy", "nohost_own",
                                      "nohost_replay"};
  static TempDir dir;
  static std::map<std::string, SelfRun> runs;
  if (runs.empty()) {
    std::vector<SelfCase> all;
    for (const char* n : cases) all.push_back({n, {"LS_PROBE_PATH=" + (dir / (std::string(n) + ".csv")), "RX_VK_PRESENT_PROBE"}, false});
    const std::vector<SelfRun> got = run_self_all(all);
    for (size_t i = 0; i < all.size(); i++) runs[all[i].name] = got[i];
  }
  REQUIRE_MESSAGE(runs.count(c), "a case not in ran's list: ", c);
  return runs.at(c);
}
static Run run(const std::string& c) {
  const SelfRun& r = ran(c);
  Run o{r.status, {}, {}, {}, {}};
  std::vector<std::string> header;
  for (auto& l : split(r.out, '\n')) {
    o.out.push_back(l);
    if (l.rfind("LOG ", 0) == 0) o.logs.push_back(l.substr(4));
    if (l.rfind("ROW ", 0) != 0) continue;
    const std::string row = l.substr(4);
    o.rows.push_back(row);
    if (row[0] == '#') continue;
    if (header.empty()) { header = split(row, ','); continue; }
    const auto f = split(row, ',');
    if (f.size() != header.size()) continue;   // (a row cut short)
    std::map<std::string, std::string> m;
    for (size_t i = 0; i < f.size(); i++) m[header[i]] = f[i];
    o.sets[std::atoi(m["set"].c_str())] = m;
  }
  return o;
}
static std::string closed(const Run& r) {
  const auto c = r.logs_with("vk: present probe: closed");
  return c.size() == 1 ? c[0] : "(" + std::to_string(c.size()) + " closing lines)";
}
using V = std::vector<int>;

TEST_CASE("held, full, first, reused: each line has its own copy's timestamp") {
  Run r = run("own");
  CHECK(r.code == 0);
  CHECK(r.sets.count(100));
  CHECK(r.own_from(100) >= 1);   // (and none another copy's)
  r = run("full");
  CHECK(r.code == 0);
  CHECK(r.own_from(100, 132) == 32);
  CHECK(r.logs_with("no copy timestamp free").size() == 1);
  CHECK(r.copy_ns(459) == "-1");
  CHECK(src_has(closed(r), "; 18 copies without their timestamp (no query free), 0 queries set aside"));
  r = run("first");
  CHECK(r.code == 0);
  CHECK(r.own_from(1, 3) == 2);
  r = run("reuse");
  CHECK(r.code == 0);
  CHECK(r.own_from(100) == 200);
  r = run("late");
  CHECK(r.code == 0);
  CHECK(r.copy_ns(100) == std::to_string(COPY + 100));
}

TEST_CASE("unset or not presented ahead: no Vulkan call, no file, no log line") {
  for (const char* c : {"unset", "behind"}) {
    CAPTURE(c);
    const Run r = run(c);
    CHECK(r.code == 0);
    CHECK(r.has("NOFILE"));
    CHECK(r.logs.empty());
    CHECK(r.line("CALLS ") == (std::string(c) == "unset" ? "CALLS 2 PRESENTS 2 SUBMITS 0" : "CALLS 0 PRESENTS 0 SUBMITS 0"));
  }
}

TEST_CASE("the probe's own timestamps not given are -1") {
  const Run r = run("unread");
  CHECK(r.code == 0);
  REQUIRE(r.sets.count(100));
  CHECK(r.sets.at(100).at("gpu_before_ns") == "-1");
  CHECK(r.sets.at(100).at("gpu_after_ns") == "-1");
}

TEST_CASE("the window's close") {
  Run r = run("close");   // (right after the last presents: the queued lines written, the file flushed)
  CHECK(r.code == 0);
  REQUIRE(!r.rows.empty());
  CHECK(r.rows[0][0] == '#');
  CHECK(r.keys() == V{1, 2, 100, 101, 102});
  CHECK(src_has(closed(r), "5 lines written, 0 not"));
  CHECK(r.has("READER 0"));   // (the reader's thread object deleted once joined)
  r = run("stuck");   // (a line whose fence never signals, queued at the close)
  CHECK(r.code == 0);
  CHECK(r.keys() == V{1, 2, 101});
  CHECK(src_has(closed(r), "3 lines written, 1 not"));
  CHECK(src_has(closed(r), "0 copies without their timestamp (no query free), 1 queries set aside"));
  r = run("stuck_taken");   // (the reader already waiting on it: the close bounded)
  CHECK(r.code == 0);
  REQUIRE(!r.line("CLOSE_MS ").empty());
  CHECK(std::atoi(r.line("CLOSE_MS ").c_str() + 9) < 1000);
  CHECK(src_has(closed(r), "2 lines written, 1 not"));
  r = run("close_first");   // (before the first copy presented ahead: no probe made after it)
  CHECK(r.code == 0);
  CHECK(r.has("NOFILE"));
  CHECK(r.logs.empty());
  CHECK(src_has(r.line("CALLS ") + " ", " PRESENTS 1 "));
  r = run("after");   // (a present after the close: made, not probed)
  CHECK(r.code == 0);
  CHECK(r.keys() == V{1, 2});
  CHECK_FALSE(r.has("PRESENT failed"));
  const std::string calls = r.line("CALLS "), want = " PRESENTS 3 SUBMITS 4";
  CHECK((calls.size() > want.size() && calls.compare(calls.size() - want.size(), want.size(), want) == 0));
  CHECK(r.logs_with("not probed").empty());
}

TEST_CASE("the window's close closes the probe before its first return") {
  const std::string close = src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void) {");
  const size_t at = close.find("present_probe_close();"), out = close.find("return;");
  CHECK(at != std::string::npos);
  CHECK((out == std::string::npos || at < out));
  CHECK(src_has(read_repo_file("gpu/vk/vk_replay.cpp"), "void present_probe_close() { probe_close(); }"));
}

TEST_CASE("a probe's submit refused around a present") {
  for (const char* which : {"before", "after"}) {
    CAPTURE(which);
    Run r = run(std::string("refused_lost_") + which);   // (the loss reported at once)
    CHECK(r.code == 3);
    CHECK(r.has("LOST"));
    CHECK(src_has(r.line("CALLS ") + " ", std::string("PRESENTS ") + (std::string(which) == "before" ? "2 " : "3 ")));
    r = run(std::string("refused_memory_") + which);   // (the present made once, its own result; the probe off)
    CHECK(r.code == 0);
    CHECK(r.line("RESULT ") == "RESULT 1000001003");
    CHECK(std::count(r.out.begin(), r.out.end(), "RESULT 0") == 1);
    CHECK(src_has(r.line("CALLS ") + " ", " PRESENTS 4 "));
    const auto said = r.logs_with("not submitted");
    CHECK(said.size() == 1);
    CHECK((said.size() == 1 && src_has(said[0], "(VkResult -1): off")));
    CHECK(src_has(closed(r), "closed: 2 lines written, 0 not"));
    CHECK(r.has("SUBMITS AFTER 0"));
    CHECK(r.keys() == V{1, 2});
    CHECK(r.logs_with("not probed").empty());
  }
}

TEST_CASE("lost and recopied copies: their queries set aside") {
  Run r = run("lost_copy");
  CHECK(r.code == 0);
  CHECK(r.copy_ns(100) == "-1");
  CHECK(r.own_from(200) == 70);
  CHECK(src_has(closed(r), "1 queries set aside"));
  r = run("recopy");
  CHECK(r.code == 0);
  CHECK(r.copy_ns(101) == std::to_string(COPY + 101));
  CHECK(src_has(closed(r), "1 queries set aside"));
}

TEST_CASE("no hostQueryReset") {
  Run r = run("nohost_own");   // (presents on their own queue: nothing orders the probe after the copies)
  CHECK(r.code == 0);
  CHECK(r.keys() == V{1, 2, 100});
  for (auto& [s, row] : r.sets) CHECK(row.at("gpu_copy_ns") == "-1");
  CHECK(r.logs_with("hostQueryReset").size() == 1);
  r = run("nohost_replay");   // (on the replay's queue: stamped)
  CHECK(r.code == 0);
  CHECK(r.keys() == V{1, 2, 100});
  CHECK(r.own_from(0) == 3);
  CHECK(r.logs_with("hostQueryReset").empty());
}

LS_SELF_MAIN(run_case)
