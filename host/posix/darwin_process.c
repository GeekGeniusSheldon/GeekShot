/* SPDX-License-Identifier: GPL-3.0-or-later */
/* macOS 14.4 baseline: public dyld/libproc and the spawn extensions available since 10.7.
   In particular, pipe2 and Linux addclosefrom_np are not used. Setting CLOEXEC on a snapshot of /dev/fd
   is not enough: another thread can open a socket after the snapshot. CLOEXEC_DEFAULT closes that race. */
#if defined(__APPLE__)
#include "darwin_process.h"
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <libproc.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

int darwin_executable_path(char *out, size_t cap) {
    if (!out || !cap) return EINVAL;
    out[0] = 0;
    char path[PROC_PIDPATHINFO_MAXSIZE];
    if (proc_pidpath(getpid(), path, sizeof path) <= 0) {
        uint32_t n = sizeof path;
        if (_NSGetExecutablePath(path, &n)) return ENAMETOOLONG;
    }
    char resolved[PATH_MAX];
    const char *chosen = realpath(path, resolved) ? resolved : path;
    const size_t n = strlen(chosen);
    if (n >= cap) return ENAMETOOLONG;
    if (chosen[0] != '/') return ENOENT;
    memcpy(out, chosen, n + 1);
    return 0;
}

int darwin_spawn(pid_t *pid, const char *path, char *const argv[], char *const envp[], const int standard[3], int replace) {
    if (!path || !*path || !argv || !argv[0] || !envp || (!replace && !pid) || (replace && standard)) return EINVAL;
    if (pid) *pid = 0;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    int e = posix_spawnattr_init(&attr);
    if (e) return e;
    e = posix_spawn_file_actions_init(&actions);
    if (e) { posix_spawnattr_destroy(&attr); return e; }
    /* Unchanged stdio uses Darwin's explicit inherit action, including for SETEXEC. Only a child
       remap needs copies: its actions must not clobber a later source if 0, 1 or 2 was initially closed. */
    int source[3] = {-1, -1, -1};
    for (int i = 0; !e && i < 3; i++) {
        const int fd = standard ? standard[i] : i;
        if (fd < 0) continue;
        if (!standard) {
            if (fcntl(fd, F_GETFD) >= 0) e = posix_spawn_file_actions_addinherit_np(&actions, fd);
            else if (errno != EBADF) e = errno;
            continue;
        }
        source[i] = fcntl(fd, F_DUPFD_CLOEXEC, 3);
        if (source[i] < 0) {
            /* Each explicit source belongs to the caller and must stay open until this call returns. */
            e = errno;
        } else e = posix_spawn_file_actions_adddup2(&actions, source[i], i);
    }
    sigset_t mask, defaults;
    sigemptyset(&mask);
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    if (!e) e = posix_spawnattr_setsigmask(&attr, &mask);
    if (!e) e = posix_spawnattr_setsigdefault(&attr, &defaults);
    const short flags = POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF |
                        (replace ? POSIX_SPAWN_SETEXEC : 0);
    if (!e) e = posix_spawnattr_setflags(&attr, flags);
    if (!e) e = posix_spawnp(pid, path, &actions, &attr, argv, envp);
    if (e && pid) *pid = 0;
    for (int i = 0; i < 3; i++) if (source[i] >= 0) close(source[i]);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    return e;                       /* a successful SETEXEC never returns */
}
int darwin_pipe_cloexec(int fd[2]) {
    if (pipe(fd)) return errno;
    int e = 0;
    for (int i = 0; i < 2 && !e; i++) {
        const int flags = fcntl(fd[i], F_GETFD);
        if (flags < 0 || fcntl(fd[i], F_SETFD, flags | FD_CLOEXEC)) e = errno;
    }
    /* Darwin's per-descriptor suppression works for pipes too, without changing another thread's
       signal disposition or swallowing a SIGPIPE that was already pending in the caller. */
    if (!e && fcntl(fd[1], F_SETNOSIGPIPE, 1)) e = errno;
    if (e) { close(fd[0]); close(fd[1]); fd[0] = fd[1] = -1; }
    return e;
}
int darwin_wait_child(pid_t pid, int *status) {
    if (pid <= 0 || !status) return EINVAL;
    pid_t got;
    do { got = waitpid(pid, status, 0); } while (got < 0 && errno == EINTR);
    return got == pid ? 0 : errno;
}
static void *reap(void *arg) {
    const pid_t pid = *(pid_t *)arg;
    free(arg);
    int status;
    (void)darwin_wait_child(pid, &status);
    return NULL;
}
int darwin_reap_child(pid_t pid) {
    if (pid <= 0) return EINVAL;
    pid_t *arg = malloc(sizeof *arg);
    if (arg) {
        *arg = pid;
        pthread_attr_t attr;
        int e = pthread_attr_init(&attr);
        if (!e) {
            e = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
            pthread_t thread;
            if (!e) e = pthread_create(&thread, &attr, reap, arg);
            pthread_attr_destroy(&attr);
        }
        if (!e) return 0;
        free(arg);
    }
    int status;
    return darwin_wait_child(pid, &status);
}
int darwin_thread_attach(pthread_t th, uint64_t *tid, thread_t *port) {
    const int e = pthread_threadid_np(th, tid);
    if (e) return e;
    const thread_t p = pthread_mach_thread_np(th);
    if (!p || mach_port_mod_refs(mach_task_self(), p, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) return ESRCH;
    *port = p;
    return 0;
}

void darwin_thread_release(thread_t port) {
    if (port) mach_port_deallocate(mach_task_self(), port);
}

int darwin_thread_cpu(thread_t port, uint64_t *user_ns, uint64_t *kernel_ns) {
    thread_basic_info_data_t info;
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&info, &count) != KERN_SUCCESS) return ESRCH;
    *user_ns = (uint64_t)info.user_time.seconds * 1000000000ULL + (uint64_t)info.user_time.microseconds * 1000;
    *kernel_ns = (uint64_t)info.system_time.seconds * 1000000000ULL + (uint64_t)info.system_time.microseconds * 1000;
    return 0;
}

