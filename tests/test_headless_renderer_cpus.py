"""On Linux a start with no window loads the renderer on a thread with the process's affinity, as a windowed start does.

longshot_vk.so has its own copy of host/posix/win32_posix.c (builder/crates/build-compile/src/plan.rs, linked -Bsymbolic), and
that copy's GetProcessAffinityMask is the mask its constructor read when the module was loaded. A windowed start loads it on
renderer_main, a CreateThread thread, which starts with the process's affinity (win32_posix.c thread_entry). Without a window
(HOS_HEADLESS=1, or no SDL) host/posix/display_sdl.c hos_display_start called rx_start on the game's own thread, which
hos_thread_pin had kept off the reserved core: the module counted the process without it. A Steam Deck started headless
logged "CPUs 8 (6 usable, 3 cores)" and "Threaded rendering: Auto: off (3 cores of 6 logical processors; ...)", the same Deck
preparing its shaders "8 usable, 4 cores". Now the headless start runs rx_start on a thread of its own and waits for it.

Checked here, built and run on Linux: win32_posix.c as the executable's copy, and again in a shared module of its own (as
longshot_vk.so is, -fPIC -shared -Wl,-Bsymbolic); hos_display_start and the helpers it calls cut from display_sdl.c; a
stand-in rx_start that loads the module and asks its GetProcessAffinityMask and the loading thread's own mask. The calling
thread is pinned off a "reserved" processor first (SetThreadAffinityMask, as hos_thread_pin does), HOS_HEADLESS=1. The module
must see the process's whole mask, and the thread that loaded it must have it too. A broken copy (rx_start called on the
game's thread, as before) must fail: the module then sees the pinned mask. Run on the base, the test fails the same way.

No GPU or game. Linux only (Windows' process mask is the process's whatever its threads'). Needs at least 2 logical
processors in its starting thread's mask. A starting mask with a processor id above 63 makes it skip (exit 0):
win32_posix.c's masks are 64 bits. A kernel CPU mask wider than 1024 bits fails the first affinity read.
python -I -B tests/test_headless_renderer_cpus.py [--cc cc] [--root <checkout>]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import parse_compiler  # noqa: E402   (the suite's rule for --cc: a path, or a command)

RUN_ALL_ARGS = ["--cc", "{cc}"]
RUN_ALL_SKIP = {"windows": "Linux threads' affinity masks (sched_getaffinity, dlopen): checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]


def body(text, marker, where):
    if text.count(marker) != 1:
        raise SystemExit("FAIL: expected one %r in %s" % (marker, where))
    start = text.index(marker)
    at = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[at] == "{") - (text[at] == "}")
        at += 1
    return text[start:at]


MODULE = r'''
#include <windows.h>
/* (the renderer module's question: its own copy's process mask) */
__attribute__((visibility("default"))) unsigned long long module_mask(void) {
    DWORD_PTR proc = 0, sys = 0;
    return GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) ? (unsigned long long)proc : 0;
}
'''

EXE = r'''
#include <windows.h>
#include <dlfcn.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"
static unsigned long long mask_of_this_thread(void) {
    cpu_set_t s;
    CPU_ZERO(&s);
    unsigned long long m = 0;
    if (sched_getaffinity(0, sizeof s, &s) == 0)
        for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &s)) m |= 1ull << i;
    return m;
}
static const char *module_path;
static unsigned long long seen_module, seen_loader;
static int starts;
/* (the stand-in renderer start: it loads the module as rx_backend.c load_vulkan does, and asks it) */
int rx_start(void *hwnd) {
    (void)hwnd;
    starts++;
    seen_loader = mask_of_this_thread();
    void *m = dlopen(module_path, RTLD_NOW | RTLD_LOCAL);
    if (!m) { printf("dlopen: %s\n", dlerror()); exit(3); }
    unsigned long long (*ask)(void) = (unsigned long long (*)(void))dlsym(m, "module_mask");
    if (!ask) { printf("no module_mask\n"); exit(3); }
    seen_module = ask();
    return 1;
}
/* (host/posix/prof.c's ask to the all-thread sampler: none runs here) */
void hos_prof_relist(void) {}
/* (display_sdl.c's state hos_display_start reads) */
static int sdl_ready = 1;
static HANDLE renderer_up;
static volatile int start_asked;
@@CODE@@
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    module_path = argv[1];
    cpu_set_t start;
    CPU_ZERO(&start);
    if (sched_getaffinity(0, sizeof start, &start) != 0) { printf("FAIL: sched_getaffinity\n"); return 4; }
    unsigned long long all = 0;   /* (from the one read above: a later failed read is never taken for a mask) */
    for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &start)) all |= 1ull << i;
    /* (win32_posix.c's masks are 64 bits: a process with processors above 63 is not what this checks) */
    if (CPU_COUNT(&start) != __builtin_popcountll(all)) { printf("SKIP: processors above 63\n"); return 0; }
    if (__builtin_popcountll(all) < 2) { printf("SKIP: fewer than 2 logical processors\n"); return 0; }
    const unsigned long long reserved = 1ull << (63 - __builtin_clzll(all));   /* (the highest: the "reserved" one) */
    /* (the game's thread, pinned off the reserved processor as hos_thread_pin does) */
    if (!SetThreadAffinityMask(GetCurrentThread(), (DWORD_PTR)(all & ~reserved))) { printf("the pin failed\n"); return 4; }
    if (mask_of_this_thread() != (all & ~reserved)) { printf("the pin did not take\n"); return 4; }
    setenv("HOS_HEADLESS", "1", 1);
    hos_display_start();
    printf("process %#llx, game thread %#llx, loader %#llx, module %#llx, starts %d, start_asked %d, renderer_up %p\n", all,
           all & ~reserved, seen_loader, seen_module, starts, start_asked, (void *)renderer_up);
    if (starts != 1 || start_asked || renderer_up) { printf("FAIL: not one headless start\n"); return 1; }
    if (mask_of_this_thread() != (all & ~reserved)) { printf("FAIL: the game's thread lost its pin\n"); return 1; }
    if (seen_loader != all) {
        /* (the expected failure of the base and the broken copy only when the module counts the pinned thread's mask too) */
        if (seen_loader == (all & ~reserved) && seen_module == (all & ~reserved)) {
            printf("FAIL: the module was loaded on a thread kept off the reserved processor\n");
            return 1;
        }
        printf("FAIL: the loader's and the module's masks are neither both the process's nor both the pinned thread's\n");
        return 1;
    }
    if (seen_module != all) { printf("FAIL: the module counts the process without the reserved processor\n"); return 1; }
    printf("ok: the module sees the process's mask\n");
    return 0;
}
'''


def cut(root):
    disp = (root / "host/posix/display_sdl.c").read_text(encoding="utf-8")
    where = "host/posix/display_sdl.c"
    parts = []
    for marker in ("static DWORD WINAPI headless_renderer_main(void *p) {", "static void headless_renderer_start(void) {"):
        if marker in disp:   # (the base has none: its hos_display_start calls rx_start itself)
            parts.append(body(disp, marker, where))
    parts.append(body(disp, "void hos_display_start(void) {", where))
    return "\n".join(parts)


OK = "ok: the module sees the process's mask"
OFF = "FAIL: the module was loaded on a thread kept off the reserved processor"


def build_and_run(cc, root, code, tmp, name):
    """(status, output): 'ok' (exit 0 and the ok line), 'skip', 'off' (exit 1 and the pinned-thread line: what the base and
    the broken copy must give), else 'other' (a build error, a crash, another failure)"""
    t = Path(tmp) / name
    t.mkdir()
    posix = root / "host/posix"
    (t / "mod.c").write_text(MODULE, encoding="utf-8")
    (t / "exe.c").write_text(EXE.replace("@@CODE@@", code), encoding="utf-8")
    common = ["-D_GNU_SOURCE", "-O1", "-I" + str(posix), "-I" + str(root / "gpu/vk/compat"), "-w"]
    so, exe = t / "libmod.so", t / "exe"
    for cmd in (cc + ["-fPIC", "-shared", "-Wl,-Bsymbolic"] + common + [str(posix / "win32_posix.c"), str(t / "mod.c"),
                                                                        "-o", str(so), "-lpthread", "-ldl", "-lm"],
                cc + common + [str(posix / "win32_posix.c"), str(t / "exe.c"), "-o", str(exe), "-lpthread", "-ldl", "-lm"]):
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
        if r.returncode:
            return "other", "build: " + (r.stdout + r.stderr)[-2500:]
    r = subprocess.run([str(exe), str(so)], capture_output=True, text=True, timeout=60)
    out = (r.stdout + r.stderr).strip()
    print("   %s: exit %d: %s" % (name, r.returncode, out.replace("\n", " | ")))
    if r.returncode == 0 and out.startswith("SKIP:"):
        return "skip", out
    if r.returncode == 0 and OK in out:
        return "ok", out
    if r.returncode == 1 and OFF in out:
        return "off", out
    return "other", out


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or "cc")
    p.add_argument("--root", default=str(ROOT), help="the checkout to check (default: this one)")
    a = p.parse_args()
    if sys.platform != "linux":
        print("SKIP: Linux only")
        return 0
    root = Path(a.root).resolve()
    cc = parse_compiler(a.cc)
    if cc and os.path.isfile(cc[0]) and "/" not in cc[0]:   # (a bare name of a file here: run as ./name)
        cc[0] = "./" + cc[0]
    code = cut(root)
    bad = []
    with tempfile.TemporaryDirectory(prefix="longshot-headless-cpus-") as tmp:
        status, out = build_and_run(cc, root, code, tmp, "this")
        if status == "skip":
            print(out)
            return 0
        if status != "ok":
            bad.append("the headless start: %s" % ("the module saw the pinned thread's mask" if status == "off" else out))
        # (a broken copy: the renderer started on the game's thread, as before; it must fail for that reason)
        old = "        headless_renderer_start();\n        return;"
        if old in code:
            status, out = build_and_run(cc, root, code.replace(old, "        rx_start(NULL);\n        return;"), tmp, "broken")
            if status != "off":
                bad.append("the broken copy (rx_start on the game's thread) does not fail for the pinned mask: %s" % out)
            else:
                print("   fails as it should: rx_start on the game's thread")
        elif not bad:
            bad.append("hos_display_start: no headless_renderer_start() in its no-window branch (no broken copy to make)")
    for b in bad:
        print("FAIL: " + b)
    if bad:
        return 1
    print("PASS: a headless start loads the renderer with the process's affinity, as a windowed one")
    return 0


if __name__ == "__main__":
    sys.exit(main())
