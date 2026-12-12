// Staged save commits through the real nn::fs HLEs (host/nn_fs.c) over the Linux Win32 layer, no game: failed overwrites,
// publication, discarded work, crash recovery, hostile journals, delete/rename, staging failure and mount fallback, links,
// retries, type changes, shared mounts, open writers, two processes, the profile's saves folder and the close
// (hos_close_finish waits for a Commit in progress and lets none start after). Kills and other processes are forks.
#include "self_run.h"
#include "a64.h"
#include <csignal>
#include <fcntl.h>
#include <functional>
#include <map>
#include <regex>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace fs = std::filesystem;
extern "C" {
extern unsigned char test_guest[];
extern char test_logs[];
extern const char* hos_user_dir;
extern const char* hos_romfs_dir;
struct HosRomfsFile;
static bool fail_romfs;
static size_t marked;
void hos_mark_written(const void* p, size_t n) {
  if (p == test_guest + 8192) marked = n;
}
int64_t __real_hos_romfs_file_read(HosRomfsFile*, uint64_t, void*, uint64_t);
int64_t __wrap_hos_romfs_file_read(HosRomfsFile* f, uint64_t off, void* buf, uint64_t n) {
  const auto got = __real_hos_romfs_file_read(f, off, buf, n);
  return fail_romfs ? -1 : got;
}
extern int test_fail_renames, test_crash_apply, test_fail_journal_move, test_fail_journal_delete, test_committed_deletes,
    test_save_locks, test_save_lock_asked, test_save_lock_got;
int test_save_lock_event(void);
void test_hold_save_lock(void);
void test_release_save_lock(void);
int test_save_lock_free(void);
int hos_fs_save_progress(uint32_t* begun, uint32_t* done, int64_t* done_ns);
int hos_fs_save_root(char* out, size_t cap);
void hos_fs_save_end(void);
int hos_save_dir_choose(void);
const char* hos_save_dir_refused(void);
const char* hos_save_dir_source(void);
void hos_close_finish(void);
#define FS_HLES(X)                                                                                                     \
  X(rom, 8MountRomEPKc) X(counted, 8ReadFileEPmNS0_10FileHandleElPvm)                                                 \
  X(option, 8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE)                                                      \
  X(mount, 13MountSaveDataEPKcRKNS_7account3UidE) X(open, 8OpenFileEPNS0_10FileHandleEPKci)                            \
  X(write, 9WriteFileENS0_10FileHandleElPKvmRKNS0_11WriteOptionE) X(resize, 11SetFileSizeENS0_10FileHandleEl)          \
  X(close, 9CloseFileENS0_10FileHandleE) X(read, 8ReadFileENS0_10FileHandleElPvm) X(flush, 9FlushFileENS0_10FileHandleE) \
  X(create, 10CreateFileEPKcl) X(remove, 10DeleteFileEPKc) X(mkdir, 15CreateDirectoryEPKc)                            \
  X(rmtree, 26DeleteDirectoryRecursivelyEPKc) X(rename, 10RenameFileEPKcS2_) X(commit, 6CommitEPKc)                   \
  X(unmount, 7UnmountEPKc) X(readonly, 21MountSaveDataReadOnlyEPKcNS_13ApplicationIdERKNS_7account3UidE)             \
  X(cache, 17MountCacheStorageEPKci) X(temp, 21MountTemporaryStorageEPKc)
#define DECLARE(key, sym) void imp__ZN2nn2fs##sym(Ctx* c);
FS_HLES(DECLARE)
}
enum Hle {
#define KEY(key, sym) H_##key,
  FS_HLES(KEY)
};
static void (*const hles[])(Ctx*) = {
#define FN(key, sym) imp__ZN2nn2fs##sym,
    FS_HLES(FN)};
static const char* const UID = "00000000000000000000000000000001";
static const uint64_t ERROR = 0x2EE202, ALL = ~0ull;
static const int ignore_xfsz = (signal(SIGXFSZ, SIG_IGN), 0);   // (a write past the size limit fails, not kills)

static void wr(const fs::path& p, const std::string& s) { write_file(p.string(), s.data(), s.size()); }
static std::string rd(const fs::path& p) { return read_file(p.string()); }
static bool there(const fs::path& p) { return fs::exists(fs::symlink_status(p)); }
template <class F> static auto limited(rlim_t size, F fn) {   // (a file size limit: a write past it fails, as on a full disk)
  rlimit old;
  getrlimit(RLIMIT_FSIZE, &old);
  rlimit lim = {size, old.rlim_max};
  setrlimit(RLIMIT_FSIZE, &lim);
  auto r = fn();
  setrlimit(RLIMIT_FSIZE, &old);
  return r;
}

// (REQUIRE in a case; in a process of its own, outside any case, a failure ends it)
#define FS_REQUIRE(x)                                                                      \
  do {                                                                                     \
    if (doctest::is_running_in_test) REQUIRE(x);                                           \
    else if (!(x)) std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x), _exit(1);   \
  } while (0)
#define FS_CHECK(x)                                                                        \
  do {                                                                                     \
    if (doctest::is_running_in_test) CHECK(x);                                             \
    else if (!(x)) std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x), _exit(1);   \
  } while (0)
