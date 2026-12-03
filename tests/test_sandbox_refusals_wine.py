"""What the confined game is refused, said with who asked (host/hos_file_windows.c note_refused), under Wine: a DLL
of another's (an add-on's, a Vulkan layer's: here addon.dll, in a folder of its own) opens a file that Windows refuses
the container (hos_file_test_force: Wine has no AppContainer) and the builder refuses too (a stub that refuses all).
The log says the path and the DLL, once a path; the program's own refusal is never said (its modules are the game's).
Streamline's DLLs (sl.*.dll) are beside the program and are NVIDIA's, not the game's: said too (#3109).

    python -I -B tests/test_sandbox_refusals_wine.py     (needs LONGSHOT_MINGW, llvm-mingw's folder, and wine)
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ADDON = r"""
#include <windows.h>
/* another's DLL: its CreateFileW through its own import table, which the layer patches */
__declspec(dllexport) int addon_open(const wchar_t *path) {
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    CloseHandle(h);
    return 1;
}
"""

CHILD = r"""
#include <windows.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hos_file_windows.h"
#include "../game/game.h"

__declspec(dllimport) int addon_open(const wchar_t *path);
__declspec(dllimport) int plugin_open(const wchar_t *path);

/* (the builder's file service: everything refused, as a place the sandbox gives no one) */
int game_builder_file(int op, uint32_t access, uint32_t share, uint32_t disp, uint32_t flags, const char *path,
                      const char *path2, uint8_t *out, size_t cap, size_t *out_n) {
    (void)op, (void)access, (void)share, (void)disp, (void)flags, (void)path, (void)path2, (void)out, (void)cap;
    *out_n = 0;
    return GAME_BUILDER_E_POLICY;
}
int game_builder_file_match(const char *pattern, const char *name) { (void)pattern, (void)name; return 0; }

static int failed, checks, said_n;
static char last[1024];
#define CHECK(name, cond) do { checks++; if (cond) printf("ok %s\n", name); else { printf("FAIL %s (said %d: %s)\n", name, said_n, last); failed = 1; } } while (0)
static void log_fn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last, sizeof last, fmt, ap);
    va_end(ap);
    said_n++;
}

int main(void) {
    hos_file_set_log(log_fn);
    CHECK("the layer installed", hos_file_hooks_install());
    hos_file_test_force(1);
    HANDLE h = CreateFileW(L"C:\\nowhere\\own.txt", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK("the program's own refusal: refused", h == INVALID_HANDLE_VALUE);
    CHECK("and not said", said_n == 0);
    CHECK("another's DLL refused", !addon_open(L"C:\\nowhere\\addon.ini"));
    CHECK("said, with the path and the DLL", said_n == 1 && strstr(last, "nowhere") && strstr(last, "addon.ini") &&
                                             strstr(last, "addon.dll"));
    CHECK("said once a path", !addon_open(L"C:\\nowhere\\addon.ini") && said_n == 1);
    CHECK("another path said", !addon_open(L"C:\\nowhere\\other.ini") && said_n == 2);
    CHECK("Streamline's DLL beside the program refused", !plugin_open(L"C:\\nowhere\\plugin.ini"));
    CHECK("said, with the DLL", said_n == 3 && strstr(last, "plugin.ini") && strstr(last, "sl.test.dll"));
    printf("checks %d\n", checks);
    return failed;
}
"""


def main():
    mingw = os.environ.get("LONGSHOT_MINGW")
    clang = Path(mingw, "bin", "x86_64-w64-mingw32-clang") if mingw else None
    wine = shutil.which("wine")
    if not clang or not clang.exists():
        print("SKIP: needs LONGSHOT_MINGW (llvm-mingw's folder, with bin/x86_64-w64-mingw32-clang)")
        return 0
    if not wine:
        print("SKIP: needs wine on PATH")
        return 0
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / "addon").mkdir()   # (not in the program's folder: what is there is the game's own)
        (tmp / "addon/addon.c").write_text(ADDON, encoding="utf-8")
        (tmp / "plugin.c").write_text(ADDON.replace("addon_open", "plugin_open"), encoding="utf-8")
        (tmp / "child.c").write_text(CHILD, encoding="utf-8")
        flags = ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror"]
        subprocess.run([str(clang), *flags, "-shared", "addon/addon.c", "-o", "addon/addon.dll",
                        "-Wl,--out-implib,addon/libaddon.a"], cwd=tmp, check=True, timeout=120)
        subprocess.run([str(clang), *flags, "-shared", "plugin.c", "-o", "sl.test.dll", "-Wl,--out-implib,libplugin.a"],
                       cwd=tmp, check=True, timeout=120)
        subprocess.run([str(clang), *flags, "-I", str(ROOT / "host"), "-I", str(ROOT / "game"), "-I",
                        str(ROOT / "builder/rt"), "child.c", str(ROOT / "host/hos_file_windows.c"), "addon/libaddon.a",
                        "libplugin.a", "-o", "child.exe", "-lshell32", "-lole32", "-luuid"], cwd=tmp, check=True, timeout=120)
        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
        # (the DLL found in its own folder, by PATH, as an add-on's is by its manifest)
        env.update(WINEDEBUG="-all", WINEPREFIX=str(tmp / "prefix"), WINEDLLOVERRIDES="mscoree,mshtml=",
                   WINEPATH="Z:" + str(tmp / "addon").replace("/", "\\"))
        for dll in ("libunwind.dll", "libc++.dll", "libwinpthread-1.dll"):
            there = Path(mingw, "x86_64-w64-mingw32", "bin", dll)
            if there.exists():
                shutil.copy2(there, tmp / dll)
        try:
            r = subprocess.run([wine, str(tmp / "child.exe")], cwd=tmp, env=env, capture_output=True, text=True,
                               errors="replace", timeout=300)
        finally:
            for how in ("-k", "-w"):
                subprocess.run(["wineserver", how], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=60)
        out = r.stdout.replace("\r", "")
        bad = [line for line in out.splitlines() if line.startswith("FAIL")]
        if bad or r.returncode or "checks " not in out:
            print(out[-3000:])
            print(r.stderr[-2000:], file=sys.stderr)
            raise SystemExit("FAIL: %s" % ("; ".join(bad) or "ended with %d" % r.returncode))
    print("PASS: a refusal of another's DLL said with the DLL, the program's own not: %d checks" % out.count("\nok "),
          flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
