"""In Windows' Xbox mode the game reads XInput's controllers itself, beside the builder's SDL (host/nn_hid.c, pads_read
and the XInput code before it; #3399).

Windows' Xbox mode (its gaming full screen experience) gives a controller's input only to the process in front. The
builder reads the pads from the background, so its SDL3 opens the controller and reads it at rest, whichever way it
asks (XInput, Windows.Gaming.Input, GameInput): an MSI Claw 8 EX's built-in controller gave the game nothing (#3399),
and an Xbox Series X pad did the same on a desktop in Xbox mode. The game, in front, gets XInput's presses: HOS_XINPUT=1,
which reads both always, was the only way out. pads_read read XInput only while SDL had no controller.

Production's pads_read and everything nn_hid.c puts between xinput_pads_now and it are compiled with fakes for SDL
(one controller, at rest), the clock, the XInput thread's reading (published as the thread publishes it) and Windows'
IsGamingFullScreenExperienceActive (found by name through GetProcAddress, as from its API set), and called as the game
calls it, a read every 4 ms. Checked:
- Xbox mode on: XInput's A, held while SDL's pad reads at rest, reaches the game, then XInput's stick too.
- Xbox mode off (the desktop): XInput's are left out beside SDL's controller, as before (a Steam Input stand-in or a
  wrapper's pad is never read twice).
- Xbox mode turned on, then off, while the game runs: XInput's count within a second of each.
- A Windows without the API set: never on.
- No controller in SDL: XInput's pads as before, at once, Xbox mode or not.
No device is read.

python -I -B tests/test_xinput_xbox_mode.py [--cc gcc]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402
from compiler_command import compiler_command, parse_compiler   # noqa: E402
from area_settings import HOS_SETTING_C   # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
ENV_ON_H = str(ROOT / "gpu" / "vk" / "compat" / "longshot_env.h")

PRELUDE = r"""#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef long LONG;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef void *HMODULE;
typedef void *HANDLE;
#define WINAPI
#define ERROR_SUCCESS 0
#define XUSER_MAX_COUNT 4
enum { XINPUT_GAMEPAD_DPAD_UP = 1, XINPUT_GAMEPAD_DPAD_DOWN = 2, XINPUT_GAMEPAD_DPAD_LEFT = 4, XINPUT_GAMEPAD_DPAD_RIGHT = 8,
       XINPUT_GAMEPAD_START = 16, XINPUT_GAMEPAD_BACK = 32, XINPUT_GAMEPAD_LEFT_THUMB = 64, XINPUT_GAMEPAD_RIGHT_THUMB = 128,
       XINPUT_GAMEPAD_LEFT_SHOULDER = 256, XINPUT_GAMEPAD_RIGHT_SHOULDER = 512, XINPUT_GAMEPAD_A = 4096,
       XINPUT_GAMEPAD_B = 8192, XINPUT_GAMEPAD_X = 16384, XINPUT_GAMEPAD_Y = 32768 };
typedef struct { WORD wButtons; uint8_t bLeftTrigger, bRightTrigger; int16_t sThumbLX, sThumbLY, sThumbRX, sThumbRY; } XINPUT_GAMEPAD;
typedef struct { DWORD dwPacketNumber; XINPUT_GAMEPAD Gamepad; } XINPUT_STATE;
typedef DWORD(WINAPI *XInputGetStateFn)(DWORD, XINPUT_STATE *);
static XInputGetStateFn xinput_get;   /* (never asked: the test publishes the XInput thread's reading itself) */
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x800
/* Windows: the gaming experience API set is there or not (api_set), and in Xbox mode or not (xbox_mode); how many times
   the game asked */
