// memory_rb_refresh's kept plan (RX_VK_RB_REFRESH_PLAN, vk_memory.cpp): random runs where the refresh at 0 (planned each
// time), 1 (kept) and check record the same commands and leave the same state, and each does what the world needs; fixed
// cases, check's log, the switch's read and a timing loop. RBP_BROKEN: a plan that ignores a new page, check must say so.
#include "self_run.h"
#include "source_text.h"
#include <regex>
#include "std_all.h"

#include <random>
#include <tuple>
#include "gpu/vk/compat/longshot_env.h"   // (env_on, env_value_off: the switches' one rule)
#define EXPECT(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
#define RBP_STR(x) #x
#ifdef RBP_BROKEN
#define RBP_CUT(name) RBP_STR(cut/name##_broken.inc)
#else
#define RBP_CUT(name) RBP_STR(cut/name.inc)
#endif
namespace fx {
constexpr uint64_t kPageShift = 12;
using VkBuffer = uint64_t;
using VkCommandBuffer = uint64_t;
struct VkBufferCopy { uint64_t srcOffset, dstOffset, size; };
struct Pool {
  uint64_t lo = 0, hi = 0;
  VkBuffer buffer = 0;
  enum : uint8_t { MIRROR_NONE, MIRROR_WANTED, MIRROR_ON, MIRROR_REFUSED } mstate = MIRROR_NONE;
  VkBuffer mirror = 0;
  VkBuffer shadow = 0;
  bool shadow_sparse = false;   // (whole shadows here: RX_VK_SHADOW_SPARSE's, shadow_sync_copy's other path, are a device's)
  struct { uint64_t alignment = 1; } shadow_req;
  std::vector<void*> shadow_blocks;
};
std::map<uint64_t, Pool> imported;
std::atomic<uint64_t> pools_gen{1};
uint64_t imports_taken = 0;   // (imported_take's count)
std::mutex pools_mu;
uint64_t mirror_epoch = 1;
bool mirror_upload = false;
int64_t st_mirrors = 1, st_mirrors_freed = 0;
bool mirrors_policy = true;   // (dev.policy.mirrors: buffer_mirrors)
bool mirror_on() { return mirrors_policy; }
std::unordered_map<uint32_t, uint64_t> rb_pages;
std::atomic<int64_t> st_rb_refresh{0}, st_rb_held{0};
thread_local uint64_t rb_joined = 0;
struct ShadowSynced { uint64_t lo, page; VkBuffer shadow; };
std::vector<ShadowSynced> shadow_synced;
struct { int64_t sync_pages = 0; } st_lfx;
int64_t fake_now_ms = -1;   // (the log case's clock; -1: the real one)
int64_t import_now_ms() {
  if (fake_now_ms >= 0) return fake_now_ms;
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// (check's counters, defined by the cut source below: what its lines must say when they are logged)
extern std::atomic<int64_t> st_rb_plan_made, st_rb_plan_checked, st_rb_plan_mismatches, st_rb_plan_copying;
int logged = 0, summaries = 0, summaries_wrong = 0, summaries_mismatched = 0, firsts = 0, firsts_late = 0;   // (summaries: check's 5-second line)
int summaries_due = 0;    // (the random runs' model of rb_plan_log: a summary due every 5 s of their clock)
int64_t summary_due_ms = 0;   // (as its logged_ms, from 0)
int64_t plan_differed = 0;  // (rb_plan_same's false answers, the fixture's own count: check's mismatches)
int64_t plan_compared = 0;  // (rb_plan_same's calls: check's plans checked)
int64_t plan_copying = 0;   // (... of them, those whose plan made now copies a page: check's count of them)
int64_t refresh_runs = 0;   // (run()'s refreshes, counted as each begins)
int64_t first_found_at = -1;  // (the refresh whose comparison found the first plan that differed)
void logf(const char* f, ...) {   // (counted and read; only check's first mismatch printed)
  logged++;
  char line[512];
  va_list a;
  va_start(a, f);
  std::vsnprintf(line, sizeof line, f, a);
  va_end(a);
  if (std::strstr(f, "kept plans checked")) {   // (its counts: the counters' now)
    summaries++;
    long long c = -1, m = -1, k = -1, n = -1, live = -1;
    char policy[4] = {};
    if (std::sscanf(line, "vk: RX_VK_RB_REFRESH_PLAN=check: %lld kept plans checked, %lld mismatches (plans made %lld: one a "
            "refresh); %lld of the plans checked copy pages; buffer mirrors %3[^,], %lld made and not freed", &c, &m, &k,
            &n, policy, &live) != 6 ||
      c != st_rb_plan_checked.load() || m != st_rb_plan_mismatches.load() || k != st_rb_plan_made.load() ||
      n != st_rb_plan_copying.load() || std::strcmp(policy, mirror_on() ? "on" : "off") || live != st_mirrors - st_mirrors_freed)
      summaries_wrong++;
    if (st_rb_plan_mismatches.load()) summaries_mismatched++;
  }
  if (std::strstr(line, "first mismatch")) {   // (logged at the first: the count 1 now)
    firsts++;
    if (st_rb_plan_mismatches.load() != 1 || first_found_at != refresh_runs) firsts_late++;   // (in the refresh that found it)
    std::printf("%s\n", line);
  }
}
// (what a refresh records, in order; off for the timing loop)
bool tracing = true;
std::vector<uint64_t> trace;
volatile uint64_t sink = 0;
enum : uint64_t { T_UPLOAD = 1ull << 60, T_FULL, T_TRANSFER, T_COPY, T_SPAN, T_SPAN_END };
void tok(uint64_t v) { if (tracing) trace.push_back(v); }
VkCommandBuffer upload_cb = 7;   // (the recording's own upload command buffer: random_runs gives each step its own)
VkCommandBuffer upload_command_buffer() { tok(T_UPLOAD); return upload_cb; }
void full_barrier(VkCommandBuffer cmd, const char* = nullptr) { tok(T_FULL), tok(cmd); }
void transfer_barrier(VkCommandBuffer cmd) { tok(T_TRANSFER), tok(cmd); }
void vkCmdCopyBuffer(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst, uint32_t n, const VkBufferCopy* r) {
  sink = sink + n + r[0].srcOffset;
  if (!tracing) return;
  tok(T_COPY), tok(cmd), tok(src), tok(dst), tok(n);
  for (uint32_t i = 0; i < n; i++) tok(r[i].srcOffset), tok(r[i].dstOffset), tok(r[i].size);
}
struct GprofSpan {
  int items = 1;   // (as vk_gprof.h's: a refresh that does not reset it counts one too many)
  uint64_t bytes = 0;
  GprofSpan(VkCommandBuffer cmd, const char*) { tok(T_SPAN), tok(cmd); }
  ~GprofSpan() { tok(T_SPAN_END), tok((uint64_t)items), tok(bytes); }
};
#include RBP_CUT(rbp_struct)
;
bool rb_plan_same(const RbPlan& x, const RbPlan& y);
#include RBP_CUT(rbp_plan)
bool rb_plan_same(const RbPlan& x, const RbPlan& y) {   // (the cut's, counted: check's counters are compared with these)
  const bool same = rb_plan_same_cut(x, y);
  plan_compared++, plan_differed += !same, plan_copying += !y.runs.empty();   // (y: the plan made now)
  if (!same && plan_differed == 1) first_found_at = refresh_runs;
  return same;
}
#include RBP_CUT(rbp_helpers)
#define memory_rb_refresh refresh_off
#define rb_plan_mode() 0
#include RBP_CUT(rbp_refresh)
#undef memory_rb_refresh
#undef rb_plan_mode
#define memory_rb_refresh refresh_on
#define rb_plan_mode() 1
#include RBP_CUT(rbp_refresh)
#undef memory_rb_refresh
#undef rb_plan_mode
#define memory_rb_refresh refresh_check
#define rb_plan_mode() 2
#include RBP_CUT(rbp_refresh)
#undef memory_rb_refresh
#undef rb_plan_mode
}
using namespace fx;

struct State {
  std::unordered_map<uint32_t, uint64_t> pages;
  std::vector<ShadowSynced> synced;
  int64_t sync_pages, refreshed, held;
};
State save() { return {rb_pages, shadow_synced, st_lfx.sync_pages, st_rb_refresh.load(), st_rb_held.load()}; }
void load(const State& s) {
  rb_pages = s.pages, shadow_synced = s.synced, st_lfx.sync_pages = s.sync_pages;
  st_rb_refresh = s.refreshed, st_rb_held = s.held;
}
bool same(const State& a, const State& b) {
  if (a.pages != b.pages || a.synced.size() != b.synced.size() || a.sync_pages != b.sync_pages || a.refreshed != b.refreshed ||
    a.held != b.held)
    return false;
  for (size_t i = 0; i < a.synced.size(); i++)
    if (a.synced[i].lo != b.synced[i].lo || a.synced[i].page != b.synced[i].page || a.synced[i].shadow != b.synced[i].shadow)
      return false;
  return true;
}
struct Out {
  bool ret;
  std::vector<uint64_t> cmds;
  State after;
};
Out run(bool (*refresh)(VkCommandBuffer)) {
  trace.clear();
  Out o;
  refresh_runs++;
  o.ret = refresh(5);
  o.cmds = trace;
  o.after = save();
  return o;
}
bool same(const Out& a, const Out& b) { return a.ret == b.ret && a.cmds == b.cmds && same(a.after, b.after); }

// ---- the random runs ----
constexpr uint64_t kBase = 0x110000000, kWindow = 512;   // (the pages the pools and the readbacks fall in: above 4 GB)
std::mt19937_64 rng;
uint64_t pick(uint64_t n) { return n ? rng() % n : 0; }
bool chance(unsigned pct) { return pick(100) < pct; }
std::deque<std::map<uint64_t, Pool>::node_type> retired;   // (a pool out of the table stays alive, as retired_pools keeps it)
uint64_t handles = 0x100;
void shadow_make(Pool& p) {   // (a shadow: whole, or sparse with some of its 16 KB blocks given memory, RX_VK_SHADOW_SPARSE)
  p.shadow = handles++;
  p.shadow_sparse = chance(40);
  p.shadow_req.alignment = p.shadow_sparse ? 4ull << kPageShift : 1;
  p.shadow_blocks.clear();
  for (uint64_t at = 0; p.shadow_sparse && at < p.hi - p.lo; at += p.shadow_req.alignment)
    p.shadow_blocks.push_back(chance(60) ? &p : nullptr);
}
Pool* any_pool() {
  if (imported.empty()) return nullptr;
  auto it = imported.begin();
  std::advance(it, (long)pick(imported.size()));
  return &it->second;
}
void step_world() {
  if (chance(30))
    for (int n = 1 + (int)pick(3); n--;) {   // (a readback: a few small ranges, now and then one too large to be noted)
      const uint64_t guest = kBase + (pick(kWindow + 64) << kPageShift) - (32ull << kPageShift) + pick(4096);
      memory_note_readback(guest, chance(5) ? 0x4001 + pick(0x4000) : 1 + pick(0x4000));
    }
  if (chance(10)) mirror_epoch += chance(8) ? 100 + pick(700) : 1, mirror_upload = true;   // (a submission begins)
  if (chance(6)) mirror_upload = false;   // (... and is over)
  if (chance(5) && imported.size() < 24) {   // (an import comes into the table: pools_gen not bumped, as imported_add)
    Pool p;
    p.lo = kBase + (pick(kWindow) << kPageShift);
    p.hi = p.lo + ((1 + pick(48)) << kPageShift) - (chance(10) ? pick(4000) : 0);
    p.buffer = handles++;
    if (chance(60)) p.mstate = Pool::MIRROR_ON, p.mirror = handles++;
    if (chance(40)) shadow_make(p);
    imported.emplace(p.lo, p);
  }
  if (chance(3) && !imported.empty()) {   // (one leaves it through imported_take: counted, and pools_gen bumped by its callers)
    auto it = imported.begin();
    std::advance(it, (long)pick(imported.size()));
    retired.push_back(imported.extract(it));
    pools_gen++, imports_taken++;
  }
  if (chance(6))
    if (Pool* p = any_pool()) {   // (its mirror: made, given back, wanted, refused; pools_gen bumped or not)
      switch (pick(5)) {
        case 0: p->mstate = Pool::MIRROR_ON, p->mirror = handles++; break;
        case 1: p->mstate = Pool::MIRROR_NONE, p->mirror = 0; break;
        case 2: p->mstate = Pool::MIRROR_WANTED; break;
        case 3: p->mstate = Pool::MIRROR_REFUSED; break;
        default: p->mirror = p->mirror ? 0 : handles++; break;
      }
      if (chance(50)) pools_gen++;
    }
  if (chance(3))
    if (Pool* p = any_pool()) {   // (its shadow made or freed)
      if (p->shadow) p->shadow = 0, p->shadow_sparse = false, p->shadow_blocks.clear();
      else shadow_make(*p);
    }
  if (chance(3))
    if (Pool* p = any_pool(); p && p->shadow_sparse && !p->shadow_blocks.empty()) {   // (a sparse shadow's block bound or not)
      void*& b = p->shadow_blocks[pick(p->shadow_blocks.size())];
      b = b ? nullptr : p;
    }
  if (chance(2))
    if (Pool* p = any_pool()) p->buffer = handles++;   // (its import's buffer)
  if (chance(1))
    if (Pool* p = any_pool()) p->hi = p->lo + ((1 + pick(48)) << kPageShift);   // (its range, in place)
  if (chance(2)) st_mirrors_freed = st_mirrors_freed == st_mirrors ? 0 : st_mirrors;   // (no mirror anywhere, or some)
  if (chance(4)) shadow_synced.clear();   // (the write-back's forget: shadow_synced_known)
  if (chance(1)) mirror_upload = !mirror_upload;
}
bool follow_stores_on() { static const bool v = env_on("RX_VK_FOLLOW_STORES"); return v; }
// (absolute, not from the cut source: the copies into the mirrors as the world says they must be, each mirrored pool's
// readback pages not pruned, from its import's buffer to its mirror at the page's own offset; [lo, hi) runs merged)
using Runs = std::map<std::pair<uint64_t, uint64_t>, std::vector<std::pair<uint64_t, uint64_t>>>;   // ((buffer, mirror): runs)
void merge_runs(Runs& r) {
  for (auto& [k, v] : r) {
    std::sort(v.begin(), v.end());
    size_t n = 0;
    for (size_t i = 1; i < v.size(); i++)
      if (v[n].second == v[i].first) v[n].second = v[i].second;
      else v[++n] = v[i];
    v.resize(v.empty() ? 0 : n + 1);
  }
}
Runs mirror_copies_wanted() {
  Runs w;
  for (const auto& [pg, epoch] : rb_pages) {
    if (epoch + 600 < mirror_epoch) continue;
    const uint64_t g = (uint64_t)pg << kPageShift;
    auto it = imported.upper_bound(g);
    if (it == imported.begin()) continue;
    const Pool& p = std::prev(it)->second;
    if (g >= p.hi || p.mstate != Pool::MIRROR_ON || !p.mirror) continue;
    w[{p.buffer, p.mirror}].push_back({g - p.lo, std::min(g + 4096, p.hi) - p.lo});
  }
  merge_runs(w);
  return w;
}
// (the pages in runs: each a page from its start, the pools' pages aligned, a pool's last one cut at its end)
int64_t pages_of(const Runs& r) {
  int64_t n = 0;
  for (const auto& [k, v] : r)
    for (const auto& [from, to] : v) n += (int64_t)((to - from + 4095) >> kPageShift);
  return n;
}
// (each mirrored pool with a shadow: its mirror's runs, from its mirror into its shadow; a sparse one's only into its
// blocks with memory)
Runs shadow_syncs_wanted(const Runs& mirrored) {
  Runs w;
  for (const auto& [lo, p] : imported)
    if (const auto it = p.shadow ? mirrored.find({p.buffer, p.mirror}) : mirrored.end(); it != mirrored.end()) {
      std::vector<std::pair<uint64_t, uint64_t>> in;
      const uint64_t b = p.shadow_req.alignment;
      for (const auto& [from, to] : it->second)
        for (uint64_t at = from; at < to;) {
          const uint64_t end = p.shadow_sparse ? std::min(to, (at / b + 1) * b) : to;
          if (!p.shadow_sparse || (at / b < p.shadow_blocks.size() && p.shadow_blocks[at / b])) in.push_back({at, end});
          at = end;
        }
      if (!in.empty()) w[{p.mirror, p.shadow}] = in;
    }
  merge_runs(w);
  return w;
}
Runs mirror_copies_made(const std::vector<uint64_t>& cmds, bool shadows = false) {   // (shadows: the shadows' syncs instead)
  std::vector<uint64_t> mirrors;   // (the copies' targets)
  for (const auto& [lo, p] : imported)
    if (shadows ? p.shadow : p.mirror) mirrors.push_back(shadows ? p.shadow : p.mirror);
  Runs got;
  for (size_t i = 0; i + 5 <= cmds.size(); i++) {
    if (cmds[i] != T_COPY) continue;
    const uint64_t src = cmds[i + 2], dst = cmds[i + 3], n = cmds[i + 4];
    EXPECT(i + 5 + 3 * n <= cmds.size());
    if (std::find(mirrors.begin(), mirrors.end(), dst) != mirrors.end())
      for (uint64_t k = 0; k < n; k++) {
        const uint64_t so = cmds[i + 5 + 3 * k], dO = cmds[i + 6 + 3 * k], size = cmds[i + 7 + 3 * k];
        EXPECT(so == dO && size > 0);   // (the page's own offset in both)
        got[{src, dst}].push_back({so, so + size});
      }
    i += 4 + 3 * n;
  }
  merge_runs(got);
  return got;
}
// (every copy into a mirror or a shadow, none elsewhere; the shadows' syncs, copies into no mirror, each after a barrier
// recorded after every copy into its own mirror, and no copy into a mirror after a sync read it: the mirror's words in
// before they are read)
bool shadows_after_barrier(const std::vector<uint64_t>& cmds) {
  std::vector<uint64_t> mirrors, shadows;
  for (const auto& [lo, p] : imported) {
    if (p.mirror) mirrors.push_back(p.mirror);
    if (p.shadow) shadows.push_back(p.shadow);
  }
  std::vector<uint64_t> unbarriered, read;   // (mirrors copied into since the last barrier; mirrors a sync has read)
  const auto has = [](const std::vector<uint64_t>& v, uint64_t x) { return std::find(v.begin(), v.end(), x) != v.end(); };
  for (size_t i = 0; i < cmds.size();) {
    const uint64_t t = cmds[i];
    if (t == T_COPY) {
      EXPECT(i + 5 <= cmds.size());
      const uint64_t src = cmds[i + 2], dst = cmds[i + 3], n = cmds[i + 4];
      if (has(mirrors, dst)) {
        if (has(read, dst)) return false;   // (a sync read this mirror before its copy)
        unbarriered.push_back(dst);
      } else {
        if (!has(shadows, dst)) return false;    // (a copy into neither a mirror nor a shadow)
        if (has(unbarriered, src)) return false;   // (its mirror's copy not behind a barrier yet)
        read.push_back(src);
      }
      i += 5 + 3 * n;
    } else if (t == T_TRANSFER || t == T_FULL) {
      unbarriered.clear(), i += 2;
    } else if (t == T_SPAN) {
      i += 2;
    } else if (t == T_SPAN_END) {
      i += 3;
    } else {
      EXPECT(t == T_UPLOAD);
      i += 1;
    }
  }
  return true;
}
// (the refresh span's counts as its end says them: the regions and bytes of the copies into the mirrors recorded in it)
bool span_counts_copies(const std::vector<uint64_t>& cmds) {
  std::vector<uint64_t> mirrors;
  for (const auto& [lo, p] : imported)
    if (p.mirror) mirrors.push_back(p.mirror);
  uint64_t items = 0, bytes = 0;
  bool open = false;
  for (size_t i = 0; i < cmds.size();) {
    const uint64_t t = cmds[i];
    if (t == T_SPAN) {
      EXPECT(!open);
      open = true, items = bytes = 0, i += 2;
    } else if (t == T_SPAN_END) {
      EXPECT(open && i + 3 <= cmds.size());
      if (cmds[i + 1] != items || cmds[i + 2] != bytes) return false;
      open = false, i += 3;
    } else if (t == T_COPY) {
      EXPECT(i + 5 <= cmds.size());
      const uint64_t dst = cmds[i + 3], n = cmds[i + 4];
      EXPECT(i + 5 + 3 * n <= cmds.size());
      if (std::find(mirrors.begin(), mirrors.end(), dst) != mirrors.end()) {
        EXPECT(open);
        items += n;
        for (uint64_t k = 0; k < n; k++) bytes += cmds[i + 7 + 3 * k];
      }
      i += 5 + 3 * n;
    } else {
      i += t == T_UPLOAD ? 1 : 2;
    }
  }
  return !open;
}
// (the pages the shadows' syncs copied, as shadow_synced must note them: from the recorded copies into the shadows)
std::vector<ShadowSynced> synced_by_copies(const std::vector<uint64_t>& cmds) {
  std::vector<ShadowSynced> v;
  for (size_t i = 0; i < cmds.size();) {
    const uint64_t t = cmds[i];
    if (t != T_COPY) {
      i += t == T_UPLOAD ? 1 : t == T_SPAN_END ? 3 : 2;
      continue;
    }
    const uint64_t dst = cmds[i + 3], n = cmds[i + 4];
    for (const auto& [lo, p] : imported)
      if (p.shadow && p.shadow == dst)
        for (uint64_t k = 0; k < n; k++) {
          const uint64_t at = cmds[i + 6 + 3 * k], size = cmds[i + 7 + 3 * k];
          for (uint64_t pg = at >> kPageShift; size && pg <= (at + size - 1) >> kPageShift; pg++) v.push_back({lo, pg, dst});
        }
    i += 5 + 3 * n;
  }
  return v;
}
// (a refresh's notes of the pages synced: those before it kept, then exactly the pages its syncs copied, no other)
bool synced_as_copied(const std::vector<ShadowSynced>& before, const Out& o) {
  const auto key = [](const ShadowSynced& s) { return std::tuple(s.lo, s.page, s.shadow); };
  const auto eq = [&](const ShadowSynced& x, const ShadowSynced& y) { return key(x) == key(y); };
  const auto by = [&](const ShadowSynced& x, const ShadowSynced& y) { return key(x) < key(y); };
  if (o.after.synced.size() < before.size() || !std::equal(before.begin(), before.end(), o.after.synced.begin(), eq))
    return false;
  std::vector<ShadowSynced> added(o.after.synced.begin() + (long)before.size(), o.after.synced.end()), want = synced_by_copies(o.cmds);
  std::sort(added.begin(), added.end(), by), std::sort(want.begin(), want.end(), by);
  return std::equal(added.begin(), added.end(), want.begin(), want.end(), eq);
}
uint64_t unmirrored_seen = 0;   // (the fixture's own count of the refreshes with no mirror anywhere, as each copy's is)
int random_runs(uint64_t seed, int steps, bool broken) {
  rng.seed(seed);
  int64_t differed = 0, refreshes = 0, kept = 0;
  for (int s = 0; s < steps; s++) {
    fake_now_ms = (fake_now_ms < 0 ? 1000000 : fake_now_ms) + 1000;   // (a second a step: check's summary every 5)
    step_world();
    upload_cb = 7 + 2 * (VkCommandBuffer)s;
    memory_rb_recording_begun();
    const State before = save();
    const int64_t k0 = st_rb_plan_kept.load(), m0 = st_rb_plan_made.load();
    const Out on = run(refresh_on);
    const int64_t kept_now = st_rb_plan_kept.load() - k0;   // (1: the plan kept, so check compares this refresh)
    kept += kept_now;
    const int64_t plans = st_rb_plan_kept.load() - k0 + st_rb_plan_made.load() - m0;   // (a refresh that plans: one)
    // (the refresh's guard, modelled on its own: with no page, nothing; with no mirror anywhere, a plan only every 64th time,
    // the pages not read for a while let go then; otherwise a plan at every refresh)
    if (!before.pages.empty() && st_mirrors == st_mirrors_freed) unmirrored_seen++;
    const bool must_plan = !before.pages.empty() && (st_mirrors != st_mirrors_freed || (unmirrored_seen & 63) == 0);
    EXPECT(plans == (must_plan ? 1 : 0));
    load(before);
    const Runs want = mirror_copies_wanted();
    const bool must = st_mirrors != st_mirrors_freed && !(follow_stores_on() && mirror_upload);   // (no skip, no join)
    const int64_t k1 = st_rb_plan_kept.load(), m1 = st_rb_plan_made.load();
    const Out off = run(refresh_off);
    EXPECT(st_rb_plan_kept.load() == k1 && st_rb_plan_made.load() - m1 == plans);   // (=0: its plan made at every refresh)
    if (must_plan) {   // (=0's plan made: the pages not read for a while gone, every other kept)
      auto left = before.pages;
      std::erase_if(left, [](const auto& kv) { return kv.second + 600 < mirror_epoch; });
      EXPECT(off.after.pages == left);
    } else {
      EXPECT(off.after.pages == before.pages && !off.ret && off.cmds.empty());
    }
    if (off.ret || must) EXPECT(off.ret == !want.empty() && mirror_copies_made(off.cmds) == want);
    // (the counters a page a page, not by the merged copies or the pools: refreshed when copied, held when joined)
    EXPECT(off.after.refreshed - before.refreshed == (off.ret ? pages_of(want) : 0));
    EXPECT(off.after.held - before.held == (must_plan && follow_stores_on() && mirror_upload ? pages_of(want) : 0));
    if ((off.ret || must) && before.synced.size() <= (1u << 20))   // (every shadow synced as its mirror: none skipped)
      EXPECT(mirror_copies_made(off.cmds, true) == shadow_syncs_wanted(want));
    if (before.synced.size() <= (1u << 20)) {   // (the pages noted synced: those the syncs copied, a sparse shadow's bound ones)
      EXPECT(synced_as_copied(before.synced, off));
      EXPECT(off.after.sync_pages - before.sync_pages == (int64_t)(off.after.synced.size() - before.synced.size()));
    }
    if (follow_stores_on() && mirror_upload)   // (a recording joined to its open submission: its pages held, no copies)
      EXPECT(!on.ret && on.cmds.empty() && !off.ret && off.cmds.empty());
    if (off.ret)   // (the copies after a full barrier: the older submissions' write-backs into guest memory first)
      EXPECT(off.cmds.size() > 3 && off.cmds[0] == T_UPLOAD && off.cmds[1] == T_FULL && off.cmds[2] == upload_cb);
    EXPECT(shadows_after_barrier(off.cmds));   // (the mirrors' copies in before the shadows' syncs read them)
    EXPECT(span_counts_copies(off.cmds));    // (the span's regions and bytes: the mirrors' copies recorded)
    for (size_t i = 0; i + 1 < off.cmds.size(); i++)   // (every copy and barrier into this recording's own)
      if (off.cmds[i] == T_COPY || off.cmds[i] == T_FULL || off.cmds[i] == T_TRANSFER) EXPECT(off.cmds[i + 1] == upload_cb);
    load(before);
    const int64_t k2 = st_rb_plan_kept.load(), m2 = st_rb_plan_made.load(), c2 = st_rb_plan_checked.load();
    if (fake_now_ms - summary_due_ms >= 5000) summary_due_ms = fake_now_ms, summaries_due++;   // (rb_plan_log's 5 s)
    const Out check = run(refresh_check);
    if (summaries != summaries_due) {   // (each one at the step it is due: none late, early or missing)
      std::fprintf(stderr, "step %d: check's summaries: %d logged, %d due\n", s, summaries, summaries_due);
      return 1;
    }
    EXPECT(st_rb_plan_kept.load() == k2 && st_rb_plan_made.load() - m2 == plans);   // (check: the plan it makes, counted made)
    if (!broken) EXPECT(st_rb_plan_checked.load() - c2 == kept_now);   // (compared wherever 1 keeps its plan: a joined one too)
    if (follow_stores_on() && mirror_upload) EXPECT(!check.ret && check.cmds.empty());
    load(off.after);
    refreshes++;
    if (!same(check, off)) {
      std::fprintf(stderr, "step %d: check's refresh differs from the one planned at every refresh\n", s);
      return 1;
    }
    if (!same(on, off)) {
      differed++;
      if (!broken) {
        std::fprintf(stderr, "step %d (seed %llu): the kept plan's refresh differs from the one planned at every refresh: "
               "returned %d/%d, %zu/%zu command words, %zu/%zu pages left, %zu/%zu synced\n", s,
               (unsigned long long)seed, on.ret, off.ret, on.cmds.size(), off.cmds.size(), on.after.pages.size(),
               off.after.pages.size(), on.after.synced.size(), off.after.synced.size());
        return 1;
      }
    }
  }
  const int64_t mismatches = st_rb_plan_mismatches.load();
  if (mismatches != plan_differed || st_rb_plan_checked.load() != plan_compared ||
    st_rb_plan_copying.load() != plan_copying) {   // (each comparison and mismatch once; the plans that copy pages)
    std::fprintf(stderr, "check's counters: %lld mismatches for %lld plans that differed, %lld checked for %lld compared, "
           "%lld copying for %lld\n", (long long)mismatches, (long long)plan_differed, (long long)st_rb_plan_checked.load(),
           (long long)plan_compared, (long long)st_rb_plan_copying.load(), (long long)plan_copying);
    return 1;
  }
  if (broken) {
    if (!differed || !mismatches) {
      std::fprintf(stderr, "the broken plan went unseen: %lld refreshes differed, %lld check mismatches\n", (long long)differed,
             (long long)mismatches);
      return 1;
    }
    if (firsts != 1 || firsts_late) {
      std::fprintf(stderr, "check's first mismatch logged %d times, %d of them not at the first\n", firsts, firsts_late);
      return 1;
    }
    if (summaries_wrong || !summaries_mismatched) {   // (its summaries after a mismatch say it, as all say the counts)
      std::fprintf(stderr, "check's summaries: %d not the counters', %d after a mismatch\n", summaries_wrong,
             summaries_mismatched);
      return 1;
    }
    std::puts("BROKEN CAUGHT");
    return 0;
  }
  EXPECT(mismatches == 0 && firsts == 0 && summaries_wrong == 0 && summaries > 1);
  EXPECT(kept > refreshes / 10);   // (the runs reach the kept plan, or they test nothing)
  EXPECT(plan_copying > 0 && plan_copying < plan_compared);   // (plans compared that copy pages and some that do not)
  return 0;
}

// (=0 in a joined recording, RX_VK_FOLLOW_STORES: the pages counted, held, and no copy regions made, as before the plan)
int fixed_cases() {
  imported.clear(), rb_pages.clear();
  Pool p;
  p.lo = 0x20000000, p.hi = p.lo + (64ull << kPageShift), p.mstate = Pool::MIRROR_ON, p.mirror = 0x77, p.buffer = 0x78;
  imported.emplace(p.lo, p);
  for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
  RbPlan x;
  rb_plan_make(x, false, false);
  EXPECT(x.eligible == 8 && x.runs.empty() && x.seen.empty());
  rb_plan_make(x, false, true);
  EXPECT(x.eligible == 8 && x.runs.size() == 1 && x.runs[0].pages == 8 && x.runs[0].rs.size() == 1 && x.seen.empty());
  std::puts("PASS fixed: =0 in a joined recording makes no copy regions; with copies, one run of the 8 pages");
  // (rb_plan_same, as cut: two plans alike the same; unlike in one field, each one it compares, not, either way round)
  RbPlan a;
  a.eligible = 3, a.pages = 5, a.copies = true;
  a.runs.push_back({&p, 3, {{0x1000, 0x1000, 0x2000}, {0x8000, 0x8000, 0x1000}}});
  EXPECT(rb_plan_same_cut(a, a));
  for (int f = 0; f < 9; f++) {
    RbPlan b = a;
    RbPlan::Run& r = b.runs[0];
    switch (f) {
    case 0: b.eligible++; break;
    case 1: b.pages++; break;
    case 2: b.runs.push_back(RbPlan::Run(r)); break;
    case 3: r.p = nullptr; break;
    case 4: r.pages++; break;
    case 5: r.rs.pop_back(); break;
    case 6: r.rs[1].srcOffset += 0x1000; break;
    case 7: r.rs[1].dstOffset += 0x1000; break;
    default: r.rs[1].size += 0x1000; break;
    }
    EXPECT(!rb_plan_same_cut(a, b) && !rb_plan_same_cut(b, a));
    if (f >= 2) {   // (a plan without copy regions, a joined recording's: its runs not compared)
      b.copies = false;
      EXPECT(rb_plan_same_cut(a, b) && rb_plan_same_cut(b, a));
    }
  }
  // (600 pages read in turn, one a submission, the pool as it is: none goes unread for 600 submissions, so once all are
  // noted the plan made then is kept, its oldest read found again by a walk of the pages when that one's date passes; the
  // kept plan's refreshes record and leave what one planned each time does)
  imported.clear(), rb_pages.clear(), shadow_synced.clear();
  p.hi = p.lo + (600ull << kPageShift);
  imported.emplace(p.lo, p);
  st_mirrors = 1, st_mirrors_freed = 0, mirror_upload = false;
  int64_t made_after = 0;
  for (int s = 0; s < 1800; s++) {
    mirror_epoch++;
    memory_note_readback(p.lo + ((uint64_t)(s % 600) << kPageShift), 1);
    memory_rb_recording_begun();
    const State before = save();
    const int64_t m0 = st_rb_plan_made.load();
    const Out on = run(refresh_on);
    if (s >= 600) made_after += st_rb_plan_made.load() - m0;
    load(before);
    EXPECT(same(on, run(refresh_off)) && on.ret && on.after.pages.size() == (size_t)std::min(s + 1, 600));
  }
  EXPECT(made_after == 0);
  // (the same with check beside 1, each from the same state, then page 0 no longer read: check keeps its plan as 1 does,
  // compared at each refresh where 1 keeps its own, through its oldest read's date passing (the walk); made again once,
  // when page 0 goes; and no mismatch, which a plan dated wrongly at the walk would show)
  imported.clear(), rb_pages.clear(), shadow_synced.clear();
  imported.emplace(p.lo, p);
  imports_taken++;   // (a new table: the kept plans made again)
  const int64_t mismatched = st_rb_plan_mismatches.load();
  int64_t made_again = 0;
  for (int s = 0; s < 2400; s++) {
    mirror_epoch++;
    if (s < 1800 || s % 600) memory_note_readback(p.lo + ((uint64_t)(s % 600) << kPageShift), 1);
    memory_rb_recording_begun();
    const State before = save();
    const int64_t k0 = st_rb_plan_kept.load(), c0 = st_rb_plan_checked.load();
    const Out on = run(refresh_on);
    const bool on_kept = st_rb_plan_kept.load() != k0;
    load(before);
    const Out ch = run(refresh_check);
    EXPECT(st_rb_plan_mismatches.load() == mismatched);
    EXPECT((st_rb_plan_checked.load() != c0) == on_kept && same(on, ch));
    if (s >= 600) made_again += !on_kept;
  }
  EXPECT(made_again == 1 && rb_pages.size() == 599);
  // (a joined recording that holds its pages, RX_VK_FOLLOW_STORES: its plan without copy regions, each value; the next
  // recording that copies makes them, and keeps them for the next)
  if (follow_stores_on()) {
    imported.clear(), rb_pages.clear(), shadow_synced.clear();
    imported.emplace(p.lo, p);
    imports_taken++;
    for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
    bool (*refresh[3])(VkCommandBuffer) = {refresh_off, refresh_on, refresh_check};
    for (int m = 0; m < 3; m++) {
      mirror_epoch++, mirror_upload = true;
      memory_rb_recording_begun();
      const int64_t held = st_rb_held.load(), k0 = st_rb_plan_kept.load(), m0 = st_rb_plan_made.load();
      EXPECT(!refresh[m](5) && st_rb_held.load() - held == 8 && st_rb_plan_made.load() - m0 == 1);
      mirror_upload = false;
      memory_rb_recording_begun();
      trace.clear();
      EXPECT(refresh[m](5) && st_rb_plan_made.load() - m0 == 2 && st_rb_plan_kept.load() == k0);   // (its regions made)
      EXPECT(refresh[m](5) && st_rb_plan_kept.load() - k0 == (m == 1 ? 1 : 0));   // (kept with 1, regions and all)
      // (then a held recording again: its plan, fresh, kept (1) or compared (check) with no copy regions made, none
      // counted as copying)
      const int64_t c0 = st_rb_plan_checked.load(), y0 = st_rb_plan_copying.load();
      mirror_epoch++, mirror_upload = true;
      memory_rb_recording_begun();
      EXPECT(!refresh[m](5) && st_rb_plan_copying.load() == y0 && st_rb_plan_checked.load() - c0 == (m == 2 ? 1 : 0));
      mirror_upload = false;
    }
  }
  return 0;
}

// (check's summary every 5 s, at every refresh: while plans are made and after the last page went; not sooner; =0 and 1
// log none, with pages to copy or none)
int log_cases() {
  imported.clear(), rb_pages.clear();
  Pool p;
  p.lo = 0x20000000, p.hi = p.lo + (64ull << kPageShift), p.mstate = Pool::MIRROR_ON, p.mirror = 0x77, p.buffer = 0x78;
  imported.emplace(p.lo, p);
  st_mirrors = 1, st_mirrors_freed = 0;
  for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;
  fake_now_ms = 1000000;
  const int64_t made = st_rb_plan_made.load();
  EXPECT(refresh_check(5) && st_rb_plan_made.load() == made + 1 && summaries == 1);   // (a plan made, its copies: the first)
  fake_now_ms += 4999;
  EXPECT(refresh_check(5) && summaries == 1);   // (not within 5 s)
  fake_now_ms += 1;
  EXPECT(refresh_check(5) && st_rb_plan_made.load() == made + 3 && summaries == 2);   // (5 s on: again, after plans)
  rb_pages.clear();   // (the last page gone)
  fake_now_ms += 4999;
  EXPECT(!refresh_check(5) && summaries == 2);
  fake_now_ms += 1;
  EXPECT(!refresh_check(5) && summaries == 3);   // (no page left to copy: logged all the same)
  fake_now_ms += 5000;
  refresh_off(5), refresh_on(5);
  EXPECT(summaries == 3);
  for (uint32_t i = 0; i < 8; i++) rb_pages[(uint32_t)(p.lo >> kPageShift) + i] = mirror_epoch;   // (pages again)
  fake_now_ms += 5000;
  EXPECT(refresh_off(5) && summaries == 3);   // (=0 with pages to copy, 5 s on: no summary)
  fake_now_ms += 5000;
  EXPECT(refresh_on(5) && summaries == 3);  // (1: the same)
  mirrors_policy = false, st_mirrors_freed = st_mirrors;   // (buffer_mirrors=Off: said so; the guard's 64th refresh plans)
  fake_now_ms += 5000;
  refresh_check(5);
  EXPECT(summaries == 4);
  mirrors_policy = true, st_mirrors_freed = 0;
  EXPECT(summaries_wrong == 0 && st_rb_plan_checked.load() > 0);   // (each summary's counts as counted then, not all 0)
  return 0;
}

static int fixture_main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--fixed")) return fixed_cases();
  if (argc > 1 && !std::strcmp(argv[1], "--log")) return log_cases();
  if (argc > 1 && !std::strcmp(argv[1], "--mode")) {   // (the switch, read twice: one value, one line)
    const int a = rb_plan_mode(), b = rb_plan_mode();
    EXPECT(a == b && logged == 1);
    std::printf("MODE %d\n", a);
    return 0;
  }
  const bool broken = argc > 1 && !std::strcmp(argv[1], "--broken");
  for (uint64_t seed = 1; seed <= 4; seed++) {
    imported.clear(), rb_pages.clear(), shadow_synced.clear(), retired.clear();
    pools_gen++, imports_taken++, mirror_epoch += 1000, mirror_upload = false, st_mirrors = 1, st_mirrors_freed = 0;
    if (const int r = random_runs(seed, 4000, broken)) return r;
    if (broken) return 0;
  }
  return 0;
}

