// The game's zstd decodes on the host's libzstd (host/hos_zstd.c, HOS_NATIVE_ZSTD and HOS_NATIVE_ZSTD_FRAMES) with the
// vendored decoder, over a guest window, on frames of made-up content (data/, made by data/make.py; gen() is its twin):
// output, answers, the stream object's fields, failures as the game's wrapper answers, pages marked for the GPU mirror,
// the core given up, and the switches with the renderer's default. Each run is a fork: the switches are read once.
// Byte-for-byte equality with the game's own decoder needs the game: checked locally, not here.
#include "check.h"
#include "site_rows.h"
#include <cstring>
#include <map>
#include <optional>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
extern uint8_t *zs_mem, *zs_shadow, zs_marks[];
extern int zs_aways, zs_backs;
struct Ctx { uint64_t x[32]; };
int hos_zstd_stream(Ctx* c);
int hos_zstd_frames(Ctx* c);
}
using Bytes = std::string;
static const uint64_t BASE = 0x10000000, SIZE = 4 << 20, S0 = BASE + 0x100, WORK = BASE + 0x2000;
static const uint64_t DDICT[2] = {BASE + 0x10000, BASE + 0x18000}, DICT[2] = {BASE + 0x20000, BASE + 0x30000};
static const uint64_t STAGE = BASE + 0x40000, SRC[2] = {BASE + 0x90000, BASE + 0x110000}, DST = BASE + 0x200000, DST2 = BASE + 0x300000;
static const int32_t STAGE_CAP = 0x22000, DST_CAP = 0x100000;

struct Lcg {   // (data/make.py's)
  uint64_t x;
  explicit Lcg(uint64_t seed) : x(seed * 2654435761u + 1) {}
  uint64_t next() { return (x = x * 6364136223846793005ull + 1442695040888963407ull) >> 33; }
};
static Bytes gen(const std::string& kind, size_t size, uint64_t seed = 0) {
  Lcg r(seed);
  Bytes out;
  if (kind == "zero") return Bytes(size, 0);
  if (kind == "noise") {
    while (out.size() < size) out += (char)(r.next() & 255);
  } else if (kind == "mesh") {
    for (uint32_t n = 0; out.size() < size; n++) {
      const uint32_t v[6] = {n % 97, n * 7 % 13, n / 97, 0, 0x3F800000, 0x3F000000};
      out.append((const char*)v, sizeof v);
    }
  } else if (kind == "text") {
    std::vector<Bytes> words(16);
    for (auto& w : words)
      for (uint64_t k = 2 + r.next() % 8; k--;) w += "etaoinshrdlucmfw"[r.next() % 16];
    while (out.size() < size) {
      const uint64_t k = 4 + r.next() % 11;
      for (uint64_t i = 0; i < k; i++) out += (i ? " " : "") + words[r.next() % 16];
      out += ".\n";
    }
  } else {
    while (out.size() < size) {
      if (r.next() % 10 < 2 || out.size() < 64) {
        for (uint64_t k = 8 + r.next() % 193; k--;) out += (char)(r.next() & 255);
      } else {
        const size_t d = 1 + r.next() % out.size();
        for (uint64_t k = 4 + r.next() % 297; k--;) out += out[out.size() - d];
      }
    }
  }
  return out.substr(0, size);
}
static Bytes data(const char* name) {
  const Bytes b = read_repo_file(std::string("host/tests/zstd/data/") + name);
  REQUIRE(!b.empty());
  return b;
}
static const Bytes TEXT = gen("text", 140 << 10, 1), SMALL = gen("text", 24 << 10, 6), MESH = gen("mesh", 64 << 10),
                   MIXED = gen("mixed", 48 << 10, 3), ZERO = gen("zero", 300 << 10), NOISE = gen("noise", 8 << 10, 5);

struct Dict { Bytes bytes; bool full; uint32_t id() const { return full ? *(const uint32_t*)&bytes[4] : 0; } };
static Dict dict(const char* name) { return {data(name), true}; }
static Dict raw_dict() { return {gen("text", 16 << 10, 7), false}; }

