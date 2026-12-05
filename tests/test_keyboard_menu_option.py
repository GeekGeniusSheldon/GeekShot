"""A key the keyboard row refuses stays refused: judged where it happens, recorded only if it counts then.

Regression: Deck B arrives as a native confirm plus Steam's injected Escape. Nothing must accept it when Keyboard Auto
suppresses gameplay keys, and a controller hot-plugged or unplugged between the press and the next present must neither
lose a press the player was allowed nor replay one that was refused. A held arrow repeats only if its press was taken
(#1563).

The host's keyboard_counts() (host/nn_hid.c), the window's recording rule (host/display.c WM_KEYDOWN) and the UI's
repeats (gpu/vk/vk_ui_keys.h HeldRepeats) are compiled as they are against stand-ins. What the Insert menu does with a
taken press is the game's (cargo test -p api menu_input). No game, controller or desktop.

    python -I -B tests/test_keyboard_menu_option.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def block(text, marker):
    start = text.index(marker)
    end = text.index('{', start) + 1
    depth = 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    hid = (ROOT / 'host/nn_hid.c').read_text()
    display = (ROOT / 'host/display.c').read_text()
    policy = block(hid, 'static int keyboard_counts(')
    assert 'int hos_keyboard_counts(int vk) { return keyboard_counts(vk); }' in hid
    down = display[display.index('case WM_KEYDOWN: {'):display.index('case WM_SYSKEYDOWN:')]
    record = down[down.index('const int first ='):down.index('if (first && !counts && !way_out)')]
    source = r'''
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <initializer_list>
#include "gpu/vk/vk_ui_keys.h"
using LONG = int;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
enum { VK_INSERT = 45, VK_UP = 38, VK_ESCAPE = 27, VK_F1 = 112, VK_RETURN = 13, VK_TAB = 9 };
static LONG pad_count_now;
static int row_mode, pending_key;
#define HOS_SETTING(field, otherwise) ((void)sizeof #field, (void)(otherwise), row_mode)
static int hos_input_held() { return 0; }
// POLICY
static int hos_keyboard_counts(int vk) { return keyboard_counts(vk); }
static void hos_vk_note_key_press(unsigned key) { pending_key = (int)key; }
static void win_keydown(int key) {
    const WPARAM wp = (WPARAM)key;
    const LPARAM lp = 0;
    // RECORD
}
static int take() { const int key = pending_key; pending_key = 0; return key; }
static void check(bool ok, const char* what, int key) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s (%d)\n", what, key); std::exit(1); }
}
int main() {
    for (int key : {VK_ESCAPE, VK_RETURN, VK_TAB, VK_UP}) {
        row_mode = 0, pad_count_now = 1, win_keydown(key);
        pad_count_now = 0;
        check(take() == 0, "a press Auto refused beside a pad was delivered once the pad went away", key);
        row_mode = 1, pad_count_now = 1, win_keydown(key);
        row_mode = 0;
        check(take() == key, "a pad arriving before the present lost an allowed press", key);
        row_mode = 2, pad_count_now = 1, win_keydown(key);
        row_mode = 0, pad_count_now = 0;
        check(take() == 0, "a press Off refused was replayed", key);
        row_mode = 0, pad_count_now = 0, win_keydown(key);
        check(take() == key, "Auto without a pad refused the keyboard", key);
    }
    row_mode = 2, pad_count_now = 1;
    for (int key : {VK_F1, VK_INSERT}) {
        win_keydown(key);
        check(take() == key, "a way out was not recorded", key);
    }
    // a refused hold never repeats, not even once the row would allow the key
    mkwvk::ui_keys::HeldRepeats refused;
    int64_t t = 1000000000LL;
    row_mode = 0, pad_count_now = 1, win_keydown(VK_UP);
    check(!refused.tick(take() == VK_UP, true, t), "a refused press repeated at once", VK_UP);
    pad_count_now = 0;
    for (int64_t later : {400000000LL, 1200000000LL})
        check(!refused.tick(take() == VK_UP, true, t + later), "a refused hold repeated after the pad went away", VK_UP);
    // an accepted one does, and stops when let go
    mkwvk::ui_keys::HeldRepeats accepted;
    row_mode = 1, pad_count_now = 1, win_keydown(VK_UP);
    check(!accepted.tick(take() == VK_UP, true, t), "the press itself counted as a repeat", VK_UP);
    check(!accepted.tick(false, true, t + 300000000LL), "a repeat before 0.35 s", VK_UP);
    check(accepted.tick(false, true, t + 400000000LL), "an accepted hold did not repeat", VK_UP);
    check(!accepted.tick(false, false, t + 500000000LL), "a released key repeated", VK_UP);
    check(!accepted.tick(false, true, t + 900000000LL), "a key down again without a press repeated", VK_UP);
    std::puts("PASS: the keyboard row is judged at the key's event; a hot-plug neither loses an allowed press nor "
              "replays a refused one; only a taken press repeats");
}
'''.replace('// POLICY', policy).replace('    // RECORD', record)
    with tempfile.TemporaryDirectory(prefix='keyboard-menu-', dir=os.environ.get('TMPDIR')) as folder:
        src = Path(folder) / 'fixture.cpp'
        exe = Path(folder) / 'fixture'
        src.write_text(source)
        subprocess.run([a.cxx, '-std=c++20', '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT), str(src), '-o', str(exe)],
                       check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