static int api_set = 1, xbox_mode, xbox_asked;
static int WINAPI fake_is_xbox_mode(void) { xbox_asked++; return xbox_mode; }
static int fake_module;
static HMODULE load(const char *name) {
    return api_set && !strcmp(name, "api-ms-win-gaming-experience-l1-1-0.dll") ? (HMODULE)&fake_module : NULL;
}
static HMODULE LoadLibraryExA(const char *name, void *file, unsigned flags) { (void)file; (void)flags; return load(name); }
static HMODULE LoadLibraryA(const char *name) { return load(name); }
static void *GetProcAddress(HMODULE m, const char *name) {
    return m == (HMODULE)&fake_module && !strcmp(name, "IsGamingFullScreenExperienceActive") ? (void *)fake_is_xbox_mode
                                                                                              : NULL;
}
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockShared(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockShared(SRWLOCK *p) { (void)p; }
static void AcquireSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { (void)p; }
typedef DWORD(WINAPI *LPTHREAD_START_ROUTINE)(void *);
static HANDLE CreateThread(void *a, size_t s, LPTHREAD_START_ROUTINE fn, void *arg, DWORD f, DWORD *id) { (void)a; (void)s; (void)fn; (void)arg; (void)f; (void)id; return NULL; }
static int CloseHandle(HANDLE h) { (void)h; return 1; }
static void Sleep(DWORD ms) { (void)ms; }
void hos_host_thread_register_self(const char *name) { (void)name; }
static void hos_log(const char *format, ...) { (void)format; }
static int64_t now_ns = 1000000000LL;
static int64_t hos_now_ns(void) { return now_ns; }
int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "stick_dead_zone") || !strcmp(field, "invert_camera_x") || !strcmp(field, "invert_camera_y") ? 0
         : otherwise;
}
static int sdl_count = 1;      /* (the controllers SDL has open: one, read at rest, as the builder's in Xbox mode) */
int hos_sdl_pads(uint64_t *buttons, int32_t stick[4], int *deck_builtin_input) {
    (void)buttons;
    if (deck_builtin_input) *deck_builtin_input = 0;
    memset(stick, 0, 4 * sizeof *stick);
    return sdl_count;
}
static void binds_load(void) {}
static void binds_fresh(void) {}
static int pad_bind[HOS_KEY_N][2] = {[HOS_KEY_TOGGLE_HUD] = {-1, -1}};
static int sampled_pad(int i, int k) { return pad_bind[i][k]; }
static LONG hud_bind_generation;
static uint64_t oc_consumed_pads;
"""

MAIN = r"""
#define PAD(p) (1ULL << HOS_PAD_##p)
static int32_t game_stick[4];
/* one read of the game's, 4 ms after the last: the pads' inputs it got (pad_raw_now, by position) */
static uint64_t game(void) {
    now_ns += 4000000;
    uint64_t b = 0;
    memset(game_stick, 0, sizeof game_stick);
    pads_read(&b, game_stick, NULL);
    return (uint64_t)(uint32_t)__atomic_load_n(&pad_raw_now, __ATOMIC_RELAXED);
}
/* what the XInput thread read last: its buttons (by position) and left stick, one controller there */
static void xinput(uint64_t raw, int32_t lx) {
    const int32_t s[4] = {lx, 0, 0, 0};
    xinput_publish(raw, s, 1);
}
/* the game's reads for ms: what any of them got */
static uint64_t over(int ms) {
    uint64_t got = 0;
    for (int t = 0; t < ms; t += 4) got |= game();
    return got;
}

