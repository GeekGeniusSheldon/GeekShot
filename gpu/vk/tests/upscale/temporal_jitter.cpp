// The temporal jitter's transport (cut: vk_temporal.cpp's publisher and reader, vk_fsr3_inputs.cpp's, vk_replay.cpp's
// callback, host/rx_backend.c's hos_dlss_jitter_clip): a whole sample latched once a host frame, each engine's own
// failure gate, freshness, the switches off, concurrent and late host callers, 100000 racing publications.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <condition_variable>
#include <tuple>
#define _Static_assert static_assert   // (rx_nvn.h is C's)
#include "gpu/vk/temporal_jitter.h"
#define dlss_jitter_clip original_dlss_jitter_clip
#include "gpu/vk/dlss_math.h"
#undef dlss_jitter_clip
#define EXPECT(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); std::exit(1); } } while (0)
using LONG = int;
using mkwvk::TemporalJitter;
using SRWLOCK = std::mutex;
#define SRWLOCK_INIT {}
std::atomic<int> host_lock_entries{0};
std::mutex host_schedule_mu;
std::condition_variable host_schedule_cv;
bool older_waiting = false, release_older = false;
thread_local bool delay_host_lock = false;
void AcquireSRWLockExclusive(SRWLOCK* lock) {
  host_lock_entries++;
  if (delay_host_lock) {
    std::unique_lock schedule(host_schedule_mu);
    older_waiting = true;
    host_schedule_cv.notify_all();
    host_schedule_cv.wait(schedule, [] { return release_older; });
  }
  lock->lock();
}
void ReleaseSRWLockExclusive(SRWLOCK* lock) { lock->unlock(); }
static_assert(MKWVK_API_VERSION >= 14);
static_assert(offsetof(MkwVkRenderer, jitter_sample) > offsetof(MkwVkRenderer, option_set));
std::atomic<uint64_t> clock_frame{100};
bool env_off = false;
const char* env_off_name = nullptr;
uint64_t texture_frame_no() { return clock_frame.load(); }
int env_switch(const char* name) { return env_off || (env_off_name && strcmp(name, env_off_name) == 0) ? 0 : -1; }
std::atomic<bool> dlss_on{true}, fsr_on{false}, fsr4_on{false}, fsr3_chain_on{false}, xess_on{false};
namespace ur {
enum { GAME = 0, DLSS = 1, FSR3 = 3, FSR4 = 4, XESS = 7, SGSR2 = 9 };
bool is_fsr4(int mode) { return mode == FSR4; }
bool is_xess(int mode) { return mode == XESS; }
}  // namespace ur
int temporal_mode() { return fsr3_chain_on ? ur::FSR3 : fsr4_on ? ur::FSR4 : xess_on ? ur::XESS : dlss_on ? ur::DLSS : ur::GAME; }
bool fsr3_wanted() { return fsr_on.load(); }
namespace gpu {
struct State {
  struct Engine { std::atomic<bool> failed{false}; } engines[5];   // (DLSS, FSR 4, FSR 3.1 on the chain, XeSS, GSR 2)
  std::atomic<uint64_t> last_frame{100};
  TemporalJitter jitter;
} state;
State& st() { return state; }
void publish(uint32_t rw, uint32_t rh, uint32_t dw, uint32_t dh) {
  State& s = st();
  const uint64_t now = texture_frame_no();
  s.last_frame = now;
#include "cut/tj_publish.inc"
  ;
}
#include "cut/tj_reader.inc"
namespace fsr3_inputs {
struct State {
  TemporalJitter jitter;
  std::atomic<uint64_t> upscaled_frame{0};
} state;
State& st() { return state; }
#include "cut/tj_fsr.inc"
}  // namespace fsr3_inputs
#include "cut/tj_callback.inc"
}  // namespace gpu
static std::atomic<int> callbacks{0}, scalar_queries{0};
static bool interleave = true;   // (a publication while the callback runs: the sample read stays whole)
std::mutex callback_mu;
std::condition_variable callback_cv;
bool block_callback = false, callback_entered = false, allow_callback = false;
void callback(MkwVkJitter* out) {
  callbacks++;
  if (block_callback) {
    std::unique_lock lock(callback_mu);
    callback_entered = true;
    callback_cv.notify_all();
    callback_cv.wait(lock, [] { return allow_callback; });
  }
  gpu::jitter_sample(out);
  if (interleave) interleave = false, gpu::publish(1720, 720, 3440, 1440);
}
int rx_option(int id, int) {
  scalar_queries++;
  const int value = (int)gpu::temporal_jitter_size(id - HOS_OPT_DLSS_JITTER_W);
  if (interleave) interleave = false, gpu::publish(1720, 720, 3440, 1440);
  return value;
}
LONG presents = 100;
volatile float hos_wide_ratio = 16.0f / 9.0f;
float projection_matrix[16]{};
#define GP(p) ((void*)(uintptr_t)(p))
MkwVkRenderer table{};
const MkwVkRenderer* vk = &table;
thread_local MkwVkJitter observed{};
int dlss_jitter_clip(const float*, float, unsigned, int phases, float width, float height, float out[2]) {
  observed = {(uint32_t)width, (uint32_t)height, (uint32_t)phases};
  out[0] = out[1] = 0;
  return width && height && phases;
}
#include "cut/tj_host.inc"
bool equal(MkwVkJitter a, MkwVkJitter b) { return a.width == b.width && a.height == b.height && a.phases == b.phases; }
void host_read() {
  float out[2];
  hos_dlss_jitter_clip((uint64_t)(uintptr_t)projection_matrix, out);
}
MkwVkJitter dlss_sample() { return gpu::temporal_jitter_sample(); }
const MkwVkJitter A{1920, 1080, 8}, B{1720, 720, 32}, NONE{};

