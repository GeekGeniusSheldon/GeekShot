"""Restart now on Windows, for a game longshot-builder started (`play`, the Launcher's and Steam's starts): the game
does not start itself again, it exits with the status that asks its builder to start it again. A game the builder
started has its channel (LONGSHOT_BUILDER_CHANNEL), which the game takes out of its environment at its start
(host/builder_channel.c bc_claim); a copy of itself started again had none, so it handed over to the builder two folders
up (host/longshot_exit.h), and that builder stopped at the profile still held by the first (single.rs): the game closed
and nothing came back.

The Windows restart and the window's close (host/hos_relaunch.c, the code between `static wchar_t *start_env;` and
`#else`, and hos_window_closed_exit) are cut out of the source and compiled with stand-ins for the Win32 calls (none of
windows.h): started by a builder, the close starts nothing and exits with the builder's restart status (the status
build_driver::play::GAME_RESTART_STATUS names, so both sides agree); started by anything else, it starts the same
program again and exits 0, as before; with no restart asked, it starts nothing and exits 0. The builder's side, play
starting the game again for that status with no build, is build_driver::play's unit test
(`a_game_that_restarts_itself_through_the_builder_is_started_again_without_a_build`). No game or GPU required.

python -I -B tests/test_restart_by_builder.py [--cc CC]   (a C compiler command, arguments too; default $CC, else gcc)
"""
import argparse
import os
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from srccut import between, block  # noqa: E402

STUBS = r"""
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* (stand-ins for the part of windows.h the restart uses: none of it is the system's) */
typedef void *HANDLE;
typedef unsigned long DWORD;
typedef int BOOL;
typedef long LONG;
typedef size_t SIZE_T;
typedef void *LPPROC_THREAD_ATTRIBUTE_LIST;
#define TRUE 1
#define FALSE 0
#define MAX_PATH 260
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define FILE_TYPE_UNKNOWN 0
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define DUPLICATE_SAME_ACCESS 2
#define HANDLE_FLAG_INHERIT 1
#define STARTF_USESTDHANDLES 0x100
#define CREATE_UNICODE_ENVIRONMENT 0x400
#define EXTENDED_STARTUPINFO_PRESENT 0x80000
#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST 0x20002
typedef struct { DWORD cb; DWORD dwFlags; HANDLE hStdInput, hStdOutput, hStdError; } STARTUPINFOW;
typedef struct { STARTUPINFOW StartupInfo; LPPROC_THREAD_ATTRIBUTE_LIST lpAttributeList; } STARTUPINFOEXW;
typedef struct { HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId; } PROCESS_INFORMATION;

static int started;            /* (CreateProcessW calls) */
static wchar_t started_exe[512];
static int closed_work;        /* (hos_close_finish calls) */
static int exit_code = -1;
static jmp_buf exited;
static int given;              /* (what bc_given says: LONGSHOT_BUILDER_CHANNEL was there at the start) */

static LONG InterlockedExchange(volatile LONG *t, LONG v) { LONG o = *t; *t = v; return o; }
static HANDLE GetStdHandle(DWORD which) { (void)which; return NULL; }
static DWORD GetFileType(HANDLE h) { (void)h; return FILE_TYPE_UNKNOWN; }
static HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)-1; }
static BOOL DuplicateHandle(HANDLE a, HANDLE b, HANDLE c, HANDLE *d, DWORD e, BOOL f, DWORD g) {
    (void)a, (void)b, (void)c, (void)e, (void)f, (void)g;
    *d = NULL;
    return FALSE;
}
static wchar_t env_block[] = L"PATH=C:\\x\0LONGSHOT_PROFILE=C:\\p\0";
static wchar_t *GetEnvironmentStringsW(void) { return env_block; }
static BOOL FreeEnvironmentStringsW(wchar_t *b) { (void)b; return TRUE; }
static DWORD GetModuleFileNameW(HANDLE m, wchar_t *out, DWORD cap) {
    (void)m;
    static const wchar_t exe[] = L"C:\\v\\builds\\default\\longshot.exe";
    if (cap <= wcslen(exe)) return cap;
    wcscpy(out, exe);
    return (DWORD)wcslen(exe);
}
static wchar_t command_line[] = L"\"C:\\v\\builds\\default\\longshot.exe\" --profile C:\\p";
static wchar_t *GetCommandLineW(void) { return command_line; }
static DWORD GetCurrentProcessId(void) { return 4242; }
static BOOL SetEnvironmentVariableW(const wchar_t *n, const wchar_t *v) { (void)n, (void)v; return TRUE; }
static BOOL SetHandleInformation(HANDLE h, DWORD m, DWORD f) { (void)h, (void)m, (void)f; return TRUE; }
static BOOL InitializeProcThreadAttributeList(LPPROC_THREAD_ATTRIBUTE_LIST l, DWORD n, DWORD f, SIZE_T *size) {
    (void)l, (void)n, (void)f;
    *size = 0;
    return FALSE;
}
static BOOL UpdateProcThreadAttribute(LPPROC_THREAD_ATTRIBUTE_LIST l, DWORD f, DWORD a, void *v, SIZE_T n, void *p,
                                      SIZE_T *r) {
    (void)l, (void)f, (void)a, (void)v, (void)n, (void)p, (void)r;
    return FALSE;
}
static void DeleteProcThreadAttributeList(LPPROC_THREAD_ATTRIBUTE_LIST l) { (void)l; }
static BOOL CreateProcessW(const wchar_t *exe, wchar_t *cmd, void *pa, void *ta, BOOL inherit, DWORD flags, void *env,
                           const wchar_t *dir, STARTUPINFOW *si, PROCESS_INFORMATION *pi) {
    (void)cmd, (void)pa, (void)ta, (void)inherit, (void)flags, (void)env, (void)dir, (void)si;
    started++;
    wcsncpy(started_exe, exe, 511);
    pi->hProcess = pi->hThread = (HANDLE)(intptr_t)1;
    return TRUE;
}
static DWORD GetLastError(void) { return 0; }
static BOOL CloseHandle(HANDLE h) { (void)h; return TRUE; }
static void ExitProcess(unsigned code) {
    exit_code = (int)code;
    longjmp(exited, 1);
}
static int hos_log_tee_wanted(DWORD kind) { (void)kind; return 0; }
static void hos_log(const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    fputs("  log: ", stdout);
    vprintf(fmt, a);
    fputc('\n', stdout);
    va_end(a);
}
static void hos_log_flush(void) {}
void hos_close_finish(void) { closed_work++; }
int bc_given(void) { return given; }
#include "hos_relaunch.h"
"""