struct Fs {
  fs::path root, c, w, j;
  explicit Fs(const fs::path& r)
      : root(r), c(r / "save" / UID), w(r / "save-work" / UID), j(r / "save-work" / (std::string(UID) + ".journal")) {
    fs::create_directories(c);
    hos_user_dir = strdup(r.c_str());
    test_logs[0] = 0;
    put(64, "save", 5);
    test_guest[128] = 1;
  }
  uint64_t put(uint64_t at, const void* d, size_t n) { return memcpy(test_guest + at, d, n), at; }
  uint64_t path(const std::string& rel, uint64_t at = 256) {
    const std::string s = "save:/" + rel;
    return put(at, s.c_str(), s.size() + 1);
  }
  uint64_t call(Hle h, std::vector<uint64_t> args) {
    Ctx ctx = {};
    std::copy(args.begin(), args.end(), ctx.x);
    hles[h](&ctx);
    return ctx.x[0];
  }
  uint64_t mount() { const uint64_t r = call(H_mount, {64, 128}); FS_REQUIRE(r == 0); return r; }
  void unmount() { call(H_unmount, {64}); }
  uint64_t commit() { return call(H_commit, {64}); }
  void create(const std::string& rel, uint64_t size = 0) { FS_REQUIRE(call(H_create, {path(rel), size}) == 0); }
  uint64_t open(const std::string& rel, uint64_t mode = 3) {
    FS_REQUIRE(call(H_open, {1024, path(rel), mode}) == 0);
    uint64_t h;
    return memcpy(&h, test_guest + 1024, 8), h;
  }
  uint64_t write(uint64_t h, const std::string& d, uint64_t at = 0) {
    return call(H_write, {h, at, put(65536, d.data(), d.size()), d.size(), 0});
  }
  std::string read(uint64_t h, size_t n) {
    return call(H_read, {h, 0, 8192, n}) == 0 ? std::string((char*)test_guest + 8192, n) : "(failed)";
  }
  void close(uint64_t h) { call(H_close, {h}); }
  void replace(const std::string& rel, const std::string& d) {
    if (!there(w / rel)) create(rel);
    const uint64_t h = open(rel);
    FS_CHECK(call(H_resize, {h, d.size()}) == 0);
    FS_CHECK(write(h, d) == 0);
    close(h);
  }
  void clean() {
    CHECK_FALSE(there(j));
    for (auto& e : fs::recursive_directory_iterator(c)) FS_CHECK(e.path().extension() != ".longshot-new");
  }
  std::string text() const { return test_logs; }
  size_t said(const std::string& s) const {
    size_t n = 0;
    for (size_t at = text().find(s); at != std::string::npos; at = text().find(s, at + 1)) n++;
    return n;
  }
};
static std::pair<uint32_t, uint32_t> saves(bool writing = false) {
  uint32_t b, d;
  int64_t at;
  CHECK(hos_fs_save_progress(&b, &d, &at) == writing);
  return {b, d};
}
static fs::path base() {
  static TempDir t;
  return t.path;
}
static Fs fresh(const std::string& name) { return Fs(base() / name); }
static std::map<fs::path, int64_t> stamps(const fs::path& d, bool files_only = false) {
  std::map<fs::path, int64_t> m;
  for (auto& e : fs::recursive_directory_iterator(d)) {
    if (files_only && !e.is_regular_file()) continue;
    struct stat st;
    lstat(e.path().c_str(), &st);
    m[e.path()] = st.st_mtim.tv_sec * 1000000000ll + st.st_mtim.tv_nsec;
  }
  return m;
}
// (a forked process: its status; the body returns 0 when all is well)
static int forked(const std::function<int()>& body) {
  fflush(stdout);
  const pid_t pid = fork();
  if (pid == 0) _exit(body());
  int st = 0;
  waitpid(pid, &st, 0);
  return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
}
#define EXPECT(c) (void)((c) || (fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c), bad = 1))

TEST_CASE("every save call the change touches is declared HLE( at a line's start (the build hooks only those)") {
  const std::string src = read_repo_file("host/nn_fs.c");
#define HOOKED(key, sym) CHECK(src.find("\nHLE(_ZN2nn2fs" #sym ")") != std::string::npos);
  FS_HLES(HOOKED)
}

// (a process of its own that runs steps when asked: the answer of each)
struct Worker {
  pid_t pid = -1;
  int to[2], from[2];
  Worker(const fs::path& root, std::vector<std::function<long(Fs&)>> steps) {
    if (pipe(to) || pipe(from)) return;
    fflush(stdout);
    if ((pid = fork()) == 0) {
      for (int fd = 3; fd < 1024; fd++)   // (only its own ends: the parent's close ends it, and its exit is the parent's EOF)
        if (fd != to[0] && fd != from[1]) close(fd);
      Fs f(root);
      for (int op; read(to[0], &op, sizeof op) == sizeof op;) {
        const long r = steps[op](f);
        if (write(from[1], &r, sizeof r) != sizeof r) break;
      }
      _exit(0);
    }
    close(to[0]), close(from[1]);
  }
  long operator()(int op) {
    long r = -999;
    if (write(to[1], &op, sizeof op) != sizeof op || read(from[0], &r, sizeof r) != sizeof r) return -999;
    return r;
  }
  int end() {
    int st = 0;
    if (pid > 0) close(to[1]), close(from[0]), waitpid(pid, &st, 0), pid = -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
  }
  ~Worker() { end(); }
};

TEST_CASE("counted RomFS reads distinguish a failed block from end of file") {
  Fs f = fresh("romfs-error");
  f.mount();   // the lock tracking stub identifies save_lock on the first mount
  f.unmount();
  const std::string dir = f.root.string();
  hos_romfs_dir = dir.c_str();
  wr(f.root / "data.bin", "abc");
  REQUIRE(f.call(H_rom, {f.put(64, "rom", 4)}) == 0);
  REQUIRE(f.call(H_open, {1024, f.put(256, "rom:/data.bin", 14), 1}) == 0);
  uint64_t h, count;
  memcpy(&h, test_guest + 1024, 8);
  for (auto op : {H_counted, H_option}) {
    CHECK(f.call(op, {2048, h, 3, 8192, 2, 0}) == 0);
    memcpy(&count, test_guest + 2048, 8);
    CHECK(count == 0);
    CHECK(f.call(op, {2048, h, 1, 8192, 2, 0}) == 0);
    memcpy(&count, test_guest + 2048, 8);
    CHECK(count == 2);
    marked = 0;
    fail_romfs = true;   // the index reader returns -1 for a failed NX slice check
    CHECK(f.call(op, {2048, h, 1, 8192, 2, 0}) == ERROR);
    fail_romfs = false;
    CHECK(marked == 2);
    CHECK(f.said("RomFS read failed"));
    memcpy(&count, test_guest + 2048, 8);
    CHECK(count == 0);
  }
  f.close(h);
  f.unmount();
  hos_romfs_dir = nullptr;
}

