/* (longshot) The profile's mods/ and profile.json watched by the system's change notices: host/mod_watch.h has the rules. */
#if !defined(_WIN32) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "mod_watch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int mod_watch_hidden(const char *rel) {
    for (const char *p = rel; p && *p;) {
        const char *end = strchr(p, '/');
        const size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n && (p[0] == '.' || (n == 12 && !memcmp(p, "node_modules", 12)))) return 1;
        p = end ? end + 1 : NULL;
    }
    return 0;
}

/* the last name of a path ('/' or '\' between) */
static const char *base_of(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') b = p + 1;
    return b;
}

#if defined(_WIN32)
/* ---- Windows: ReadDirectoryChangesW, overlapped, on the root's tree (one handle) and on the list's folder ---- */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#define NOTICE_BYTES (64u << 10)   /* (a buffer of notices; over a network share no more than 64 KiB is taken) */

typedef struct {
    HANDLE dir;
    OVERLAPPED ov;
    DWORD *buf;                    /* (DWORD-aligned, as the call asks) */
    int tree;
    DWORD filter;
} Dir;

struct ModWatch {
    Dir root, list;
    HANDLE wake;
    wchar_t list_name[260];
    char root_path[1024];
    wchar_t root_name[260];
    int root_waits;    /* (the root is not there: root is its parent's folder, watched alone for the root's name) */
    ModWatchStats st;
};

static wchar_t *wide(const char *s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? (wchar_t *)malloc(sizeof *w * (size_t)n) : NULL;
    if (w && !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) free(w), w = NULL;
    return w;
}

static int dir_arm(Dir *d) {
    ResetEvent(d->ov.hEvent);
    return ReadDirectoryChangesW(d->dir, d->buf, NOTICE_BYTES, d->tree, d->filter, NULL, &d->ov, NULL) != 0;
}

