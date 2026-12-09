"""Game-free pop-out input from WM_KEYDOWN and SDL2/SDL3 event bytes through the renderer.

Both hosts retain fresh presses at capacity and coalesce repeats between reads. Their marked Page Up and Page Down
repeats go through the renderer, while Enter and other non-navigation repeats stay out of UI dispatch.
SDL events from a gone pop-out stay out of the game window's event switch.
With sources before the split queues, the host checks read the original combined queue.

python -I -B tests/test_popout_input.py [--cc COMPILER] [--cxx COMPILER]
"""
import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from compiler_command import compiler_command, parse_compiler  # noqa: E402
from srccut import between, block  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}", "--cxx", "{cxx_command}"]

ROOT = Path(__file__).resolve().parents[1]

COMMON = r'''#include "gpu/vk/vk_api.h"
#include <stdio.h>
#include <string.h>
/* VK */
/* QUEUES */
static int fails;
#define CHECK(what, x) do { if (!(x)) { printf("FAIL: %s\n", what); fails++; } } while (0)
'''

HOST = COMMON + r'''
static void AcquireSRWLockExclusive(void *l) { (void)l; }
static void ReleaseSRWLockExclusive(void *l) { (void)l; }
static int pop_lock;
/* POP */
static MkwVkPopout read_pop(Pop *p) {
    MkwVkPopout got = {0};
    MkwVkPopout *g = &got;
    /* DRAIN */
    return got;
}
static void key(int vk, int repeat);
static void check_keys(Pop *p) {
    key(VK_DOWN, 0);
    key(VK_DOWN, 1);
    key(VK_DOWN, 1);
    key(VK_RETURN, 0);
    key(VK_RETURN, 1);
    MkwVkPopout got = read_pop(p);
#ifdef SPLIT_POPOUT_QUEUES
    CHECK("Down and Enter each have a fresh press and one marked repeat",
          got.nkeys == 2 && got.keys[0] == VK_DOWN && got.keys[1] == VK_RETURN &&
          got.nrepeats == 2 && got.repeats[0] == (MKW_VK_POPOUT_REPEAT | VK_DOWN) &&
          got.repeats[1] == (MKW_VK_POPOUT_REPEAT | VK_RETURN));

    key(VK_DOWN, 1);
    got = read_pop(p);
    CHECK("a key still held repeats again after the read cleared both queues",
          got.nkeys == 0 && got.nrepeats == 1 && got.repeats[0] == (MKW_VK_POPOUT_REPEAT | VK_DOWN));

    for (int i = 0; i < MKW_VK_POPOUT_KEYS - 1; i++) key(VK_DOWN, 0);
    key(VK_F2, 1);
    key(VK_RETURN, 0);
    got = read_pop(p);
    CHECK("an F2 repeat leaves room for the final fresh Enter",
          got.nkeys == MKW_VK_POPOUT_KEYS && got.keys[MKW_VK_POPOUT_KEYS - 1] == VK_RETURN &&
          got.nrepeats == 1 && got.repeats[0] == (MKW_VK_POPOUT_REPEAT | VK_F2));
    for (int i = 0; i < MKW_VK_POPOUT_KEYS - 1; i++)
        CHECK("fresh presses keep their order", got.keys[i] == VK_DOWN);

    key(VK_PRIOR, 1);
    key(VK_NEXT, 1);
    got = read_pop(p);
    CHECK("Page Up and Page Down arrive as marked repeats",
          got.nkeys == 0 && got.nrepeats == 2 && got.repeats[0] == (MKW_VK_POPOUT_REPEAT | VK_PRIOR) &&
          got.repeats[1] == (MKW_VK_POPOUT_REPEAT | VK_NEXT));
    printf("PAGES %u %u\n", (unsigned)got.repeats[0], (unsigned)got.repeats[1]);
#else
    CHECK("the host delivers Down and Enter each with one marked repeat in the combined queue",
          got.nkeys == 4 && got.keys[0] == VK_DOWN && got.keys[1] == (MKW_VK_POPOUT_REPEAT | VK_DOWN) &&
          got.keys[2] == VK_RETURN && got.keys[3] == (MKW_VK_POPOUT_REPEAT | VK_RETURN));
    key(VK_DOWN, 1);
    got = read_pop(p);
    CHECK("a key still held repeats again after the read",
          got.nkeys == 1 && got.keys[0] == (MKW_VK_POPOUT_REPEAT | VK_DOWN));
#endif
}
'''

