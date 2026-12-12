/* host/hos_sdl.c starts each SDL subsystem once (#1524): SDL counts starts in 8 bits, so the 256th microphone list
   restarted sound and freed the microphone's stream. A fake SDL3 counts as src/SDL.c does; 600 lists must keep it. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
typedef void *HMODULE;
typedef void (*FARPROC)(void);
typedef long LONG;
typedef struct { int held; } SRWLOCK;
#define SRWLOCK_INIT {0}
static void AcquireSRWLockExclusive(SRWLOCK *l) { CHECK(!l->held); l->held = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { CHECK(l->held); l->held = 0; }
#define InterlockedCompareExchange(p, x, c) __sync_val_compare_and_swap((p), (c), (x))
enum { HOS_SDL_AUDIO = 0x10, HOS_SDL_VIDEO = 0x20, HOS_SDL_GAMEPAD = 0x2000, HOS_SDL_EVENTS = 0x4000 };
static void hos_log(const char *fmt, ...) { (void)fmt; }

static uint8_t refcount[32];   /* (SDL's static Uint8 SDL_SubsystemRefCount[32]) */
static int audio_starts, audio_quits, init_calls, fail_next, stream_alive;
static int bit_index(uint32_t bit) { int i = 0; while (bit > 1) bit >>= 1, i++; return i; }
static _Bool fake_init(uint32_t flags) {
    init_calls++;
    if (fail_next) { fail_next = 0; return 0; }
    for (uint32_t bit = 1; bit; bit <<= 1) {
        if (!(flags & bit)) continue;
        const int i = bit_index(bit);
        if (refcount[i] == 0 && bit == HOS_SDL_AUDIO) {   /* SDL_InitAudio quits a running driver first */
            if (audio_starts) audio_quits++, stream_alive = 0;
            audio_starts++;
        }
        refcount[i]++;   /* (wraps at 256: SDL's assert is not in a release build) */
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
#include "cut/sdl_init_once.inc"

int main(void) {
    uint32_t ids[4];
    char names[4][128];
    const int pads = bit_index(HOS_SDL_GAMEPAD);
    fail_next = 1;   /* a failed start counts nothing and is tried again */
    CHECK(!hos_sdl_init(HOS_SDL_GAMEPAD) && refcount[pads] == 0);
    CHECK(hos_sdl_init(HOS_SDL_GAMEPAD) && refcount[pads] == 1);
    CHECK(hos_sdl_mic_list(ids, names, 4) == 1 && ids[0] == 7 && !strcmp(names[0], "USB microphone"));
    CHECK(audio_starts == 1);
    stream_alive = 1;
    for (int i = 0; i < 600 && stream_alive; i++) CHECK(hos_sdl_mic_list(ids, names, 4) == 1);
    CHECK(stream_alive && audio_starts == 1 && audio_quits == 0);
    for (int i = 0; i < 300; i++) CHECK(hos_sdl_init(HOS_SDL_GAMEPAD) && hos_sdl_init(HOS_SDL_VIDEO | HOS_SDL_EVENTS));
    CHECK(refcount[pads] == 1 && refcount[bit_index(HOS_SDL_VIDEO)] == 1 && refcount[bit_index(HOS_SDL_EVENTS)] == 1);
    CHECK(refcount[bit_index(HOS_SDL_AUDIO)] == 1);
    CHECK(init_calls == 4);   /* (the failed start, the pads', sound's, the window's: a repeat never reaches SDL) */
    return LS_DONE();
}
