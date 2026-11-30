/* (longshot) What the game's side of the Windows process sandbox decides, as plain C with no system call (host/sandbox_windows.c
   applies it; docs/dev/reference/sandbox.md#windows says what it means for a player): whether this start runs here, is refused
   or is already confined, the path form the game's file layer asks the builder in (game/crates/longshot-game builder_link files.rs), and what the
   builder hands the confined game (the .nup's handle, the needs list, the note). The plan itself (which folders and files
   the container is given, and how) and the record of its grants are the builder's: build_core::sandbox_windows::plan,
   ported one for one from what was here. tests/test_sandbox_windows.py builds this header alone on the host.

   Paths here are UTF-8, as the game's are, with '\' as the separator ('/' is taken for one and made '\'). A path taken
   is absolute: a drive's ("C:\..."). A UNC path (\\server\share) is refused: a capability-free AppContainer has no way to
   the network, and so none to a share. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "sandbox_plan.h"   /* (sbx_mode_of, sbx_should_confine: the same rule as Linux) */

/* ---- what this start is ----
   in_container: this process already runs in an AppContainer (the token says so: TokenIsAppContainer); prepare_only: the
   builder's --prepare-shaders, which runs no game. The builder starts the confined game in its container
   (build_core::sandbox_windows), never the game itself */
enum {
    SBXW_RUN = 0,        /* go on here, unconfined (HOS_SANDBOX=0, the builder's preparation) */
    SBXW_REFUSE = 1,     /* to be confined and not in the container: not started by the builder, so it does not start */
    SBXW_INSIDE = 2,     /* already confined: started by the builder, or the Test Farm's own container */
};
static inline int sbxw_decide(int mode, int in_container, int prepare_only) {
    if (in_container) return SBXW_INSIDE;   /* (whatever HOS_SANDBOX says: a container cannot be left from inside) */
    if (prepare_only) return SBXW_RUN;
    return sbx_should_confine(mode) ? SBXW_REFUSE : SBXW_RUN;
}

/* ---- paths ---- */
#define SBXW_PATH_MAX 1024
/* p made the plan's form into out: '/' made '\', a "\\?\" prefix dropped, no '\' at the end (but a drive's root "C:\"), the
   drive letter upper-cased. 1, or 0 when it is not a drive's absolute path, has a "." or ".." part, a ':' past the drive's
   (an alternate stream), a character Windows refuses in a name, or does not fit */
static inline int sbxw_path_norm(const char *p, char *out, size_t cap) {
    if (!p || !cap) return 0;
    if (!strncmp(p, "\\\\?\\", 4) || !strncmp(p, "//?/", 4)) p += 4;
    const size_t n = strlen(p);
    if (n < 3 || n >= cap || n >= SBXW_PATH_MAX) return 0;
    const char d = p[0];
    if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z')) || p[1] != ':' || (p[2] != '\\' && p[2] != '/')) return 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        char c = p[i] == '/' ? '\\' : p[i];
        const unsigned char u = (unsigned char)c;
        if (u < 0x20 || c == '"' || c == '<' || c == '>' || c == '|' || c == '*' || c == '?' || (c == ':' && i != 1)) return 0;
        if (c == '\\' && k && out[k - 1] == '\\') continue;   /* (a doubled separator is one) */
        out[k++] = c;
    }
    out[k] = 0;
    out[0] = (char)(d >= 'a' && d <= 'z' ? d - 32 : d);
    while (k > 3 && out[k - 1] == '\\') out[--k] = 0;
    /* (no "." or ".." part: what the plan grants is what it names) */
    for (size_t i = 2; i < k; i++) {
        if (out[i] != '\\') continue;
        const char *part = out + i + 1;
        const size_t m = strcspn(part, "\\");
        if ((m == 1 && part[0] == '.') || (m == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (m && (part[m - 1] == '.' || part[m - 1] == ' ')) return 0;   /* (Windows drops these: "a." is "a") */
    }
    return 1;
}
static inline char sbxw_fold(char c) { return (char)(c >= 'a' && c <= 'z' ? c - 32 : c); }
/* ---- what a grant allows (the builder's plan's names; build_core::files_rules' roots take them) ---- */
enum {
    SBXW_READ = 1,      /* a folder: read, list and run, inherited by what is in it */
    SBXW_WRITE = 2,     /* a folder: read, write, make and remove (modify), inherited by what is in it */
    SBXW_FILE_RW = 3,   /* one file: read and write in place, nothing beside it */
    SBXW_FILE_READ = 4, /* one file: read */
};
static inline const char *sbxw_access_name(int a) {
    return a == SBXW_READ ? "read" : a == SBXW_WRITE ? "write" : a == SBXW_FILE_RW ? "file-write" : a == SBXW_FILE_READ ? "file-read" : NULL;
}
static inline int sbxw_access_is_file(int a) { return a == SBXW_FILE_RW || a == SBXW_FILE_READ; }
/* ---- the confined game's environment, set by the builder ---- */
#define SBXW_NUP_HANDLE_ENV "LONGSHOT_NUP_HANDLE"       /* (the .nup's handle the builder opened: sbxw_handle_text) */
#define SBXW_NEEDS_ENV "LONGSHOT_SANDBOX_NEEDS"         /* (what the confined game must read, probed first: sbxw_needs_next) */

/* ---- what the confined side reads of LONGSHOT_SANDBOX_NOTE ----
   Lines of the log, each "sandbox: ...", at most SBXW_NOTE_MAX bytes: only lines that start so are logged (the variable
   is the builder's, but the log is the player's to read) */
#define SBXW_NOTE_MAX 6144u
static inline int sbxw_note_line_ok(const char *line, size_t n) {
    if (n < 10 || memcmp(line, "sandbox: ", 9)) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)line[i] < 0x20 || line[i] == 0x7f) return 0;
    return 1;
}