int main(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;

    /* (#3399) Xbox mode on: SDL holds the controller and reads it at rest; XInput has its A held */
    xbox_mode = 1;
    xinput(PAD(SOUTH), 0);
    if (!(over(100) & PAD(SOUTH))) {
        fputs("FAIL: in Xbox mode, XInput's A, held while the builder's SDL reads its controller at rest, never reached "
              "the game (#3399: the Claw 8 EX; an Xbox pad the same)\n", stderr);
        return 1;
    }
    CHECK(game() == PAD(SOUTH));   /* (and keeps reaching it while held) */
    xinput(0, 20000);              /* (let go, the stick pushed: XInput's stick too) */
    CHECK((game() & PAD(SOUTH)) == 0 && game_stick[0] == 20000);   /* (the stick pushed is a way of its own too: HOS_PAD_LS_*) */
    xinput(0, 0);
    CHECK(over(40) == 0);
    /* (Windows is asked at most once a second, not at each read) */
    const int asked = xbox_asked;
    over(500);
    CHECK(xbox_asked <= asked + 1);

    /* Xbox mode turned off while the game runs: within a second XInput's are left to SDL again, as on main */
    xbox_mode = 0;
    over(1100);
    xinput(PAD(SOUTH), 0);
    CHECK((over(500) & PAD(SOUTH)) == 0);
    /* and on again: within a second they count */
    xbox_mode = 1;
    CHECK(over(1100) & PAD(SOUTH));
    CHECK(game() == PAD(SOUTH));
    xinput(0, 0);
    CHECK(over(40) == 0);

    /* no controller in SDL: XInput's pads as before, at once, Xbox mode or not */
    sdl_count = 0;
    xbox_mode = 0;
    over(1100);
    xinput(PAD(NORTH), 0);
    CHECK(game() == PAD(NORTH));
    xinput(0, 0);
    sdl_count = 1;
    CHECK(over(40) == 0);
    puts("PASS: in Xbox mode XInput's presses reach the game beside SDL's controller read at rest; off it they are left "
         "to SDL; the mode followed within a second, Windows asked once a second; with no SDL controller XInput's count "
         "at once");
    return 0;
}
"""

MAIN_NO_API = r"""
#define PAD(p) (1ULL << HOS_PAD_##p)
int main(void) {
    for (int i = 0; i < HOS_SW_N; i++) pad_bind[i][0] = pad_default[i], pad_bind[i][1] = -1;
    /* a Windows without the gaming experience API set (before 11 24H2): never in Xbox mode */
    api_set = 0;
    xbox_mode = 1;
    xinput_publish(PAD(SOUTH), (const int32_t[4]){0, 0, 0, 0}, 1);
    uint64_t got = 0;
    for (int t = 0; t < 2000; t += 4) {
        now_ns += 4000000;
        uint64_t b = 0;
        int32_t s[4] = {0};
        pads_read(&b, s, NULL);
        got |= (uint64_t)(uint32_t)__atomic_load_n(&pad_raw_now, __ATOMIC_RELAXED);
    }
    CHECK((got & PAD(SOUTH)) == 0 && xbox_asked == 0);
    puts("PASS: with no gaming experience API set, XInput's are left to SDL's controller");
    return 0;
}
"""


def build(cc, tmp, name, main_src):
    hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    state = hid[hid.index("static volatile LONG pad_raw_now;"):hid.index("uint32_t hos_pad_raw(")]
    # (the shared keyboard policy declares pad_count_now earlier in nn_hid.c, outside this slice)
    state += "\nstatic volatile LONG pad_count_now;   /* (the keyboard policy's; declared earlier in nn_hid.c) */\n" \
        if "pad_count_now" not in state else ""
    xinput = hid[hid.index("static volatile LONG xinput_pads_now;"):hid.index("static void pads_read(")]
    code = "\n".join((
        block(api, "enum { HOS_SW_A") + ";", block(api, "enum { HOS_PAD_SOUTH") + ";",
        block(api, "enum { HOS_KEY_MOVE_UP") + ";",
        re.search(r"^enum \{ HOS_PAD_TOUCHPAD = \d+ \};", api, re.M).group(0),
        PRELUDE,
        HOS_SETTING_C,
        "static const signed char pad_default[HOS_SW_N] = {1, 0, 3, 2, 7, 8, 9, 10, 15, 16, 6, 4, 13, 11, 14, 12};",
        block(hid, "static void stick_max("), block(hid, "static uint64_t hud_pad_mask("),
        block(hid, "static uint64_t bound_pad_buttons("), state,
        block(hid, "void hos_filter_stick("), "void hos_stick_range(int percent, int32_t v[4]);",
        block(hid, "static volatile LONG pad_left_raw["),
        xinput,
        block(hid, "static void pads_read("),
        main_src))
    src = Path(tmp) / (name + ".c")
    src.write_text(code, encoding="utf-8")
    exe = Path(tmp) / (name + ".exe")
    subprocess.run([*cc, "-std=c11", "-include", ENV_ON_H, "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                    "-Wno-unused-variable", "-o", str(exe), str(src)], check=True)
    return exe


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", help="the C compiler (a command with its arguments too); default $CC, else gcc or clang")
    a = p.parse_args()
    cc = parse_compiler(a.cc) if a.cc else compiler_command("CC", "gcc", "clang", "cc")
    # (the programs check pads_read with HOS_XINPUT off, as a player has it: a setting of the caller's must not turn it on)
    env = {k: v for k, v in os.environ.items() if k.upper() != "HOS_XINPUT"}
    failed = False
    with tempfile.TemporaryDirectory(prefix="longshot-xinput-xbox-mode-") as tmp:
        for name, src in (("xbox_mode", MAIN), ("no_api", MAIN_NO_API)):
            r = subprocess.run([str(build(cc, tmp, name, src))], capture_output=True, text=True, env=env)
            sys.stdout.write(r.stdout)
            sys.stderr.write(r.stderr)
            failed |= r.returncode != 0
    if failed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