WINDOWS = r'''#include <stdint.h>
typedef void *HWND;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM;
typedef intptr_t LRESULT;
typedef unsigned UINT;
typedef void *HBITMAP;   /* (the Pop's painted picture, not read here) */
enum { WM_KEYDOWN = 0x100, WM_SYSKEYDOWN = 0x104 };
''' + HOST + r'''
static Pop pop;
static HWND const the = (HWND)&pop;
static Pop *pop_of_window(HWND w) { return w == the ? &pop : NULL; }
static short GetKeyState(int vk) { (void)vk; return 0; }
static uint32_t clipboard_line(HWND w, uint32_t *out, uint32_t max) { (void)w; (void)out; (void)max; return 0; }
static LRESULT key_message(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    /* KEYDOWN */
    default: break;
    }
    return -1;
}
static void key(int vk, int repeat) {
    key_message(the, WM_KEYDOWN, (WPARAM)vk, 1 | ((LPARAM)repeat << 30));
}
int main(void) {
    check_keys(&pop);
    return fails ? 1 : 0;
}
'''

LINUX = "#define _GNU_SOURCE\n" + HOST + r'''
#include "host/hos_sdl.h"
enum { POP_MAX = /* MAX */ };
static Pop pops[POP_MAX];
void hos_sdl_text_input(void *window, int on) { (void)window; (void)on; }
char *hos_sdl_clipboard(void) { return NULL; }
void hos_sdl_free(void *p) { (void)p; }
void *window = &fails;
static uint32_t game_id = 3;
uint32_t hos_sdl_window_id(void *w) { return w == window ? game_id : 0; }
static void pop_focus_publish(void) {}
static void hos_background_focus_changed(void) {}
static uint32_t sdl_button_bit(int b) { return 1u << (b - 1); }
static void pop_text_utf8(Pop *p, const char *utf8, int first_line) { (void)p; (void)utf8; (void)first_line; }
static void pop_expose(Pop *p) { (void)p; }   /* (the picture shown again when uncovered: not keys) */
/* SCANCODE_VK */
/* UI_KEY_VK */
static int version;
/* (hos_sdl.c's table, as the decoder reads it: no SDL2 version to ask here, so a wheel event's point is its SDL3 one) */
static struct { void *GetVersion; } f;
#define CALL(type, fn) ((type)f.fn)
/* DECODER */
/* POPOUT_EVENT */
static void key(int vk, int repeat) {
    int32_t scancode, keycode;
    switch (vk) {
    case VK_DOWN:  scancode = 81; keycode = 0x40000051; break;
    case VK_RETURN: scancode = 40; keycode = 13; break;
    case VK_F2:    scancode = 59; keycode = 0x4000003b; break;
    case VK_PRIOR: scancode = 75; keycode = 0x4000004b; break;
    case VK_NEXT:  scancode = 78; keycode = 0x4000004e; break;
    default: CHECK("fixture key is mapped", 0); return;
    }
    uint8_t raw[128] = {0};
    const uint32_t type = 0x300, id = 7;
    memcpy(raw, &type, 4);
    if (version == 3) {
        memcpy(raw + 16, &id, 4);
        memcpy(raw + 24, &scancode, 4);
        memcpy(raw + 28, &keycode, 4);
        raw[36] = 1;   /* down */
        raw[37] = (uint8_t)repeat;
    } else {
        memcpy(raw + 8, &id, 4);
        raw[12] = 1;   /* state: pressed */
        raw[13] = (uint8_t)repeat;
        memcpy(raw + 16, &scancode, 4);
        memcpy(raw + 20, &keycode, 4);
    }
    HosSdlEvent e;
    read_event(raw, &e);
    CHECK("SDL decoded a pop-out key down with the original repeat flag",
          e.type == HOS_SDL_EV_KEY_DOWN && e.window == id && e.repeat == repeat);
    CHECK("a pop-out window's key is its own", popout_event(&e) == 1);
}
static int routed(uint32_t sdl3_type, uint8_t sdl2_event, uint32_t id) {
    const uint32_t type = version == 2 && sdl2_event ? 0x200 : sdl3_type;
    uint8_t raw[128] = {0};
    memcpy(raw, &type, 4);
    memcpy(raw + (version == 3 ? 16 : 8), &id, 4);
    if (version == 2) raw[12] = sdl2_event;
    HosSdlEvent e;
    read_event(raw, &e);
    return popout_event(&e);
}
int main(void) {
    Pop *p = &pops[2];
    p->w = &pops, p->id = 7;
    for (version = 2; version <= 3; version++) {
        check_keys(p);
        static const uint32_t sdl3[] = {0x20f, 0x20d, 0x210};
        static const uint8_t sdl2[] = {13, 11, 14};
        game_id = 3;
        for (size_t i = 0; i < sizeof sdl2 / sizeof sdl2[0]; i++) {
            CHECK("focus lost, leave and close from a gone pop-out stay out of the game",
                  routed(sdl3[i], sdl2[i], 9) == 1);
            CHECK("the game window's own events still reach it", routed(sdl3[i], sdl2[i], 3) == 0);
        }
        CHECK("a quit event reaches the game", routed(0x100, 0, 0) == 0);
        game_id = 0;
        CHECK("an unknown window's event reaches the game when its own window id is unavailable",
              routed(0x20f, 13, 9) == 0);
    }
    return fails ? 1 : 0;
}
'''

