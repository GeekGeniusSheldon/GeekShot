// The host's screenshot deadline (host/control.c shot_finished, shot_pair_done) and the renderer's ownership of the pair it
// wrote (vk_replay.cpp shot_ask_finish), cut: a pair finished after its deadline is removed, others' files never.
#include "check.h"
#include "std_all.h"
#include <filesystem>
#include <fstream>
#include <string_view>
#define CTL_PENDING 1
struct Conn {};
struct Buf { char *unused; };
struct Pending { int token, id; int64_t deadline; char path[1100]; };
static struct {
    std::mutex mu;
    Pending pending[CTL_PENDING];
    struct { int token, done, ok; int64_t present; char scene[1100]; } shots[CTL_PENDING];
} G;
static std::mutex shot_ask_mu;
static size_t shot_outstanding, shot_writers;
static std::string error;
static void ctl_lock(std::mutex *m) { m->lock(); }
static void ctl_unlock(std::mutex *m) { m->unlock(); }
static void reply_error(Conn*, int, const char* code, const char*, ...) { error = code; }
static void reply_start(Buf*, int, int) {}
static void reply_end(Conn*, Buf*) {}
static void buf_printf(Buf*, const char*, ...) {}
static void buf_str(Buf*, const char*) {}
static void buf_puts(Buf*, const char*) {}
[[maybe_unused]] static void logf(const char*, ...) {}
#include "cut/shot_types.inc"
#include "cut/shot_host_finished.inc"
#include "cut/shot_finish.inc"

TEST_CASE("an expired pair is removed, a reused token untouched, accepted and existing files kept") {
    namespace fs = std::filesystem;
    TempDir tmp;
    const auto folder = tmp.path / fs::path(u8"捕獲");
    fs::create_directory(folder);
    const auto marked = folder / "shot.png";
    const auto clean = folder / "ls-scene-shot.png";
    const auto neighbour = folder / "other.png";
    const auto marked_name = marked.u8string();
    const auto clean_name = clean.u8string();
    const std::string path(marked_name.begin(), marked_name.end());
    const std::string scene(clean_name.begin(), clean_name.end());
    auto& pending = G.pending[0];
    pending = {1, 7, 100, {}};
    std::snprintf(pending.path, sizeof pending.path, "%s", path.c_str());
    Conn conn;
    G.shots[0].token = pending.token;
    CHECK(!shot_finished(&pending, &conn, 99));
    CHECK((shot_finished(&pending, &conn, 100) && error == "timeout"));
    CHECK(G.shots[0].token == 0);
    // The writer finishes after the deadline, after the slot has been reused.
    G.shots[0].token = 2;
    const ShotAsk first{path, 0, nullptr, reinterpret_cast<void*>(intptr_t{1}), false, shot_pair_done};
    std::ofstream(marked).put('M');
    std::ofstream(clean).put('C');
    std::ofstream(neighbour).put('N');
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(first, 10, 1, scene.c_str(), true);
    CHECK_MESSAGE(!(fs::exists(marked) || fs::exists(clean)), "an expired capture left its files");
    CHECK(fs::exists(neighbour));
    CHECK((G.shots[0].token == 2 && !G.shots[0].done));
    CHECK((shot_outstanding == 0 && shot_writers == 0));
    // Accepted pairs are retained for the client.
    const ShotAsk second{path, 0, nullptr, reinterpret_cast<void*>(intptr_t{2}), false, shot_pair_done};
    std::ofstream(marked).put('M');
    std::ofstream(clean).put('C');
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(second, 11, 1, scene.c_str(), true);
    CHECK((G.shots[0].done && G.shots[0].ok == 1 && G.shots[0].present == 11));
    CHECK((scene == G.shots[0].scene && fs::exists(marked) && fs::exists(clean)));
    CHECK((shot_outstanding == 0 && shot_writers == 0));
    // An unsuccessful write never owns either path and must leave existing files alone.
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(first, 12, 0, nullptr, true);
    CHECK((fs::exists(marked) && fs::exists(clean) && fs::exists(neighbour)));
    CHECK((shot_outstanding == 0 && shot_writers == 0));
}
