// A game started by itself keeps the program cache its build prepared in another shader store, through the record beside
// the cache (vk_progcache.cpp disk_init, longshot_shader_store_ref.txt; #2629 / #2632): disk_init runs once a process, so
// each start is a process of its own (`--case start`), over a store made by `--case make-store`. Made-up data only.
// Not covered: the Windows case-folding cases (they need a case-sensitive folder by fsutil), a record past 4 KB.
#include "gpu/vk/thread_stack.h"   // (the cut starts its threads on it)
#include "self_run.h"
#include "std_all.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <future>
#include <optional>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#include "windows.h"   // (host/posix: the Windows names the renderer's Linux build gets)

#define SPIRV_PACK_NO_ZSTD   // (blobs kept as they are)
#include "spirv_pack.h"

namespace mkwvk {
struct DiskRecord { int64_t at; size_t size; uint32_t kind; };
std::string test_cache_dir, test_log;
bool env_on(const char* name) {
  const char* v = std::getenv(name);
  return v && *v && std::strcmp(v, "0") != 0;
}
std::string cache_path(const char* name) { return test_cache_dir + name; }
void logf(const char* fmt, ...) {
  char buf[4096];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  test_log += buf;
  test_log += "\n";
}
const uint64_t STAMP = 0x5354414d50303031ull;
uint64_t program_cache_stamp() { return STAMP; }
#include "cut/progcache_store_record.inc"
}   // namespace mkwvk