RENDERER = COMMON + r'''#include "gpu/vk/ui_draw.h"
#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>
/* REPEAT_KEYS */
uint32_t reserved_keys[8] = {};
static bool pad_last = false;
/* UTF8_PUT */
/* NAV_OF */
/* RESERVED */
/* UI_HEARS */
/* PUT_KEY */
/* POPOUT_KEYS */

int main(int argc, char **argv) {
    CHECK("both page codes from Windows, SDL2 and SDL3 are available", argc == 7);
    for (int i = 1; i + 1 < argc; i += 2) {
        MkwVkPopout pop{};
        pop.nkeys = 1;
        pop.keys[0] = VK_RETURN;
        pop.nrepeats = 5;
        pop.repeats[0] = (uint16_t)std::strtoul(argv[i], nullptr, 10);
        pop.repeats[1] = (uint16_t)std::strtoul(argv[i + 1], nullptr, 10);
        pop.repeats[2] = MKW_VK_POPOUT_REPEAT | VK_DOWN;
        pop.repeats[3] = MKW_VK_POPOUT_REPEAT | 'S';
        pop.repeats[4] = MKW_VK_POPOUT_REPEAT | VK_RETURN;
        MkwUiInput in{};
        std::vector<uint16_t> keys, repeats;
        std::string typed;
        popout_keys(in, keys, repeats, typed, pop, 0);
        const uint16_t expected[] = {VK_PRIOR, VK_NEXT, VK_DOWN, 'S'};
        CHECK("host page repeats and list keys arrive as unmarked navigation repeats",
              in.nrepeat_keys == std::size(expected) && in.repeat_keys &&
              std::equal(std::begin(expected), std::end(expected), in.repeat_keys));
        CHECK("Enter confirms once and repeats do not become fresh presses or nav bits",
              keys == std::vector<uint16_t>({VK_RETURN}) && in.nav == MKW_UI_NAV_CONFIRM);
        keys.clear(), repeats.clear();
        in = {};
        popout_keys(in, keys, repeats, typed, pop, MKW_UI_OUT_LISTENS);
        CHECK("while already listening a Keybind gets the fresh press only",
              keys == std::vector<uint16_t>({VK_RETURN}) && repeats.empty());
    }

    MkwVkPopout pop{};
    pop.nrepeats = 1;
    pop.repeats[0] = MKW_VK_POPOUT_REPEAT | VK_F2;
    pop.ntext = 1;
    pop.text[0] = 0x7F;
    MkwUiInput in{};
    in.nav = MKW_UI_NAV_DOWN;
    std::vector<uint16_t> keys, repeats;
    std::string typed;
    pad_last = true;
    popout_keys(in, keys, repeats, typed, pop, 0);
    CHECK("a rejected repeat leaves controller prompts and navigation alone",
          pad_last && in.nav == MKW_UI_NAV_DOWN && keys.empty() && repeats.empty());
    popout_keys(in, keys, repeats, typed, pop, MKW_UI_OUT_TEXT);
    CHECK("discarded text leaves the controller prompts alone", pad_last && typed.empty());
    pop.text[0] = 'x';
    popout_keys(in, keys, repeats, typed, pop, MKW_UI_OUT_TEXT);
    CHECK("accepted text switches to keyboard prompts", !pad_last && typed == "x");
    return fails ? 1 : 0;
}
'''


def source(path):
    return (ROOT / path).read_text(encoding="utf-8")


def host_parts(host):
    # (a host's Pop holds its popOutOnTop state, PopTop (#3478, the SDL host), where it has one: cut with it)
    top = block(host, "typedef struct PopTop {") + " PopTop;\n" if "typedef struct PopTop {" in host else ""
    return {
        "/* POP */": top + block(host, "typedef struct Pop {") + " Pop;",
        "/* DRAIN */": between(host, "g->nkeys = p->nkeys", "\n    }"),
    }