// (the workers are forks of this process)
TEST_CASE("two processes: one owner of a save at a time, its pending recovery left alone, taken over at its exit") {
  const fs::path root = base() / "processes";
  const fs::path c = root / "save" / UID, w = root / "save-work" / UID;
  const fs::path j = root / "save-work" / (std::string(UID) + ".journal"), lock = root / "save-work" / (std::string(UID) + ".lock");
  const fs::path failed = j.string() + ".failed";
  fs::create_directories(c / "slot");
  wr(c / "slot/progress.sav", "old");
  const std::string busy = "fs: save: another running copy of the game has this save; refusing mount";
  auto recovery = [&] {
    std::map<fs::path, std::pair<std::string, int64_t>> m;
    for (auto& [p, t] : stamps(root / "save-work")) if (fs::is_regular_file(p)) m[p] = {rd(p), t};
    for (auto& [p, t] : stamps(c)) if (p.extension() == ".longshot-new") m[p] = {rd(p), t};
    return m;
  };
  enum { MOUNT, RMTREE, OWNER, ZERO, COMMIT, DELETES, RETRY, FAIL, UNFAIL, UNMOUNT, ALIAS, CRASH };
  Worker a(root, {[](Fs& f) { return (long)f.call(H_mount, {64, 128}); },
                  [](Fs& f) { return (long)f.call(H_rmtree, {f.path("slot")}); },
                  [](Fs& f) { return f.replace("slot/progress.sav", "owner"), 0l; },
                  [](Fs&) { return test_committed_deletes = 0, 0l; }, [](Fs& f) { return (long)f.commit(); },
                  [](Fs&) { return (long)test_committed_deletes; },
                  [](Fs& f) { return f.replace("slot/progress.sav", "retry"), 0l; },
                  [](Fs&) { return test_fail_renames = 1000, 0l; }, [](Fs&) { return test_fail_renames = 0, 0l; },
                  [](Fs& f) { return f.unmount(), 0l; },
                  [](Fs& f) { return f.put(4096, "alias", 6), (long)f.call(H_mount, {4096, 128}); },
                  [](Fs& f) {
                    f.replace("slot/progress.sav", "pending");
                    f.call(H_unmount, {4096});
                    test_crash_apply = 1;
                    return (long)f.commit();   // (exits 86 at its first rename, the journal flushed)
                  }});
  enum { TRY, BUSY, UNAVAILABLE };
  Worker b(root, {[](Fs& f) { return (long)f.call(H_mount, {64, 128}); },
                  [&](Fs& f) { return (long)f.said(busy); },
                  [](Fs& f) { return (long)f.said("work copy unavailable"); }});
  REQUIRE(a(MOUNT) == 0);
  struct stat st;
  lstat(lock.c_str(), &st);
  const ino_t inode = st.st_ino;
  CHECK(a(RMTREE) == 0);
  a(OWNER);
  auto before = recovery();
  CHECK(b(TRY) != 0);
  CHECK(b(BUSY) == 1);
  CHECK(b(UNAVAILABLE) == 0);
  CHECK(recovery() == before);   // (the second mount touched nothing of the owner's work)
  a(ZERO);
  CHECK(a(COMMIT) == 0);
  CHECK(rd(c / "slot/progress.sav") == "owner");
  CHECK(a(DELETES) == 0);   // (no committed file deleted before its replacement)

  a(RETRY), a(FAIL);
  CHECK(a(COMMIT) == (long)ERROR);
  CHECK(there(j));
  wr(failed, "retired marker");
  before = recovery();
  CHECK(b(TRY) != 0);
  CHECK(recovery() == before);   // (the non-owner neither replayed, retired nor cleaned it)
  CHECK(a(COMMIT) == (long)ERROR);
  CHECK(recovery() == before);
  CHECK(a(DELETES) == 0);
  a(UNFAIL);
  CHECK(a(COMMIT) == 0);
  CHECK_FALSE(there(j));
  CHECK(rd(c / "slot/progress.sav") == "retry");

  a(UNMOUNT);
  before = recovery();
  CHECK(b(TRY) != 0);
  CHECK(b(BUSY) == 3);   // (Unmount keeps ownership until the process ends)
  CHECK(recovery() == before);
  CHECK(a(MOUNT) == 0);
  CHECK(a(ALIAS) == 0);
  a(CRASH);
  CHECK(a.end() == 86);
  CHECK(there(j));
  CHECK(rd(c / "slot/progress.sav") == "retry");
  CHECK(b(MOUNT) == 0);   // (the owner gone: b owns, and replays J)
  CHECK(rd(c / "slot/progress.sav") == "pending");
  CHECK(rd(w / "slot/progress.sav") == "pending");
  CHECK_FALSE(there(j));
  CHECK(rd(failed) == "retired marker");
  lstat(lock.c_str(), &st);
  CHECK(st.st_ino == inode);

  const fs::path fb = base() / "fallback-owner";
  fs::create_directories(fb / "save" / UID);
  wr(fb / "save" / UID / "option.sav", std::string(96, 'o'));
  Worker owner(fb, {[](Fs& f) { return limited(8, [&] { return (long)f.call(H_mount, {64, 128}); }); },
                    [](Fs& f) { return (long)f.said("using the committed folder"); }, [](Fs& f) { return f.unmount(), 0l; }});
  Worker second(fb, {[](Fs& f) { return (long)f.call(H_mount, {64, 128}); }, [&](Fs& f) { return (long)f.said(busy); }});
  CHECK(owner(0) == 0);
  CHECK(owner(1) > 0);
  owner(2);
  CHECK(second(0) != 0);
  CHECK(second(1) > 0);   // (a failed staging setup kept ownership)
}

TEST_CASE("(a) a real partial overwrite fails; C stays old and CloseFile restores W") {
  Fs f = fresh("a");
  std::string old;
  for (int i = 0; i < 256; i++) old += "old saved bytes!";
  wr(f.c / "progress.sav", old);
  f.mount();
  const uint64_t h = f.open("progress.sav");
  CHECK(limited(8, [&] { return f.write(h, std::string(64, 'N')); }) == ERROR);
  f.close(h);
  CHECK(rd(f.c / "progress.sav") == old);
  CHECK(rd(f.w / "progress.sav") == old);
  f.unmount();
}

TEST_CASE("(b) three files committed together, nothing staged left, a no-op Commit") {
  Fs f = fresh("b");
  wr(f.c / "option.sav", "old");
  f.mount();
  for (const char* p : {"slot_00/progress.sav", "slot_00/caption.sav", "option.sav"}) f.replace(p, fs::path(p).stem().string());
  CHECK(rd(f.c / "option.sav") == "old");
  CHECK_FALSE(there(f.c / "slot_00"));
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "option.sav") == "option");
  CHECK(rd(f.c / "slot_00/progress.sav") == "progress");
  CHECK(rd(f.c / "slot_00/caption.sav") == "caption");
  f.clean();
  const auto before = stamps(f.c);
  CHECK(f.commit() == 0);
  CHECK(stamps(f.c) == before);
  for (const char* s : {"fs: save: published 3 files in ", "create file", "write save:", "resize save:", "close save:", "fs: Commit:"})
    CHECK_MESSAGE(f.said(s) > 0, s);
  f.unmount();
}

