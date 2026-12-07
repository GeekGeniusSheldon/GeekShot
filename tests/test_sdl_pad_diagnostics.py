"""SDL2/SDL3 connection, open-failure, and disconnect diagnostics: the real loader and log calls, without SDL or a pad.

Known mapping, no mapping, missing optional calls, zero GUID, allocation ownership,
existing gyro/Steam suffixes, bounded mapping text, connect metadata (vid:pid, transport,
virtual, type, vib_kind, id/serial, optional battery) on both direct SDL and builder-pad
paths, rate-limited open failures, and disconnect duration. The same fixture against
--source <base checkout> fails on the missing diagnostics, not on compilation.
python -I -B tests/test_sdl_pad_diagnostics.py [--cc gcc] [--source repository]
"""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cc", "gcc"]
ROOT = Path(__file__).resolve().parents[1]


def block(source, marker):
    start = source.index(marker)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def statement_after(source, anchor):
    at = source.index("\n", source.index(anchor)) + 1
    while source[at] in " \t\r\n":
        at += 1
    return source[at:source.index(";", at) + 1].strip()


def if_stmt_after(source, anchor):
    at = source.index("\n", source.index(anchor)) + 1
    while source[at] in " \t\r\n":
        at += 1
    semi = source.index(";", at)
    brace = source.find("{", at, semi)
    if brace == -1:
        return source[at:semi + 1].strip()
    end = brace + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[at:end].strip()


