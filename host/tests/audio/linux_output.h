/* What both Linux playback fixtures share: host/audio_output_devices.c (cut) over single-threaded lock stand-ins, with
   weak SDL output functions that each fixture defines or leaves. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <limits.h>
#include <string.h>
#undef _WIN32
#include "audio_output_devices.h"
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *p) { assert(!*p); *p=1; }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { assert(*p); *p=0; }
#define AcquireSRWLockShared AcquireSRWLockExclusive
#define ReleaseSRWLockShared ReleaseSRWLockExclusive
#include "options_path.h"
const char *hos_options_file(void) { return NULL; }
#include "host/tests/game_options_stub.h"
extern int hos_sdl_output_count(void) __attribute__((weak));
extern int hos_sdl_output_info(int, char *, int, char *, int) __attribute__((weak));
extern int hos_sdl_output_resolve(const char *) __attribute__((weak));
#include "cut/linux_audio_devices.inc"