TEST_CASE("(confined) the user folder's parent refused, as the sandbox does: Commit still publishes") {
  if (geteuid() == 0) return;
  const fs::path up = base() / "confined";
  Fs f(up / "user");
  f.mount();
  chmod(up.c_str(), 0311);   // (passed through, not opened)
  f.replace("slot_00/progress.sav", "progress");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "slot_00/progress.sav") == "progress");
  f.clean();
  f.unmount();
  chmod(up.c_str(), 0700);
}

TEST_CASE("(save) a save counts once both its files are written and committed; not a failed write, nor another file's") {
  Fs f = fresh("which-save");
  f.mount();
  const uint32_t first = saves().first;
  f.replace("slot_00/progress.sav", "progress");
  CHECK(f.commit() == 0);
  CHECK(saves().first == first + 1);
  CHECK(saves().second <= first);   // (no caption)
  f.replace("slot_00/caption.sav", "caption");
  f.replace("slot_00/progress.sav", "progress");   // (the same bytes: still a save)
  CHECK(saves().second <= first);   // (not before its Commit)
  CHECK(f.commit() == 0);
  CHECK(saves() == std::make_pair(first + 2, first + 2));
  f.replace("option.sav", "options");
  CHECK(f.commit() == 0);
  CHECK(saves() == std::make_pair(first + 2, first + 2));
  f.replace("slot_01/caption.sav", "caption");
  f.replace("slot_01/progress.sav", "progress");
  test_fail_renames = 100;
  CHECK(f.commit() == ERROR);
  CHECK(saves().second == first + 2);
  test_fail_renames = 0;
  CHECK(f.commit() == 0);
  CHECK(saves().second == first + 3);   // (a Commit that replays the journal)
  for (const char* spoiled : {"progress.sav", "caption.sav"}) {
    CAPTURE(spoiled);
    const uint32_t before = saves().second;
    for (const char* name : {"progress.sav", "caption.sav"}) {
      const uint64_t h = f.open(std::string("slot_00/") + name);
      saves(!strcmp(name, "progress.sav"));
      if (!strcmp(name, spoiled)) CHECK(limited(2, [&] { return f.write(h, std::string(64, 'N')); }) == ERROR);
      else CHECK(f.write(h, "NEW") == 0);
      f.close(h);
      saves();
    }
    f.commit();
    CHECK(saves().second == before);   // (the old one restored)
    f.replace("slot_00/progress.sav", "progress");
    f.replace("slot_00/caption.sav", "caption");
    CHECK(f.commit() == 0);
    CHECK(saves().second > before);
  }
  f.unmount();
}

TEST_CASE("(c) a mount again discards work without a Commit") {
  Fs f = fresh("c");
  wr(f.c / "option.sav", "old");
  f.mount();
  f.replace("option.sav", "uncommitted");
  f.unmount();
  f.mount();
  CHECK(rd(f.w / "option.sav") == "old");
  f.unmount();
}

TEST_CASE("(d) a crash after the journal's publication, and one during its apply, replay at the next mount") {
  for (int crash : {1, 2}) {
    CAPTURE(crash);
    Fs f = fresh("d" + std::to_string(crash));
    wr(f.c / "option.sav", "old");
    CHECK(forked([&] {
            f.mount();
            f.replace("option.sav", "new");
            f.replace("account.sav", "account");
            test_crash_apply = crash;
            f.commit();
            return 87;
          }) == 86);
    const std::string jt = rd(f.j);
    CHECK(jt.size() >= 2);
    CHECK(jt.substr(jt.size() - 2) == "E\n");
    if (crash == 1) {
      CHECK(rd(f.c / "option.sav") == "old");
      CHECK_FALSE(there(f.c / "account.sav"));
    }
    f.mount();
    CHECK(rd(f.c / "option.sav") == "new");
    CHECK(rd(f.c / "account.sav") == "account");
    CHECK(rd(f.w / "account.sav") == "account");
    f.clean();
    f.unmount();
  }
}

TEST_CASE("(e) incomplete and hostile journals refused without deleting unrelated files") {
  const std::string journals[] = {"R option.sav\n", "R option.sav\nD ../outside\nE\n", "R option.sav\nD /outside\nE\n",
                                  std::string("R option.sav\0x\nE\n", 17), std::string("R option.sav\nE\0x\n", 17), ""};
  int i = 0;
  for (const std::string& journal : journals) {
    CAPTURE(i);
    Fs f = fresh("e" + std::to_string(i++));
    wr(f.c / "option.sav", "old");
    fs::create_directories(f.w.parent_path());
    wr(f.j, journal);
    wr(f.c / "0.longshot-new", "new");
    wr(f.c / "stray.longshot-new", "stray");
    f.mount();
    CHECK(rd(f.c / "option.sav") == "old");
    CHECK_FALSE(there(f.j));
    CHECK(rd(f.c / "0.longshot-new") == "new");
    CHECK(rd(f.c / "stray.longshot-new") == "stray");
    f.unmount();
  }
}

TEST_CASE("(f) delete tree, rename, folder made, file deleted; the player's own files kept") {
  Fs f = fresh("f");
  fs::create_directories(f.c / "slot_00");
  fs::create_directories(f.c / "old-slot/inner");
  fs::create_directories(f.c / "kept");
  wr(f.c / "slot_00/progress.sav", "old");
  wr(f.c / "old.sav", "rename me");
  wr(f.c / "old-slot/inner/progress.sav", "folder rename");
  wr(f.c / "kept/option.sav", "old");
  f.mount();
  wr(f.c / "player.txt", "keep");
  wr(f.c / "kept/player.txt", "keep nested");
  f.replace("kept/option.sav", "new");
  CHECK(f.call(H_rmtree, {f.path("slot_00")}) == 0);
  const uint64_t h = f.open("old.sav");
  CHECK(f.call(H_rename, {f.path("old.sav"), f.path("new.sav", 2048)}) != 0);   // (open: refused)
  CHECK(f.call(H_remove, {f.path("old.sav")}) != 0);
  f.close(h);
  CHECK(f.call(H_rename, {f.path("old.sav"), f.path("new.sav", 2048)}) == 0);
  CHECK(f.call(H_rename, {f.path("old-slot"), f.path("new-slot", 2048)}) == 0);
  f.create("delete.sav");
  CHECK(f.call(H_remove, {f.path("delete.sav")}) == 0);
  CHECK(f.call(H_mkdir, {f.path("empty")}) == 0);
  CHECK(there(f.c / "slot_00/progress.sav"));
  CHECK(f.commit() == 0);
  for (const char* gone : {"slot_00", "old.sav", "delete.sav", "old-slot"}) CHECK_MESSAGE(!there(f.c / gone), gone);
  CHECK(rd(f.c / "new.sav") == "rename me");
  CHECK(fs::is_directory(f.c / "empty"));
  CHECK(rd(f.c / "player.txt") == "keep");
  CHECK(rd(f.c / "kept/player.txt") == "keep nested");
  CHECK(rd(f.c / "kept/option.sav") == "new");
  CHECK(rd(f.c / "new-slot/inner/progress.sav") == "folder rename");
  f.clean();
  f.unmount();
}