MAIN = r"""
/* The window closed (as the menu's Restart now closes it: hos_relaunch_ask, then hos_window_closed_exit), for a game
   the builder started or not: what it started, what it exited with */
static void close_window(int ask, int by_builder) {
    started = closed_work = 0, exit_code = -1, started_exe[0] = 0;
    given = by_builder;
    relaunch_asked = 0;
    if (ask) hos_relaunch_ask();
    if (!setjmp(exited)) {
        hos_window_closed_exit();
        printf("FAIL: hos_window_closed_exit returned\n");
        exit(1);
    }
}

int main(int argc, char **argv) {
    const int restart_status = argc > 1 ? atoi(argv[1]) : -1;
    int failed = 0;
    close_window(1, 1);
    if (started || exit_code == 0 || closed_work != 1) {
        printf("FAIL: started by a builder, Restart now started %d program(s) and exited %d: the game started again "
               "has no channel and hands over to the builder, which finds the profile still held (nothing comes "
               "back). It should start nothing and exit with the builder's restart status\n", started, exit_code);
        failed = 1;
    } else if (exit_code != restart_status) {
        printf("FAIL: started by a builder, Restart now exited %d, not the builder's restart status %d\n", exit_code,
               restart_status);
        failed = 1;
    }
    close_window(1, 0);
    if (started != 1 || wcscmp(started_exe, L"C:\\v\\builds\\default\\longshot.exe") || exit_code != 0 ||
        closed_work != 1) {
        printf("FAIL: started by anything else, Restart now started %d program(s) and exited %d: it should start the "
               "same program again and exit 0\n", started, exit_code);
        failed = 1;
    }
    close_window(0, 1);
    if (started || exit_code != 0 || closed_work != 1) {
        printf("FAIL: a plain close started %d program(s) and exited %d: it should start nothing and exit 0\n", started,
               exit_code);
        failed = 1;
    }
    close_window(0, 0);
    if (started || exit_code != 0) {
        printf("FAIL: a plain close of a game no builder started started %d program(s) and exited %d\n", started,
               exit_code);
        failed = 1;
    }
    return failed;
}
"""


def builder_status():
    """build_driver::play::GAME_RESTART_STATUS, the status the builder starts the game again for (None: it has none)"""
    play = (ROOT / "builder/crates/build-driver/src/play.rs").read_text(encoding="utf-8")
    m = re.search(r"pub const GAME_RESTART_STATUS: i32 = (\d+);", play)
    return int(m.group(1)) if m else None


def fixture():
    src = (ROOT / "host/hos_relaunch.c").read_text(encoding="utf-8")
    return "\n".join((STUBS, "static volatile LONG relaunch_asked;", block(src, "void hos_relaunch_ask(void) {"),
                      between(src, "static wchar_t *start_env;", "#else"),
                      block(src, "void hos_window_closed_exit(void) {"), MAIN))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=os.environ.get("CC") or "gcc")
    args = parser.parse_args()
    status = builder_status()
    with tempfile.TemporaryDirectory(prefix="restart-by-builder-") as tmp:
        c, exe = Path(tmp) / "restart.c", Path(tmp) / "restart.exe"
        c.write_text(fixture(), encoding="utf-8")
        cc = shlex.split(args.cc, posix=os.name != "nt")
        subprocess.run([*cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-I",
                        str(ROOT / "host"), str(c), "-o", str(exe)], check=True, timeout=120)
        run = subprocess.run([str(exe), str(-1 if status is None else status)], capture_output=True, text=True,
                             timeout=60)
    print(run.stdout, end="")
    if run.returncode:
        raise SystemExit("FAIL: host/hos_relaunch.c's restart, for a game the builder started (above)")
    if status is None:
        raise SystemExit("FAIL: builder/crates/build-driver/src/play.rs has no GAME_RESTART_STATUS")
    header = (ROOT / "host/hos_relaunch.h").read_text(encoding="utf-8")
    m = re.search(r"#define HOS_RESTART_EXIT (\d+)", header)
    if not m or int(m.group(1)) != status:
        raise SystemExit("FAIL: host/hos_relaunch.h's HOS_RESTART_EXIT is not the builder's GAME_RESTART_STATUS (%s)"
                         % status)
    print("PASS: Restart now, for a game the builder started, asks the builder to start it again (exit %d); else as "
          "before" % status)


if __name__ == "__main__":
    main()