def run(command, suffix, code, name, tmp, args=()):
    src, exe = Path(tmp) / (name + suffix), Path(tmp) / (name + ".exe")
    src.write_text(code, encoding="utf-8")
    r = subprocess.run(command + ["-I", str(ROOT), "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)],
                       capture_output=True, text=True)
    if r.returncode:
        return [], "FAIL: %s did not compile:\n%s%s" % (name, r.stdout, r.stderr)
    r = subprocess.run([str(exe), *args], capture_output=True, text=True)
    if r.returncode:
        return [], r.stdout + r.stderr + "FAIL: %s (exit %d)\n" % (name, r.returncode)
    pages = [word for line in r.stdout.splitlines() if line.startswith("PAGES ") for word in line.split()[1:]]
    return pages, ""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc")
    p.add_argument("--cxx")
    a = p.parse_args()
    api = source("gpu/vk/vk_api.h")
    split_queues = "MKW_VK_POPOUT_REPEATS" in api
    queues = "#define SPLIT_POPOUT_QUEUES" if split_queues else ""
    if "MKW_VK_POPOUT_REPEAT" not in api:
        # main gives no marked repeats. Use the expected mark to check what its hosts actually deliver.
        queues = "#define MKW_VK_POPOUT_REPEAT 0x100"

    cc = parse_compiler(a.cc) if a.cc else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0]:
        raise SystemExit("missing C compiler (set CC or install gcc or clang)")

    vk = "\n".join(re.findall(r"^#define VK_\w+ 0x[0-9A-Fa-f]+", source("host/posix/windows.h"), re.M))

    def fill(code, parts):
        for k, v in {"/* VK */": vk, "/* QUEUES */": queues, **parts}.items():
            assert code.count(k) == 1, k
            code = code.replace(k, v)
        return code

    win = source("host/display.c")
    proc = block(win, "static LRESULT CALLBACK pop_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {")
    windows = fill(WINDOWS, {**host_parts(win), "/* KEYDOWN */": between(proc, "case WM_KEYDOWN:", "case WM_SYSCHAR:")})

    sdl = source("host/posix/display_sdl.c")
    events = source("host/hos_sdl.c")
    linux = fill(LINUX, {
        **host_parts(sdl),
        "/* MAX */": re.search(r"\bPOP_MAX\s*=\s*(\d+)", sdl).group(1),
        "/* SCANCODE_VK */": block(sdl, "static int scancode_vk(int sc) {"),
        "/* UI_KEY_VK */": block(sdl, "static int ui_key_vk(int keycode, int scancode) {"),
        "/* DECODER */": between(events, "static void event_text(", "int hos_sdl_wait_event("),
        "/* POPOUT_EVENT */": block(sdl, "static int popout_event(const HosSdlEvent *e) {"),
    })

    with tempfile.TemporaryDirectory(prefix="popout-keys-") as tmp:
        windows_pages, windows_error = run(cc + ["-std=c11"], ".c", windows, "windows", tmp)
        linux_pages, linux_error = run(cc + ["-std=gnu11"], ".c", linux, "linux", tmp)
        if windows_error or linux_error:
            raise SystemExit(windows_error + linux_error)
        if not split_queues:
            print("PASS: pop-out host input on Windows, SDL2 and SDL3")
            return

        cxx = parse_compiler(a.cxx) if a.cxx else compiler_command("CXX", "g++", "clang++")
        if not cxx or not cxx[0]:
            raise SystemExit("missing C++ compiler (set CXX or install g++ or clang++)")
        ui = source("gpu/vk/vk_ui.cpp")
        renderer = fill(RENDERER, {
            "/* REPEAT_KEYS */": re.search(r"^constexpr int kRepeatKeys\[\] = \{[^}]*\};", ui, re.M).group(0),
            "/* UTF8_PUT */": block(ui, "void utf8_put(std::string& out, uint32_t c) {"),
            "/* NAV_OF */": block(ui, "static uint32_t nav_of(int vk) {"),
            "/* RESERVED */": block(ui, "static bool reserved(int vk) {"),
            "/* UI_HEARS */": block(ui, "static bool ui_hears(int vk, bool listens) {"),
            "/* PUT_KEY */": block(ui, "static void put_key(MkwUiInput& in, std::vector<uint16_t>& keys, int vk) {"),
            "/* POPOUT_KEYS */": block(ui, "static void popout_keys("),
        })
        _, renderer_error = run(cxx + ["-std=c++20"], ".cpp", renderer, "renderer", tmp, windows_pages + linux_pages)
        if renderer_error:
            raise SystemExit(renderer_error)
    print("PASS: pop-out input through Windows, SDL2, SDL3 and the renderer")


if __name__ == "__main__":
    main()