TEST_CASE("(g) a failure in staging keeps C; a later Commit publishes") {
  Fs f = fresh("g");
  wr(f.c / "option.sav", "old");
  f.mount();
  f.replace("option.sav", std::string(4096, 'N'));
  f.replace("account.sav", std::string(4096, 'A'));
  CHECK(limited(16, [&] { return f.commit(); }) == ERROR);
  CHECK(rd(f.c / "option.sav") == "old");
  CHECK_FALSE(there(f.c / "account.sav"));
  f.clean();
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "option.sav") == std::string(4096, 'N'));
  CHECK(rd(f.c / "account.sav") == std::string(4096, 'A'));
  f.clean();
  f.unmount();
}

TEST_CASE("(h) the work copy failing at mount falls back to writes in place") {
  Fs f = fresh("h");
  std::string old(4096, 'o');
  wr(f.c / "option.sav", old);
  const fs::path outside = f.root / "outside";
  fs::create_directories(outside);
  wr(outside / "kept", "outside");
  fs::create_directory_symlink(outside, f.c / "linked");
  fs::create_symlink(outside / "kept", f.c / "file-link");
  limited(8, [&] { return f.mount(), 0; });
  f.create("linked/through");
  CHECK(there(outside / "through"));   // (in place: its old link behaviour)
  uint64_t h = f.open("file-link", 1);
  CHECK(f.read(h, 7) == "outside");
  f.close(h);
  h = f.open("option.sav");
  CHECK(f.write(h, "direct") == 0);
  f.close(h);
  CHECK(rd(f.c / "option.sav").rfind("direct", 0) == 0);
  CHECK(f.said("using the committed folder") > 0);
  const uint32_t before = saves().first;
  f.create("progress.sav");
  f.create("caption.sav");
  for (const char* n : {"progress.sav", "caption.sav"}) {
    h = f.open(n);
    CHECK(f.call(H_resize, {h, 8}) == 0);
    CHECK(f.write(h, "in place") == 0);
    f.close(h);
  }
  CHECK(f.commit() == 0);
  CHECK(saves() == std::make_pair(before + 1, before + 1));
  h = f.open("progress.sav");
  CHECK(f.call(H_resize, {h, ALL}) == ERROR);
  f.close(h);
  h = f.open("caption.sav");
  CHECK(f.write(h, "in place") == 0);
  f.close(h);
  CHECK(f.commit() == 0);
  CHECK(saves().second == before + 1);   // (not counted with a failed write in place)
  f.unmount();
}

TEST_CASE("ownership unavailable: the mount refused, recovery files untouched") {
  Fs f = fresh("ownership-unavailable");
  wr(f.c / "option.sav", "committed");
  fs::create_directories(f.w);
  wr(f.w / "option.sav", "work");
  fs::create_directory(f.root / "save-work" / (std::string(UID) + ".lock"));
  wr(f.j, "R option.sav\nE\n");
  wr(f.c / "0.longshot-new", "pending");
  const auto before = stamps(f.root, true);
  CHECK(f.call(H_mount, {64, 128}) != 0);
  CHECK(f.said("journal recovery must finish before mounting") > 0);
  CHECK(f.said("another running copy") == 0);
  CHECK(stamps(f.root, true) == before);
  CHECK(rd(f.c / "0.longshot-new") == "pending");
}

TEST_CASE("type changes, an open writer refusing Commit, and a replay after a refused rename") {
  Fs f = fresh("extra");
  fs::create_directories(f.c / "folder");
  wr(f.c / "folder/old", "old");
  wr(f.c / "file", "file");
  f.mount();
  CHECK(f.call(H_rmtree, {f.path("folder")}) == 0);
  f.replace("folder", "now a file");
  CHECK(f.call(H_remove, {f.path("file")}) == 0);
  CHECK(f.call(H_mkdir, {f.path("file")}) == 0);
  f.replace("file/child", "now a folder");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "folder") == "now a file");
  CHECK(rd(f.c / "file/child") == "now a folder");
  const uint64_t h = f.open("folder");
  CHECK(f.commit() == ERROR);
  f.close(h);
  f.replace("folder", "retry");
  test_fail_renames = 100;
  CHECK(f.commit() == ERROR);
  CHECK(there(f.j));
  test_fail_renames = 0;
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "folder") == "retry");
  f.clean();
  f.unmount();
}

TEST_CASE("only the game's deletions removed: children from outside survive, or block a type change") {
  Fs f = fresh("outside-children");
  fs::create_directories(f.c / "removed/inner");
  fs::create_directories(f.c / "replaced");
  wr(f.c / "removed/inner/old", "old");
  wr(f.c / "replaced/old", "old");
  f.mount();
  CHECK(f.call(H_rmtree, {f.path("removed")}) == 0);
  CHECK(f.call(H_rmtree, {f.path("replaced")}) == 0);
  f.replace("replaced", "file");
  wr(f.c / "removed/inner/outside", "keep nested");
  wr(f.c / "replaced/outside", "keep");
  CHECK(f.commit() == ERROR);
  CHECK(there(f.j));
  CHECK_FALSE(there(f.c / "removed/inner/old"));
  CHECK(rd(f.c / "removed/inner/outside") == "keep nested");
  CHECK(rd(f.c / "replaced/outside") == "keep");
  wr(f.c / "removed/late", "keep late");   // (a child after the journal's promise survives its replay too)
  fs::remove(f.c / "replaced/outside");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "replaced") == "file");
  CHECK(rd(f.c / "removed/late") == "keep late");
  CHECK(rd(f.c / "removed/inner/outside") == "keep nested");
  f.clean();
  f.unmount();
}