static int run_case(const char* mode) {
  char prog[] = "rbp", arg[64];
  std::snprintf(arg, sizeof arg, "%s", mode);
  char* argv[] = {prog, arg, nullptr};
  return fixture_main(*mode ? 2 : 1, argv);
}
static void expect_run(const char* mode, const char* want = nullptr) {
  CAPTURE(mode);
  const SelfRun r = run_self(mode);
  CHECK_MESSAGE(r.status == 0, r.out);
  if (want) CHECK_MESSAGE(src_has(r.out, want), r.out);
}
#ifndef RBP_BROKEN
TEST_CASE("the kept plan's refreshes record what a plan made at every refresh records; fixed cases, the log") {
  ScopedEnv plan("RX_VK_RB_REFRESH_PLAN", nullptr);
  for (const char* follow : {(const char*)nullptr, "1"}) {   // (RX_VK_FOLLOW_STORES: a joined recording's pages held instead)
    ScopedEnv f("RX_VK_FOLLOW_STORES", follow);
    CAPTURE(follow ? follow : "unset");
    expect_run("");
    expect_run("--fixed");
  }
  ScopedEnv f("RX_VK_FOLLOW_STORES", nullptr);
  expect_run("--log");
}

TEST_CASE("RX_VK_RB_REFRESH_PLAN: unset and 1 on, 0/off/false/no off, check and 2 check, one line") {
  const std::pair<const char*, int> values[] = {{nullptr, 1}, {"", 1}, {"1", 1}, {"on", 1}, {"yes", 1}, {"0", 0}, {"off", 0},
                                                {"FALSE", 0}, {"no", 0}, {"check", 2}, {"2", 2}};
  for (const auto& [v, want] : values) {
    ScopedEnv e("RX_VK_RB_REFRESH_PLAN", v);
    expect_run("--mode", ("MODE " + std::to_string(want)).c_str());
  }
}

