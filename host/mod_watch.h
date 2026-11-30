/* (longshot) The profile's mods/ and profile.json watched by the system's change notices, for hot reload (Modding API spec 7.6;
   the game side's api::watch, game/crates/api/src/watch.rs, is what reacts): inotify on Linux, ReadDirectoryChangesW on
   Windows. Game-free: no thread of its own (the caller's waits in mod_watch_wait), nothing of the game's. game_host.h
   re-exports it; game/crates/host-sys binds it as host_sys::watch.

   - The root (the profile's mods/) is watched whole: on Windows one handle for the tree (bWatchSubtree); on Linux one inotify
     watch a folder, added for every folder under it at the open and for each folder that appears later (made, or moved
     in), taken off a folder moved away. Folders and files whose names start with '.' are neither watched nor told (the
     launcher stages a mod in mods/.adding-<n>/ and moves it into place at the end: the move is the one notice), and
     neither are node_modules folders (a script mod's build tools; the game loads what is built).
   - The list (the profile's profile.json): its folder watched alone (not what is in its folders), notices of
     other names in it dropped here.
   - A notice is what changed (a file written and closed, made, deleted, moved, its times), never its bytes: the caller
     waits until the folder has been quiet, then looks.
   - Lost notices (inotify's queue overflowed; Windows' buffer did) are told as MOD_WATCH_OVERFLOW: the caller looks at
     everything again, once.
   - Where notices cannot be had (no inotify, more folders than max_dirs, a folder the system or a sandbox does not let
     us watch, force_poll) the root or the list is not watched (stats: root_notify, list_notify 0) and the caller walks
     it now and then instead (api::watch, every 2 s).
   Nothing is read or held with nothing to watch: no thread, no handle, no memory past the struct. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ModWatch ModWatch;

enum {
    MOD_WATCH_ROOT,       /* rel: what changed under the root, '/' between names ("" the root itself) */
    MOD_WATCH_LIST,       /* the list file changed (made, written, moved over, deleted); rel its name */
    MOD_WATCH_OVERFLOW,   /* notices were lost: look at everything again; rel "" */
};
typedef void ModWatchFn(void *user, int what, const char *rel);

typedef struct ModWatchStats {
    int root_notify;     /* the root is watched by notices (else the caller walks it) */
    int list_notify;      /* the list's folder is */
    int dirs;             /* folders the system watches for us (Linux: inotify watches; Windows: 1 for the tree) */
    int overflows;        /* times notices were lost */
    int64_t notices;      /* notices read (before the '.' and node_modules filter) */
    int64_t wakeups;      /* returns from the system's wait (notices, a wake, a timeout) */
    size_t bytes;         /* the memory this holds (its tables and buffers) */
} ModWatchStats;

/* Watches root (a folder, UTF-8, '/' or '\' between) and list_file (UTF-8; NULL none). max_dirs: the most folders watched
   one by one (Linux), past which the root is walked instead; force_poll: no notices at all (the A/B, the tests). NULL only
   when out of memory: a root or list that cannot be watched is said by mod_watch_stats */
ModWatch *mod_watch_open(const char *root, const char *list_file, int max_dirs, int force_poll);
/* Waits up to timeout_ms (-1: until a notice or mod_watch_wake) and hands each notice to fn, on this thread. Returns how many
   notices were handed (0: the time ran out, or a wake) */
int mod_watch_wait(ModWatch *w, int timeout_ms, ModWatchFn *fn, void *user);
/* Any thread: the wait that runs (or the next) returns at once */
void mod_watch_wake(ModWatch *w);
void mod_watch_stats(const ModWatch *w, ModWatchStats *out);
void mod_watch_close(ModWatch *w);

/* 1 when a path under the root is one no notice is told for: a name in it starts with '.', or is node_modules */
int mod_watch_hidden(const char *rel);

/* ---- what the watching thread needs besides the notices, UTF-8 paths throughout (the W functions on Windows) ---- */

/* A folder's files as one number: each file's path under it, size and time of writing, in any order (an entry's own hash
   is added). Not '.' names or node_modules; with entry_top non-NULL, not src or test at the top either unless it is
   entry_top (a script mod's: the game loads what is built). At most limit files, 12 folders deep, never through a link */
uint64_t mod_watch_hash(const char *dir, const char *entry_top, int limit);
/* A file's size and time of writing as one number, 0 when it is not there */
uint64_t mod_watch_file_sig(const char *path);
/* fn(arg) on a thread of its own named name (a 256 KiB stack): 1 when it was made */
int mod_watch_thread(void (*fn)(void *), void *arg, const char *name);
/* The same with a stack of stack bytes (reserved: its pages are taken only as the thread reaches them) */
int mod_watch_thread_stack(void (*fn)(void *), void *arg, const char *name, size_t stack);

#ifdef __cplusplus
}
#endif