TEST_CASE("a shared mount, and a failed write's restoration retried") {
  Fs f = fresh("retry-and-shared");
  wr(f.c / "option.sav", "old");
  f.mount();
  f.replace("option.sav", "work");
  f.put(4096, "alias", 6);
  CHECK(f.call(H_mount, {4096, 128}) == 0);
  CHECK(rd(f.w / "option.sav") == "work");
  CHECK(f.call(H_commit, {4096}) == 0);
  CHECK(rd(f.c / "option.sav") == "work");
  f.call(H_unmount, {4096});
  const uint64_t h = f.open("option.sav");
  CHECK(limited(2, [&] { return f.write(h, "bad bytes"); }) == ERROR);
  limited(2, [&] { return f.close(h), 0; });   // (the restoration fails too: no room)
  CHECK(rd(f.c / "option.sav") == "work");
  CHECK(limited(2, [&] { return f.commit(); }) == ERROR);
  CHECK(rd(f.c / "option.sav") == "work");
  CHECK(f.commit() == 0);
  CHECK(rd(f.w / "option.sav") == "work");
  f.unmount();
}

TEST_CASE("a refused resize, and names the game cannot address, are kept out of the commit") {
  Fs f = fresh("bad-resize");
  wr(f.c / "option.sav", "old tail");
  f.mount();
  const uint64_t h = f.open("option.sav");
  CHECK(f.call(H_resize, {h, ALL}) == ERROR);
  CHECK(f.write(h, "new") == 0);
  f.close(h);
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "option.sav") == "old tail");
  f.unmount();
  Fs u = fresh("unaddressable");
  wr(u.c / "what?", "keep");
  wr(u.c / "a:b", "keep too");
  wr(u.c / "backup.longshot-new", "backup");
  u.mount();
  u.replace("option.sav", "new");
  CHECK(u.commit() == 0);
  CHECK(rd(u.c / "what?") == "keep");
  CHECK(rd(u.c / "a:b") == "keep too");
  CHECK(rd(u.c / "backup.longshot-new") == "backup");
  u.unmount();
}

TEST_CASE("a staging file left behind by an earlier run does not fail the Commit") {
  Fs f = fresh("stale-stage");
  wr(f.c / "option.sav", "old");
  wr(f.c / "0.longshot-new", "left behind");   // (no journal: an earlier run died or was cut after staging)
  f.mount();
  f.replace("option.sav", "new");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "option.sav") == "new");
  CHECK_FALSE(there(f.j));
  f.unmount();
}

TEST_CASE("a staging name that is a hard link to another save file leaves that file intact") {
  Fs f = fresh("stale-stage-link");
  wr(f.c / "option.sav", "old");
  wr(f.c / "other.sav", "other save, kept whole");
  std::error_code ec;
  fs::create_hard_link(f.c / "other.sav", f.c / "0.longshot-new", ec);
  if (ec) return;   // (no hard links on this file system)
  f.mount();
  f.replace("option.sav", "new");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "option.sav") == "new");
  CHECK(rd(f.c / "other.sav") == "other save, kept whole");
  f.unmount();
}

TEST_CASE("a folder with contents at a staging name is never deleted") {
  Fs f = fresh("stale-stage-dir");
  wr(f.c / "option.sav", "old");
  fs::create_directories(f.c / "0.longshot-new");
  wr(f.c / "0.longshot-new/keep", "inside the folder");
  f.mount();
  f.replace("option.sav", "new");
  (void)f.commit();   // (may fail; what matters is that nothing inside the folder is lost)
  CHECK(rd(f.c / "0.longshot-new/keep") == "inside the folder");
  CHECK(rd(f.c / "option.sav") == "old");
  f.unmount();
}

TEST_CASE("a replay that fails refuses the mount and keeps the journal until recovery") {
  for (const std::string retire : {"move", "delete", "refuse"}) {
    CAPTURE(retire);
    Fs f = fresh("failed-replay-" + retire);
    wr(f.c / "option.sav", "old");
    f.mount();
    f.replace("option.sav", "unfinished");
    test_fail_renames = 1000;
    CHECK(f.commit() == ERROR);
    CHECK(f.commit() == ERROR);   // (Commit keeps a journal it cannot replay)
    CHECK(there(f.j));
    f.unmount();
    if (retire == "move") wr(fs::path(f.j.string() + ".failed"), "older failure");
    test_fail_journal_move = retire != "move";
    test_fail_journal_delete = retire == "refuse";
    CHECK(f.call(H_mount, {64, 128}) != 0);
    CHECK(there(f.j));
    bool staged = false;
    for (auto& e : fs::directory_iterator(f.c)) staged |= e.path().extension() == ".longshot-new";
    CHECK(staged);   // (the journal's staged files kept)
    test_fail_journal_move = test_fail_journal_delete = test_fail_renames = 0;
    f.mount();
    CHECK(rd(f.c / "option.sav") == "unfinished");
    f.clean();
    f.unmount();
  }
}

TEST_CASE("a file or folder gone from the work copy: C kept, said once, dropped; other files published") {
  Fs f = fresh("missing-notes");
  fs::create_directories(f.c / "directory");
  wr(f.c / "file", "committed file");
  wr(f.c / "directory/kept", "committed child");
  f.mount();
  f.replace("healthy", std::string(4096, 'N'));
  f.close(f.open("file"));
  fs::remove(f.w / "file");
  fs::remove_all(f.w / "directory");
  CHECK(f.call(H_mkdir, {f.path("directory")}) == 0);
  fs::remove(f.w / "directory");
  CHECK(limited(16, [&] { return f.commit(); }) == ERROR);
  for (const char* rel : {"file", "directory"})
    CHECK(f.said(std::string("fs: save: ") + rel + " is gone from the work folder; the committed file is kept") == 1);
  wr(f.w / "file", "outside file");   // (dropped notes stay dropped, whatever an outside writer brings back)
  wr(f.w / "directory", "outside replacement");
  CHECK(f.commit() == 0);
  CHECK(rd(f.c / "file") == "committed file");
  CHECK(rd(f.c / "directory/kept") == "committed child");
  CHECK(rd(f.c / "healthy") == std::string(4096, 'N'));
  CHECK(f.said("is gone from the work folder;") == 2);
  f.clean();
  f.unmount();
}

