// A kill while a setting is written never leaves a torn file (host/hos_atomic_file.h): the fixture is killed at each of its
// steps, and the file is the old one or the new one, whole; the next write and the start's clean-up leave no stand-in.
// The old ways (fopen "w", a copy at the final name) tear, so a tear can be seen.
#include "check.h"
#include <cstring>
#include <set>
#include <random>
#include <thread>
#ifndef _WIN32
#include <csignal>
#include <sys/stat.h>
#include <sys/wait.h>
#endif
namespace fs = std::filesystem;

struct Ran { bool killed; long steps; int status; };
static Ran run(const char* mode, long step, const fs::path& dir) {
    const std::string out = (dir.parent_path() / "out.txt").string();
    const int st = run_command("\"" + std::string(std::getenv("LS_ATOMIC_FIXTURE")) + "\" " + mode + " " + std::to_string(step) +
                               " \"" + dir.string() + "\" > \"" + out + "\"");
#ifdef _WIN32
    const bool killed = st == 137;
    const int code = st;
#else
    const bool killed = WIFSIGNALED(st) || (WIFEXITED(st) && WEXITSTATUS(st) == 128 + SIGKILL);
    const int code = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
    const std::string text = read_file(out);
    const size_t at = text.find("steps ");
    CHECK_MESSAGE((killed || code == 0 || code == 1), mode, " ", step, ": exit ", st);
    return {killed, at == std::string::npos ? -1 : std::atol(text.c_str() + at + 6), code};
}

// 1 or a later generation, whole; -1 source.ini's bytes (a copy); 0 torn; -2 absent
static int kind(const fs::path& p) {
    if (!fs::exists(p)) return -2;
    const std::string d = read_file(p.string());
    if (d.empty() || d.size() % 4) return 0;
    uint32_t gen;
    std::memcpy(&gen, d.data(), 4);
    for (size_t i = 0; i < d.size(); i += 4)
        if (std::memcmp(d.data() + i, &gen, 4)) return 0;
    if (gen == 1 && d.size() == 40000) return -1;
    return d.size() == (gen > 1 ? 8004u : 8000u) ? (int)gen : 0;
}
static int stand_ins(const fs::path& dir) {
    int n = 0;
    for (auto& e : fs::recursive_directory_iterator(dir)) n += e.path().string().ends_with(".hosnew");
    return n;
}
static fs::path fresh(TempDir& t) {
    static int n;
    return t.path / std::to_string(n++);
}

TEST_CASE("each kill leaves the old file or the new one, whole") {
    TempDir t;
    const struct { const char *mode, *start; int old, now; } sweeps[] = {
        {"write", "setup", 1, 2}, {"write", "setup_new", -2, 2}, {"copy", "setup", 1, -1}, {"copy", "setup_new", -2, -1}};
    for (const auto& s : sweeps) {
        CAPTURE(s.mode);
        CAPTURE(s.start);
        const fs::path probe = fresh(t);
        run(s.start, 0, probe);
        const long n = run(s.mode, 0, probe).steps;
        REQUIRE(n >= 3);
        std::set<int> seen;
        for (long k = 1; k <= n; k++) {
            CAPTURE(k);
            const fs::path d = fresh(t), d2 = fresh(t);
            run(s.start, 0, d);
            CHECK(run(s.mode, k, d).killed);
            const int what = kind(d / "settings.ini");
            CHECK((what == s.old || what == s.now));
            seen.insert(what);
            fs::copy(d, d2, fs::copy_options::recursive);   // (the next write goes over the stand-in the kill left)
            CHECK(run(s.mode, 0, d2).status == 0);
            CHECK(kind(d2 / "settings.ini") == s.now);
            CHECK(stand_ins(d2) == 0);
            run("remove_stale", 0, d);   // (the start's clean-up)
            CHECK(kind(d / "settings.ini") == what);
            CHECK(stand_ins(d) == 0);
        }
        CHECK(seen.size() == 2);
    }
}

TEST_CASE("a stand-in left from before is removed at the start, the setting kept") {
    TempDir t;
    const fs::path d = fresh(t);
    run("setup", 0, d);
    const std::string before = read_file((d / "settings.ini").string());
    CHECK(run("stale", 0, d).status == 0);
    CHECK(!fs::exists(d / "settings.ini.hosnew"));
    CHECK(read_file((d / "settings.ini").string()) == before);
}

TEST_CASE("the old ways tear: the checks can see a tear") {
    TempDir t;
    for (const char* mode : {"plain_write", "plain_copy"}) {
        CAPTURE(mode);
        const fs::path probe = fresh(t);
        run("setup", 0, probe);
        const long n = run(mode, 0, probe).steps;
        int torn = 0;
        for (long k = 1; k <= n; k++) {
            const fs::path d = fresh(t);
            run("setup", 0, d);
            CHECK(run(mode, k, d).killed);
            torn += kind(d / "settings.ini") == 0;
        }
        CHECK(torn > 0);
    }
}

#ifndef _WIN32
TEST_CASE("killed at random moments of writes without end: every file whole") {
    TempDir t;
    std::mt19937 rng(7);
    for (int i = 0; i < 15; i++) {
        CAPTURE(i);
        const fs::path d = fresh(t);
        run("setup", 0, d);
        const pid_t pid = fork();
        if (pid == 0) {
            freopen("/dev/null", "w", stdout);
            execl(std::getenv("LS_ATOMIC_FIXTURE"), "fixture", "loop", "0", d.c_str(), (char*)nullptr);
            _exit(127);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10 + rng() % 90));
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        const int what = kind(d / "settings.ini");
        CHECK(what >= 1);
        run("remove_stale", 0, d);
        CHECK(stand_ins(d) == 0);
    }
}

TEST_CASE("a settings file that is a link is written where it is; a folder that takes no new file keeps the old one") {
    TempDir t;
    const fs::path d = fresh(t), target = t.path / "elsewhere.ini";
    run("setup", 0, d);
    fs::copy_file(d / "settings.ini", target);
    fs::remove(d / "settings.ini");
    fs::create_symlink(target, d / "settings.ini");
    CHECK(run("write", 0, d).status == 0);
    CHECK(fs::is_symlink(d / "settings.ini"));
    CHECK(kind(target) == 2);
    CHECK(stand_ins(d) == 0);
    if (geteuid() != 0) {   // (root makes files in any folder)
        const fs::path r = fresh(t);
        run("setup", 0, r);
        chmod(r.c_str(), 0555);
        run("write", 0, r);
        CHECK(kind(r / "settings.ini") == 1);
        chmod(r.c_str(), 0755);
        CHECK(stand_ins(r) == 0);
    }
}
#endif
