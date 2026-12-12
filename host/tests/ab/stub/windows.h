/* windows.h for hos_ab.c in its check: no thread is started (the check calls hos_ab_tick itself). */
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef uint32_t DWORD;
typedef void *HANDLE;
#define WINAPI
typedef DWORD (*LPTHREAD_START_ROUTINE)(void *);
static int threads_started;
static HANDLE CreateThread(void *attr, size_t stack, LPTHREAD_START_ROUTINE fn, void *arg, DWORD flags, DWORD *id) {
    (void)attr, (void)stack, (void)fn, (void)arg, (void)flags, (void)id;
    threads_started++;
    return (HANDLE)1;
}
static void Sleep(DWORD ms) { (void)ms; }