TEST_CASE("a CreateFile whose room fails is refused and gone from W; a short journal write leaves C, retried") {
  Fs f = fresh("create-full");
  f.mount();
  CHECK(limited(8, [&] { return f.call(H_create, {f.path("too-big"), 4096}); }) == ERROR);
  CHECK_FALSE(there(f.w / "too-big"));
  CHECK_FALSE(there(f.c / "too-big"));
  CHECK(f.commit() == 0);
  f.clean();
  f.unmount();
  Fs g = fresh("journal-full");
  const std::string name(80, 'a');
  wr(g.c / "option.sav", "old");
  g.mount();
  g.replace(name, "x");
  CHECK(limited(16, [&] { return g.commit(); }) == ERROR);
  CHECK(rd(g.c / "option.sav") == "old");
  CHECK_FALSE(there(g.c / name));
  g.clean();
  CHECK(g.commit() == 0);
  CHECK(rd(g.c / name) == "x");
  g.clean();
  g.unmount();
}

TEST_CASE("links: C itself may be a link; links in C or W never let a write escape") {
  Fs f = fresh("linked-root");
  fs::remove(f.c);
  const fs::path target = f.root / "kept-save";
  fs::create_directories(target);
  fs::create_directory_symlink(target, f.c);
  wr(target / "option.sav", "old");
  f.mount();
  f.replace("option.sav", "new");
  CHECK(f.commit() == 0);
  CHECK(fs::is_symlink(f.c));
  CHECK(rd(target / "option.sav") == "new");
  f.unmount();

  Fs l = fresh("links");
  const fs::path outside = l.root / "outside";
  fs::create_directories(outside);
  wr(outside / "keep", "outside");
  fs::create_directory_symlink(outside, l.c / "link");
  fs::create_symlink(outside / "keep", l.c / "file-link");
  l.mount();
  CHECK_FALSE(there(l.w));
  CHECK(l.said("using the committed folder") > 0);
  const uint64_t h = l.open("file-link", 1);
  CHECK(l.read(h, 7) == "outside");
  l.close(h);
  l.unmount();

  Fs w = fresh("work-links");
  w.mount();
  fs::create_directory_symlink(outside, w.w / "bad");
  CHECK(w.call(H_create, {w.path("bad/escaped"), 1}) != 0);
  fs::create_symlink(outside / "missing", w.w / "dangling");
  CHECK(w.call(H_create, {w.path("dangling"), 1}) != 0);
  CHECK_FALSE(there(outside / "missing"));
  w.create("safe");
  CHECK(w.commit() == 0);
  CHECK(rd(outside / "keep") == "outside");
  w.unmount();

  Fs r = fresh("replaced-work-root");
  wr(r.c / "option.sav", "old");
  const fs::path out2 = r.root / "outside";
  fs::create_directories(out2);
  r.mount();
  const fs::path kept = r.w.parent_path() / "kept-work";
  fs::rename(r.w, kept);
  CHECK(r.call(H_create, {r.path("escaped"), 1}) != 0);
  CHECK(r.commit() == ERROR);   // (a missing W root is no list of deletions)
  fs::create_directory_symlink(out2, r.w);
  CHECK(r.call(H_create, {r.path("escaped"), 1}) != 0);
  CHECK(r.commit() == ERROR);
  CHECK_FALSE(there(out2 / "escaped"));
  CHECK(rd(r.c / "option.sav") == "old");
  fs::remove(r.w);
  fs::rename(kept, r.w);
  r.unmount();
}

