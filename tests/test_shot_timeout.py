"""Exercise the host's shot deadline and the renderer's ownership of the finished pair."""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import compiler_command, parse_compiler
from srccut import block, between

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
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

@PRODUCTION@

int main() {
    namespace fs = std::filesystem;
    const auto folder = fs::path(u8"捕獲");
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
    assert(!shot_finished(&pending, &conn, 99));
    assert(shot_finished(&pending, &conn, 100) && error == "timeout");
    assert(G.shots[0].token == 0);

    // The writer finishes after the deadline, after the slot has been reused.
    G.shots[0].token = 2;
    const ShotAsk first{path, 0, nullptr, reinterpret_cast<void*>(intptr_t{1}), false, shot_pair_done};
    std::ofstream(marked).put('M');
    std::ofstream(clean).put('C');
    std::ofstream(neighbour).put('N');
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(first, 10, 1, scene.c_str(), true);
    if (fs::exists(marked) || fs::exists(clean)) {
        std::fputs("expired capture left its files in staging\n", stderr);
        return 1;
    }
    assert(fs::exists(neighbour));
    assert(G.shots[0].token == 2 && !G.shots[0].done);
    assert(shot_outstanding == 0 && shot_writers == 0);

    // Accepted pairs are retained for the client.
    const ShotAsk second{path, 0, nullptr, reinterpret_cast<void*>(intptr_t{2}), false, shot_pair_done};
    std::ofstream(marked).put('M');
    std::ofstream(clean).put('C');
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(second, 11, 1, scene.c_str(), true);
    assert(G.shots[0].done && G.shots[0].ok == 1 && G.shots[0].present == 11);
    assert(scene == G.shots[0].scene && fs::exists(marked) && fs::exists(clean));
    assert(shot_outstanding == 0 && shot_writers == 0);

    // An unsuccessful write never owns either path and must leave existing files alone.
    shot_outstanding = shot_writers = 1;
    shot_ask_finish(first, 12, 0, nullptr, true);
    assert(fs::exists(marked) && fs::exists(clean) && fs::exists(neighbour));
    assert(shot_outstanding == 0 && shot_writers == 0);
    std::puts("PASS: expired pair removed, reused token untouched, accepted and pre-existing files retained");
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx")
    args = parser.parse_args()
    compiler = parse_compiler(args.cxx) if args.cxx else compiler_command("CXX", "g++", "clang++")
    if not compiler or not compiler[0]:
        raise SystemExit("missing C++ compiler (set CXX or install g++ or clang++)")
    host = (ROOT / "host/control.c").read_text(encoding="utf-8")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    callback = re.search(r"^static (?:int|void) shot_pair_done\(", host, re.MULTILINE)
    if not callback:
        raise SystemExit("missing host screenshot callback")
    functions = [
        between(replay, "using ShotDone =", "std::mutex shot_ask_mu;"),
        block(host, callback.group()),
        block(host, "static int shot_finished("),
        block(replay, "void shot_ask_finish("),
    ]
    with tempfile.TemporaryDirectory(prefix="shot-timeout-") as directory:
        cpp, exe = Path(directory) / "fixture.cpp", Path(directory) / "fixture.exe"
        cpp.write_text(HARNESS.replace("@PRODUCTION@", "\n".join(functions)), encoding="utf-8")
        subprocess.run(compiler + ["-std=c++20", "-pthread", "-Wall", "-Wextra", "-Werror", str(cpp),
                       "-o", str(exe)], check=True)
        subprocess.run([str(exe)], cwd=directory, timeout=15, check=True)


if __name__ == "__main__":
    main()