namespace fs = std::filesystem;
static int run_case(const char* name) {
  if (!strcmp(name, "make-store")) {
    spirv_pack::Store s;
    if (!s.open(getenv("TEST_FOLDER"))) return std::puts("FAIL: the store did not open"), 1;
    const uint32_t w[4] = {0x07230203, 0x00010000, 1, 2};
    if (s.put(w, 4) < 0) return std::puts("FAIL: no blob put"), 1;
    return std::printf("store %08x\n", s.id()), 0;
  }
  using namespace mkwvk;
  test_cache_dir = std::string(getenv("TEST_CACHE")) + "/";
  disk_init();
  std::printf("disk_on %d\nstore_on %d\nstore_id %08x\nstore_folder %s\nkeys %zu\n", disk_on ? 1 : 0, store_on ? 1 : 0,
              store_on ? store->id() : 0u, store_on ? store->folder().c_str() : "", disk_records.size());
  std::printf("log-begin\n%slog-end\n", test_log.c_str());
  // (whether another Longshot could take the cache's lock now: a start that goes without the cache gives it back)
  const int fd = open((test_cache_dir + "longshot_programs.bin.lock").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
  std::printf("lock_free %d\n", fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0);
  return 0;
}
LS_SELF_MAIN(run_case)

static const uint32_t MAGIC = 0x31505348;   // (vk_progcache.cpp kDiskMagic)
static fs::path base() {
  static TempDir t;
  return t.path;
}
static std::string rd(const fs::path& p) { return read_file(p.string()); }
static std::string hex(uint32_t v) {
  char b[16];
  return snprintf(b, sizeof b, "%08x", v), b;
}
static uint32_t other(uint32_t x, uint32_t k) { return (x ^ k) ? x ^ k : ~k; }   // (not x, not 0)
static bool same(const fs::path& a, const fs::path& b) {
  auto n = [](fs::path p) {
    std::string s = p.lexically_normal().string();
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
  };
  return n(a) == n(b);
}
// A program cache: its head (magic, store id, stamp), then records of [key][size][payload: flags, the index's kind]
static std::string records(uint64_t first_key, int n) {
  std::string d;
  for (int k = 0; k < n; k++) {
    const uint64_t key = first_key + k, size = 8;
    const uint32_t payload[2] = {0, (uint32_t)k};
    d.append((const char*)&key, 8).append((const char*)&size, 8).append((const char*)payload, 8);
  }
  return d;
}
static std::string cache_file(const fs::path& p, uint32_t id, uint64_t stamp = mkwvk::STAMP, int n = 3) {
  fs::create_directories(p.parent_path());
  std::string d((const char*)&MAGIC, 4);
  d.append((const char*)&id, 4).append((const char*)&stamp, 8).append(records(0x1000, n));
  write_file(p.string(), d.data(), d.size());
  return d;
}
static void append(const fs::path& p, uint64_t first_key) {
  std::ofstream(p, std::ios::binary | std::ios::app) << records(first_key, 2);
}

struct Out {
  std::map<std::string, std::string> v;
  std::string log, raw;
  std::string operator[](const char* k) const { return v.count(k) ? v.at(k) : "?"; }
  bool fresh() const { return log.find("prepared again") != std::string::npos; }   // (the file started over)
  bool says(const char* s) const { return log.find(s) != std::string::npos; }
};
static std::string to_string(const Out& o) { return o.raw; }

struct Case {
  fs::path home, cache, def, built;
  std::map<std::string, std::string> env;
  std::set<uint32_t> ids;
  explicit Case(const std::string& name) : home(base() / name), cache(home / "game" / "cache"),
                                           def(home / "user" / ".cache" / "longshot" / "shaders"),
                                           built(home / "builder" / "shader-store") {
    fs::create_directories(cache);
    env["HOME"] = (home / "user").string();
  }
  fs::path bin() const { return cache / "longshot_programs.bin"; }
  fs::path ref() const { return cache / "longshot_shader_store_ref.txt"; }
  SelfRun run(const char* what, std::map<std::string, std::string> more = {}) {
    std::map<std::string, std::string> e = env;
    for (auto& [k, v] : more) e[k] = v;
    std::vector<std::unique_ptr<ScopedEnv>> set;
    for (const char* k : {"HOME", "XDG_CACHE_HOME", "LOCALAPPDATA", "LONGSHOT_SHADER_STORE", "TEST_FOLDER", "TEST_CACHE"})
      set.emplace_back(new ScopedEnv(k, e.count(k) ? e[k].c_str() : nullptr));
    return run_self(what);
  }
  uint32_t store(const fs::path& folder) {   // (a store there, its id none of the case's earlier stores')
    for (int i = 0; i < 8; i++) {
      const SelfRun r = run({"make-store"}, {{"TEST_FOLDER", folder.string()}});
      REQUIRE_MESSAGE(r.status == 0, r.out);
      const uint32_t id = (uint32_t)std::stoul(r.out.substr(r.out.find("store ") + 6, 8), nullptr, 16);
      if (ids.insert(id).second) return id;
      fs::remove(folder / "spirv.zpack"), fs::remove(folder / "spirv.zidx");
    }
    FAIL("no store id of its own");
    return 0;
  }
  Out start(std::map<std::string, std::string> more = {}) {
    more["TEST_CACHE"] = cache.string();
    const SelfRun r = run("start", more);
    REQUIRE_MESSAGE(r.status == 0, r.out);
    Out o;
    o.raw = r.out;
    std::istringstream in(r.out);
    for (std::string l; std::getline(in, l) && l != "log-begin";) o.v[l.substr(0, l.find(' '))] = l.substr(l.find(' ') + 1);
    const size_t a = r.out.find("log-begin\n") + 10;
    o.log = r.out.substr(a, r.out.find("log-end") - a);
    const size_t lf = r.out.find("lock_free ");
    o.v["lock_free"] = r.out.substr(lf + 10, 1);
    return o;
  }
  std::optional<std::pair<uint32_t, std::string>> record() const {
    if (!fs::is_regular_file(ref())) return std::nullopt;
    std::string l = rd(ref());
    while (!l.empty() && isspace((unsigned char)l.back())) l.pop_back();
    if (l.size() < 10 || l[8] != ' ') return std::make_pair(0u, "bad: " + l);
    return std::make_pair((uint32_t)std::stoul(l.substr(0, 8), nullptr, 16), l.substr(9));
  }
  bool recorded(uint32_t id, const fs::path& folder) const {
    const auto r = record();
    return r && r->first == id && same(r->second, folder);
  }
  void write_record(uint32_t id, const std::string& folder, const std::string& tail = "\n") {
    const std::string l = hex(id) + " " + folder + tail;
    write_file(ref().string(), l.data(), l.size());
  }
};
#define SHOW(o) CAPTURE(to_string(o))

TEST_CASE("the record names the build's store: that store opened, its keys kept") {
  Case c("record");
  c.store(c.def);
  const uint32_t a = c.store(c.built);
  cache_file(c.bin(), a);
  c.write_record(a, c.built);
  const Out o = c.start();
  SHOW(o);
  CHECK(o["disk_on"] == "1");
  CHECK(o["keys"] == "3");
  CHECK(o["store_id"] == hex(a));
  CHECK(same(o["store_folder"], c.built));
  CHECK(o.says("longshot_shader_store_ref.txt names"));
}

TEST_CASE("no record: as main, the file starts over against the store opened, the record written, the next start warm") {
  Case c("no-record");
  const uint32_t b = c.store(c.def), a = c.store(c.built);
  cache_file(c.bin(), a);
  Out o = c.start();
  SHOW(o);
  CHECK(o["keys"] == "0");
  CHECK(o.says(("another shader store (" + hex(a) + ", this one " + hex(b) + "): prepared again").c_str()));
  CHECK(c.recorded(b, c.def));
  CHECK(o["lock_free"] == "0");   // (the start keeps the cache's lock)
  append(c.bin(), 0x2000);
  o = c.start();
  CHECK(o["keys"] == "2");
  CHECK_FALSE(o.says("another shader store"));
}

TEST_CASE("a record of another store than the cache's head: taken as none, replaced by the default's") {
  Case c("stale-record");
  const uint32_t d = c.store(c.def), a = c.store(c.built), stale = c.store(c.home / "named" / "shader-store");
  cache_file(c.bin(), stale);
  c.write_record(a, c.built);
  const Out o = c.start();
  SHOW(o);
  CHECK(o["keys"] == "0");
  CHECK(o.says(("(" + hex(stale) + ", this one " + hex(d) + "): prepared again").c_str()));
  CHECK(c.recorded(d, c.def));
}

TEST_CASE("the record names a store made again since, or the default made again: the file starts over") {
  for (bool def : {false, true}) {
    Case c(def ? "default-remade" : "remade");
    if (!def) c.store(c.def);
    const uint32_t a = c.store(def ? c.def : c.built), gone = other(a, def ? 0x0F0F0F0F : 0x5A5A5A5A);
    cache_file(c.bin(), gone);
    c.write_record(gone, (def ? c.def : c.built).string());
    const Out o = c.start();
    SHOW(o);
    CHECK(o["keys"] == "0");
    CHECK(o.fresh());
  }
}

TEST_CASE("a recorded store's files deleted (its lock left): the file kept, a warm fallback beside it") {
  Case c("gone");
  c.store(c.def);
  const std::string before = cache_file(c.bin(), 0x12345678);
  const fs::path gone = c.home / "deleted" / "shader-store";
  fs::create_directories(gone);
  write_file((gone / "spirv.lock").string(), "", 0);
  c.write_record(0x12345678, gone.string());
  const Out o = c.start();
  SHOW(o);
  CHECK(rd(c.bin()) == before);
  CHECK(o.says("out of reach"));
  CHECK(o["store_on"] == "1");
  CHECK_FALSE(fs::exists(gone / "spirv.zpack"));   // (no store made in its folder)
  const fs::path fallback = c.cache / "longshot_programs.fallback.bin";
  REQUIRE(fs::is_regular_file(fallback));
  cache_file(fallback, (uint32_t)std::stoul(o["store_id"], nullptr, 16), mkwvk::STAMP, 2);
  CHECK(c.start()["keys"] == "2");
  CHECK(rd(c.bin()) == before);
  CHECK(c.recorded(0x12345678, gone));
}

TEST_CASE("a recorded store whose lookup blocks: the fallback within the start's deadline; the store's keys back after") {
  Case c("blocked-store");
  c.store(c.def);
  const uint32_t a = c.store(c.built);
  const std::string before = cache_file(c.bin(), a);
  c.write_record(a, c.built);
  const int lk = open((c.built / "spirv.lock").c_str(), O_RDWR);
  REQUIRE(flock(lk, LOCK_EX) == 0);
  const auto t0 = std::chrono::steady_clock::now();
  const Out o = c.start();   // (the lock held all through it)
  const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  close(lk);
  SHOW(o);
  CHECK(s < 2.5);
  CHECK(o["disk_on"] == "1");
  CHECK(o.says("out of reach"));
  CHECK(c.start()["keys"] == "3");
  CHECK(rd(c.bin()) == before);
}

TEST_CASE("a recorded store out of reach (not mounted, no access): the file kept, the fallback on, the lock given back") {
  for (bool locked : {false, true}) {
    if (locked && geteuid() == 0) continue;   // (root reads a folder of mode 000)
    Case c(locked ? "unreachable-no-access" : "unreachable-not-mounted");
    c.store(c.def);
    const std::string before = cache_file(c.bin(), 0x12345678);
    const fs::path where = locked ? c.home / "locked" / "shader-store" : c.home / "mnt" / "ssd" / "shader-store";
    fs::create_directories(locked ? where : where.parent_path());
    if (locked) chmod((c.home / "locked").c_str(), 0);
    c.write_record(0x12345678, where.string());
    const Out o = c.start();
    if (locked) chmod((c.home / "locked").c_str(), 0755);
    SHOW(o);
    CHECK(rd(c.bin()) == before);
    CHECK(o.says("out of reach"));
    CHECK(o["disk_on"] == "1");
    CHECK(o["store_on"] == "1");
    CHECK(o["lock_free"] == "1");
    if (!locked) CHECK_FALSE(fs::exists(where));
  }
}

TEST_CASE("a recorded store whose lookup fails (a link to itself on the way, as root too): out of reach, the file kept") {
  Case c("unreachable-link-loop");
  c.store(c.def);
  const std::string before = cache_file(c.bin(), 0x12345678);
  fs::create_directory_symlink(c.home / "loop", c.home / "loop");   // (its lookup: ELOOP, whoever asks)
  const fs::path where = c.home / "loop" / "shader-store";
  c.write_record(0x12345678, where.string());
  const Out o = c.start();
  SHOW(o);
  CHECK(rd(c.bin()) == before);
  CHECK(o.says("out of reach"));
  CHECK(o["disk_on"] == "1");
  CHECK(o["store_on"] == "1");
  CHECK(o["lock_free"] == "1");
}

TEST_CASE("recorded stores that are not whole: the file kept, nothing made over them") {
  SUBCASE("an empty folder (a mount point)") {
    Case c("empty-mount-point");
    c.store(c.def);
    const std::string before = cache_file(c.bin(), 0x11223344);
    const fs::path mp = c.home / "mnt" / "store";
    fs::create_directories(mp);
    c.write_record(0x11223344, mp.string());
    c.start();
    CHECK(rd(c.bin()) == before);
    CHECK(fs::is_empty(mp));
  }
  for (const char* how : {"no index", "empty index", "zero ids"}) {
    SUBCASE(how) {
      Case c(std::string("store-") + how);
      c.store(c.def);
      const uint32_t a = c.store(c.built);
      const std::string before = cache_file(c.bin(), a), pack = rd(c.built / "spirv.zpack");
      if (!strcmp(how, "no index")) fs::remove(c.built / "spirv.zidx");
      else if (!strcmp(how, "empty index")) write_file((c.built / "spirv.zidx").string(), "", 0);
      else
        for (const char* n : {"spirv.zpack", "spirv.zidx"}) {
          std::string d = rd(c.built / n);
          memset(&d[8], 0, 4);
          write_file((c.built / n).string(), d.data(), d.size());
        }
      c.write_record(a, c.built);
      c.start();
      CHECK(rd(c.bin()) == before);
      if (strcmp(how, "zero ids")) CHECK(rd(c.built / "spirv.zpack") == pack);
    }
  }
  SUBCASE("out of reach with no default folder (no HOME)") {
    Case c("no-home");
    c.env.erase("HOME");
    const std::string before = cache_file(c.bin(), 0x0BADF00D);
    c.write_record(0x0BADF00D, (c.home / "mnt" / "x" / "shader-store").string());
    c.start();
    CHECK(rd(c.bin()) == before);
  }
}

TEST_CASE("the recorded default store deleted (files, folder, spelled otherwise): as main, made again, the next start warm") {
  for (const char* how : {"files", "folder", "xdg dot", "record dot", "linked parent"}) {
    CAPTURE(how);
    Case c(std::string("default-deleted-") + how);
    fs::path dflt = c.def;
    const std::string h = how;
    if (h == "xdg dot") c.env["XDG_CACHE_HOME"] = (c.home / "xdg").string() + "/.", dflt = c.home / "xdg" / "longshot" / "shaders";
    if (h == "record dot") c.env["XDG_CACHE_HOME"] = (c.home / "xdg2").string(), dflt = c.home / "xdg2" / "longshot" / "shaders";
    if (h == "linked parent") {
      fs::create_directories(c.home / "real-cache");
      fs::create_directory_symlink(c.home / "real-cache", c.home / "xdg-link");
      c.env["XDG_CACHE_HOME"] = (c.home / "xdg-link").string(), dflt = c.home / "xdg-link" / "longshot" / "shaders";
    }
    const uint32_t b = c.store(dflt);
    cache_file(c.bin(), b);
    if (h == "files" || h == "folder") c.write_record(b, dflt.string());
    else if (h == "record dot") c.write_record(b, dflt.string() + "/.");
    else c.start();   // (the record the game writes, through that spelling)
    if (h == "files") fs::remove(dflt / "spirv.zpack"), fs::remove(dflt / "spirv.zidx");
    else fs::remove_all(dflt);
    const Out o = c.start();
    SHOW(o);
    CHECK(o["keys"] == "0");
    CHECK(o.fresh());
    CHECK(fs::is_regular_file(dflt / "spirv.zpack"));
    if (h != "files" && h != "folder") continue;
    const auto r = c.record();
    REQUIRE(r);
    CHECK(r->first != b);
    CHECK(o["store_id"] == hex(r->first));
    CHECK(same(r->second, dflt));
    append(c.bin(), 0x3000);
    const Out w = c.start();
    CHECK(w["keys"] == "2");
    CHECK_FALSE(w.says("another shader store"));
  }
}

TEST_CASE("records taken as none (the file starts over against the default): NUL, blank line, DEL, backslash, relative") {
  for (const char* how : {"nul", "blank line", "del", "backslash", "relative"}) {
    CAPTURE(how);
    const std::string h = how;
    Case c(std::string("record-") + how);
    c.store(c.def);
    if (h == "relative") {
      cache_file(c.bin(), 0x13572468);
      c.write_record(0x13572468, "shader-store");
      fs::create_directories(c.cache / "shader-store");   // (an empty folder of that name where the game runs)
      const fs::path was = fs::current_path();
      fs::current_path(c.cache);
      const Out o = c.start();
      fs::current_path(was);
      CHECK(o.fresh());
      continue;
    }
    const std::string folder = h == "backslash" ? (c.home / "foo").string() + "\\" : c.built.string();
    const uint32_t a = c.store(h == "backslash" ? fs::path(folder + "/") : c.built);
    cache_file(c.bin(), a);
    c.write_record(a, folder, h == "nul" ? std::string("\0\n", 2) : h == "blank line" ? "\n\n" : h == "del" ? "\x7f\n" : "\n");
    const Out o = c.start();
    SHOW(o);
    CHECK(o["keys"] == "0");
    CHECK(o.fresh());
    if (h == "backslash") CHECK_FALSE(fs::exists(folder + "spirv.zpack"));
  }
}

TEST_CASE("the default store does not open, no record: the file kept for the next, the lock held, as main") {
  Case c("unopened");
  const uint32_t a = c.store(c.built);
  const std::string before = cache_file(c.bin(), a);
  fs::create_directories(c.def.parent_path());
  write_file(c.def.string(), "not a folder", 12);
  const Out o = c.start();
  SHOW(o);
  CHECK(rd(c.bin()) == before);
  CHECK(o.says("did not open"));
  CHECK(o["disk_on"] == "0");
  CHECK(o["lock_free"] == "0");
}

TEST_CASE("LONGSHOT_SHADER_STORE names the build's store: its keys kept, the record written (absolute)") {
  Case c("named");
  c.store(c.def);
  const uint32_t a = c.store(c.built);
  cache_file(c.bin(), a);
  const Out o = c.start({{"LONGSHOT_SHADER_STORE", c.built.string()}});
  CHECK(o["keys"] == "3");
  CHECK(c.recorded(a, c.built));
  Case r("relative");
  const uint32_t b = r.store(r.cache / "rel-store");
  cache_file(r.bin(), b);
  const fs::path was = fs::current_path();
  fs::current_path(r.cache);
  r.start({{"LONGSHOT_SHADER_STORE", "rel-store"}});
  fs::current_path(was);
  CHECK(r.recorded(b, r.cache / "rel-store"));
}

TEST_CASE("a store folder the record's reader refuses (a tab, a DEL, a trailing backslash, such a link): opened, not recorded") {
  for (const char* how : {"tab", "del", "backslash slash", "backslash", "backslash link"}) {
    CAPTURE(how);
    const std::string h = how;
    Case c(std::string("named-") + (h == "tab" ? "tab" : h == "del" ? "del" : h == "backslash" ? "bs" : h == "backslash slash" ? "bss" : "bsl"));
    std::string folder = h == "tab" ? (c.home / "tab\tstore").string() : h == "del" ? (c.home / "del\x7fstore").string()
                                                                         : (c.home / "shaders").string() + "\\";
    if (h == "backslash slash") folder += "/";
    if (h == "backslash link") {
      fs::create_directories(c.home / "real-store");
      folder = (c.home / "store").string() + "\\";
      fs::create_directory_symlink(c.home / "real-store", folder);
    }
    const uint32_t a = c.store(folder);
    cache_file(c.bin(), a);
    const Out o = c.start({{"LONGSHOT_SHADER_STORE", folder}});
    SHOW(o);
    if (h != "backslash link") CHECK(o["keys"] == "3");
    CHECK_FALSE(c.record());
  }
}

TEST_CASE("the default store, the cache's own: kept, the record names it") {
  Case c("default");
  const uint32_t b = c.store(c.def);
  cache_file(c.bin(), b);
  const Out o = c.start();
  CHECK(o["keys"] == "3");
  CHECK(c.recorded(b, c.def));
}

TEST_CASE("a translator update: as main, begun from the default store's copy") {
  Case c("translator-update");
  const uint32_t b = c.store(c.def), a = c.store(c.built);
  cache_file(c.bin(), a, mkwvk::STAMP ^ 1);
  c.write_record(a, c.built);
  char copy[64];
  snprintf(copy, sizeof copy, "spirv.pack.programs-%016llx", (unsigned long long)mkwvk::STAMP);
  cache_file(c.def / copy, b);
  const Out o = c.start();
  SHOW(o);
  CHECK(o.says("begun from the shader store's copy"));
  CHECK(o["keys"] == "3");
  CHECK(o["store_id"] == hex(b));

  Case s("seeded");   // (a copy of a store made again since, a record of that store out of reach: begun, then over)
  const uint32_t d = s.store(s.def), old = other(d, 0x33333333);
  cache_file(s.def / copy, old);
  s.write_record(old, (s.home / "mnt" / "gone" / "shader-store").string());
  const Out q = s.start();
  CHECK(q.says("begun from the shader store's copy"));
  CHECK(q.fresh());
  CHECK(q["keys"] == "0");
}

TEST_CASE("record spellings: through a folder removed later (canonical), through a link and .., a pipe not read") {
  Case c("default-spelling");
  const uint32_t b = c.store(c.def);
  cache_file(c.bin(), b);
  const fs::path anchor = c.def.parent_path() / "anchor";
  fs::create_directories(anchor);
  c.start({{"LONGSHOT_SHADER_STORE", (anchor / ".." / c.def.filename()).string()}});
  fs::remove(anchor);
  Out o = c.start();
  CHECK(o["keys"] == "3");
  CHECK(o["store_id"] == hex(b));

  Case l("link-dotdot");
  l.store(l.def);
  fs::create_directories(l.home / "ssd" / "anchor");
  const fs::path real = l.home / "ssd" / l.def.filename();
  const uint32_t a = l.store(real);
  fs::create_directory_symlink(l.home / "ssd" / "anchor", l.def.parent_path() / "link");
  cache_file(l.bin(), a);
  l.write_record(a, (l.def.parent_path() / "link" / ".." / l.def.filename()).string());
  for (int i = 0; i < 2; i++) {   // (and again from the record the game wrote)
    o = l.start();
    CHECK(o["keys"] == "3");
    CHECK(o["store_id"] == hex(a));
  }
  CHECK(same(o["store_folder"], real));

  Case f("fifo");
  const uint32_t d = f.store(f.def);
  cache_file(f.bin(), d);
  mkfifo(f.ref().c_str(), 0644);
  CHECK(f.start()["keys"] == "3");
  fs::remove(f.ref());
}

TEST_CASE("as before: another store named, LONGSHOT_SHADER_STORE=0, another stamp") {
  Case c("named-other");
  cache_file(c.bin(), c.store(c.built));
  Out o = c.start({{"LONGSHOT_SHADER_STORE", (c.home / "elsewhere").string()}});
  CHECK(o["keys"] == "0");
  CHECK(o.fresh());
  Case z("zero");
  const uint32_t a = z.store(z.built);
  cache_file(z.bin(), a);
  z.write_record(a, z.built);
  o = z.start({{"LONGSHOT_SHADER_STORE", "0"}});
  CHECK(o["store_on"] == "0");
  CHECK(o.says("LONGSHOT_SHADER_STORE=0"));
  CHECK(o["keys"] == "0");
  CHECK(z.recorded(a, z.built));
  Case s("stamp");
  const uint32_t b = s.store(s.built);
  s.store(s.def);
  cache_file(s.bin(), b, mkwvk::STAMP ^ 1);
  o = s.start();
  CHECK(o["disk_on"] == "1");
  CHECK(o["keys"] == "0");
}
