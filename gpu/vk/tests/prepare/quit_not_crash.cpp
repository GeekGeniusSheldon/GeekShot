// A quit is not a crash (gpu/vk/crash_markers.h): a start's four steps (vk_draw.cpp) leave a file that counts the starts that
// crashed in them; the close (vk_main.cpp) puts the files back first. Starts end through, by a crash, a kill or a quit (also
// ended while it closes): two quits leave a step as it was, crashes and kills still let it go. And every close path's wiring.
#include "self_run.h"
#include "source_text.h"
#include <cctype>
#include <filesystem>
#include "std_all.h"
#include <condition_variable>
#include <stdio.h>
#include "warm_bounded.h"
#include "crash_markers.h"
#include "precompile_save.h"

namespace mkwvk {
std::string dir, fate;
std::atomic<bool> halt{false}, prep_running{false}, working{false}, ending{false};
struct Event {
  std::mutex mu;
  std::condition_variable cv;
  bool set = false;
};
using HANDLE = Event*;
constexpr unsigned WAIT_OBJECT_0 = 0, WAIT_TIMEOUT = 258;
HANDLE prep_ended = new Event;
void SetEvent(HANDLE e) {
  std::lock_guard lk(e->mu);
  e->set = true;
  e->cv.notify_all();
}
/// A quit whose process is ended from outside while the close is at this point (quit-killed-early: the close's first part other
/// than the files; quit-killed-waiting: its wait for the workers): the close stays here until then
[[noreturn]] void ended_here() {
  ending.store(true);
  for (;;) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}
unsigned WaitForSingleObject(HANDLE e, unsigned ms) {   // (the close's 10 s, a hundredth of it here)
  if (fate == "quit-killed-waiting") ended_here();
  std::unique_lock lk(e->mu);
  return e->cv.wait_for(lk, std::chrono::milliseconds(ms / 100), [e] { return e->set; }) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}
/// One of the close's other parts, where vk_main.cpp has it (the caches' saves, FSR 4's and DLSS's close): each can take time
void slow(const char* /*what*/) {
  if (fate == "quit-killed-early") ended_here();
}
void logf(const char* fmt, ...) {
  va_list a;
  va_start(a, fmt);
  std::vprintf(fmt, a);
  va_end(a);
  std::printf("\n");
  std::fflush(stdout);
}
void prepare_stop() { halt.store(true); }
bool prepare_stopped() { return halt.load(); }
std::string pipe_notes_path() { return dir + "/longshot_pipelines.bin"; }
std::string precompile_built_path() { return pipe_notes_path() + ".built"; }
std::string predict_pending_path() { return pipe_notes_path() + ".predicting"; }
std::string prepared_path() { return dir + "/longshot_prepared.bin"; }
struct Plan { uint64_t coverage() const { return 1; } };
Plan compute_warm_plan() { return {}; }
static uint64_t warm_coverage() { return compute_warm_plan().coverage(); }   // (vk_draw.cpp: the warm plan's coverage, without the fallback bit)
void precompile_built_write(size_t n, uint64_t, bool = false) {
  if (FILE* f = fopen(precompile_built_path().c_str(), "wb")) fprintf(f, "%u\n", (unsigned)n), fclose(f);
}
void precompile_built_whole() {}
size_t journal_left_out_for_now() { return 0; }   // (vk_draw.cpp: the programs a preparation left out for itself alone)
void pcache_init() {}
void driver_env_note() {}   // (vk_draw.cpp: a completed build records its driver environment; nothing to record here)
void pipeline_cache_save(bool) {}
std::atomic<bool> prepare_saving_now{false};   // (vk_draw.cpp, main's #721: precompile_warm says its pipeline cache save is under way)
thread_local precompile_save::Outcome pcache_save_outcome;   // (vk_draw.cpp: what the last save on this thread did)
struct NoteRef {};
std::vector<NoteRef> pipe_notes_refs() { return std::vector<NoteRef>(3); }
std::vector<NoteRef> start_note_refs(bool) { return pipe_notes_refs(); }   // (vk_draw.cpp: the start's one walk)

/// The step's work, begun. through: done at once. crash: the process ends there, nothing run after it. quit-screen: it goes on
/// until the close stops it; the other quits and kill: it never stops (no start-up screen, or a compile longer than the close
/// waits)
void work() {
  std::printf("work\n");
  std::fflush(stdout);
  working.store(true);
  if (fate == "crash") std::_Exit(3);
  if (fate == "through") return;
  while (fate != "quit-screen" || !prepare_stopped()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

void precompile() {
#include "cut/qnc_precompile.inc"
 done_marker{running};
  work();
}

void warm() {
#include "cut/qnc_warm_head.inc"
  work();
  const bool all = !prepare_stopped();
  static const bool prepare_only = false, prepare_leaves = true;
  const size_t total = refs.size();
  std::atomic<size_t> passing{0};   // (vk_draw.cpp: the pipelines not made for a passing reason)
#include "cut/qnc_warm_tail.inc"
}

void predict() {
#include "cut/qnc_predict_head.inc"
  work();
#include "cut/qnc_predict_tail.inc"
}

bool warm_libraries(void (*)(size_t done, size_t total)) {
  work();
  return !prepare_stopped();
}
bool libraries_alone(void (*progress)(size_t done, size_t total)) {   // (prepare_run's driver's part alone)
  const std::string warming = prepared_path() + ".warming";
  const bool libraries = true;
#include "cut/qnc_libraries.inc"
  return true;
}
}   // namespace mkwvk

extern "C" void mkwvk_close_asked(void) {   // (as vk_main.cpp has it: the stop and the files as they are, the rest stand-ins)
  using namespace mkwvk;
#include "cut/qnc_markers_close.inc"
  ();
  slow("the close's other parts");   // (the caches' saves, FSR 4's and DLSS's close: each can take time)
#include "cut/qnc_stop.inc"
}

static int run_case(const char* name) {   // ("<folder>|<step>|<fate>")
  const std::string c = name;
  const size_t a = c.find('|'), b = c.find('|', a + 1);
  mkwvk::dir = c.substr(0, a);
  const std::string step = c.substr(a + 1, b - a - 1);
  mkwvk::fate = c.substr(b + 1);
  static std::atomic<bool> returned{false};
  const auto run = [step] {
    if (step == "precompile") mkwvk::precompile();
    else if (step == "warm") mkwvk::warm();
    else if (step == "predict") mkwvk::predict();
    else if (step == "libraries") mkwvk::libraries_alone(nullptr);
    else std::_Exit(1);
    returned.store(true);
    mkwvk::SetEvent(mkwvk::prep_ended);   // (prepare_with_screen's worker, once the steps return)
  };
  if (mkwvk::fate == "through" || mkwvk::fate == "crash") {
    run();
    return 0;
  }
  if (mkwvk::fate == "kill") {   // (ended from outside while the step works, no quit asked: End task, kill -9, power cut)
    std::thread(run).detach();
    while (!mkwvk::working.load() && !returned.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::_Exit(9);
  }
  // A quit: the step at work on its thread and the close on another (the window's, the control socket's), then the
  // process ends at once, as ExitProcess does (host/posix/win32_posix.c: fflush(NULL), _exit)
  mkwvk::prep_running.store(mkwvk::fate != "quit");   // (the start-up screen's: the close stops the workers and waits)
  std::thread(run).detach();
  while (!mkwvk::working.load() && !returned.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  if (mkwvk::fate.rfind("quit-killed", 0) == 0) {
    // (the close on the window's thread, which does not answer meanwhile: the player quits again, Force Quit or End task,
    // and the process ends there, from outside: nothing more of the close runs)
    std::thread(mkwvk_close_asked).detach();
    while (!mkwvk::ending.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::_Exit(9);
  }
  mkwvk_close_asked();
  std::fflush(nullptr);
  std::_Exit(0);
}

#include <future>
namespace fs = std::filesystem;
static const char* const kQuits[] = {"quit", "quit-screen", "quit-slow", "quit-killed-early", "quit-killed-waiting"};
static bool killed(const std::string& f) { return f == "kill" || f.rfind("quit-killed", 0) == 0; }
/// One start that ends as told: whether it got to the step's work
static bool start(const std::string& folder, const std::string& step, const std::string& fate) {
  const SelfRun r = run_self(folder + "|" + step + "|" + fate);
  const bool worked = ("\n" + r.out).find("\nwork\n") != std::string::npos;
  CAPTURE(fate);
  CHECK_MESSAGE(r.status == (worked && fate == "crash" ? 3 : killed(fate) ? 9 : 0), r.out);
  return worked;
}
/// A new game folder and its starts in turn, then one that gets through: whether each got to the step's work
static std::vector<bool> starts(const TempDir& tmp, const std::string& step, std::vector<std::string> fates) {
  static std::atomic<int> n{0};   // (the steps run at once, below)
  const std::string folder = tmp / ("starts-" + std::to_string(n++));
  fs::create_directories(folder);
  write_file(folder + "/longshot_pipelines.bin", "the notes", 9);
  fates.push_back("through");
  std::vector<bool> got;
  for (const auto& f : fates) got.push_back(start(folder, step, f));
  return got;
}
using B = std::vector<bool>;

TEST_CASE("a quit in a step leaves its file as found; crashes and kills still let the step go") {
  TempDir tmp;
  // (each step's starts on a thread of their own: a step's starts follow one another in its own folders)
  std::vector<std::future<void>> steps;
  for (const auto& [step_, strikes_] : {std::pair<std::string, int>{"precompile", 2}, {"warm", 2}, {"predict", 2}, {"libraries", 1}})
   steps.push_back(std::async(std::launch::async, [&tmp, step = step_, strikes = strikes_] {
    CAPTURE(step);
    for (const char* end : {"crash", "kill"}) {   // (a kill with no quit asked for counts as a crash does)
      CAPTURE(end);
      B want(strikes, true);
      want.push_back(false);
      CHECK(starts(tmp, step, std::vector<std::string>(strikes, end)) == want);
    }
    for (const char* q : kQuits) {
      CAPTURE(q);
      CHECK(starts(tmp, step, {q, q}) == B{true, true, true});   // (two quits are no crash)
      CHECK(starts(tmp, step, {q, "crash"}) == B{true, true, strikes > 1});   // (a quit then a crash: one crash)
      if (strikes == 2) {
        CHECK(starts(tmp, step, {"crash", q}) == B{true, true, true});
        CHECK(starts(tmp, step, {"crash", q, "crash"}) == B{true, true, true, false});   // (a quit clears no crash)
      }
      const std::string folder = tmp / (std::string("one-quit-") + step + q);
      fs::create_directories(folder);
      start(folder, step, q);
      std::vector<std::string> left;
      for (const auto& e : fs::directory_iterator(folder)) left.push_back(e.path().filename().string());
      if (step == "predict") {   // (a prediction not finished is begun again at the next start, not counted)
        CHECK(left == std::vector<std::string>{"longshot_pipelines.bin.predicting"});
        std::string pending = read_file(folder + "/longshot_pipelines.bin.predicting");
        while (!pending.empty() && std::isspace((unsigned char)pending.back())) pending.pop_back();
        CHECK(pending == "0");
      } else {
        CHECK(left.empty());
      }
    }
    if (strikes == 2) CHECK(starts(tmp, step, {"crash", "through", "crash"}) == B{true, true, true, true});
   }));
  for (auto& f : steps) f.get();
}

TEST_CASE("every close path calls the close first; the close puts the files back first; every marker by crash_markers") {
  const std::string quit = src_block(read_repo_file("host/control.c"), "static void game_quit(void) {");
  CHECK(src_at(quit, "rx_close_asked();") < src_at(quit, "ExitProcess(0);"));
  for (const char* name : {"host/display.c", "host/posix/display_sdl.c"}) {
    CAPTURE(name);
    std::stringstream in(read_repo_file(name));
    std::string line, before;
    int calls = 0;
    while (std::getline(in, line)) {
      line.erase(0, line.find_first_not_of(" \t"));
      if (line.empty()) continue;
      if (line.rfind("hos_window_closed_exit();", 0) == 0) {
        calls++;
        CHECK(before.rfind("rx_close_asked();", 0) == 0);
      }
      before = line;
    }
    CHECK(calls > 0);
  }
  CHECK(src_has(src_block(read_repo_file("host/hos_close.c"), "void hos_window_closed_exit(void) {"), "ExitProcess(0);"));
  CHECK(src_has(src_block(read_repo_file("host/rx_backend.c"), "void rx_close_asked(void) {"), "\"mkwvk_close_asked\""));
  // (the close's first statement, past its using-directive and comments)
  std::stringstream close(src_block(read_repo_file("gpu/vk/vk_main.cpp"), "void mkwvk_close_asked(void) {"));
  std::string first;
  for (std::string l; std::getline(close, l);) {
    l.erase(0, l.find_first_not_of(" \t"));
    if (l.empty() || l[0] == '{' || l.rfind("//", 0) == 0 || l.rfind("using ", 0) == 0 || l.rfind("void mkwvk_close_asked", 0) == 0) continue;
    first = l;
    break;
  }
  CHECK(first.rfind("crash_markers::close();", 0) == 0);
  const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
  for (const char* w : {"fopen(running.c_str(), \"wb\")", "fopen(warming.c_str(), \"wb\")", "fopen(predict_pending_path().c_str(), \"wb\")"})
    CHECK_FALSE(src_has(draw, w));   // (a step's file written by hand: the close cannot put it back)
  for (const auto& [sig, n] : {std::pair{"bool prepare_run(", 3}, {"void precompile_warm(", 1}, {"void precompile_run(", 1}, {"void predict_run(", 1}})
    CHECK(src_count(src_block(draw, sig), "crash_markers::begin(") == n);
  const std::string prepare = src_block(draw, "bool prepare_run(");
  std::string stopped = src_block(prepare, "if (prepare_stopped()) {");
  for (size_t at; (at = stopped.find("crash_markers::close")) != std::string::npos;) stopped.erase(at, 20);
  CHECK_FALSE(src_has(stopped, "warming"));   // (the close's to do)
  CHECK_FALSE(src_has(prepare, "remove(warming.c_str())"));   // (a close in the compute warm would clear a crash, #426)
}

LS_SELF_MAIN(run_case)
