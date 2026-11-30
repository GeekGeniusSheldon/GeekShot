/* (longshot) The Insert menu's Restart now (gpu/vk/vk_menu.cpp): it saves its options and asks the window to close for a
   restart (WM_APP + 9: host/display.c, host/posix/display_sdl.c). The window closes as when the player closes it, and at
   the very end of that, instead of only exiting, the game is started again:
     Linux: the process becomes the game again (execve) with the arguments and the environment it started with
     (/proc/self/cmdline and /proc/self/environ: longshot_env.txt's lines are read again, not kept), so whatever waits
     for it (the launcher, a stream, a test) still has it. The game is the game folder's longshot-game on disk (bin/longshot
     in a folder an older builder made), never run from inside a packed program, so /proc/self/exe is the game;
     argv[0] on the PATH if that is gone (the folder built again meanwhile).
     Windows: a new process of this executable (GetModuleFileNameW) with this one's command line (GetCommandLineW), in
     the same folder, with the environment this one started with (kept by hos_relaunch_keep_env before longshot_env.txt
     was read: the file's lines are read again, and its edits since are taken, not left out as the environment's own),
     and the standard handles it was started with when it was given a stderr (a run's log.txt), inherited alone;
     then this one exits. */
#include "hos.h"
#include "../game/game.h"   /* (the game's hook this file calls: its last log lines) */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "hos_relaunch.h"
#include "romfs_index.h"   /* (hos_romfs_nup_passed: the .nup's handle a confined game reads through, passed on) */
#include "sandbox_win_plan.h"   /* (sbxw_handle_text, SBXW_NUP_HANDLE_ENV) */
#include "sandbox.h"   /* (hos_sandbox_in_container: a confined game never starts itself again) */

static volatile LONG relaunch_asked;

void hos_relaunch_ask(void) { InterlockedExchange(&relaunch_asked, 1); }

#ifdef _WIN32
static wchar_t *start_env;   /* (the environment block at the start: hos_relaunch_keep_env) */
static HANDLE start_std[3];  /* (the standard handles the game was given, if it was given a stderr: hos_relaunch_keep_env) */

static HANDLE start_err_dup;   /* (a copy of the stderr the game was given, kept for a restart: below) */