PRELUDE = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
typedef void *HMODULE;
typedef void (*FARPROC)(void);
static FARPROC GetProcAddress(HMODULE module, const char *name);
static char logged[4096];
static void hos_log(const char *format, ...) {
    char message[1024];   /* host/hos_thread.c's real per-message limit */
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
static const char *fake_sdl_error = "Couldn't open gamepad";
static const char *hos_sdl_error(void) { return fake_sdl_error; }
#define CALL(type, fn) ((type)f.fn)
#define PAD_REMOTE(value) do { if (game_builder_pads_remote()) return (value); } while (0)
#define PAD_REMOTE_VOID(action) do { if (game_builder_pads_remote()) { action; return; } } while (0)
'''

FIXTURE = r'''
enum { NO_GUID = 1, NO_MAPPING = 2, NO_FREE = 4, NO_JOYSTICK = 8 };
/* (takes, not "gets": MinGW's stdio.h still declares gets(), and a variable of that name does not compile there) */
static int missing, unknown, takes, frees, wrong_symbols, unexpected_calls, checks, failures;
static char *allocated;
static const char *mapping_text;
static void dummy(void) { unexpected_calls++; }
static const char *pad_name(void *pad) { (void)pad; return "Test controller"; }
static void *joystick(void *pad) { return pad; }
static HosSdlGuid guid_of(void *pad) {
    (void)pad;
    HosSdlGuid guid = {{0}};
    if (!unknown) {
        const unsigned char bytes[16] = {3,0,0,0,0x34,0x12,0,0,0x78,0x56,0,0,1,0,0,0};
        memcpy(guid.data, bytes, sizeof bytes);
    }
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
    frees++;
    free(ptr);
    allocated = NULL;
}
static FARPROC GetProcAddress(HMODULE module, const char *name) {
    (void)module;
    if (strstr(name,"Serial") || strstr(name,"Path")) unexpected_calls++;
    if (!strcmp(name,"SDL_GetGamepadName") || !strcmp(name,"SDL_GameControllerName")) return (FARPROC)pad_name;
    if (!strcmp(name,"SDL_GetGamepadJoystick") || !strcmp(name,"SDL_GameControllerGetJoystick")) {
        if ((version == 3) != !strcmp(name,"SDL_GetGamepadJoystick")) wrong_symbols++;
        return missing & NO_JOYSTICK ? NULL : (FARPROC)joystick;
    }
    if (!strcmp(name,"SDL_GetJoystickGUID") || !strcmp(name,"SDL_JoystickGetGUID")) {
        if ((version == 3) != !strcmp(name,"SDL_GetJoystickGUID")) wrong_symbols++;
        return missing & NO_GUID ? NULL : (FARPROC)guid_of;
    }
    if (!strcmp(name,"SDL_GetGamepadMapping") || !strcmp(name,"SDL_GameControllerMapping")) {
        if ((version == 3) != !strcmp(name,"SDL_GetGamepadMapping")) wrong_symbols++;
        return missing & NO_MAPPING ? NULL : (FARPROC)mapping_of;
    }
    if (!strcmp(name,"SDL_free")) return missing & NO_FREE ? NULL : (FARPROC)free_mapping;
    return dummy;   /* required unrelated entry points are resolved, never called */
}
#define CHECK(c) do { checks++; if (!(c)) { fprintf(stderr,"FAIL SDL%d line %d: %s\n  %s\n",version,__LINE__,#c,logged); failures++; } } while (0)
static void connect_pad(int motion, int steam, int32_t id, uint32_t serial, uint16_t vendor, uint16_t product,
                        int wireless, int virtual_pad, int vib_kind) {
    struct {
        int32_t id;
        uint32_t serial;
        uint16_t vendor, product;
        int wireless, virtual_pad, vib_kind, motion, steam;
    } pads[1] = {{id, serial, vendor, product, wireless, virtual_pad, vib_kind, motion, steam}};
    const int slot = 0;
    void *gc = (void *)(uintptr_t)1;
    (void)pads; (void)slot; (void)gc;
    ACTUAL_CONNECTION
}
static void disconnect_pad(int32_t id, uint32_t serial, int wireless, int64_t opened_ns, int64_t now) {
    struct {
        void *gc;
        int32_t id;
        uint32_t serial;
        int wireless;
        int64_t opened_ns;
    } pads[1] = {{(void *)(uintptr_t)1, id, serial, wireless, opened_ns}};
    const int i = 0;
    (void)pads; (void)i; (void)now;
    ACTUAL_DISCONNECT
}
static void open_fail_pad(int32_t id, int open_what, int64_t now) {
    int opens[1] = {open_what};
    void *gc = NULL;
    (void)id; (void)opens; (void)now; (void)gc;
    for (int j = 0; j < 1; j++) {
        ACTUAL_OPEN_FAIL
    }
}
static void load(int absent) {
    memset(&f,0,sizeof f);
    missing = absent;
    takes = frees = 0;
    logged[0] = 0;
    CHECK(get_all((HMODULE)(uintptr_t)1, version == 3));
}
int main(void) {
    (void)hos_sdl_pad_type;
    (void)hos_sdl_pad_battery;
    (void)hos_sdl_error;
    for (version = 2; version <= 3; version++) {
        remote = 0;
        fake_pad_type = 6;
        fake_pad_battery = -1;
        unknown = 0;
        mapping_text = "03000000341200007856000001000000,Test mapping,a:b1,b:b2,x:b0,y:b3,platform:Windows,";
        load(0);
        connect_pad(1, 1, 7, 3, 0x054c, 0x0ce6, 1, 0, 1);
        CHECK(strstr(logged,"connected (SDL), with a gyroscope, Steam Input's") != NULL);
        CHECK(strstr(logged,"id=7; serial=3; vid:pid=054c:0ce6; transport=wireless; virtual=0; type=6; vib_kind=1") != NULL);
        CHECK(!strstr(logged,"battery="));
        CHECK(strstr(logged,"guid=03000000341200007856000001000000") != NULL);
        CHECK(strstr(logged,"mapping=available; mapping-name=\"Test mapping\"") != NULL);
        CHECK(strstr(logged,mapping_text) != NULL);
        CHECK(takes == 1 && frees == 1 && !allocated);
        printf("SDL%d known: %s\n",version,logged);

        unknown = 1;
        mapping_text = NULL;
        load(0);
        connect_pad(0, 0, 2, 4, 0x045e, 0x02ea, 0, 1, 2);
        CHECK(strstr(logged,"id=2; serial=4; vid:pid=045e:02ea; transport=wired; virtual=1; type=6; vib_kind=2") != NULL);
        CHECK(strstr(logged,"guid=unknown; mapping=none; mapping-name=\"?\"") != NULL);
        CHECK(!strstr(logged,"with a gyroscope") && !strstr(logged,"Steam Input's"));
        CHECK(takes == 1 && frees == 0);
        printf("SDL%d unknown: %s\n",version,logged);

        load(NO_GUID | NO_MAPPING);
        connect_pad(0, 0, 3, 5, 0, 0, -1, 0, 0);
        CHECK(strstr(logged,"id=3; serial=5; vid:pid=0000:0000; transport=unknown; virtual=0; type=6; vib_kind=0") != NULL);
        CHECK(strstr(logged,"guid=unavailable; mapping=unavailable") != NULL);
        CHECK(takes == 0 && frees == 0);
        printf("SDL%d missing functions: %s\n",version,logged);

        unknown = 0;
        mapping_text = "03000000341200007856000001000000,Other name,a:b0,";
        load(NO_MAPPING);
        connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
        CHECK(strstr(logged,"guid=03000000341200007856000001000000; mapping=unavailable") != NULL);
        CHECK(!takes && !frees);
        load(NO_GUID);
        connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
        CHECK(strstr(logged,"guid=unavailable; mapping=available") != NULL);
        CHECK(takes == 1 && frees == 1);
        if (version == 2) {   /* SDL3 already requires SDL_free to enumerate controllers. */
            load(NO_FREE);
            connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
            CHECK(strstr(logged,"mapping=unavailable") != NULL);
            CHECK(!takes && !frees);   /* never allocate a string that cannot be freed */
        } else {
            load(NO_JOYSTICK);
            connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
            CHECK(strstr(logged,"guid=unavailable; mapping=available") != NULL);
            CHECK(takes == 1 && frees == 1);
        }
        char long_mapping[1400];
        memset(long_mapping,'z',sizeof long_mapping);
        memcpy(long_mapping,"03000000341200007856000001000000,Long mapping,",46);
        strcpy(long_mapping + 1300,"END_MUST_NOT_BE_LOGGED");
        mapping_text = long_mapping;
        load(0);
        connect_pad(0, 0, 1, 1, 0x054c, 0x0ce6, 0, 0, 1);
        CHECK(strstr(logged,"mapping=available") != NULL);
        CHECK(!strstr(logged,"END_MUST_NOT_BE_LOGGED"));
        CHECK(strstr(logged," (truncated)") != NULL);
        const char *first = strstr(logged,"mapping-string[1/2]=\""), *second = strstr(logged,"mapping-string[2/2]=\"");
        CHECK(first && second);
        if (first && second) {
            first += strlen("mapping-string[1/2]=\"");
            second += strlen("mapping-string[2/2]=\"");
            CHECK(!strncmp(first,long_mapping,512) && first[512] == '"');
            CHECK(!strncmp(second,long_mapping+512,512) && second[512] == '"');
        }
        CHECK(strlen(logged) < 1500);
        CHECK(takes == 1 && frees == 1 && !allocated);

        /* Builder-pad path: same metadata including optional initial battery, no direct SDL mapping/GUID lookup. */
        remote = 1;
        fake_pad_type = 7;
        fake_pad_battery = 85;
        load(0);
        connect_pad(1, 0, 11, 9, 0x057e, 0x2009, 1, 0, 3);
        CHECK(strstr(logged,"hid: controller \"Builder controller\" connected (SDL in the builder), with a gyroscope") != NULL);
        CHECK(strstr(logged,"id=11; serial=9; vid:pid=057e:2009; transport=wireless; virtual=0; type=7; vib_kind=3; battery=85%") != NULL);
        CHECK(takes == 0 && frees == 0);
        printf("SDL%d builder: %s\n",version,logged);

        /* Disconnect duration on direct SDL and builder-pad paths (including non-negative guard on clock skew). */
        remote = 0;
        logged[0] = 0;
        disconnect_pad(7, 3, 1, 10000000000LL, 22500000000LL);
        CHECK(strstr(logged,"hid: controller \"Test controller\" disconnected (SDL); id=7; serial=3; transport=wireless; connected=12.5s") != NULL);
        remote = 1;
        logged[0] = 0;
        disconnect_pad(11, 9, 0, 20000000000LL, 15000000000LL);
        CHECK(strstr(logged,"hid: controller \"Builder controller\" disconnected (SDL in the builder); id=11; serial=9; transport=wired; connected=0.0s") != NULL);

        CHECK(!wrong_symbols && !unexpected_calls);
    }

    /* Rate-limited open failures on direct SDL and builder-pad paths. */
    version = 3;
    remote = 0;
    logged[0] = 0;
    open_fail_pad(42, 42, 1000000000LL);
    CHECK(strstr(logged,"hid: failed to open controller id=42 (open=42, SDL): Couldn't open gamepad") != NULL);
    logged[0] = 0;
    open_fail_pad(42, 42, 2000000000LL);
    open_fail_pad(42, 42, 10000000000LL);
    CHECK(logged[0] == 0);   /* suppressed within 30 s cooldown */
    open_fail_pad(99, 99, 11000000000LL);
    CHECK(strstr(logged,"hid: failed to open controller id=99 (open=99, SDL): Couldn't open gamepad") != NULL);
    logged[0] = 0;
    open_fail_pad(42, 42, 32000000000LL);
    CHECK(strstr(logged,"hid: failed to open controller id=42 (open=42, SDL): Couldn't open gamepad (2 suppressed)") != NULL);
    remote = 1;
    logged[0] = 0;
    open_fail_pad(77, 77, 1000000000LL);
    CHECK(strstr(logged,"hid: failed to open controller id=77 (open=77, SDL in the builder):") != NULL);

    /* >= 9 (> PAD_OPEN_FAIL_CAP) active failing IDs must not evict unexpired entries or thrash every second. */
    remote = 0;
    logged[0] = 0;
    for (int id = 101; id <= 109; id++)
        open_fail_pad(id, id, 100000000000LL);
    CHECK(strstr(logged,"id=101") != NULL && strstr(logged,"id=108") != NULL);
    CHECK(strstr(logged,"id=109") != NULL && strstr(logged,"open-failure table full") != NULL);
    logged[0] = 0;
    for (int tick = 1; tick <= 3; tick++)
        for (int id = 101; id <= 109; id++)
            open_fail_pad(id, id, 100000000000LL + tick * 1000000000LL);
    CHECK(logged[0] == 0);   /* all 9 IDs suppressed while within 30 s cooldown */
    logged[0] = 0;
    for (int id = 101; id <= 109; id++)
        open_fail_pad(id, id, 131000000000LL);
    CHECK(strstr(logged,"id=101") != NULL && strstr(logged,"(3 suppressed)") != NULL);
    CHECK(strstr(logged,"id=109") != NULL && strstr(logged,"(3 overflow suppressed)") != NULL);

    printf("%s: %d checks, %d failures; SDL2/SDL3 connection diagnostics\n",failures ? "FAIL" : "PASS",checks,failures);
    return failures != 0;
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default="gcc")
    parser.add_argument("--source", type=Path, default=ROOT)
    args = parser.parse_args()
    sdl_h = (args.source / "host/hos_sdl.h").read_text(encoding="utf-8")
    sdl = (args.source / "host/hos_sdl.c").read_text(encoding="utf-8")
    pad = (args.source / "host/pad_sdl.c").read_text(encoding="utf-8")
    state = sdl[sdl.index("static struct {"):sdl.index("} f;") + len("} f;")]
    guid = re.search(r"typedef struct \{[^}]*\} HosSdlGuid;", sdl)
    # The baseline only needs this type for the fixture's fake SDL function ABI.
    declaration = guid.group(0) if guid else "typedef struct { uint8_t data[16]; } HosSdlGuid;"
    extra = ""
    diag = re.search(r"typedef struct \{[^}]*\} HosSdlPadDiag;", sdl_h)
    if diag:
        extra += diag.group(0) + "\n"
    if "static inline const char *hos_sdl_pad_transport(" in sdl_h:
        extra += block(sdl_h, "static inline const char *hos_sdl_pad_transport(") + "\n"
    code = PRELUDE + state + "\n" + declaration + "\n" + extra
    code += block(sdl, "static int get_all(") + "\n" + block(sdl, "const char *hos_sdl_pad_name(") + "\n"
    if "void hos_sdl_pad_log_connection(" in sdl:
        code += block(sdl, "void hos_sdl_pad_log_connection(") + "\n"
    if "static void pad_log_disconnect(" in pad:
        code += block(pad, "static void pad_log_disconnect(") + "\n"
    if "#define PAD_OPEN_FAIL_CAP" in pad:
        start = pad.index("#define PAD_OPEN_FAIL_CAP")
        fn = block(pad, "static void pad_log_open_failure(")
        fn_start = pad.index("static void pad_log_open_failure(")
        code += pad[start:fn_start] + fn + "\n"
    connection = statement_after(pad, "pads[slot].motion_only = 0;")
    disconnect = statement_after(pad, "if (pads[i].gc && !hos_sdl_pad_connected(pads[i].gc)) {")
    open_fail = if_stmt_after(pad, "void *gc = hos_sdl_pad_open(opens[j]);")
    code += (
        FIXTURE.replace("ACTUAL_CONNECTION", connection)
        .replace("ACTUAL_DISCONNECT", disconnect)
        .replace("ACTUAL_OPEN_FAIL", open_fail)
    )
    with tempfile.TemporaryDirectory(prefix="longshot-sdl-diagnostics-") as temp:
        src, exe = Path(temp) / "test.c", Path(temp) / "test.exe"
        src.write_text(code, encoding="utf-8")
        subprocess.run([args.cc,"-std=c11","-Wall","-Wextra","-Werror",str(src),"-o",str(exe)],check=True)
        subprocess.run([str(exe)],check=True,timeout=30)


if __name__ == "__main__":
    main()