typedef struct LoadedModule {
    void *handle;
    unsigned refs;
    char path[PATH_MAX];
    struct LoadedModule *next;
} LoadedModule;
static pthread_mutex_t modules_mu = PTHREAD_MUTEX_INITIALIZER;
static LoadedModule *loaded_modules;

void *darwin_module_open(char *path, char *why, size_t why_cap) {
    why[0] = 0;
    char local[PATH_MAX];
    if (!strchr(path, '/') && !darwin_executable_path(local, sizeof local)) {
        char *base = strrchr(local, '/');
        const size_t prefix = (size_t)(base + 1 - local);
        if (prefix + strlen(path) < sizeof local) {
            strcpy(local + prefix, path);
            /* A broken packaged library must fail visibly, not silently load an installed version. */
            if (access(local, F_OK) == 0) strcpy(path, local);
        }
    }
    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char *error = dlerror();
        snprintf(why, why_cap, "%s", error && error[0] ? error : "dlopen failed");
        return NULL;
    }
    pthread_mutex_lock(&modules_mu);
    LoadedModule *m = loaded_modules;
    while (m && m->handle != handle) m = m->next;
    if (!m) {
        m = calloc(1, sizeof *m);
        if (m) {
            m->handle = handle;
            if (!realpath(path, m->path)) snprintf(m->path, sizeof m->path, "%s", path);
            m->next = loaded_modules;
            loaded_modules = m;
        }
    }
    if (m) m->refs++;
    pthread_mutex_unlock(&modules_mu);
    if (!m) {
        dlclose(handle);   /* constructors/destructors may call the loader: never under modules_mu */
        return NULL;
    }
    return handle;
}

int darwin_module_close(void *handle) {
    pthread_mutex_lock(&modules_mu);
    LoadedModule **at = &loaded_modules;
    while (*at && (*at)->handle != handle) at = &(*at)->next;
    const int known = *at != NULL;
    if (known && !--(*at)->refs) { LoadedModule *old = *at; *at = old->next; free(old); }
    pthread_mutex_unlock(&modules_mu);
    return known && dlclose(handle) == 0;
}

int darwin_module_path(void *m, char *path, size_t cap) {
    path[0] = 0;
    pthread_mutex_lock(&modules_mu);
    for (LoadedModule *it = loaded_modules; it; it = it->next)
        if (it->handle == m) { snprintf(path, cap, "%s", it->path); break; }
    pthread_mutex_unlock(&modules_mu);
    if (!path[0]) {
        Dl_info info;
        char resolved[PATH_MAX];
        if (dladdr(m, &info) && info.dli_fbase == m && info.dli_fname)
            snprintf(path, cap, "%s", realpath(info.dli_fname, resolved) ? resolved : info.dli_fname);
    }
    return path[0] != 0;
}
#endif