// (by the order of events, no wall time: the work, run while save_lock is held, asks for it, then release() lets it go
// and only after that does the work get it. The wait for the ask is bounded only for a broken build, which never asks)
template <class F, class R> static bool waits_for_save_lock(F work, R release) {
  __atomic_store_n(&test_save_lock_asked, 0, __ATOMIC_SEQ_CST);
  __atomic_store_n(&test_save_lock_got, 0, __ATOMIC_SEQ_CST);
  std::thread t(work);
  for (int i = 0; i < 20000 && !__atomic_load_n(&test_save_lock_asked, __ATOMIC_SEQ_CST); i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const int released = test_save_lock_event();
  release();
  t.join();
  const int asked = __atomic_load_n(&test_save_lock_asked, __ATOMIC_SEQ_CST), got = __atomic_load_n(&test_save_lock_got, __ATOMIC_SEQ_CST);
  CAPTURE(asked);
  CAPTURE(released);
  CAPTURE(got);
  return asked && asked < released && released < got;
}

TEST_CASE("a staged read, and a Commit, wait while save_lock is held; the bridge's listing refuses a pending journal") {
  Fs f = fresh("read-lock");
  wr(f.c / "option.sav", "old");
  f.mount();
  const uint64_t h = f.open("option.sav", 1);
  std::atomic<bool> done{false};
  uint64_t result = 1;
  test_hold_save_lock();
  CHECK(waits_for_save_lock([&] { result = f.call(H_read, {h, 0, 8192, 3}), done = true; }, [] { test_release_save_lock(); }));
  CHECK((done && result == 0));
  CHECK(std::string((char*)test_guest + 8192, 3) == "old");
  f.close(h);
  f.unmount();

  Fs b = fresh("bridge-lock");
  wr(b.c / "option.sav", "old");
  b.mount();
  b.replace("option.sav", "new");
  char root[2048];
  REQUIRE(hos_fs_save_root(root, sizeof root) == 1);
  done = false;
  bool old_while_held = false;
  CHECK(waits_for_save_lock([&] { result = b.commit(), done = true; },
                            [&] { old_while_held = rd(b.c / "option.sav") == "old", hos_fs_save_end(); }));
  CHECK(old_while_held);
  CHECK((done && result == 0));
  CHECK(rd(b.c / "option.sav") == "new");
  wr(b.j, "pending");
  CHECK(test_save_lock_free());   // (the bridge's own hold ended with hos_fs_save_end)
  CHECK(hos_fs_save_root(root, sizeof root) == 0);
  CHECK(test_save_lock_free());   // (a refusal holds nothing: cmd_saves calls no hos_fs_save_end after it)
  fs::remove(b.j);
  b.unmount();
}

TEST_CASE("read-only save, cache and temp mounts stay in place, without save_lock") {
  for (const std::string kind : {"readonly", "cache", "temp"}) {
    CAPTURE(kind);
    Fs f = fresh("in-place-" + kind);
    fs::path target = f.c;
    const uint64_t mounted = kind == "readonly" ? f.call(H_readonly, {64, 0, 128}) : kind == "cache" ? f.call(H_cache, {64, 0})
                                                                                                      : f.call(H_temp, {64});
    CHECK(mounted == 0);
    if (kind != "readonly") target = kind == "cache" ? f.root / "cache" / "0" : f.root / "temp";
    __atomic_store_n(&test_save_locks, 0, __ATOMIC_SEQ_CST);
    f.create("plain");
    const uint64_t h = f.open("plain");
    CHECK(f.write(h, "direct") == 0);
    CHECK(f.call(H_resize, {h, 6}) == 0);
    CHECK(f.call(H_flush, {h}) == 0);
    CHECK(f.read(h, 6) == "direct");
    f.close(h);
    CHECK(__atomic_load_n(&test_save_locks, __ATOMIC_SEQ_CST) == 0);
    CHECK(rd(target / "plain") == "direct");
    CHECK(f.commit() == 0);
    CHECK_FALSE(there(f.w));
    f.unmount();
  }
}

// ---- cases that need a process of their own from its start (the save folder is chosen once a run) ----
static int run_case(const char* name) {
  dup2(1, 2);   // (its failures in the output the case reads)
  signal(SIGXFSZ, SIG_IGN);
  int bad = 0;
  const std::string n = name, user = getenv("TEST_USER") ? getenv("TEST_USER") : "", dir = getenv("TEST_DIR") ? getenv("TEST_DIR") : "";
  if (n == "close") {   // (a Commit holds save_lock from its start to its end: the close waits for it; none starts after)
    Fs f{fs::path(user)};
    wr(f.c / "option.sav", "old");
    EXPECT(f.mount() == 0);
    f.replace("option.sav", "late");
    std::atomic<bool> held{false}, ended{false};
    std::thread([&] {
      test_hold_save_lock();
      held = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      ended = true;
      test_release_save_lock();
    }).detach();
    while (!held) std::this_thread::yield();
    hos_close_finish();
    EXPECT(ended);
    std::atomic<bool> late_done{false};
    std::thread([&] { f.commit(), late_done = true; }).detach();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    EXPECT(!late_done && rd(f.c / "option.sav") == "old");
    fflush(stderr);
    _exit(bad);   // (the late Commit waits until the process ends, as in the game)
  }
  Fs f{fs::path(user)};
  if (n == "none") {
    EXPECT(hos_save_dir_choose() == 1 && hos_save_dir_source() == nullptr);
    EXPECT(!there(dir));   // (HOS_SAVE_DIR's folder not made)
  } else if (n == "refused") {
    EXPECT(hos_save_dir_choose() == 0);
    const std::string why = hos_save_dir_refused() ? hos_save_dir_refused() : "";
    EXPECT(why.find("the profile's saves folder ") != std::string::npos && why.find("not a whole path") != std::string::npos);
  } else {   // (ok: the saves and their work copies in the profile's saves/, none in the user folder)
    EXPECT(hos_save_dir_choose() == 1);
    EXPECT(hos_save_dir_source() && std::string(hos_save_dir_source()) == "the builder");
    EXPECT(f.mount() == 0);
    f.replace("slot_00/progress.sav", "profile two");
    EXPECT(f.commit() == 0);
    EXPECT(rd(fs::path(dir) / "save" / UID / "slot_00/progress.sav") == "profile two");
    EXPECT(fs::is_directory(fs::path(dir) / "save-work" / UID));
    EXPECT(!there(fs::path(user) / "save" / UID / "slot_00"));
    EXPECT(!there(fs::path(user) / "save-work" / UID));
    const char* other = getenv("HOS_SAVE_DIR");
    EXPECT(!other || !there(other));
    char root[2048];
    EXPECT(hos_fs_save_root(root, sizeof root) == 1);   // (the control bridge's save folder follows)
    hos_fs_save_end();
    std::string got = root;   // (the Win32 layer's separator: the bridge opens it through the same layer)
    for (char& ch : got) ch = ch == '\\' ? '/' : ch;
    if (got != dir + "/save/" + UID) std::fprintf(stderr, "save root %s\n", root);
    EXPECT(got == dir + "/save/" + UID);
    f.unmount();
  }
  return bad;
}
LS_SELF_MAIN(run_case)

TEST_CASE("the profile's saves folder the builder names, or its refusal; HOS_SAVE_DIR (gone) changes nothing") {
  const fs::path p = base() / "profiles";
  const std::string refused = "the profile's saves folder profile/saves is not a whole path (a folder from the root, as a launcher gives it)";
  struct { const char *want, *saves, *why, *other; } cases[] = {
      {"ok", "two/saves", nullptr, nullptr}, {"ok", "three/saves", nullptr, "elsewhere"},
      {"ok", "four/modpacks/local.test/saves", nullptr, "four/saves"},
      {"none", nullptr, nullptr, "gone"}, {"refused", nullptr, refused.c_str(), nullptr}};
  int i = 0;
  for (auto& k : cases) {
    CAPTURE(i);
    const std::string saves = k.saves ? (p / k.saves).string() : "";
    if (k.saves)
      for (const char* sub : {"save", "save-work", "modstore"}) fs::create_directories(fs::path(saves) / sub);
    const std::string dir = k.saves ? saves : (p / (k.other ? k.other : "profile/saves")).string();
    const std::string user = (base() / ("user-" + std::to_string(i++))).string();
    const std::string other = k.other ? (p / k.other).string() : "";
    ScopedEnv e1("TEST_SAID_saves", k.saves ? saves.c_str() : nullptr), e2("TEST_SAID_saves_refused", k.why),
        e3("HOS_SAVE_DIR", k.other ? other.c_str() : nullptr), e4("LONGSHOT_PROFILE", nullptr),
        e5("TEST_USER", user.c_str()), e6("TEST_DIR", dir.c_str());
    const SelfRun r = run_self(k.want);
    CHECK_MESSAGE(r.status == 0, r.out);
  }
}

TEST_CASE("the close waits for a Commit in progress and lets none start after it") {
  const std::string user = (base() / "close").string();
  ScopedEnv e1("TEST_USER", user.c_str()), e2("HOS_SAVE_DIR", nullptr), e3("LONGSHOT_PROFILE", nullptr);
  const SelfRun r = run_self("close");
  CHECK_MESSAGE(r.status == 0, r.out);
}
