/* (longshot) The game always writes its own longshot_log.txt: the rule host/hos_main.c opens the log by. The stderr it was
   started with (a terminal, longshot-builder's JSON relay, the launcher's file, a file or pipe a player chose, Steam's
   Gaming-mode pipe) is not the log: it is kept, and every log line is copied to it as well (host/hos_thread.c's
   hos_log_tee_set), so a terminal, the launcher's start-up screen and its launch log see what they always saw. A restart
   (host/hos_relaunch.c) gives the new run that same stderr again.
   The includer has DWORD and FILE_TYPE_* (windows.h, or host/posix's).
   tests/test_log_open_failure.py and tests/test_restart_log.py compile it. */
#pragma once

/* err_kind: GetFileType of the stderr the game was started with (FILE_TYPE_UNKNOWN when it has none); prepare_only: a
   --prepare-shaders run, the builder's own subprocess, which reads its pipe and writes no log of its own: its stderr stays
   as it is. Every other run, whatever its stderr is, writes the log. */
static inline int hos_log_gate(DWORD err_kind, int prepare_only) {
    return err_kind == FILE_TYPE_UNKNOWN || !prepare_only;
}

/* Whether the stderr the game was started with gets a copy of each log line: any it was given (none: nothing to copy to) */
static inline int hos_log_tee_wanted(DWORD err_kind) {
    return err_kind != FILE_TYPE_UNKNOWN;
}
