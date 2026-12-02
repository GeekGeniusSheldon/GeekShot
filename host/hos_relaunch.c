/* (longshot) The Insert menu's Restart now (gpu/vk/vk_menu.cpp): it saves its options and asks the window to close for a
   restart (WM_APP + 9: host/display.c, host/posix/display_sdl.c). The window closes as when the player closes it, and at
   the very end of that, instead of only exiting, the game is started again:
     Linux: the process becomes the game again (execve) with the arguments and the environment it started with
     (/proc/self/cmdline and /proc/self/environ: longshot_env.txt's lines are read again, not kept), so whatever waits
     for it (the launcher, a stream, a test) still has it. The game is the game folder's longshot on disk (bin/longshot
     in a folder an older builder made), never run from inside a packed program, so /proc/self/exe is the game;
     argv[0] on the PATH if that is gone (the folder built again meanwhile).
     Windows, a game a builder started (`longshot-builder play`: the Launcher's, a shortcut's, Steam's; it has the
     builder's channel, host/builder_channel.h bc_given): nothing is started here, the game exits with
     HOS_RESTART_EXIT (host/hos_relaunch.h) and that builder, which waits for it, starts it again as it started it,
     the profile still held. A copy started here has no channel (bc_claim took it out of the environment) and would
     hand over to the builder two folders up (host/longshot_exit.h), which stops at the profile the first builder
     holds: nothing came back.
     Windows, any other game (a developer's folder, a test's): a new process of this executable (GetModuleFileNameW)
     with this one's command line (GetCommandLineW), in the same folder, with the environment this one started with
     (kept by hos_relaunch_keep_env before longshot_env.txt was read: the file's lines are read again, and its edits
     since are taken, not left out as the environment's own), and the standard handles it was started with when it
     was given a stderr (a run's log.txt), inherited alone; then this one exits. */
#include "hos.h"
#include "../game/game.h"   /* (the game's hook this file calls: its last log lines) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "hos_relaunch.h"
#include "builder_channel.h"   /* (bc_given: a builder started the game, and starts it again) */
#include "log_gate.h"   /* (whether the stderr the game was given is kept for the log's copy: hos_main.c's rule) */

static volatile LONG relaunch_asked;

void hos_relaunch_ask(void) { InterlockedExchange(&relaunch_asked, 1); }

#ifdef _WIN32
static wchar_t *start_env;   /* (the environment block at the start: hos_relaunch_keep_env) */
static HANDLE start_std[3];  /* (the standard handles the game was given, if it was given a stderr: hos_relaunch_keep_env) */

static HANDLE start_err_dup;   /* (a copy of the stderr the game was given, kept for the log's copy and a restart: below) */

