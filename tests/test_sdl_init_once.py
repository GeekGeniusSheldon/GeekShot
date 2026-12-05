"""SDL starts each subsystem once: listing or opening microphones again never restarts SDL's sound (#1524).

SDL3 (3.4.20, the SDL3.dll Longshot ships) and SDL2 count a subsystem's starts in an 8-bit counter
(`static Uint8 SDL_SubsystemRefCount[32]` in src/SDL.c), checked only by an SDL_assert, which a release build leaves
out. Every 256th SDL_InitSubSystem wraps the count to 0, and the next one starts the subsystem again: for sound,
SDL_InitAudio calls SDL_QuitAudio first, which destroys every stream opened with SDL_OpenAudioDeviceStream, the
microphone's among them. host/hos_sdl.c's rec_ready started sound on every hos_sdl_mic_list and hos_sdl_mic_open,
and host/nn_audio_in.c looks a microphone chosen by name up again every 5 s (and the Insert menu counts them each
time it opens), so after about 21 minutes the game read a freed stream (SDL_GetAudioStreamAvailable, the crashes of
#1524, #1928, #2310 and #2498).

This compiles the real hos_sdl_init and the microphones' rec_ready and hos_sdl_mic_list out of host/hos_sdl.c with a
fake SDL3 whose SDL_InitSubSystem counts as SDL's does (8 bits, the sound restarted when the count is 0), then lists
the microphones 600 times with a stream open: the stream must still be alive and SDL's sound started once. It also
checks a failed start is tried again, and that the pads' and the window's starts are each made once.

No SDL, game, GPU or sound device. Run: python -I -B tests/test_sdl_init_once.py [--cc gcc]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block, between  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cc", "{cc}"]

FIXTURE = r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef void *HMODULE;
typedef void (*FARPROC)(void);
typedef long LONG;
typedef struct { int held; } SRWLOCK;
#define SRWLOCK_INIT {0}
static void AcquireSRWLockExclusive(SRWLOCK *l) { assert(!l->held); l->held = 1; }   /* (hos_sdl_init's lock: one thread here) */
static void ReleaseSRWLockExclusive(SRWLOCK *l) { assert(l->held); l->held = 0; }
#define InterlockedCompareExchange(p, x, c) __sync_val_compare_and_swap((p), (c), (x))
enum { HOS_SDL_AUDIO = 0x10, HOS_SDL_VIDEO = 0x20, HOS_SDL_GAMEPAD = 0x2000, HOS_SDL_EVENTS = 0x4000 };
static void hos_log(const char *fmt, ...) { (void)fmt; }

/* ---- a fake SDL3: SDL_InitSubSystem counts as src/SDL.c does ---- */
static uint8_t refcount[32];          /* (SDL's static Uint8 SDL_SubsystemRefCount[32]) */
static int audio_starts, audio_quits, init_calls, fail_next;
static int stream_alive;              /* the microphone's stream, opened by SDL_OpenAudioDeviceStream */
static int bit_index(uint32_t bit) { int i = 0; while (bit > 1) bit >>= 1, i++; return i; }
static _Bool fake_init(uint32_t flags) {
    init_calls++;
    if (fail_next) { fail_next = 0; return 0; }
    for (uint32_t bit = 1; bit; bit <<= 1) {
        if (!(flags & bit)) continue;
        const int i = bit_index(bit);
        if (refcount[i] == 0 && bit == HOS_SDL_AUDIO) {   /* SDL_InitAudio: SDL_QuitAudio first when a driver is up */
            if (audio_starts) audio_quits++, stream_alive = 0;
            audio_starts++;
        }
        refcount[i]++;   /* (Uint8: the 256th wraps to 0; the SDL_assert is not in a release build) */
    }
    return 1;
}
static uint32_t device_ids[1] = {7};
static uint32_t *fake_devices(int *count) { *count = 1; return device_ids; }
static const char *fake_name(uint32_t id) { (void)id; return "USB microphone"; }
static void fake_free(void *p) { (void)p; }
static int fake_proc(void) { return 0; }

static int version = 3;
static struct { void *InitSubSystem, *Free; } f = {(void *)fake_init, (void *)fake_free};
#define CALL(type, fn) ((type)f.fn)
static int hos_sdl_load(void) { return version; }
static HMODULE load_one(const char *dll) { (void)dll; return (HMODULE)1; }
static FARPROC GetProcAddress(HMODULE m, const char *name) {
    (void)m;
    if (!strcmp(name, "SDL_GetAudioRecordingDevices")) return (FARPROC)fake_devices;
    if (!strcmp(name, "SDL_GetAudioDeviceName")) return (FARPROC)fake_name;
    return (FARPROC)fake_proc;
}

@INIT@
@REC@
@LIST@

int main(void) {
    uint32_t ids[4];
    char names[4][128];
    /* a failed start is tried again (and counts nothing) */
    fail_next = 1;
    assert(!hos_sdl_init(HOS_SDL_GAMEPAD) && refcount[bit_index(HOS_SDL_GAMEPAD)] == 0);
    assert(hos_sdl_init(HOS_SDL_GAMEPAD) && refcount[bit_index(HOS_SDL_GAMEPAD)] == 1);
    /* the first list starts sound; the stream opened after it lives through every later list */
    assert(hos_sdl_mic_list(ids, names, 4) == 1 && ids[0] == 7 && !strcmp(names[0], "USB microphone"));
    assert(audio_starts == 1);
    stream_alive = 1;
    for (int i = 0; i < 600; i++) {   /* (50 minutes of a named microphone's 5 s lookups) */
        assert(hos_sdl_mic_list(ids, names, 4) == 1);
        if (!stream_alive) {
            fprintf(stderr, "FAIL: list %d restarted SDL's sound (%d starts, %d quits): the microphone's stream was freed\n",
                    i + 2, audio_starts, audio_quits);
            return 1;
        }
    }
    assert(audio_starts == 1 && audio_quits == 0);
    /* the pads and the window, once each, however often asked */
    for (int i = 0; i < 300; i++) assert(hos_sdl_init(HOS_SDL_GAMEPAD) && hos_sdl_init(HOS_SDL_VIDEO | HOS_SDL_EVENTS));
    assert(refcount[bit_index(HOS_SDL_GAMEPAD)] == 1 && refcount[bit_index(HOS_SDL_VIDEO)] == 1 &&
           refcount[bit_index(HOS_SDL_EVENTS)] == 1);
    assert(refcount[bit_index(HOS_SDL_AUDIO)] == 1);
    assert(init_calls == 4);   /* (the failed start, the pads', sound's and the window's: a repeat never reaches SDL) */
    printf("PASS: SDL's sound started once over 601 microphone lists, its stream alive; pads and window once; a failed start retried\n");
    return 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    sdl = (ROOT / "host/hos_sdl.c").read_text(encoding="utf-8")
    source = (FIXTURE
              .replace("@INIT@", block(sdl, "int hos_sdl_init(uint32_t subsystems) {"))
              .replace("@REC@", between(sdl, "static struct {\n    void *GetDevices,", "/* SDL2: the capture callback"))
              .replace("@LIST@", block(sdl, "int hos_sdl_mic_list(uint32_t *ids, char (*names)[128], int max) {")))
    with tempfile.TemporaryDirectory(prefix="sdl-init-once-") as folder:
        work = Path(folder)
        (work / "fixture.c").write_text(source, encoding="utf-8")
        exe = work / ("fixture.exe" if os.name == "nt" else "fixture")
        subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        str(work / "fixture.c"), "-o", str(exe)], check=True)
        result = subprocess.run([str(exe)])
        if result.returncode:
            sys.exit(result.returncode)


if __name__ == "__main__":
    main()