void hos_relaunch_keep_env(void) {
    /* (a copy of the stderr the game was started with (the builder's, which copies it into the game's log:
       build_core::game_log), inheritable: the game started again is given it as its own stderr, with the standard handles
       it was started with, so its output goes where this one's did. A game given no stderr passes none on. A
       --prepare-shaders run never restarts) */
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
    if (kind != FILE_TYPE_UNKNOWN &&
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


static void relaunch(void) {
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH * 4);
    if (!n || n >= MAX_PATH * 4) {
        hos_log("restart: this executable's path was not found: the game only exits");
        return;
    }
    const wchar_t *line = GetCommandLineW();
    const size_t len = wcslen(line);
    wchar_t *cmd = (wchar_t *)malloc((len + 1) * sizeof *cmd);   /* (CreateProcessW may write into it) */
    if (!cmd) return;
    memcpy(cmd, line, (len + 1) * sizeof *cmd);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    /* (the new process is told which run it follows, HOS_RESTART_OF; the environment the game started with) */
    wchar_t pid[16];
    swprintf(pid, 16, L"%lu", (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"HOS_RESTART_OF", pid);
    wchar_t *env = start_env ? hos_relaunch_env_block(start_env, L"HOS_RESTART_OF", pid) : NULL;   /* (NULL: this one's) */
    /* (a confined game reading its .nup through the handle the builder opened: the game started again reads through it too,
       inherited with its value, as it may not open the .nup itself) */
    char hv[24];
    wchar_t whv[24];
    const HANDLE nup = (HANDLE)(uintptr_t)hos_romfs_nup_passed;
    const int pass_nup = hos_romfs_nup_passed && sbxw_handle_text(hos_romfs_nup_passed, hv, sizeof hv) &&
                         MultiByteToWideChar(CP_UTF8, 0, hv, -1, whv, 24) > 0 &&
                         SetHandleInformation(nup, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    if (pass_nup && start_env) {
        wchar_t *with = hos_relaunch_env_block(env ? env : start_env, L"" SBXW_NUP_HANDLE_ENV, whv);
        if (with) free(env), env = with;
    }
    /* (a game given its standard handles (a run of scripts/longshot_ctl.py, whose log.txt is the game's stderr) passes
       them on, so the game started again logs where this one did. Only those handles are inherited
       (PROC_THREAD_ATTRIBUTE_HANDLE_LIST), never another this process holds open, and each only while it is still the
       one the game was started with (stderr's is the copy made at the start: the log is now the game's stderr). Should the
       start with them fail, the game is started as before, without them) */
    HANDLE pass[4];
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
    if (!six.StartupInfo.hStdError) six.StartupInfo.dwFlags = 0, npass = 0;   /* (no stderr given: none of them passed) */
    if (pass_nup) pass[npass++] = nup;
    SIZE_T list_size = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST list = NULL;
    if (npass) {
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
}
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

extern char **environ;

static int start_err_fd = -1;   /* (a copy of the stderr the game was given: for a restart) */

void hos_relaunch_keep_env(void) {
    /* (the environment is read again from /proc/self/environ; kept here is a copy of the stderr the game was started with
       (the builder's: build_core::game_log), which the game started again is given as its own stderr. A game given none
       keeps none. A --prepare-shaders run never restarts) */
    const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    const DWORD kind = (!err || err == INVALID_HANDLE_VALUE) ? FILE_TYPE_UNKNOWN : GetFileType(err);
    if (kind != FILE_TYPE_UNKNOWN) start_err_fd = fcntl(STDERR_FILENO, F_DUPFD_CLOEXEC, 3);
}


static void relaunch(void) {
    HosRelaunch r;
    if (!hos_relaunch_command("/proc/self/cmdline", "/proc/self/environ", &r)) {
        hos_log("restart: this process's command was not found: the game only exits");
        hos_log_flush();
        return;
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
    /* (the new run is given the stderr this one was started with (the builder's, which copies it into the game's log), or
       /dev/null when it had none; this one's back if the exec fails) */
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
    void hos_sdl_vibration_shutdown(void);
    hos_sdl_vibration_shutdown();
    void game_shutdown(void);   /* (longshot) game/game.h: the mods' stores written */
    game_shutdown();
    void hos_net_finish(void);   /* (longshot) host/net_link.c: the mods' network link closed, its engine waited for (2 s) */
    hos_net_finish();
    hos_log("stop: close work done (a file the game was writing waited for, at most 3 s)");
    hos_ab_end();   /* (longshot) HOS_AB: the sides' sums in the log (host/hos_ab.c) */
    hos_log_flush();
    void hos_crash_clean_end(void);
    hos_crash_clean_end();
}

/* (longshot) The game quits with an exit code (game_host.h's hos_quit: the game's test mode's end, game/crates/longshot-game/
   src/mod_tests.rs): as the control bridge's quit, on a thread of its own, since the close waits for work of the main
   thread's, from which the game side asks. Once */
static volatile LONG quit_asked;
static int quit_code;
void rx_close_asked(void);   /* (rx_backend.c) */
static DWORD WINAPI quit_thread(LPVOID unused) {
    (void)unused;
    rx_close_asked();
    hos_log("quit: the game exits with %d", quit_code);
    hos_close_finish();
    ExitProcess((UINT)quit_code);
    return 0;
}
void hos_quit(int code) {
    if (InterlockedExchange(&quit_asked, 1)) return;
    quit_code = code;
    HANDLE t = CreateThread(NULL, 0, quit_thread, NULL, 0, NULL);
    if (t) {
        CloseHandle(t);
        return;
    }
    hos_close_finish();   /* (no thread: the close from here, the window's work not waited for) */
    ExitProcess((UINT)code);
}

/* The window was closed (host/display.c's WM_CLOSE, host/posix/display_sdl.c's quit): the game exits, and starts again
   first when the menu asked for it */
void hos_window_closed_exit(void) {
    int again = relaunch_asked != 0;
    hos_log(again ? "display: window closed for a restart (the Insert menu's Restart now)" : "display: window closed, exiting");
    /* (longshot) a mod's code that waits for a build, and the builder that started the game took restart_to_apply over
       its channel (game/game.h game_restart_via_builder): it exits normally, and the builder builds the game and starts it
       again. Asked before the close, so its log line is in the close's flush */
    int game_restart_via_builder(void);
    if (again && game_restart_via_builder()) again = 0;
#ifdef _WIN32
    /* (a confined game starts no process: Windows refuses it one, PROCESS_CREATION_CHILD_PROCESS_RESTRICTED, and a game it
       started would have none of the builder's pipes. Only the builder starts it again) */
    if (again && hos_sandbox_in_container()) {
        hos_log("restart: the builder did not take the restart, and a confined game cannot start itself: it only exits");
        again = 0;
    }
#endif
    hos_close_finish();
    if (again) relaunch();
    ExitProcess(0);
}