/* ---- the .nup's handle ----
   The builder opens the player's .nup read-only (as host/romfs_index.c romfs_os_open does: overlapped, sharing read
   and write) and the confined game inherits that handle (PROC_THREAD_ATTRIBUTE_HANDLE_LIST), its value in
   LONGSHOT_NUP_HANDLE as "0x" and hex digits. So the .nup is read whatever its ACL lets this user change: a .nup the player
   may read but not re-permission (error 5 at its grant) still plays confined. The index's own checks (the .nup's size and
   its TOC's SHA-256) still say whether it is the one the game was built from. A value that is not a handle's (0, a low bit
   set, more than 8 hex digits) is refused, and the game opens the .nup by its path as before */
static inline int sbxw_handle_text(uint64_t h, char *out, size_t cap) {
    if (!h || (h & 3) || h >> 32) return 0;
    const int n = snprintf(out, cap, "0x%llx", (unsigned long long)h);
    return n > 0 && (size_t)n < cap;
}
static inline int sbxw_handle_parse(const char *s, uint64_t *h) {
    if (!s || s[0] != '0' || (s[1] != 'x' && s[1] != 'X') || !s[2]) return 0;
    uint64_t v = 0;
    int digits = 0;
    for (const char *p = s + 2; *p; p++, digits++) {
        const char c = *p;
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0 || digits >= 8) return 0;
        v = v << 4 | (uint64_t)d;
    }
    if (!v || (v & 3)) return 0;
    *h = v;
    return 1;
}

/* ---- what the confined game must read, probed at its start ----
   LONGSHOT_SANDBOX_NEEDS: paths joined by '|' (a character no Windows name has), each a folder (listed) or a file (read).
   The confined game opens each before anything else; one it cannot ends it with SBXW_NEED_EXIT, the path on its stderr,
   and the builder says why it did not start (it never starts unconfined: HOS_SANDBOX=0 does that) */
#define SBXW_NEED_EXIT 72u
#define SBXW_NEEDS_MAX 8192u
/* the next path of list from *at into out: 1, 0 at the end (a path too long for out is skipped) */
static inline int sbxw_needs_next(const char *list, size_t *at, char *out, size_t cap) {
    while (list[*at]) {
        const char *p = list + *at;
        const size_t k = strcspn(p, "|");
        *at += k + (p[k] == '|');
        if (k && k < cap) {
            memcpy(out, p, k), out[k] = 0;
            return 1;
        }
    }
    return 0;
}
