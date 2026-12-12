/* A controller's log lines on SDL2 and SDL3 (host/hos_sdl.c, host/pad_sdl.c): connect metadata, GUID and mapping (bounded,
   freed, missing calls), the builder's pads, the disconnect's duration, and open failures rate-limited. */
#include <stdint.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include "c_check.h"
typedef void *HMODULE;
typedef void (*FARPROC)(void);
static FARPROC GetProcAddress(HMODULE module, const char *name);
static char logged[4096];
static void hos_log(const char *format, ...) {
    char message[1024];   /* host/hos_thread.c's per-message limit */
    va_list ap;
    va_start(ap, format);
    vsnprintf(message, sizeof message, format, ap);
    va_end(ap);
    strncat(logged, message, sizeof logged - strlen(logged) - 1);
    strncat(logged, "\n", sizeof logged - strlen(logged) - 1);
}
static int version, remote;
static int game_builder_pads_remote(void) { return remote; }
static const char *game_builder_pad_name(void *pad) { (void)pad; return "Builder controller"; }
static int fake_pad_type = 6, fake_pad_battery = -1;
static int hos_sdl_pad_type(void *pad) { (void)pad; return fake_pad_type; }
static int hos_sdl_pad_battery(void *pad) { (void)pad; return fake_pad_battery; }
static const char *hos_sdl_error(void) { return "Couldn't open gamepad"; }
#define CALL(type, fn) ((type)f.fn)
#define PAD_REMOTE(value) do { if (game_builder_pads_remote()) return (value); } while (0)
#define PAD_REMOTE_VOID(action) do { if (game_builder_pads_remote()) { action; return; } } while (0)
#include "cut/sdl_diag_h.inc"
#include "cut/sdl_diag_state.inc"
} f;
#include "cut/sdl_diag_c.inc"
#include "cut/sdl_diag_pad.inc"

enum { NO_GUID = 1, NO_MAPPING = 2, NO_FREE = 4, NO_JOYSTICK = 8 };
static int missing, unknown, takes, frees, wrong_symbols, unexpected_calls;
static char *allocated;
static const char *mapping_text;
static void dummy(void) { unexpected_calls++; }
static const char *pad_name(void *pad) { (void)pad; return "Test controller"; }
static void *joystick(void *pad) { return pad; }
static HosSdlGuid guid_of(void *pad) {
    (void)pad;
    HosSdlGuid guid = {{0}};
    const unsigned char bytes[16] = {3, 0, 0, 0, 0x34, 0x12, 0, 0, 0x78, 0x56, 0, 0, 1, 0, 0, 0};
    if (!unknown) memcpy(guid.data, bytes, sizeof bytes);
    return guid;
}
static char *mapping_of(void *pad) {
    (void)pad;
    takes++;
    if (!mapping_text) return NULL;
    allocated = malloc(strlen(mapping_text) + 1);
    if (allocated) strcpy(allocated, mapping_text);
    return allocated;
}
static void free_mapping(void *ptr) {
    if (ptr != allocated) unexpected_calls++;
    frees++, free(ptr), allocated = NULL;
}
static FARPROC pick(const char *name, const char *v3, const char *v2, int absent, FARPROC fn) {
    if (strcmp(name, v3) && strcmp(name, v2)) return NULL;
    if ((version == 3) != !strcmp(name, v3)) wrong_symbols++;
    return missing & absent ? NULL : fn;
}
static FARPROC GetProcAddress(HMODULE module, const char *name) {
    (void)module;
    FARPROC p;
    if (strstr(name, "Serial") || strstr(name, "Path")) unexpected_calls++;
    if (!strcmp(name, "SDL_GetGamepadName") || !strcmp(name, "SDL_GameControllerName")) return (FARPROC)pad_name;
    if ((p = pick(name, "SDL_GetGamepadJoystick", "SDL_GameControllerGetJoystick", NO_JOYSTICK, (FARPROC)joystick))) return p;
    if ((p = pick(name, "SDL_GetJoystickGUID", "SDL_JoystickGetGUID", NO_GUID, (FARPROC)guid_of))) return p;
    if ((p = pick(name, "SDL_GetGamepadMapping", "SDL_GameControllerMapping", NO_MAPPING, (FARPROC)mapping_of))) return p;
    if (!strcmp(name, "SDL_GetGamepadJoystick") || !strcmp(name, "SDL_GameControllerGetJoystick") ||
        !strcmp(name, "SDL_GetJoystickGUID") || !strcmp(name, "SDL_JoystickGetGUID") ||
        !strcmp(name, "SDL_GetGamepadMapping") || !strcmp(name, "SDL_GameControllerMapping")) return NULL;
    if (!strcmp(name, "SDL_free")) return missing & NO_FREE ? NULL : (FARPROC)free_mapping;
    return dummy;   /* (other entry points are resolved, never called) */
}
static void connect_pad(int motion, int steam, int32_t id, uint32_t serial, uint16_t vendor, uint16_t product,
                        int wireless, int virtual_pad, int vib_kind) {
    struct { int32_t id; uint32_t serial; uint16_t vendor, product; int wireless, virtual_pad, vib_kind, motion, steam; }
        pads[1] = {{id, serial, vendor, product, wireless, virtual_pad, vib_kind, motion, steam}};
    const int slot = 0;
    void *gc = (void *)(uintptr_t)1;
#include "cut/sdl_diag_connect.inc"
    });
}
static void disconnect_pad(int32_t id, uint32_t serial, int wireless, int64_t opened_ns, int64_t now) {
    struct { void *gc; int32_t id; uint32_t serial; int wireless; int64_t opened_ns; }
        pads[1] = {{(void *)(uintptr_t)1, id, serial, wireless, opened_ns}};
    const int i = 0;
#include "cut/sdl_diag_disconnect.inc"
}
static void open_fail_pad(int32_t id, int64_t now) {
    int opens[1] = {id};
    void *gc = NULL;
    for (int j = 0; j < 1; j++) {
#include "cut/sdl_diag_open_fail.inc"
    }
}
static int has(const char *s) { return strstr(logged, s) != NULL; }
static void load(int absent) {
    memset(&f, 0, sizeof f);
    missing = absent, takes = frees = 0, logged[0] = 0;
    CHECK(get_all((HMODULE)(uintptr_t)1, version == 3));
}
static void after_load(int absent, int t, int fr, const char *line) {
    load(absent);
    connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
    CHECK(has(line) && takes == t && frees == fr);
}