static int run_case(const char* c) {
  env_off = !strcmp(c, "off");
  table.jitter_sample = callback;
  gpu::publish(1920, 1080, 1920, 1080);
  gpu::fsr3_inputs::upscaled(1720, 720, 3440, 1440);
  if (!strcmp(c, "late-host")) {   // (an older caller reaching the lock after a newer frame filled the cache: no roll-back)
    interleave = false;
    MkwVkJitter older_sample{};
    std::thread older([&] { delay_host_lock = true, host_read(), older_sample = observed; });
    {
      std::unique_lock schedule(host_schedule_mu);
      EXPECT(host_schedule_cv.wait_for(schedule, std::chrono::seconds(5), [] { return older_waiting; }));
    }
    presents = 101;
    host_read();
    const MkwVkJitter first = observed;
    gpu::publish(1720, 720, 3440, 1440);
    { std::lock_guard schedule(host_schedule_mu); release_older = true; }
    host_schedule_cv.notify_all();
    older.join();
    host_read();
    EXPECT(equal(first, observed));
    EXPECT(equal(older_sample, first));
    EXPECT(callbacks == 1);
    return 0;
  }
  if (!strcmp(c, "parallel-host")) {   // (a second caller waits for the first's whole sample)
    interleave = false, block_callback = true;
    MkwVkJitter first{}, second{};
    std::thread t1([&] { host_read(), first = observed; });
    {
      std::unique_lock lock(callback_mu);
      EXPECT(callback_cv.wait_for(lock, std::chrono::seconds(5), [] { return callback_entered; }));
    }
    std::thread t2([&] { host_read(), second = observed; });
    while (host_lock_entries.load() < 2) std::this_thread::yield();
    { std::lock_guard lock(callback_mu); allow_callback = true; }
    callback_cv.notify_all();
    t1.join(), t2.join();
    EXPECT(equal(first, A));
    EXPECT(equal(second, first));
    EXPECT(callbacks == 1);
    return 0;
  }
  if (env_off) {
    EXPECT(equal(dlss_sample(), NONE));
    fsr_on = true;
    EXPECT(equal(gpu::fsr3_inputs::jitter_sample(), NONE));
    return 0;
  }
  if (!strcmp(c, "fsr-jitter-off")) {   // (RX_VK_FSR_JITTER=0: FSR 3.1 on the chain only)
    env_off_name = "RX_VK_FSR_JITTER";
    host_read(), presents++, host_read();
    EXPECT(equal(observed, B));
    fsr3_chain_on = true;
    EXPECT(equal(dlss_sample(), NONE));
    fsr3_chain_on = false;
    EXPECT(equal(dlss_sample(), B));
    dlss_on = false, fsr4_on = true;
    EXPECT(equal(dlss_sample(), B));
    return 0;
  }
  host_read();
  EXPECT(equal(observed, A));   // (whole, though B was published before the callback returned)
  EXPECT(callbacks == 1 && scalar_queries == 0);
  for (int i = 0; i < 100; i++) host_read();
  EXPECT(callbacks == 1 && equal(observed, A));
  presents++, host_read();
  EXPECT(equal(observed, B) && callbacks == 2);
  // each engine behind its own failure gate: FSR 4 slot 1, FSR 3.1 on the chain 2, XeSS 3
  auto gate = [](std::atomic<bool>& engine_on, int slot, int other) {
    engine_on = true;
    EXPECT(equal(dlss_sample(), B));
    gpu::state.engines[slot].failed = true;
    EXPECT(equal(dlss_sample(), NONE));
    gpu::state.engines[slot].failed = false, gpu::state.engines[other].failed = true;
    EXPECT(equal(dlss_sample(), B));
    gpu::state.engines[other].failed = false;
    engine_on = false;
  };
  dlss_on = false;
  gate(fsr4_on, 1, 3), gate(xess_on, 3, 1), gate(fsr3_chain_on, 2, 1);
  fsr_on = true;
  gpu::fsr3_inputs::upscaled(2293, 960, 3440, 1440);
  presents++, host_read();
  EXPECT(equal(observed, {2293, 960, 18}));
  dlss_on = true, fsr_on = false;
  gpu::state.engines[0].failed = true;
  EXPECT(equal(dlss_sample(), NONE));
  gpu::state.engines[0].failed = false, gpu::state.last_frame = 0;
  EXPECT(equal(dlss_sample(), NONE));
  gpu::publish(1920, 1080, 1920, 1080);
  clock_frame = 130;
  EXPECT(equal(dlss_sample(), A));
  clock_frame = 131;   // (stale)
  EXPECT(equal(dlss_sample(), NONE));
  fsr_on = true;
  EXPECT(equal(gpu::fsr3_inputs::jitter_sample(), NONE));
  vk = nullptr, presents++, host_read();
  EXPECT(equal(observed, NONE));   // (WebGPU: no callback)
  vk = &table, table.jitter_sample = nullptr, presents++, host_read();
  EXPECT(equal(observed, NONE));
  TemporalJitter invalid;
  EXPECT(equal(invalid.read(1), NONE));
  for (auto [w, h, p, f] : std::initializer_list<std::tuple<uint32_t, uint32_t, uint32_t, uint64_t>>{{0u, 1080u, 8u, 1u}, {1920u, 0u, 8u, 1u}, {1920u, 1080u, 0u, 1u}, {1920u, 1080u, 8u, 0u}}) {
    invalid.publish(w, h, p, f);
    EXPECT(equal(invalid.read(1), NONE));
  }
  clock_frame = 700, dlss_on = true, fsr_on = true;
  gpu::publish(1920, 1080, 1920, 1080), gpu::fsr3_inputs::upscaled(1920, 1080, 1920, 1080);
  std::thread writer([] {
    for (int i = 0; i < 100000; i++)
      if (i & 1) gpu::publish(1920, 1080, 1920, 1080), gpu::fsr3_inputs::upscaled(1920, 1080, 1920, 1080);
      else gpu::publish(1720, 720, 3440, 1440), gpu::fsr3_inputs::upscaled(1720, 720, 3440, 1440);
  });
  std::vector<std::thread> readers;
  for (int n = 0; n < 3; n++)
    readers.emplace_back([] {
      for (int i = 0; i < 100000; i++) {
        const auto a = dlss_sample(), b = gpu::fsr3_inputs::jitter_sample();
        EXPECT(equal(a, A) || equal(a, B));
        EXPECT(equal(b, A) || equal(b, B));
      }
    });
  writer.join();
  for (auto& r : readers) r.join();
  return 0;
}

TEST_CASE("the temporal jitter's transport") {
  for (const char* c : {"default", "off", "fsr-jitter-off", "parallel-host", "late-host"}) {
    const SelfRun r = run_self(c);
    CHECK_MESSAGE(r.status == 0, c, ": ", r.out);
  }
  CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_replay.cpp"), "void fill_replay_table("), "t.jitter_sample = jitter_sample;"));
}

LS_SELF_MAIN(run_case)