struct Write { uint64_t at; Bytes b; };
struct Op { std::vector<Write> w; std::vector<uint64_t> x; bool frames = false; };
struct Call { int32_t h, changed, unmarked, aways, backs; uint64_t x0; int32_t state, left; uint64_t out; };
static int64_t sgn(uint64_t x0) { return (int32_t)(uint32_t)x0; }

template <class T> static void put(Bytes& b, size_t at, T v) { memcpy(&b[at], &v, sizeof v); }
// A DDict as the game's lays it out: content and size at +8/+16, repeat offsets +0x6834, dictID +0x6840, entropy +0x6844
static uint64_t place(std::vector<Write>& w, int slot, const Dict& d, bool wrong_id = false) {
  Bytes dd(0x6860, 0);
  put<uint64_t>(dd, 8, DICT[slot]), put<uint64_t>(dd, 16, d.bytes.size());
  memcpy(&dd[0x18], d.bytes.data(), std::min<size_t>(d.bytes.size(), 0x6800));   // (stands for the game's tables)
  put<uint32_t>(dd, 0x6834, 1), put<uint32_t>(dd, 0x6838, 4), put<uint32_t>(dd, 0x683c, 8);
  put<uint32_t>(dd, 0x6840, wrong_id ? d.id() ^ 1 : d.id()), put<uint32_t>(dd, 0x6844, d.full);
  w.push_back({DDICT[slot], dd}), w.push_back({DICT[slot], d.bytes});
  return DDICT[slot];
}
static uint64_t s_obj(int i) { return S0 + i * 0x40; }
static Write s_init(int i, uint64_t dst = DST, int32_t room = DST_CAP, int32_t cap = STAGE_CAP, uint64_t work = WORK) {
  Bytes b(56, 0);   // (state, output, room, still to come, workspace, staging, its size and fill, context)
  b[0] = 1, put(b, 8, dst), put(b, 16, room), put(b, 24, work), put<uint64_t>(b, 32, STAGE + (i & 1) * 0x24000), put(b, 40, cap);
  return {s_obj(i), b};
}
// The frame as the game's job loop feeds it: the first `first` bytes with the first chunk, then chunks of `split`
// (0: whole, -1: random sizes)
static std::vector<Op> stream(int i, const Bytes& f, long split, uint64_t ddict = 0, std::optional<Write> init = std::nullopt,
                              uint64_t seed = 0, size_t first = 18) {
  std::vector<size_t> sizes;
  const size_t rest = f.size() > first ? f.size() - first : 0;
  Lcg r(seed);
  for (size_t left = rest; left;) {
    static const size_t pick[] = {1, 2, 5, 17, 300, 4096, 20000, 70000, 140000};
    const size_t n = std::min(left, split == 0 ? left : split < 0 ? pick[r.next() % 9] : (size_t)split);
    sizes.push_back(n), left -= n;
  }
  std::vector<Bytes> chunks;
  size_t at = std::min(first, f.size());
  chunks.push_back(f.substr(0, at));
  for (size_t k = 0; k < sizes.size(); k++) {
    if (k == 0) chunks[0] += f.substr(at, sizes[0]);
    else chunks.push_back(f.substr(at, sizes[k]));
    at += sizes[k];
  }
  std::vector<Op> ops;
  for (size_t k = 0; k < chunks.size(); k++) {
    if (chunks[k].empty() && chunks.size() > 1) continue;
    Op o;
    if (init && k == 0) o.w.push_back(*init);
    o.w.push_back({SRC[k & 1], chunks[k]});
    o.x = {s_obj(i), SRC[k & 1], chunks[k].size(), ddict};
    ops.push_back(o);
  }
  return ops;
}

