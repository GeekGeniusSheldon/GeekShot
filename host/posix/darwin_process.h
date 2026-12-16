/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#if defined(__APPLE__)
#include <stddef.h>
#include <mach/mach_types.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Error-number results (zero is success); no truncated paths. */
int darwin_executable_path(char *out, size_t cap);
/* Only the listed standard descriptors survive. -1 leaves that descriptor closed; NULL preserves the
   currently open standard descriptors. The kernel closes all others, including descriptors created
   concurrently. replace requires standard == NULL and keeps the PID with unchanged stdio (SETEXEC). */
int darwin_spawn(pid_t *pid, const char *path, char *const argv[], char *const envp[], const int standard[3], int replace);
int darwin_pipe_cloexec(int fd[2]);
int darwin_wait_child(pid_t pid, int *status);
/* Starts a detached waiter; if resources prevent it, waits here instead. Never abandons a spawned child. */
int darwin_reap_child(pid_t pid);
/* The loader's own handle registry (dlopen handles are opaque on Darwin: never a link_map). open: a bare file name
   prefers a copy beside the executable when one exists (path is rewritten to it); NULL with why set when dlopen
   failed, NULL with why empty when out of memory. close: 0 for a handle open did not return, else whether dlclose
   succeeded. path: the loaded path for open's handles, else the image whose Mach-O base m is; 0 when not known. */
/* th's id and a send right to its Mach port (released with darwin_thread_release), and its CPU times in ns */
int darwin_thread_attach(pthread_t th, uint64_t *tid, thread_t *port);
void darwin_thread_release(thread_t port);
int darwin_thread_cpu(thread_t port, uint64_t *user_ns, uint64_t *kernel_ns);
void *darwin_module_open(char *path, char *why, size_t why_cap);
int darwin_module_close(void *m);
int darwin_module_path(void *m, char *path, size_t cap);
#ifdef __cplusplus
}
#endif
#endif