static DWORD open_error;   /* (dir_open's last refusal: whether the folder is missing, or refused) */
static int dir_open(Dir *d, const char *path, int tree) {
    memset(d, 0, sizeof *d);
    d->dir = INVALID_HANDLE_VALUE;
    open_error = ERROR_OUTOFMEMORY;
    /* (a drive's path past MAX_PATH: its \\?\ form, '\' between its parts, which Windows takes at any length) */
    char longer[1100];
    const size_t n = strlen(path);
    if (n >= 240 && n + 5 < sizeof longer && path[1] == ':' && (path[2] == '\\' || path[2] == '/')) {
        snprintf(longer, sizeof longer, "\\\\?\\%s", path);
        for (char *c = longer; *c; c++)
            if (*c == '/') *c = '\\';
        path = longer;
    }
    wchar_t *w = wide(path);
    if (!w) return 0;
    d->dir = CreateFileW(w, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                         FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    open_error = d->dir == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    free(w);
    if (d->dir == INVALID_HANDLE_VALUE) return 0;
    d->tree = tree;
    d->filter = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE |
                FILE_NOTIFY_CHANGE_LAST_WRITE;
    d->ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    d->buf = (DWORD *)malloc(NOTICE_BYTES);
    if (!d->ov.hEvent || !d->buf || !dir_arm(d)) {
        if (d->ov.hEvent) CloseHandle(d->ov.hEvent);
        free(d->buf);
        CloseHandle(d->dir);
        memset(d, 0, sizeof *d);
        d->dir = INVALID_HANDLE_VALUE;
        return 0;
    }
    return 1;
}

static void dir_close(Dir *d) {
    if (d->dir == INVALID_HANDLE_VALUE || !d->dir) return;
    CancelIoEx(d->dir, &d->ov);
    DWORD got;
    GetOverlappedResult(d->dir, &d->ov, &got, TRUE);
    CloseHandle(d->ov.hEvent);
    CloseHandle(d->dir);
    free(d->buf);
    d->dir = INVALID_HANDLE_VALUE;
}

ModWatch *mod_watch_open(const char *root, const char *list_file, int max_dirs, int force_poll) {
    (void)max_dirs;
    ModWatch *w = (ModWatch *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->root.dir = w->list.dir = INVALID_HANDLE_VALUE;
    w->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!w->wake) {
        free(w);
        return NULL;
    }
    if (!force_poll && root) snprintf(w->root_path, sizeof w->root_path, "%s", root);
    if (!force_poll && root && dir_open(&w->root, root, 1)) {
        w->st.root_notify = 1, w->st.dirs = 1;
    } else if (!force_poll && root && (open_error == ERROR_FILE_NOT_FOUND || open_error == ERROR_PATH_NOT_FOUND)) {
        /* (no mods folder yet: its parent watched for it to be made. Refused another way (access, a lock): not watched,
           root_notify 0, so the caller scans it) */
        char parent[1024];
        snprintf(parent, sizeof parent, "%s", root);
        size_t n = strlen(parent);
        while (n > 1 && (parent[n - 1] == '/' || parent[n - 1] == '\\')) parent[--n] = 0;
        const char *b = base_of(parent);
        wchar_t *name = wide(b);
        if (name && wcslen(name) < 260) wcscpy(w->root_name, name);
        free(name);
        snprintf(parent, sizeof parent, "%.*s", (int)(b - parent), w->root_path);
        if (!parent[0]) snprintf(parent, sizeof parent, ".");
        if (w->root_name[0] && dir_open(&w->root, parent, 0)) w->root_waits = 1, w->st.root_notify = 1, w->st.dirs = 1;
    }
    if (!force_poll && list_file) {
        char folder[1024];
        const char *b = base_of(list_file);
        snprintf(folder, sizeof folder, "%.*s", (int)(b - list_file), list_file);
        if (!folder[0]) snprintf(folder, sizeof folder, ".");
        wchar_t *name = wide(b);
        if (name && wcslen(name) < 260) wcscpy(w->list_name, name);
        free(name);
        if (w->list_name[0] && dir_open(&w->list, folder, 0)) w->st.list_notify = 1;
    }
    w->st.bytes = sizeof *w + (w->st.root_notify ? NOTICE_BYTES : 0) + (w->st.list_notify ? NOTICE_BYTES : 0);
    return w;
}

/* one buffer of notices handed out: names made UTF-8 and '/'-separated */
static int dir_take(ModWatch *w, Dir *d, int what, ModWatchFn *fn, void *user) {
    DWORD got = 0;
    int n = 0;
    if (!GetOverlappedResult(d->dir, &d->ov, &got, FALSE) || !got) {
        /* (0 bytes, or ERROR_NOTIFY_ENUM_DIR: more changed than the buffer held, the notices lost. The list's folder: the
           list may have changed) */
        if (what == MOD_WATCH_ROOT) w->st.overflows++;
        fn(user, what == MOD_WATCH_ROOT ? MOD_WATCH_OVERFLOW : MOD_WATCH_LIST, "");
        n = 1;
    } else {
        for (const BYTE *p = (const BYTE *)d->buf;;) {
            const FILE_NOTIFY_INFORMATION *f = (const FILE_NOTIFY_INFORMATION *)p;
            char rel[2048];
            const int len = WideCharToMultiByte(CP_UTF8, 0, f->FileName, (int)(f->FileNameLength / sizeof(WCHAR)), rel,
                                                (int)sizeof rel - 1, NULL, NULL);
            w->st.notices++;
            if (len > 0) {
                rel[len] = 0;
                for (char *c = rel; *c; c++)
                    if (*c == '\\') *c = '/';
                if (what == MOD_WATCH_ROOT && w->root_waits) {   /* (the parent's: the root made, or moved in?) */
                    const size_t ln = wcslen(w->root_name);
                    if (f->FileNameLength / sizeof(WCHAR) == ln &&
                        CompareStringOrdinal(f->FileName, (int)ln, w->root_name, (int)ln, TRUE) == CSTR_EQUAL) {
                        dir_close(d);
                        w->root_waits = 0;
                        if (dir_open(d, w->root_path, 1)) fn(user, MOD_WATCH_ROOT, "");
                        else w->st.root_notify = 0, w->st.dirs = 0, fn(user, MOD_WATCH_OVERFLOW, "");
                        return n + 1;
                    }
                } else if (what == MOD_WATCH_LIST) {
                    const size_t ln = wcslen(w->list_name);
                    if (f->FileNameLength / sizeof(WCHAR) == ln &&
                        CompareStringOrdinal(f->FileName, (int)ln, w->list_name, (int)ln, TRUE) == CSTR_EQUAL)
                        fn(user, MOD_WATCH_LIST, rel), n++;
                } else if (!mod_watch_hidden(rel)) {
                    fn(user, MOD_WATCH_ROOT, rel), n++;
                }
            } else if (what == MOD_WATCH_ROOT && !w->root_waits) {
                /* (a name too long for rel (2047 bytes of UTF-8 or more): a change not told by name, so everything is
                   looked at again rather than the change missed) */
                w->st.overflows++;
                fn(user, MOD_WATCH_OVERFLOW, ""), n++;
            } else if (what == MOD_WATCH_LIST) {
                fn(user, MOD_WATCH_LIST, ""), n++;   /* (the list's folder: the list may be what changed) */
            }
            if (!f->NextEntryOffset) break;
            p += f->NextEntryOffset;
        }
    }
    if (!dir_arm(d)) {   /* (the folder went: no more notices from it; the caller walks it) */
        dir_close(d);
        if (what == MOD_WATCH_ROOT) w->st.root_notify = 0, w->st.dirs = 0;
        else w->st.list_notify = 0;
        fn(user, what == MOD_WATCH_ROOT ? MOD_WATCH_OVERFLOW : MOD_WATCH_LIST, "");
        n++;
    }
    return n;
}

int mod_watch_wait(ModWatch *w, int timeout_ms, ModWatchFn *fn, void *user) {
    HANDLE h[3];
    int which[3], k = 0;
    h[k] = w->wake, which[k++] = -1;
    if (w->st.root_notify) h[k] = w->root.ov.hEvent, which[k++] = MOD_WATCH_ROOT;
    if (w->st.list_notify) h[k] = w->list.ov.hEvent, which[k++] = MOD_WATCH_LIST;
    const DWORD r = WaitForMultipleObjects((DWORD)k, h, FALSE, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    w->st.wakeups++;
    if (r < WAIT_OBJECT_0 || r >= WAIT_OBJECT_0 + (DWORD)k) return 0;
    const int at = which[r - WAIT_OBJECT_0];
    if (at < 0) return 0;
    int n = dir_take(w, at == MOD_WATCH_ROOT ? &w->root : &w->list, at, fn, user);
    /* (the other one, if it is ready too, without waiting) */
    if (at == MOD_WATCH_ROOT && w->st.list_notify && WaitForSingleObject(w->list.ov.hEvent, 0) == WAIT_OBJECT_0)
        n += dir_take(w, &w->list, MOD_WATCH_LIST, fn, user);
    return n;
}

void mod_watch_wake(ModWatch *w) { SetEvent(w->wake); }

void mod_watch_close(ModWatch *w) {
    if (!w) return;
    dir_close(&w->root);
    dir_close(&w->list);
    CloseHandle(w->wake);
    free(w);
}

#elif defined(__linux__)
/* ---- Linux: inotify, one watch a folder of the root's tree (and one on the list's folder), and an eventfd to wake ---- */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT_MASK (IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB | IN_DELETE_SELF | \
                   IN_MOVE_SELF | IN_ONLYDIR | IN_DONT_FOLLOW)
#define LIST_MASK (IN_CLOSE_WRITE | IN_CREATE | IN_DELETE | IN_MOVED_TO | IN_MOVED_FROM | IN_ATTRIB | IN_ONLYDIR)
#define WALK_DEPTH 24

typedef struct { int wd; char *rel; } Wd;   /* (by wd, which grows: kept in order, found by halving) */

struct ModWatch {
    int fd, wake;
    char root[1024];
    char list_name[256];
    int list_wd;
    int parent_wd;        /* (the root is not there: its parent's watch, for the root's name; -1 none). The game folder holds
                             both mods/ and profile.json (a profile's): then the parent is the list's folder, and inotify gives the
                             one folder one watch, so parent_wd is list_wd. Each is added with IN_MASK_ADD (neither takes
                             the other's events away), each notice is looked at for both, and neither role takes off a
                             watch the other still has (rm_watch) */
    char root_name[256];
    Wd *wds;
    int nwds, capwds;
    int max_dirs;
    size_t rel_bytes;
    ModWatchStats st;
    char buf[64 << 10] __attribute__((aligned(__alignof__(struct inotify_event))));
};

/* a watch of the root's (or the parent's) taken off, unless the list's folder is that folder: its one watch is the list's too */
static void rm_watch(ModWatch *w, int wd) {
    if (wd != w->list_wd) inotify_rm_watch(w->fd, wd);
}

static int wd_find(const ModWatch *w, int wd) {
    int lo = 0, hi = w->nwds - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        if (w->wds[mid].wd == wd) return mid;
        if (w->wds[mid].wd < wd) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

static void wd_drop(ModWatch *w, int at) {
    w->rel_bytes -= strlen(w->wds[at].rel) + 1;
    free(w->wds[at].rel);
    memmove(&w->wds[at], &w->wds[at + 1], sizeof *w->wds * (size_t)(w->nwds - at - 1));
    w->nwds--;
    w->st.dirs = w->nwds;
}

/* (all of the root's watches off: the root is walked from now on) */
static void root_off(ModWatch *w) {
    for (int i = 0; i < w->nwds; i++) {
        rm_watch(w, w->wds[i].wd);
        free(w->wds[i].rel);
    }
    w->nwds = 0, w->rel_bytes = 0;
    w->st.dirs = 0, w->st.root_notify = 0;
}

/* rel (under the root) watched; 1, or 0 when it cannot be (past max_dirs: the root is then walked instead) */
static int add_one(ModWatch *w, const char *rel) {
    if (w->nwds >= w->max_dirs) return 0;
    char path[2100];
    if (snprintf(path, sizeof path, "%s%s%s", w->root, *rel ? "/" : "", rel) >= (int)sizeof path) return 1;   /* (too long:
                                                                                                                   left out) */
    /* (the root itself may be a link to the folder: followed; a link under it never is) */
    const int wd = inotify_add_watch(w->fd, path, *rel ? ROOT_MASK : ROOT_MASK & ~(uint32_t)IN_DONT_FOLLOW);
    if (wd < 0) return errno != ENOSPC && errno != ENOMEM;   /* (gone already, not a folder: nothing to watch; out of
                                                                 watches: walked instead) */
    int at = wd_find(w, wd);
    if (at >= 0) {   /* (the same folder again, a second name for it: the newer name) */
        w->rel_bytes -= strlen(w->wds[at].rel) + 1;
        free(w->wds[at].rel);
    } else {
        if (w->nwds == w->capwds) {
            const int cap = w->capwds ? w->capwds * 2 : 64;
            Wd *g = (Wd *)realloc(w->wds, sizeof *g * (size_t)cap);
            if (!g) {
                rm_watch(w, wd);
                return 0;
            }
            w->wds = g, w->capwds = cap;
        }
        at = w->nwds;
        while (at > 0 && w->wds[at - 1].wd > wd) at--;
        memmove(&w->wds[at + 1], &w->wds[at], sizeof *w->wds * (size_t)(w->nwds - at));
        w->nwds++;
    }
    w->wds[at].wd = wd;
    w->wds[at].rel = strdup(rel);
    if (!w->wds[at].rel) w->wds[at].rel = strdup("");
    w->rel_bytes += strlen(w->wds[at].rel) + 1;
    w->st.dirs = w->nwds;
    return 1;
}

/* rel and every folder under it watched (not '.' names, node_modules or links); 0 when past max_dirs */
static int add_tree(ModWatch *w, const char *rel, int depth) {
    if (!add_one(w, rel)) return 0;
    if (depth >= WALK_DEPTH) return 1;
    char path[2100];
    if (snprintf(path, sizeof path, "%s%s%s", w->root, *rel ? "/" : "", rel) >= (int)sizeof path) return 1;
    DIR *d = opendir(path);
    if (!d) return 1;
    int ok = 1;
    for (struct dirent *e; ok && (e = readdir(d));) {
        const char *n = e->d_name;
        if (n[0] == '.' || !strcmp(n, "node_modules")) continue;
        int dir = e->d_type == DT_DIR;
        if (e->d_type == DT_UNKNOWN) {
            struct stat st;
            char full[2400];
            snprintf(full, sizeof full, "%s/%s", path, n);
            dir = !lstat(full, &st) && S_ISDIR(st.st_mode);
        }
        if (!dir) continue;
        char sub[2100];
        if (snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", n) >= (int)sizeof sub) continue;
        ok = add_tree(w, sub, depth + 1);
    }
    closedir(d);
    return ok;
}

/* the watches of rel and what is under it taken off (a folder moved away: its watches follow it elsewhere) */
static void drop_tree(ModWatch *w, const char *rel) {
    const size_t n = strlen(rel);
    for (int i = w->nwds - 1; i >= 0; i--) {
        const char *r = w->wds[i].rel;
        if (!strncmp(r, rel, n) && (r[n] == 0 || r[n] == '/')) {
            rm_watch(w, w->wds[i].wd);
            wd_drop(w, i);
        }
    }
}

/* (no root yet) its parent watched for it: 1 when it is */
static int wait_root(ModWatch *w) {
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", w->root);
    const char *b = base_of(parent);
    snprintf(w->root_name, sizeof w->root_name, "%.255s", b);
    parent[b - parent] = 0;
    if (!parent[0]) snprintf(parent, sizeof parent, ".");
    w->parent_wd = w->root_name[0] ? inotify_add_watch(w->fd, parent, IN_CREATE | IN_MOVED_TO | IN_ONLYDIR | IN_MASK_ADD) : -1;
    w->st.root_notify = w->parent_wd >= 0;
    return w->parent_wd >= 0;
}

ModWatch *mod_watch_open(const char *root, const char *list_file, int max_dirs, int force_poll) {
    ModWatch *w = (ModWatch *)calloc(1, sizeof *w);
    if (!w) return NULL;
    w->list_wd = w->parent_wd = -1;
    w->max_dirs = max_dirs > 0 ? max_dirs : 1;
    w->wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    w->fd = force_poll ? -1 : inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (w->fd >= 0 && root) {
        snprintf(w->root, sizeof w->root, "%s", root);
        for (char *c = w->root; *c; c++)
            if (*c == '\\') *c = '/';
        size_t n = strlen(w->root);
        while (n > 1 && w->root[n - 1] == '/') w->root[--n] = 0;
        w->st.root_notify = 1;
        if (!add_tree(w, "", 0)) root_off(w);   /* (past max_dirs: walked instead) */
        else if (!w->nwds) root_off(w), wait_root(w);   /* (no mods folder yet: its parent watched for it to be made) */
    }
    if (w->fd >= 0 && list_file) {
        char folder[1024];
        const char *b = base_of(list_file);
        snprintf(folder, sizeof folder, "%.*s", (int)(b - list_file), list_file);
        if (!folder[0]) snprintf(folder, sizeof folder, ".");
        snprintf(w->list_name, sizeof w->list_name, "%s", b);
        /* (IN_MASK_ADD: the parent's watch, when the mods folder is not there and this is its parent, keeps its events) */
        w->list_wd = w->list_name[0] ? inotify_add_watch(w->fd, folder, LIST_MASK | IN_MASK_ADD) : -1;
        w->st.list_notify = w->list_wd >= 0;
    }
    return w;
}

int mod_watch_wait(ModWatch *w, int timeout_ms, ModWatchFn *fn, void *user) {
    struct pollfd p[2] = {{w->wake, POLLIN, 0}, {w->fd, POLLIN, 0}};
    const int np = w->fd >= 0 && (w->st.root_notify || w->st.list_notify) ? 2 : 1;
    const int r = poll(p, (nfds_t)np, timeout_ms < 0 ? -1 : timeout_ms);
    w->st.wakeups++;
    if (r <= 0) return 0;
    if (p[0].revents & POLLIN) {
        uint64_t v;
        if (read(w->wake, &v, sizeof v) < 0) {}
    }
    if (np < 2 || !(p[1].revents & POLLIN)) return 0;
    int told = 0;
    for (;;) {
        const ssize_t got = read(w->fd, w->buf, sizeof w->buf);
        if (got <= 0) break;
        for (char *at = w->buf; at < w->buf + got;) {
            const struct inotify_event *e = (const struct inotify_event *)at;
            at += sizeof *e + e->len;
            w->st.notices++;
            if (e->mask & IN_Q_OVERFLOW) {
                w->st.overflows++;
                fn(user, MOD_WATCH_OVERFLOW, ""), told++;
                continue;
            }
            /* (one watch may be the parent's and the list's at once: each role looks at the notice) */
            const int as_parent = w->parent_wd >= 0 && e->wd == w->parent_wd, as_list = w->list_wd >= 0 && e->wd == w->list_wd;
            if (as_parent && (e->mask & IN_IGNORED)) {   /* (the parent went: the root is walked) */
                w->parent_wd = -1, w->st.root_notify = 0;
                fn(user, MOD_WATCH_OVERFLOW, ""), told++;
            } else if (as_parent && (e->mask & (IN_CREATE | IN_MOVED_TO)) && (e->mask & IN_ISDIR) && e->len &&
                       !strcmp(e->name, w->root_name)) {   /* (the root made, or moved in: only those, as a watch shared with
                                                              the list's also hears the root deleted or moved away) */
                rm_watch(w, w->parent_wd);
                w->parent_wd = -1;
                w->st.root_notify = 1;
                if (add_tree(w, "", 0) && w->nwds) fn(user, MOD_WATCH_ROOT, ""), told++;
                else root_off(w), fn(user, MOD_WATCH_OVERFLOW, ""), told++;
            }
            if (as_list) {
                if (e->mask & IN_IGNORED) w->list_wd = -1, w->st.list_notify = 0;   /* (its folder went: walked) */
                if (e->len && !strcmp(e->name, w->list_name)) fn(user, MOD_WATCH_LIST, e->name), told++;
                else if (e->mask & IN_IGNORED) fn(user, MOD_WATCH_LIST, w->list_name), told++;
            }
            if (as_parent || (as_list && wd_find(w, e->wd) < 0)) continue;   /* (the list in a folder of the root's: both) */
            const int k = wd_find(w, e->wd);
            if (k < 0) continue;
            if (e->mask & IN_IGNORED) {   /* (its folder deleted, or moved away and dropped: its watch is gone) */
                const int root = !w->wds[k].rel[0];
                wd_drop(w, k);
                if (root) {   /* (the mods folder deleted: watched for again from its parent) */
                    root_off(w);
                    wait_root(w);
                    fn(user, MOD_WATCH_OVERFLOW, ""), told++;
                }
                continue;
            }
            if (!e->len) continue;   /* (the folder's own: told by its parent, as a name in it) */
            char rel[2100];
            if (snprintf(rel, sizeof rel, "%s%s%s", w->wds[k].rel, w->wds[k].rel[0] ? "/" : "", e->name) >= (int)sizeof rel) {
                fn(user, MOD_WATCH_OVERFLOW, ""), told++;   /* (a path too long to tell: everything looked at again) */
                continue;
            }
            if (mod_watch_hidden(rel)) continue;
            if (e->mask & IN_ISDIR) {
                if (e->mask & IN_MOVED_FROM) drop_tree(w, rel);
                if (e->mask & (IN_CREATE | IN_MOVED_TO)) {
                    if (!add_tree(w, rel, 1)) {   /* (past max_dirs now: the root is walked from here on) */
                        root_off(w);
                        fn(user, MOD_WATCH_OVERFLOW, ""), told++;
                        break;
                    }
                }
            }
            fn(user, MOD_WATCH_ROOT, rel), told++;
        }
    }
    return told;
}

void mod_watch_wake(ModWatch *w) {
    const uint64_t one = 1;
    if (w->wake >= 0 && write(w->wake, &one, sizeof one) < 0) {}
}

void mod_watch_close(ModWatch *w) {
    if (!w) return;
    for (int i = 0; i < w->nwds; i++) free(w->wds[i].rel);
    free(w->wds);
    if (w->fd >= 0) close(w->fd);
    if (w->wake >= 0) close(w->wake);
    free(w);
}

#else
/* ---- elsewhere: no notices; the caller walks (a wait is a sleep a wake ends) ---- */
#include <pthread.h>
#include <time.h>
#include <errno.h>
struct ModWatch {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int woken;
    ModWatchStats st;
};
ModWatch *mod_watch_open(const char *root, const char *list_file, int max_dirs, int force_poll) {
    (void)root, (void)list_file, (void)max_dirs, (void)force_poll;
    ModWatch *w = (ModWatch *)calloc(1, sizeof *w);
    if (!w) return NULL;
    pthread_mutex_init(&w->lock, NULL);
    pthread_cond_init(&w->cond, NULL);
    return w;
}
int mod_watch_wait(ModWatch *w, int timeout_ms, ModWatchFn *fn, void *user) {
    (void)fn, (void)user;
    pthread_mutex_lock(&w->lock);
    if (!w->woken) {
        if (timeout_ms < 0) {
            pthread_cond_wait(&w->cond, &w->lock);
        } else {
            struct timespec t;
            clock_gettime(CLOCK_REALTIME, &t);
            t.tv_sec += timeout_ms / 1000, t.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
            if (t.tv_nsec >= 1000000000L) t.tv_sec++, t.tv_nsec -= 1000000000L;
            pthread_cond_timedwait(&w->cond, &w->lock, &t);
        }
    }
    w->woken = 0;
    w->st.wakeups++;
    pthread_mutex_unlock(&w->lock);
    return 0;
}
void mod_watch_wake(ModWatch *w) {
    pthread_mutex_lock(&w->lock);
    w->woken = 1;
    pthread_cond_signal(&w->cond);
    pthread_mutex_unlock(&w->lock);
}
void mod_watch_close(ModWatch *w) {
    if (!w) return;
    pthread_mutex_destroy(&w->lock);
    pthread_cond_destroy(&w->cond);
    free(w);
}
#endif

/* ---- the walk, a file's numbers and the thread ---- */

#define HASH_DEPTH 12

static void mix(uint64_t *h, const void *p, size_t n) {
    for (size_t i = 0; i < n; i++) *h = (*h ^ ((const unsigned char *)p)[i]) * 0x100000001b3ULL;
}
static uint64_t entry_hash(const char *sub, uint64_t size, uint64_t mtime) {
    uint64_t e = 0xcbf29ce484222325ULL;
    mix(&e, sub, strlen(sub) + 1);
    mix(&e, &size, sizeof size);
    mix(&e, &mtime, sizeof mtime);
    return e;
}
static int skipped(const char *n, int depth, const char *entry_top) {
    return n[0] == '.' || !strcmp(n, "node_modules") ||
           (!depth && entry_top && strcmp(n, entry_top) && (!strcmp(n, "src") || !strcmp(n, "test")));
}

#if defined(_WIN32)
static void hash_walk(const char *dir, const char *rel, int depth, uint64_t *h, int *files, const char *entry_top, int limit) {
    if (depth > HASH_DEPTH || *files >= limit) return;
    char pattern[1200];
    if (snprintf(pattern, sizeof pattern, "%s\\*", dir) >= (int)sizeof pattern) return;
    for (char *p = pattern; *p; p++)
        if (*p == '/') *p = '\\';
    wchar_t *w = wide(pattern);
    if (!w) return;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW(w, &fd);
    free(w);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        char n[600];
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, fd.cFileName, -1, n, sizeof n, NULL, NULL)) continue;
        if (!strcmp(n, ".") || !strcmp(n, "..") || skipped(n, depth, entry_top)) continue;
        char path[1200], sub[700];
        if (snprintf(path, sizeof path, "%s/%s", dir, n) >= (int)sizeof path ||
            snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", n) >= (int)sizeof sub)
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            hash_walk(path, sub, depth + 1, h, files, entry_top, limit);
            continue;
        }
        *h += entry_hash(sub, (uint64_t)fd.nFileSizeHigh << 32 | fd.nFileSizeLow,
                         (uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32 | fd.ftLastWriteTime.dwLowDateTime);
        ++*files;
    } while (*files < limit && FindNextFileW(f, &fd));
    FindClose(f);
}

uint64_t mod_watch_file_sig(const char *path) {
    wchar_t *w = wide(path);
    WIN32_FILE_ATTRIBUTE_DATA a;
    const int ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &a);
    free(w);
    if (!ok) return 0;
    return entry_hash("", (uint64_t)a.nFileSizeHigh << 32 | a.nFileSizeLow,
                      (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) | 1;
}

typedef struct { void (*fn)(void *); void *arg; wchar_t name[64]; } Start;
static DWORD WINAPI thread_main(void *p) {
    Start s = *(Start *)p;
    free(p);
    SetThreadDescription(GetCurrentThread(), s.name);
    s.fn(s.arg);
    return 0;
}
int mod_watch_thread_stack(void (*fn)(void *), void *arg, const char *name, size_t stack) {
    Start *s = (Start *)calloc(1, sizeof *s);
    if (!s) return 0;
    s->fn = fn, s->arg = arg;
    MultiByteToWideChar(CP_UTF8, 0, name, -1, s->name, 63);
    HANDLE t = CreateThread(NULL, stack, thread_main, s, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) {
        free(s);
        return 0;
    }
    CloseHandle(t);
    return 1;
}
#else
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
static void hash_walk(const char *dir, const char *rel, int depth, uint64_t *h, int *files, const char *entry_top, int limit) {
    if (depth > HASH_DEPTH || *files >= limit) return;
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; *files < limit && (e = readdir(d));) {
        const char *n = e->d_name;
        if (!strcmp(n, ".") || !strcmp(n, "..") || skipped(n, depth, entry_top)) continue;
        char path[1200], sub[700];
        if (snprintf(path, sizeof path, "%s/%s", dir, n) >= (int)sizeof path ||
            snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", n) >= (int)sizeof sub)
            continue;
        struct stat st;
        if (lstat(path, &st) || S_ISLNK(st.st_mode)) continue;
        if (S_ISDIR(st.st_mode)) {
            hash_walk(path, sub, depth + 1, h, files, entry_top, limit);
            continue;
        }
        *h += entry_hash(sub, (uint64_t)st.st_size, (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec);
        ++*files;
    }
    closedir(d);
}

uint64_t mod_watch_file_sig(const char *path) {
    struct stat st;
    if (stat(path, &st)) return 0;
    return entry_hash("", (uint64_t)st.st_size, (uint64_t)st.st_mtim.tv_sec * 1000000000ull + (uint64_t)st.st_mtim.tv_nsec) | 1;
}

typedef struct { void (*fn)(void *); void *arg; char name[16]; } Start;
static void *thread_main(void *p) {
    Start s = *(Start *)p;
    free(p);
#ifdef __linux__
    pthread_setname_np(pthread_self(), s.name);
#endif
    s.fn(s.arg);
    return NULL;
}
int mod_watch_thread_stack(void (*fn)(void *), void *arg, const char *name, size_t stack) {
    Start *s = (Start *)calloc(1, sizeof *s);
    if (!s) return 0;
    s->fn = fn, s->arg = arg;
    snprintf(s->name, sizeof s->name, "%s", name);   /* (15 bytes and the NUL: Linux's limit) */
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, stack);
    pthread_t t;
    const int ok = !pthread_create(&t, &at, thread_main, s);
    pthread_attr_destroy(&at);
    if (!ok) {
        free(s);
        return 0;
    }
    pthread_detach(t);
    return 1;
}
#endif

int mod_watch_thread(void (*fn)(void *), void *arg, const char *name) {
    return mod_watch_thread_stack(fn, arg, name, 256u << 10);
}

uint64_t mod_watch_hash(const char *dir, const char *entry_top, int limit) {
    uint64_t h = 0;
    int files = 0;
    hash_walk(dir, "", 0, &h, &files, entry_top, limit);
    return h;
}

void mod_watch_stats(const ModWatch *w, ModWatchStats *out) {
    memset(out, 0, sizeof *out);
    if (!w) return;
    *out = w->st;
#if defined(__linux__) && !defined(_WIN32)
    out->bytes = sizeof *w + sizeof *w->wds * (size_t)w->capwds + w->rel_bytes;
#endif
}