void hos_relaunch_keep_env(void) {
    /* (kept before hos_main.c opens longshot_log.txt as stderr (host/log_gate.h: the game always writes it): a copy of the
       stderr the game was started with, inheritable, because the log takes stderr's place and the C library closes the
       handle it had. The log's lines are copied to it (hos_main.c, hos_log_tee_set), and the game started again is given it
       as its own stderr, with the standard handles it was started with: its log is a new one, its output goes where this
       one's did. A game given no stderr passes none on. A --prepare-shaders run never restarts, and writes no log) */
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
    if (hos_log_tee_wanted(kind) &&
        DuplicateHandle(GetCurrentProcess(), err, GetCurrentProcess(), &start_err_dup, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        start_std[0] = GetStdHandle(STD_INPUT_HANDLE);
        start_std[1] = GetStdHandle(STD_OUTPUT_HANDLE);
        start_std[2] = start_err_dup;
    }
    wchar_t *b = GetEnvironmentStringsW();
    if (!b) return;
    size_t n = 0;
    while (b[n]) n += wcslen(b + n) + 1;
    start_env = (wchar_t *)malloc((n + 1) * sizeof *start_env);
    if (start_env) memcpy(start_env, b, (n + 1) * sizeof *start_env);
    FreeEnvironmentStringsW(b);
}

intptr_t hos_relaunch_start_stderr(void) { return (intptr_t)start_err_dup; }

/* (the status the game exits with: HOS_RESTART_EXIT when its builder starts it again, else 0) */
static int relaunch(void) {
    if (bc_given()) {
        hos_log("restart: the builder that started the game starts it again (exit status %d)", HOS_RESTART_EXIT);
        hos_log_flush();
        return HOS_RESTART_EXIT;
    }
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 4);
    if (!n || n >= MAX_PATH * 4) {
        hos_log("restart: this executable's path was not found: the game only exits");
        return 0;
    }
    const wchar_t *line = GetCommandLineW();
    const size_t len = wcslen(line);
    wchar_t *cmd = (wchar_t *)malloc((len + 1) * sizeof *cmd);   /* (CreateProcessW may write into it) */
    if (!cmd) return 0;
    memcpy(cmd, line, (len + 1) * sizeof *cmd);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    /* (the new process waits for this one to end before it moves longshot_log.txt to .1 and opens its own: this one still
       has it open until it exits, and a rename of an open file fails on Windows, so the new run overwrote the old run's
       log. hos_main.c reads HOS_RESTART_OF) */
    wchar_t pid[16];
    swprintf(pid, 16, L"%lu", (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"HOS_RESTART_OF", pid);
    wchar_t *env = start_env ? hos_relaunch_env_block(start_env, L"HOS_RESTART_OF", pid) : NULL;   /* (NULL: this one's) */
    /* (a game given its standard handles (a run of scripts/longshot_ctl.py, whose log.txt is the game's stderr) passes
       them on, so the game started again logs where this one did. Only those handles are inherited
       (PROC_THREAD_ATTRIBUTE_HANDLE_LIST), never another this process holds open, and each only while it is still the
       one the game was started with (stderr's is the copy made at the start: the log is now the game's stderr). Should the
       start with them fail, the game is started as before, without them) */
    HANDLE pass[3];
    DWORD npass = 0;
    STARTUPINFOEXW six;
    memset(&six, 0, sizeof six);
    six.StartupInfo.cb = sizeof six;
    six.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    HANDLE *const std_slot[3] = {&six.StartupInfo.hStdInput, &six.StartupInfo.hStdOutput, &six.StartupInfo.hStdError};
    static const DWORD std_which[3] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    for (int i = 0; i < 3; i++) {
        const HANDLE h = start_std[i];
        if (!h || h == INVALID_HANDLE_VALUE || (i != 2 && GetStdHandle(std_which[i]) != h)) continue;
        DWORD k = 0;
        while (k < npass && pass[k] != h) k++;   /* (stdout and stderr are often one handle: listed once) */
        if (k == npass) {
            if (!SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) continue;
            pass[npass++] = h;
        }
        *std_slot[i] = h;
    }
    SIZE_T list_size = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST list = NULL;
    if (npass && six.StartupInfo.hStdError) {
        InitializeProcThreadAttributeList(NULL, 1, 0, &list_size);
        list = list_size ? (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(list_size) : NULL;
        if (list && !InitializeProcThreadAttributeList(list, 1, 0, &list_size)) free(list), list = NULL;
        if (list && !UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, pass, npass * sizeof *pass,
                                               NULL, NULL)) {
            DeleteProcThreadAttributeList(list);
            free(list), list = NULL;
        }
    }
    BOOL started = FALSE;
    if (list) {
        six.lpAttributeList = list;
        started = CreateProcessW(exe, cmd, NULL, NULL, TRUE,
                                 (env ? CREATE_UNICODE_ENVIRONMENT : 0) | EXTENDED_STARTUPINFO_PRESENT, env, NULL,
                                 &six.StartupInfo, &pi);
        const DWORD error = started ? 0 : GetLastError();
        DeleteProcThreadAttributeList(list);
        free(list);
        if (!started) {
            hos_log("restart: the game could not be started again with its standard handles (error %lu): trying "
                    "without them", (unsigned long)error);
            memcpy(cmd, line, (len + 1) * sizeof *cmd);   /* (as it was: CreateProcessW may have written into it) */
        }
    }
    if (started ||
        CreateProcessW(exe, cmd, NULL, NULL, FALSE, env ? CREATE_UNICODE_ENVIRONMENT : 0, env, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        hos_log("restart: the game could not be started again (error %lu): it only exits", (unsigned long)GetLastError());
        hos_log_flush();
    }
    free(cmd);
    free(env);
    return 0;
}
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

extern char **environ;

static int start_err_fd = -1;   /* (a copy of the stderr the game was given: for the log's copy and a restart) */

void hos_relaunch_keep_env(void) {
    /* (the environment is read again from /proc/self/environ; kept here, before hos_main.c opens longshot_log.txt as stderr
       (host/log_gate.h: the game always writes it), is a copy of the stderr the game was started with: the log's lines are
       copied to it (hos_main.c, hos_log_tee_set), and the game started again is given it as its own stderr. A game given
       none keeps none. A --prepare-shaders run never restarts, and writes no log) */
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
    if (hos_log_tee_wanted(kind)) start_err_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
}

intptr_t hos_relaunch_start_stderr(void) { return start_err_fd; }

/* (returns only when the game could not be started again: the game exits 0) */
static int relaunch(void) {
    HosRelaunch r;
    if (!hos_relaunch_command("/proc/self/cmdline", "/proc/self/environ", &r)) {
        hos_log("restart: this process's command was not found: the game only exits");
        hos_log_flush();
        return 0;
    }
    /* (every file this process opened closes with it, as at an exit: the new one opens its own) */
    DIR *d = opendir("/proc/self/fd");
    if (d) {
        const int skip = dirfd(d);
        for (struct dirent *e; (e = readdir(d));) {
            const int fd = atoi(e->d_name);
            if (fd > 2 && fd != skip) fcntl(fd, F_SETFD, fcntl(fd, F_GETFD) | FD_CLOEXEC);
        }
        closedir(d);
    }
    fflush(NULL);
    /* (this run's stderr is its own log, which execve would keep: the new run would take it for a stderr it was given, and
       neither move it to .1 nor name it for the crash window. It is given the stderr this one was started with instead, or
       /dev/null when it had none; its log back if the exec fails) */
    int log_err = -1;
    const int none = start_err_fd >= 0 ? -1 : open("/dev/null", O_WRONLY | O_CLOEXEC);
    const int give = start_err_fd >= 0 ? start_err_fd : none;
    if (give >= 0 && (log_err = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 0)) >= 0) dup2(give, STDERR_FILENO);
    if (none >= 0) close(none);
    execve("/proc/self/exe", r.argv, r.envp);
    environ = r.envp;   /* (execvp searches the PATH of the environment it is given: the one the game started with) */
    execvp(r.argv[0], r.argv);
    if (log_err >= 0) dup2(log_err, STDERR_FILENO), close(log_err);
    hos_log("restart: the game could not be started again: it only exits");
    hos_log_flush();
    return 0;
}
#endif

/* Shared tail after rx_close_asked returned. No process exit or restart here: the Windows stop worker must
   keep its watchdog alive until all explicit close work and the log flush have returned. */
void hos_close_finish(void) {
    void hos_input_movie_close(void);   /* (input_movie.c: an input recording's last run, and a playback's count) */
    hos_input_movie_close();
    void hos_pad_speaker_shutdown(void);   /* (longshot) host/pad_speaker.c: the DualSense's sound goes back to its jack */
    hos_pad_speaker_shutdown();
    void hos_fs_wait_writes(void);   /* (nn_fs.c: a file the game is writing, up to 3 s) */
    hos_fs_wait_writes();
    void hos_fs_hold_saves(void);   /* (nn_fs.c: then a save being committed, up to 3 s; none starts after) */
    hos_fs_hold_saves();
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    hos_log("stop: close work done (a file being written and a save being committed waited for, at most 3 s each)");
    hos_ab_end();   /* (longshot) HOS_AB: the sides' sums in the log (host/hos_ab.c) */
    game_close_log();   /* (longshot) the game's last log lines (game/game.h): the cloth's HOS_CLOTH_DECLINES counts */
    hos_log_flush();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
}

/* The window was closed (host/display.c's WM_CLOSE, host/posix/display_sdl.c's quit): the game exits, and starts again
   first when the menu asked for it (or exits with HOS_RESTART_EXIT, for the builder that started it to start it again) */
void hos_window_closed_exit(void) {
    const int again = relaunch_asked != 0;
    hos_log(again ? "display: window closed for a restart (the Insert menu's Restart now)" : "display: window closed, exiting");
    hos_close_finish();
    ExitProcess(again ? relaunch() : 0);
}