// (the code without comments, its literals kept: a // or /* in a string is no comment)
static std::string code(const std::string& t) {
  std::string o;
  for (size_t i = 0; i < t.size();) {
    if (t[i] == '"' || (t[i] == '\'' && (i == 0 || !std::isalnum((unsigned char)t[i - 1])))) {
      const char q = t[i];
      size_t j = i + 1;
      while (j < t.size() && t[j] != q && t[j] != '\n') j += t[j] == '\\' ? 2 : 1;
      o.append(t, i, j + 1 - i), i = j + 1;
    } else if (!t.compare(i, 2, "//")) {
      o += ' ', i = t.find('\n', i);
      if (i == std::string::npos) break;
    } else if (!t.compare(i, 2, "/*")) {
      o += ' ', i = t.find("*/", i) + 2;
    } else {
      o += t[i++];
    }
  }
  return o;
}
static std::string squeeze(std::string s) { s.erase(std::remove_if(s.begin(), s.end(), ::isspace), s.end()); return s; }

TEST_CASE("imported_take, the table's only way out, counts each import it takes; the refresh's wiring") {
  const std::string text = code(read_repo_file("gpu/vk/vk_memory.cpp"));
  const std::string take = src_block(text, "std::map<uint64_t, Pool>::node_type imported_take(");
  CHECK(squeeze(take.substr(take.find('{'))) ==
        squeeze("{ live_reach.remove(it->second.hi - it->second.lo); imports_taken++; return imported.extract(it); }"));
  const std::regex out(R"(\bimported\s*\.\s*(?:extract|erase)\s*\()");
  CHECK(std::distance(std::sregex_iterator(text.begin(), text.end(), out), std::sregex_iterator()) == 1);
  // (every other use finds, walks, counts or adds: none takes an import out uncounted, as erase_if, clear or a swap would)
  const std::string plain = std::regex_replace(text, std::regex(R"("(?:\\.|[^"\\\n])*")"), "\"\"");
  const std::regex use(R"(\bimported\b)"), call(R"(^imported\s*\.\s*(\w+)\s*\()"), walked(R"(\bfor\s*\(\s*(?:const\s+)?auto\s*&{0,2}\s*(?:\[[^\]]*\]|\w+)\s*:\s*$)"),
      decl(R"(std::map<uint64_t,\s*Pool>\s*$)");
  const std::set<std::string> calls = {"extract", "emplace", "insert", "try_emplace", "find", "upper_bound", "lower_bound", "begin",
                                       "end", "size", "count", "empty"};
  for (std::sregex_iterator m(plain.begin(), plain.end(), use), e; m != e; ++m) {
    const size_t at = m->position();
    const std::string after = plain.substr(at, 80), before = plain.substr(at > 200 ? at - 200 : 0, at > 200 ? 200 : at);
    std::smatch c;
    if (std::regex_search(after, c, call) && calls.count(c[1])) continue;
    if (std::regex_search(before, walked) && std::regex_search(after, std::regex(R"(^imported\s*\))"))) continue;
    if (std::regex_search(before, decl) && std::regex_search(after, std::regex(R"(^imported\s*;)"))) continue;
    FAIL_CHECK("the table used otherwise than to find, walk, count or add: " << plain.substr(at > 40 ? at - 40 : 0, 80));
  }
  const std::string refresh = src_block(text, "bool memory_rb_refresh(VkCommandBuffer up) {");
  CHECK(src_has(refresh, "gp.items = 0;"));
  CHECK(src_has(refresh, "rb_plan_make(plan, plan_mode != 0, !hold);"));
  CHECK(src_has(src_block(text, "bool rb_plan_same(const RbPlan& x, const RbPlan& y) {"), "x.pages != y.pages"));
}
#else
TEST_CASE("a kept plan that ignores a new readback page: seen, and check's lines say so at the first mismatch") {
  ScopedEnv plan("RX_VK_RB_REFRESH_PLAN", nullptr), f("RX_VK_FOLLOW_STORES", nullptr);
  expect_run("--broken", "BROKEN CAUGHT");
}
#endif

LS_SELF_MAIN(run_case)
