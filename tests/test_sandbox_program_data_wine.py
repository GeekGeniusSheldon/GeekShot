"""The confined game's answer to SHGetKnownFolderPath(FOLDERID_ProgramData) where Windows refuses it (#3085), under Wine:
host/hos_file_windows.c's layer installed in a test program's import table, Windows' refusal made with hos_file_test_force
(Wine has no AppContainer: its call never fails), the builder's folder in LONGSHOT_SANDBOX_PROGRAMDATA as
build_core::sandbox_windows hands it. NVIDIA's NGX asks that path before anything else and, refused, gives up: no DLSS
(`NGXGetPath failed to obtain path to models`). The checks:

- refused, the builder's folder is the answer, once logged with Windows' error;
- not refused (unforced), Windows' own answer is kept;
- another known folder is never answered;
- a value that is not a drive's whole path, or none, leaves Windows' refusal as it was;
- a token (another user's folders) is never answered.

The builder's file service is not needed here: the layer's requests to it are a stub that refuses everything.

    python -I -B tests/test_sandbox_program_data_wine.py     (needs LONGSHOT_MINGW, llvm-mingw's folder, and wine)
"""
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

CHILD = r"""
#include <windows.h>
#include <shlobj.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "hos_file_windows.h"

/* (the builder's file service, which these checks never reach: everything refused) */
int game_builder_file(int op, uint32_t access, uint32_t share, uint32_t disp, uint32_t flags, const char *path,
                      const char *path2, uint8_t *out, size_t cap, size_t *out_n) {
    (void)op, (void)access, (void)share, (void)disp, (void)flags, (void)path, (void)path2, (void)out, (void)cap;
    *out_n = 0;
    return -1;
}
int game_builder_file_match(const char *pattern, const char *name) { (void)pattern, (void)name; return 0; }

static int failed, checks, logged;
static char log_line[512];
#define CHECK(name, cond) do { checks++; if (cond) printf("ok %s\n", name); else { printf("FAIL %s\n", name); failed = 1; } } while (0)
static void log_fn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(log_line, sizeof log_line, fmt, ap);
    va_end(ap);
    logged++;
}

/* SHGetKnownFolderPath through this program's import table, as NGX calls it: its HRESULT, the path in got */
static HRESULT ask(REFKNOWNFOLDERID id, HANDLE token, wchar_t *got, size_t cap) {
    PWSTR p = NULL;
    const HRESULT hr = SHGetKnownFolderPath(id, 0, token, &p);
    got[0] = 0;
    if (p) {
        wcsncpy(got, p, cap - 1);
        got[cap - 1] = 0;
    }
    CoTaskMemFree(p);
    return hr;
}

int main(void) {
    wchar_t windows_own[1024], got[1024];
    CHECK("Wine answers ProgramData itself", SUCCEEDED(ask(&FOLDERID_ProgramData, NULL, windows_own, 1024)) && windows_own[0]);
    SetEnvironmentVariableW(L"LONGSHOT_SANDBOX_PROGRAMDATA", L"D:\\Datos de programa");
    hos_file_set_log(log_fn);
    CHECK("the layer installed", hos_file_hooks_install());

    CHECK("not refused: Windows' own answer kept",
          SUCCEEDED(ask(&FOLDERID_ProgramData, NULL, got, 1024)) && !wcscmp(got, windows_own));
    CHECK("nothing answered yet", hos_file_program_data_answered() == 0 && !logged);

    hos_file_test_force(1);
    CHECK("refused: the builder's folder given",
          ask(&FOLDERID_ProgramData, NULL, got, 1024) == S_OK && !wcscmp(got, L"D:\\Datos de programa"));
    CHECK("counted", hos_file_program_data_answered() == 1);
    CHECK("logged once, with Windows' error", logged == 1 && strstr(log_line, "0x80070005") && strstr(log_line, "Datos de programa"));
    CHECK("again: given, not logged again",
          ask(&FOLDERID_ProgramData, NULL, got, 1024) == S_OK && !wcscmp(got, L"D:\\Datos de programa") && logged == 1);

    CHECK("another known folder: Windows' answer", SUCCEEDED(ask(&FOLDERID_LocalAppData, NULL, got, 1024)) && got[0]);
    CHECK("a token's: never answered", FAILED(ask(&FOLDERID_ProgramData, (HANDLE)(LONG_PTR)-4 /* (GetCurrentProcessToken) */, got, 1024)) && !got[0]);

    const wchar_t *bad[] = {L"relative\\ProgramData", L"\\\\server\\share\\ProgramData", L"C:", L"C:\\Pro\tgramData", L""};
    for (size_t i = 0; i < sizeof bad / sizeof *bad; i++) {
        SetEnvironmentVariableW(L"LONGSHOT_SANDBOX_PROGRAMDATA", bad[i]);
        char name[96];
        snprintf(name, sizeof name, "a value that is not a drive's whole path (%zu): still refused", i);
        CHECK(name, ask(&FOLDERID_ProgramData, NULL, got, 1024) == E_ACCESSDENIED && !got[0]);
    }
    SetEnvironmentVariableW(L"LONGSHOT_SANDBOX_PROGRAMDATA", NULL);
    CHECK("no value: still refused", ask(&FOLDERID_ProgramData, NULL, got, 1024) == E_ACCESSDENIED && !got[0]);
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
        (tmp / "child.c").write_text(CHILD, encoding="utf-8")
        subprocess.run([str(clang), "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "host"),
                        "-I", str(ROOT / "game"), "-I", str(ROOT / "builder/rt"), "child.c",
                        str(ROOT / "host/hos_file_windows.c"), "-o", "child.exe", "-lshell32", "-lole32", "-luuid"],
                       cwd=tmp, check=True, timeout=120)
        # (no display: nothing of Wine's draws; its own lines off)
        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
        env.update(WINEDEBUG="-all", WINEPREFIX=str(tmp / "prefix"), WINEDLLOVERRIDES="mscoree,mshtml=")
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
    print("PASS: ProgramData's path answered where Windows refuses it: %d checks" % out.count("\nok "), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