struct Run { std::vector<Call> calls; Bytes mem; bool crashed = false; };
// The ops in a fork with these switches (nullptr: unset) and the renderer's default (nullptr: no renderer)
static Run run(const std::vector<Op>& ops, const char* mode = "1", const std::vector<Write>& pre = {}, const char* renderer = nullptr) {
  static uint8_t* shared = (uint8_t*)mmap(nullptr, SIZE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  static Call* calls = (Call*)mmap(nullptr, 4096 * sizeof(Call), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  static uint8_t* before = (uint8_t*)malloc(SIZE);
  static uint8_t* shadow = (uint8_t*)malloc(SIZE);
  zs_mem = shared, zs_shadow = shadow;
  memset(shared, 0, SIZE);
  for (auto& w : pre) memcpy(shared + (w.at - BASE), w.b.data(), w.b.size());
  REQUIRE(ops.size() <= 4096);
  fflush(stdout);
  const pid_t pid = fork();
  if (pid == 0) {
    for (const char* k : {"HOS_NATIVE_ZSTD", "HOS_NATIVE_ZSTD_FRAMES"}) mode ? setenv(k, mode, 1) : unsetenv(k);
    renderer ? setenv("ZS_RENDERER_ZSTD", renderer, 1) : unsetenv("ZS_RENDERER_ZSTD");
    for (size_t k = 0; k < ops.size(); k++) {
      for (auto& w : ops[k].w) memcpy(shared + (w.at - BASE), w.b.data(), w.b.size());
      Ctx c = {};
      std::copy(ops[k].x.begin(), ops[k].x.end(), c.x);
      const uint64_t g = ops[k].frames ? S0 : c.x[0];
      memcpy(before, shared, SIZE);
      memset(zs_marks, 0, SIZE >> 12);
      zs_aways = zs_backs = 0;
      Call& r = calls[k];
      r.h = ops[k].frames ? hos_zstd_frames(&c) : hos_zstd_stream(&c);
      r.changed = r.unmarked = 0;
      for (size_t q = 0; q < SIZE >> 12; q++)   // (unmarked, or written after its last mark)
        if (memcmp(before + (q << 12), shared + (q << 12), 4096))
          r.changed++, r.unmarked += !zs_marks[q] || memcmp(zs_shadow + (q << 12), shared + (q << 12), 4096);
      r.aways = zs_aways, r.backs = zs_backs, r.x0 = c.x[0];
      r.state = shared[g - BASE], memcpy(&r.left, shared + (g - BASE) + 20, 4), memcpy(&r.out, shared + (g - BASE) + 8, 8);
    }
    _exit(0);
  }
  int st = 0;
  waitpid(pid, &st, 0);
  Run out;
  out.crashed = !WIFEXITED(st) || WEXITSTATUS(st);
  out.calls.assign(calls, calls + ops.size());
  out.mem.assign((const char*)shared, SIZE);
  return out;
}
struct Fields { uint8_t state; uint64_t dst; int32_t room, left; uint64_t work, stage; int32_t cap, staged; uint64_t ctx; };
static Fields field(const Bytes& mem, int i) {
  Fields f;
  const char* p = &mem[s_obj(i) - BASE];
  f.state = p[0], memcpy(&f.dst, p + 8, 8), memcpy(&f.room, p + 16, 4), memcpy(&f.left, p + 20, 4), memcpy(&f.staged, p + 44, 4);
  memcpy(&f.ctx, p + 48, 8);
  return f;
}
static Bytes at(const Bytes& mem, uint64_t a, size_t n) { return mem.substr(a - BASE, n); }

static void check_calls(const Run& r, const std::string& mode = "1") {
  REQUIRE_FALSE(r.crashed);
  for (size_t k = 0; k < r.calls.size(); k++) {
    const Call& c = r.calls[k];
    CAPTURE(k);
    CHECK(c.unmarked == 0);
    if (c.h) CHECK(((c.aways == c.backs && c.aways == (mode == "1")) || (c.aways == 0 && c.backs == 0 && sgn(c.x0) == -1)));
    else CHECK(c.changed == 0);
  }
}
static void good(const Bytes& content, const Bytes& frame, long split, const Dict* d = nullptr, uint64_t seed = 0,
                 const char* mode = "1", const char* renderer = nullptr, const char* expect = nullptr) {
  std::vector<Write> pre;
  const uint64_t dd = d ? place(pre, 0, *d) : 0;
  const Run r = run(stream(0, frame, split, dd, s_init(0), seed), mode, pre, renderer);
  check_calls(r, expect ? expect : mode ? mode : "");
  for (size_t k = 0; k < r.calls.size(); k++) {
    const Call& c = r.calls[k];
    CAPTURE(k);
    CHECK(c.h == 1);
    CHECK(c.state == (k + 1 == r.calls.size() ? 4 : 2));
    // (each answer what is still to come: the content less what is out; 0 only once all of it is)
    CHECK(sgn(c.x0) == c.left);
    CHECK(c.left == (int64_t)content.size() - (int64_t)(c.out - DST));
  }
  CHECK(sgn(r.calls.back().x0) == 0);
  CHECK(at(r.mem, DST, content.size()) == content);
  const Fields f = field(r.mem, 0);
  CHECK(f.state == 4);
  CHECK(f.dst == DST + content.size());
  CHECK(f.room == DST_CAP - (int32_t)content.size());
  CHECK(f.left == 0);
  CHECK(f.staged == 0);
  CHECK(f.ctx == WORK);
}
static void fails(const Bytes& frame, long split, int64_t want, const Dict* d = nullptr, std::optional<Write> init = std::nullopt,
                  bool wrong_id = false, size_t first = 18) {
  std::vector<Write> pre;
  const uint64_t dd = d ? place(pre, 0, *d, wrong_id) : 0;
  const Run r = run(stream(0, frame, split, dd, init ? init : s_init(0), 0, first), "1", pre);
  check_calls(r);
  size_t k = 0;
  while (k < r.calls.size() && !(r.calls[k].h && sgn(r.calls[k].x0) < 0)) k++;
  REQUIRE(k < r.calls.size());
  CHECK(sgn(r.calls[k].x0) == want);
  CHECK(field(r.mem, 0).state == 3);
  for (k++; k < r.calls.size(); k++) CHECK(r.calls[k].h == 0);   // (a failed stream left to the lifted code)
}
static Bytes flip_last(Bytes f) { return f.back() ^= 1, f; }

TEST_CASE("frames decoded whole and in chunks: the original, each answer what is still to come, the object as the wrapper leaves it") {
  const Dict full = dict("full.dict"), raw = raw_dict();
  struct { const char* name; Bytes content; const char* frame; const Dict* d; } cases[] = {
      {"text", TEXT, "text.zst", nullptr}, {"mesh-l19-ck", MESH, "mesh.zst", nullptr}, {"mixed-ck", MIXED, "mixed.zst", nullptr},
      {"rle", ZERO, "zero.zst", nullptr}, {"raw-ck", NOISE, "noise.zst", nullptr}, {"empty", "", "empty.zst", nullptr},
      {"one-byte-ck", "A", "one.zst", nullptr}, {"dict-ck", SMALL, "small-full-ck.zst", &full},
      {"raw-dict", SMALL, "small-raw.zst", &raw}};
  for (auto& c : cases) {
    const Bytes f = data(c.frame);
    for (long split : {0l, 300l, 4096l, 131075l, -1l, 7l}) {
      if (split == 7 && f.size() >= 16000) continue;   // (7-byte chunks for small frames only: a call each)
      CAPTURE(c.name);
      CAPTURE(split);
      good(c.content, f, split, c.d, strlen(c.name));
    }
  }
}

TEST_CASE("failures answer as the game's wrapper: -1, -2 for too little room, -3 for bytes after the frame") {
  const Dict full = dict("full.dict"), other = dict("other.dict");
  const Bytes small = data("small.zst"), with_full = data("small-full.zst"), text = data("text.zst");
  fails(small + "\x28\xb5", 0, -3);
  for (long split : {0l, 7l}) {
    CAPTURE(split);
    fails(flip_last(data("mesh.zst")), split, -1);   // (a wrong checksum)
    fails(text, split == 7 ? 300 : split, -2, nullptr, s_init(0, DST, (int32_t)TEXT.size() - 1));
    fails(with_full, split, -1, &other);   // (a wrong dictionary)
    fails(with_full, split, -1);           // (none)
  }
  fails(text, 7, -1, nullptr, s_init(0, DST, DST_CAP, 0x100));   // (a block split, the staging too small)
  fails("\x29" + small.substr(1), 0, -1);   // (a bad magic)
  fails(data("small-nosize.zst"), 0, -1);
  fails(small, 3, -1, nullptr, std::nullopt, false, 0);   // (the header split from the first chunk)
}

TEST_CASE("a stream object used again, two in turn, and a DDict made again in place (same ID and size)") {
  const Dict full = dict("full.dict"), a = dict("same_a.dict"), b = dict("same_b.dict");
  REQUIRE(a.id() == b.id());
  REQUIRE(a.bytes.size() == b.bytes.size());
  std::vector<Write> pre;
  const uint64_t dd = place(pre, 1, full);
  std::vector<Op> ops = stream(0, data("text-ck.zst"), 4096, 0, s_init(0));
  for (auto& o : stream(0, data("small-full-ck.zst"), 7, dd, s_init(0, DST2))) ops.push_back(o);
  Run r = run(ops, "1", pre);
  check_calls(r);
  CHECK(at(r.mem, DST2, SMALL.size()) == SMALL);
  CHECK(field(r.mem, 0).state == 4);
  CHECK(sgn(r.calls.back().x0) == 0);

  const auto x = stream(0, data("mixed.zst"), 4096, 0, s_init(0)), y = stream(1, data("small-full-ck.zst"), 100, dd, s_init(1, DST2));
  ops.clear();
  for (size_t k = 0; k < std::max(x.size(), y.size()); k++) {
    if (k < x.size()) ops.push_back(x[k]);
    if (k < y.size()) ops.push_back(y[k]);
  }
  r = run(ops, "1", pre);
  check_calls(r);
  CHECK(at(r.mem, DST, MIXED.size()) == MIXED);
  CHECK(at(r.mem, DST2, SMALL.size()) == SMALL);
  CHECK(field(r.mem, 0).state == 4);
  CHECK(field(r.mem, 1).state == 4);

  pre.clear();
  const uint64_t same = place(pre, 0, a);
  ops = stream(0, data("tiny-a.zst"), 0, same, s_init(0));
  std::vector<Op> second = stream(0, data("tiny-b.zst"), 0, same, s_init(0, DST2));
  place(second[0].w, 0, b);   // (the game makes its DDict again at the same place, for the other dictionary)
  ops.insert(ops.end(), second.begin(), second.end());
  r = run(ops, "1", pre);
  check_calls(r);
  CHECK(at(r.mem, DST2, 300) == gen("mixed", 300, 12));
  CHECK(sgn(r.calls.back().x0) == 0);
}

TEST_CASE("left to the lifted code: the switch off, a misaligned workspace, a DDict whose ID libzstd reads otherwise, no free entry") {
  const Dict full = dict("full.dict");
  struct { const char* name; const char* mode; Write init; const Dict* d; } cases[] = {
      {"switch off", "0", s_init(0), nullptr}, {"misaligned workspace", "1", s_init(0, DST, DST_CAP, STAGE_CAP, WORK + 1), nullptr},
      {"DDict ID differs", "1", s_init(0), &full}};
  for (auto& c : cases) {
    CAPTURE(c.name);
    std::vector<Write> pre;
    const uint64_t dd = c.d ? place(pre, 0, *c.d, true) : 0;
    const Run r = run(stream(0, data(c.d ? "small-full.zst" : "small.zst"), 4096, dd, c.init), c.mode, pre);
    // (the first call decides; past it the lifted code would have started the stream, which no run here does)
    for (size_t k = 0; k < (strcmp(c.mode, "0") ? 1 : r.calls.size()); k++) CHECK((r.calls[k].h == 0 && r.calls[k].changed == 0));
  }
  const Bytes f = data("text.zst");   // (65 streams start; the first ends, and its entry takes the next)
  std::vector<Op> ops;
  for (int i = 0; i < 65; i++) ops.push_back({{s_init(i), {SRC[0], f.substr(0, 100)}}, {s_obj(i), SRC[0], 100, 0}});
  ops.push_back({{{SRC[1], f.substr(100)}}, {s_obj(0), SRC[1], f.size() - 100, 0}});
  ops.push_back({{s_init(65, DST2), {SRC[0], f.substr(0, 100)}}, {s_obj(65), SRC[0], 100, 0}});
  const Run r = run(ops);
  for (int i = 0; i < 64; i++) CHECK(r.calls[i].h == 1);
  CHECK((r.calls[64].h == 0 && r.calls[64].changed == 0));
  CHECK((r.calls[65].h == 1 && sgn(r.calls[65].x0) == 0));
  CHECK(r.calls[66].h == 1);   // (free again after a stream ended)
}

TEST_CASE("the core given up with =1, kept with =2 or unset; unset follows the renderer's default; a value set wins") {
  const Bytes f = data("text.zst");
  struct { const char *mode, *renderer, *expect; } cases[] = {
      {"2", nullptr, "2"}, {nullptr, nullptr, "2"}, {"", nullptr, "2"}, {nullptr, "1", "1"}, {"", "1", "1"},
      {nullptr, "2", "2"}, {nullptr, "0", "2"}, {"2", "1", "2"}, {"1", "2", "1"}};
  for (auto& c : cases) {
    CAPTURE(c.mode ? c.mode : "(unset)");
    CAPTURE(c.renderer ? c.renderer : "(none)");
    good(TEXT, f, 4096, nullptr, 0, c.mode, c.renderer, c.expect);
  }
}

// ---- the whole-buffer decode (hos_zstd_frames, for f_8010b380) ----
static Op whole(const Bytes& frame, size_t room, uint64_t dd = 0, uint64_t raw_at = 0, uint64_t raw_n = 0) {
  const Bytes guard(64, '\xA5');   // (nonzero bytes either side of the room: a write past it shows)
  Op o{{{SRC[0], frame}, {DST - 64, guard}, {DST + room, guard}}, {WORK, DST, room, SRC[0], frame.size(), raw_at, raw_n, dd}, true};
  return o;
}
static uint64_t zerr(uint64_t x0) { return x0 > ~0ull - 120 ? 0 - x0 : 0; }
static void same_outside(const Run& r, const std::vector<Op>& ops, const std::vector<Write>& pre, size_t room) {
  const Run off = run(ops, "0", pre);   // (memory as it was: nothing changes outside the output room)
  CHECK(r.mem.substr(0, DST - BASE) == off.mem.substr(0, DST - BASE));
  CHECK(r.mem.substr(DST - BASE + room) == off.mem.substr(DST - BASE + room));
}

TEST_CASE("the whole-buffer decode: the content's size and the original, all of it marked, nothing outside the room") {
  const Dict full = dict("full.dict"), raw = raw_dict();
  const Bytes skip = Bytes("\x55\x2a\x4d\x18\x05\0\0\0skip!", 13);
  struct { const char* name; Bytes content; Bytes frame; const Dict* d; } cases[] = {
      {"dict-ck", SMALL, data("small-full-ck.zst"), &full}, {"raw-dict", SMALL, data("small-raw.zst"), &raw},
      {"text", TEXT, data("text.zst"), nullptr}, {"mesh-l19-ck", MESH, data("mesh.zst"), nullptr},
      {"mixed-ck", MIXED, data("mixed.zst"), nullptr}, {"rle", ZERO, data("zero.zst"), nullptr},
      {"raw-ck", NOISE, data("noise.zst"), nullptr}, {"empty", "", data("empty.zst"), nullptr},
      {"one-byte-ck", "A", data("one.zst"), nullptr}, {"unknown content size", SMALL, data("small-nosize.zst"), nullptr},
      {"two frames, a skippable one between", TEXT + SMALL, data("text.zst") + skip + data("small-ck.zst"), nullptr}};
  int i = 0;
  for (auto& c : cases) {
    for (size_t more : {(size_t)0, (size_t)64 << 10}) {
      if (more && i >= 4) continue;   // (64 KB more room: the first four)
      CAPTURE(c.name);
      CAPTURE(more);
      std::vector<Write> pre;
      const uint64_t dd = c.d ? place(pre, 0, *c.d) : 0;
      const size_t room = c.content.size() + more;
      const std::vector<Op> ops = {whole(c.frame, room, dd)};
      const Run r = run(ops, "1", pre);
      REQUIRE_FALSE(r.crashed);
      const Call& k = r.calls[0];
      CHECK(k.h == 1);
      CHECK(k.x0 == c.content.size());
      CHECK(at(r.mem, DST, c.content.size()) == c.content);
      const int handoff = std::max(room, c.frame.size()) >= 128 << 10;   // (large calls hand the core back)
      CHECK(k.unmarked == 0);
      CHECK(k.aways == handoff);
      CHECK(k.backs == handoff);
      same_outside(r, ops, pre, room);
    }
    i++;
  }
}

TEST_CASE("the whole-buffer decode's failures give zstd's codes; a DDict made again is taken anew; what it leaves alone") {
  enum { E_CHECKSUM = 22, E_DICT = 32, E_PREFIX = 10, E_ROOM = 70, E_SRCSIZE = 72 };
  const Dict full = dict("full.dict"), other = dict("other.dict");
  const Bytes small = data("small.zst"), with_full = data("small-full.zst");
  std::vector<Write> pre;
  const uint64_t dd_other = place(pre, 1, other);
  struct { const char* name; Bytes frame; size_t room; uint64_t dd; uint64_t want; } cases[] = {
      {"wrong checksum", flip_last(data("mesh.zst")), MESH.size(), 0, E_CHECKSUM},
      {"output room short", data("text.zst"), TEXT.size() - 1, 0, E_ROOM},
      {"wrong dictionary", with_full, SMALL.size(), dd_other, E_DICT}, {"no dictionary", with_full, SMALL.size(), 0, E_DICT},
      {"bad magic", "\x29" + small.substr(1), SMALL.size(), 0, E_PREFIX},
      {"bytes after the frame", small + "\x28\xb5", SMALL.size(), 0, E_SRCSIZE}};
  for (auto& c : cases) {
    CAPTURE(c.name);
    const std::vector<Op> ops = {whole(c.frame, c.room, c.dd)};
    const Run r = run(ops, "1", pre);
    REQUIRE_FALSE(r.crashed);
    CHECK(r.calls[0].h == 1);
    CHECK(zerr(r.calls[0].x0) == c.want);
    CHECK(r.calls[0].unmarked == 0);
    const int handoff = std::max(c.room, c.frame.size()) >= 128 << 10;
    CHECK(r.calls[0].aways == handoff);
    CHECK(r.calls[0].backs == handoff);
    same_outside(r, ops, pre, c.room);
  }
  pre.clear();
  const Dict a = dict("same_a.dict"), b = dict("same_b.dict");
  const uint64_t dd = place(pre, 0, a);
  std::vector<Op> ops = {whole(data("tiny-a.zst"), 300, dd), whole(data("tiny-b.zst"), 300, dd)};
  place(ops[1].w, 0, b);
  const Run r = run(ops, "1", pre);
  CHECK(r.calls[1].x0 == 300);
  CHECK(at(r.mem, DST, 300) == gen("mixed", 300, 12));
  same_outside(r, ops, pre, 300);

  std::vector<Write> fmt = {{WORK + 0x7110, Bytes("\1\0\0\0", 4)}};   // (the game's context: another format)
  struct { const char* name; const char* mode; Op op; std::vector<Write> pre; } left[] = {
      {"switch off", "0", whole(small, SMALL.size()), {}}, {"a raw dictionary", "1", whole(small, SMALL.size(), 0, DICT[0], 1000), {}},
      {"another format", "1", whole(small, SMALL.size()), fmt}};
  for (auto& c : left) {
    CAPTURE(c.name);
    const Run q = run({c.op}, c.mode, c.pre);
    CHECK((q.calls[0].h == 0 && q.calls[0].changed == 0));
  }
  for (const char* mode : {(const char*)nullptr, ""}) {   // (the default: done on the host)
    const Run q = run({whole(small, SMALL.size())}, mode);
    CHECK(q.calls[0].h == 1);
    CHECK(at(q.mem, DST, SMALL.size()) == SMALL);
  }
}

TEST_CASE("the decodes reach the host at their hook sites' entries, and return with its answer") {
  const std::string engine = read_repo_file("game/crates/game-core/src/engine.rs"), sites = read_repo_file("game/crates/host-sys/src/sites.rs");
  for (auto [s, fn] : {std::pair{"stream", "f_80115c80"}, {"frames", "f_8010b380"}}) {
    CAPTURE(s);
    const std::string row = site_row(std::string("zstd.") + s);
    CHECK(toml_line(row, "builds.e0f3ccfa") == std::string("{ fn = \"") + fn + "\" }");
    CHECK(toml_line(row, "at") == "");
    CHECK(src_has(row, "can_return = true"));
    CHECK(engine.find(std::string("EngineCallback { site: \"zstd.") + s + "\", handler: Handler::C(host_sys::sites::zstd_" + s +
                      "()) }") != std::string::npos);
    CHECK(sites.find(std::string("zstd_") + s + " => hos_zstd_" + s + ";") != std::string::npos);
  }
}
