"""The game always writes its log to logs/longshot_log.txt (host/hos_main.c, game_main): stderr is opened again on that file,
whatever stderr it was started with (host/log_gate.h): /dev/null from its icon, Steam's Gaming-mode log pipe (#1259: an
anonymous FIFO drained into Steam's console-linux.txt, a sink the player cannot see), longshot-builder's JSON relay pipe
(the launcher's window, the Test Farm), the launcher's own temporary file (--output user from its shortcut), a terminal or a
pipe or file a player chose. The stderr it was started with is not lost: host/hos_relaunch.c made a copy of it before the log
took its place, and the game's log lines are copied to it (hos_log_tee_set), so what read the game's output before still
does. Only a --prepare-shaders run, the builder's own subprocess whose pipe the builder reads, keeps its stderr and writes no
log.

When the log file cannot be opened (a logs/ folder left by a run as root, a read-only game folder), the game keeps the
stderr it was started with: the C library's freopen closes stderr when its open fails, and the next file the game opened
(the guest memory's memfd) then took its descriptor, 2.

The code is cut out of hos_main.c and run with stubs for the Windows calls it makes. The log's path is made unopenable
by a file named logs where the folder would be, which no user, root included, can open a file under; the fixture checks
that before it runs the code. A second run with a real logs/ folder checks that the log is opened there at all.

python -I -B tests/test_log_open_failure.py [--cc gcc]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_SKIP = {"windows": "the fixture checks POSIX file descriptors: the code is the same on Windows"}

ROOT = Path(__file__).resolve().parents[1]

START = "HANDLE err = GetStdHandle(STD_ERROR_HANDLE);"
END = "} else hos_crash_record_prepare(NULL);"

FIXTURE = r'''#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define MAX_PATH 4096
#define HOS_PATH_CAP MAX_PATH
typedef unsigned long DWORD;
typedef void *HANDLE;
#define STD_ERROR_HANDLE ((DWORD)-12)
#define INVALID_HANDLE_VALUE ((HANDLE)-1)
#define FILE_TYPE_UNKNOWN 0
#define FILE_TYPE_DISK 1
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#define MOVEFILE_REPLACE_EXISTING 1
#define CHECK(x) do { if (!(x)) { printf("FAIL: %s (%s)\n", #x, why); return 1; } } while (0)
static const char *game_exe;
static int startup_stderr = -1;
static int file_type = FILE_TYPE_UNKNOWN;   /* (what the run says stderr is: an icon run's /dev/null, or Steam's log pipe) */
#define FILE_TYPE_PIPE 3
#include "log_gate.h"
/* (host/hos_relaunch.c's copy of the stderr the game was given, made before the log took its place; host/hos_thread.c's
   hos_log_tee_set, which the block hands it to once the log is open) */
static int saved_err = -1, tee_given = -1;
static intptr_t hos_relaunch_start_stderr(void) { return saved_err; }
static void hos_log_tee_set(intptr_t h) { tee_given = (int)h; }
/* (host/hos_paths.h: a release's diagnostics/logs/ or a developer's logs/; the cases here are a developer's) */
static int hos_organized_build(void) { return 0; }
/* (the block reads argv for --prepare-shaders: the fixture hands it a played game by default (argc 1: no build-step
   flag), or the builder's command line for the steam-prepare case) */
static char arg0[] = "longshot", argp[] = "--prepare-shaders";
static int argc = 1;
static char *argv[3] = {arg0, argp, NULL};
static HANDLE GetStdHandle(DWORD which) { (void)which; return (HANDLE)&startup_stderr; }
static DWORD GetFileType(HANDLE h) { (void)h; return (DWORD)file_type; }
static DWORD hos_game_path_a(char *out, DWORD size) { snprintf(out, size, "%s", game_exe); return (DWORD)strlen(out); }
static DWORD GetFileAttributesA(const char *p) { struct stat st; return stat(p, &st) ? INVALID_FILE_ATTRIBUTES : 0; }
static int MoveFileExA(const char *from, const char *to, DWORD flags) { (void)flags; return rename(from, to) == 0; }
static const char *record_log;
static void hos_crash_record_recover_previous(void) { }
static void hos_crash_record_prepare(const char *log_path) { record_log = log_path ? "selected" : NULL; }
/* (the run before's log redacted, host/log_redact.c: it opens no descriptor this run keeps) */
static int hos_log_redact_file(const char *path, const char *run_id) { (void)path; (void)run_id; return 0; }
static void open_log(void) {
''' + "{body}" + r'''
}
int main(int real_argc, char **real_argv) {
    const char *why = "";
    (void)argc; (void)argv;   /* (used by the cut block when it scans for --prepare-shaders; keeps the fixture compiling against any revision of the block) */
    game_exe = real_argv[1];
    const char *mode = real_argv[2];
    const int unopenable = !strcmp(mode, "unopenable") || !strcmp(mode, "relay-file-unopenable");
    const int steampipe = !strcmp(mode, "steam-pipe");
    const int shellpipe = !strcmp(mode, "shell-pipe");
    const int steamtty = !strcmp(mode, "steam-tty");
    const int prepare = !strcmp(mode, "prepare");
    const int relaypipe = !strcmp(mode, "relay-pipe");
    const int relayfile = !strcmp(mode, "relay-file") || !strcmp(mode, "relay-file-unopenable");
    if (prepare) argc = 2;   /* (the builder's command line: this run carries --prepare-shaders) */
    char log[MAX_PATH];
    snprintf(log, sizeof log, "%s", game_exe);
    *strrchr(log, '/') = 0;
    strcat(log, "/logs/longshot_log.txt");
    char given[MAX_PATH];
    snprintf(given, sizeof given, "%s", game_exe);
    *strrchr(given, '/') = 0;
    strcat(given, "/launcher-output.tmp");
    const int pipecase = steampipe || shellpipe || steamtty || prepare || relaypipe;
    if (relayfile) {
        /* (stderr as the launcher's shortcut leaves it: a file of the launcher's that the game inherits from the builder) */
        const int f = open(given, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        why = "stderr is the launcher's file"; CHECK(f >= 0 && dup2(f, 2) == 2 && close(f) == 0);
        file_type = FILE_TYPE_DISK;
    } else if (pipecase) {
        /* (stderr as a pipe, like Steam's srt-logger FIFO or a shell's `game | tee`. Steam sets its marker variable in
           everything it starts; the game's own log replaces an invisible Steam pipe (#1259) and leaves a chosen pipe
           alone. stdin tells Steam's seat from a developer's session holding Steam's markers in a terminal: Steam gives
           its started programs /dev/null on stdin (measured on Deck hardware), a terminal session has a tty there) */
        int fds[2];
        why = "pipe"; CHECK(pipe(fds) == 0);
        why = "stderr is the pipe"; CHECK(dup2(fds[1], 2) == 2 && close(fds[1]) == 0);
        file_type = FILE_TYPE_PIPE;
        if (steamtty) {
            const int m = posix_openpt(O_RDWR | O_NOCTTY);
            char *sl = m >= 0 ? ptsname(m) : NULL;
            why = "pty for the developer-session stdin"; CHECK(m >= 0 && sl && grantpt(m) == 0 && unlockpt(m) == 0);
            const int s = open(sl, O_RDWR);
            why = "stdin is the pty"; CHECK(s >= 0 && dup2(s, 0) == 0);
        } else {
            const int nul0 = open("/dev/null", O_RDONLY);   /* (Steam's stdin for what it starts) */
            why = "stdin is /dev/null"; CHECK(nul0 >= 0 && dup2(nul0, 0) == 0 && close(nul0) == 0);
        }
        if (steampipe || steamtty) setenv("SteamGameId", "14308674106319437824", 1);   /* (a real non-Steam tile id from the Deck) */
    } else {
        const int null = open("/dev/null", O_WRONLY);   /* (stderr as a desktop launcher leaves it) */
        why = "set up";
        CHECK(null >= 0 && dup2(null, 2) == 2 && close(null) == 0);
    }
    if (unopenable) {
        FILE *f = fopen(log, "w");
        why = "the log must not be openable for this case";
        CHECK(!f && errno == ENOTDIR);
    }
    if (file_type != FILE_TYPE_UNKNOWN) saved_err = fcntl(2, F_DUPFD_CLOEXEC, 3);   /* (hos_relaunch_keep_env, before the log) */
    open_log();
    fprintf(stderr, "the line after\n");
    fflush(stderr);
    if (unopenable) {
        why = "stderr was closed: the next file the game opens takes descriptor 2";
        CHECK(fcntl(2, F_GETFD) != -1);
        const int next = open("/dev/null", O_RDONLY);
        CHECK(next != 2);
        why = "the crash record must inspect the retained stderr, not the unopened log";
        CHECK(!record_log);
        why = "a log that did not open leaves stderr as it was: no copy is made of it";
        CHECK(tee_given < 0);
        printf("PASS: an unopenable log leaves the stderr the game was started with\n");
    } else if (prepare) {
        FILE *f = fopen(log, "r");
        struct stat st;
        why = "the builder's --prepare-shaders step: longshot-builder reads its pipe, the game writes no log and keeps stderr as it is";
        CHECK(!f);
        CHECK(fstat(2, &st) == 0 && S_ISFIFO(st.st_mode));
        CHECK(tee_given < 0);
        printf("PASS: a --prepare-shaders build step keeps its pipe and writes no log\n");
    } else if (pipecase || relayfile) {
        FILE *f = fopen(log, "r");
        char line[64] = "";
        struct stat st, given_st;
        why = "the game's own log is written whatever stderr it was started with";
        CHECK(f && fgets(line, sizeof line, f) && !strcmp(line, "the line after\n"));
        CHECK(record_log);
        fclose(f);
        why = "and stderr is the log now, so the bug report and the crash record find the file";
        CHECK(fstat(2, &st) == 0 && S_ISREG(st.st_mode));
        why = "the stderr the game was started with is handed on, to get a copy of each log line";
        CHECK(tee_given >= 0 && fstat(tee_given, &given_st) == 0);
        if (relayfile) {
            struct stat g;
            why = "the copy goes to the launcher's file, which is no longer the game's stderr";
            CHECK(stat(given, &g) == 0 && g.st_ino == given_st.st_ino && g.st_ino != st.st_ino);
        } else {
            why = "the copy goes to the pipe the game was started with";
            CHECK(S_ISFIFO(given_st.st_mode));
        }
        printf("PASS: %s\n", relayfile ? "a game under the launcher's shortcut file writes its own log and copies its lines to the file"
                                       : "a game given a pipe or a terminal writes its own log and copies its lines to what it was given");
    } else {
        FILE *f = fopen(log, "r");
        char line[64] = "";
        why = "the log was not opened in logs/";
        CHECK(f && fgets(line, sizeof line, f) && !strcmp(line, "the line after\n"));
        why = "a game given no stderr has nothing to copy its lines to";
        CHECK(tee_given < 0);
        printf("PASS: the log is opened in logs/, with nothing to copy it to\n");
    }
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default="gcc")
    a = p.parse_args()
    text = (ROOT / "host" / "hos_main.c").read_text(encoding="utf-8")
    start = text.index(START)
    end = text.index(END, start) + len(END)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        src = tmp / "fixture.c"
        src.write_text(FIXTURE.replace("{body}", text[start:end]), encoding="utf-8")
        exe = tmp / "fixture"
        subprocess.run([a.cc, "-std=c11", "-D_XOPEN_SOURCE=700", "-Wall", "-Werror", "-iquote", str(ROOT / "host"), str(src),
                        "-o", str(exe)], check=True)
        failed = 0
        base_env = {k: v for k, v in os.environ.items() if k not in ("SteamGameId", "SteamAppId")}   # (a dev machine with Steam open: the fixture sets the marker per case itself)
        for case in ("openable", "unopenable", "steam-pipe", "shell-pipe", "steam-tty", "relay-pipe", "relay-file",
                     "relay-file-unopenable", "prepare"):
            game = tmp / case
            game.mkdir()
            if not case.endswith("unopenable"):
                (game / "logs").mkdir()
            else:
                (game / "logs").write_text("a file where the logs folder would be\n", encoding="utf-8")
            r = subprocess.run([str(exe), str(game / "longshot"), case], stdout=subprocess.PIPE, text=True, env=base_env)
            print(r.stdout.strip())
            failed |= r.returncode != 0
        raise SystemExit(1 if failed else 0)


if __name__ == "__main__":
    main()