int main(void) {
    for (version = 2; version <= 3; version++) {
        remote = 0, fake_pad_type = 6, fake_pad_battery = -1, unknown = 0;
        mapping_text = "03000000341200007856000001000000,Test mapping,a:b1,b:b2,x:b0,y:b3,platform:Windows,";
        load(0);
        connect_pad(1, 1, 7, 3, 0x054c, 0x0ce6, 1, 0, 1);
        CHECK(has("connected (SDL), with a gyroscope, Steam Input's"));
        CHECK(has("id=7; serial=3; vid:pid=054c:0ce6; transport=wireless; virtual=0; type=6; vib_kind=1") && !has("battery="));
        CHECK(has("guid=03000000341200007856000001000000") && has("mapping=available; mapping-name=\"Test mapping\""));
        CHECK(has(mapping_text) && takes == 1 && frees == 1 && !allocated);

        unknown = 1, mapping_text = NULL;
        load(0);
        connect_pad(0, 0, 2, 4, 0x045e, 0x02ea, 0, 1, 2);
        CHECK(has("id=2; serial=4; vid:pid=045e:02ea; transport=wired; virtual=1; type=6; vib_kind=2"));
        CHECK(has("guid=unknown; mapping=none; mapping-name=\"?\"") && !has("with a gyroscope") && !has("Steam Input's"));
        CHECK(takes == 1 && frees == 0);

        load(NO_GUID | NO_MAPPING);
        connect_pad(0, 0, 3, 5, 0, 0, -1, 0, 0);
        CHECK(has("id=3; serial=5; vid:pid=0000:0000; transport=unknown; virtual=0; type=6; vib_kind=0"));
        CHECK(has("guid=unavailable; mapping=unavailable") && takes == 0 && frees == 0);

        unknown = 0, mapping_text = "03000000341200007856000001000000,Other name,a:b0,";
        after_load(NO_MAPPING, 0, 0, "guid=03000000341200007856000001000000; mapping=unavailable");
        after_load(NO_GUID, 1, 1, "guid=unavailable; mapping=available");
        if (version == 2) after_load(NO_FREE, 0, 0, "mapping=unavailable");   /* (never a string that can't be freed) */
        else after_load(NO_JOYSTICK, 1, 1, "guid=unavailable; mapping=available");

        char long_mapping[1400];
        memset(long_mapping, 'z', sizeof long_mapping);
        memcpy(long_mapping, "03000000341200007856000001000000,Long mapping,", 46);
        strcpy(long_mapping + 1300, "END_MUST_NOT_BE_LOGGED");
        mapping_text = long_mapping;
        after_load(0, 1, 1, "mapping=available");
        CHECK(!has("END_MUST_NOT_BE_LOGGED") && has(" (truncated)") && strlen(logged) < 1500 && !allocated);
        const char *first = strstr(logged, "mapping-string[1/2]=\""), *second = strstr(logged, "mapping-string[2/2]=\"");
        CHECK(first && second);
        if (first && second) {
            first += 21, second += 21;
            CHECK(!strncmp(first, long_mapping, 512) && first[512] == '"');
            CHECK(!strncmp(second, long_mapping + 512, 512) && second[512] == '"');
        }

        remote = 1, fake_pad_type = 7, fake_pad_battery = 85;   /* the builder's pads: no SDL mapping or GUID lookup */
        load(0);
        connect_pad(1, 0, 11, 9, 0x057e, 0x2009, 1, 0, 3);
        CHECK(has("hid: controller \"Builder controller\" connected (SDL in the builder), with a gyroscope"));
        CHECK(has("id=11; serial=9; vid:pid=057e:2009; transport=wireless; virtual=0; type=7; vib_kind=3; battery=85%"));
        CHECK(takes == 0 && frees == 0);

        remote = 0, logged[0] = 0;
        disconnect_pad(7, 3, 1, 10000000000LL, 22500000000LL);
        CHECK(has("hid: controller \"Test controller\" disconnected (SDL); id=7; serial=3; transport=wireless; connected=12.5s"));
        remote = 1, logged[0] = 0;   /* (a clock gone back: never negative) */
        disconnect_pad(11, 9, 0, 20000000000LL, 15000000000LL);
        CHECK(has("hid: controller \"Builder controller\" disconnected (SDL in the builder); id=11; serial=9; transport=wired; connected=0.0s"));
        CHECK(!wrong_symbols && !unexpected_calls);
    }

    version = 3, remote = 0, logged[0] = 0;
    open_fail_pad(42, 1000000000LL);
    CHECK(has("hid: failed to open controller id=42 (open=42, SDL): Couldn't open gamepad"));
    logged[0] = 0;
    open_fail_pad(42, 2000000000LL);
    open_fail_pad(42, 10000000000LL);
    CHECK(logged[0] == 0);   /* (30 s apart at most once) */
    open_fail_pad(99, 11000000000LL);
    CHECK(has("hid: failed to open controller id=99 (open=99, SDL): Couldn't open gamepad"));
    logged[0] = 0;
    open_fail_pad(42, 32000000000LL);
    CHECK(has("hid: failed to open controller id=42 (open=42, SDL): Couldn't open gamepad (2 suppressed)"));
    remote = 1, logged[0] = 0;
    open_fail_pad(77, 1000000000LL);
    CHECK(has("hid: failed to open controller id=77 (open=77, SDL in the builder):"));

    remote = 0, logged[0] = 0;   /* nine failing ids, past PAD_OPEN_FAIL_CAP: no eviction, no thrash */
    for (int id = 101; id <= 109; id++) open_fail_pad(id, 100000000000LL);
    CHECK(has("id=101") && has("id=108") && has("id=109") && has("open-failure table full"));
    logged[0] = 0;
    for (int tick = 1; tick <= 3; tick++)
        for (int id = 101; id <= 109; id++) open_fail_pad(id, 100000000000LL + tick * 1000000000LL);
    CHECK(logged[0] == 0);
    for (int id = 101; id <= 109; id++) open_fail_pad(id, 131000000000LL);
    CHECK(has("id=101") && has("(3 suppressed)") && has("id=109") && has("(3 overflow suppressed)"));
    return LS_DONE();
}
