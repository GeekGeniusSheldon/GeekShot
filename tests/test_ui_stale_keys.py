"""Keys pressed while the Insert menu is closed do not move it when it opens again. No game or GPU needed: take_keys of
gpu/vk/vk_ui.cpp, and the drop of the keys nobody took, are compiled with a stub of the host's key queue.

The window latches every key pressed (MkwVkHost.take_key_press) until someone takes it, and take_keys runs only on the
presents whose keys are UI's. W, A, S, D and Space pressed in play stayed latched, and the menu's first take after it
opened again got them: arrows and Confirm, so walking changed the focused row. A key pressed as the menu takes the
keyboard again is the menu's and must arrive.
Run: python3 -I tests/test_ui_stale_keys.py [--cxx g++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import block  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

PREFIX = r'''
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { VK_UP = 0x26, VK_DOWN = 0x28, VK_LEFT = 0x25, VK_RIGHT = 0x27, VK_RETURN = 0x0D, VK_ESCAPE = 0x1B, VK_PRIOR = 0x21,
       VK_NEXT = 0x22, VK_DELETE = 0x2E };
enum { MKW_UI_NAV_UP = 1, MKW_UI_NAV_DOWN = 2, MKW_UI_NAV_LEFT = 4, MKW_UI_NAV_RIGHT = 8, MKW_UI_NAV_CONFIRM = 16,
       MKW_UI_NAV_BACK = 32, MKW_UI_NAV_TAB_PREV = 64, MKW_UI_NAV_TAB_NEXT = 128, MKW_UI_NAV_RESET = 256 };
struct MkwUiInput { uint32_t nav; };
static int queue[256];   // (the window's latched key presses)
static int take(int vk) { const int g = queue[vk]; queue[vk] = 0; return g; }
static struct { int (*take_key_press)(int); } host_v{take}, *host = &host_v;
static bool pad_last = true;
static bool menu_open = true;
static bool menu_is_open() { return menu_open; }
std::atomic<bool> ui_debug_vk[256];
#define MKW_UI_OUT_LISTENS 2048u
std::atomic<uint32_t> asked{0};
static bool usable() { return true; }
[[maybe_unused]] static bool keys_taken;   // (vk_ui.cpp's: whether this present's take_keys ran)
'''

FIXTURE = r'''
/// One present, as menu_tick runs it: ui_tick (take_keys, while the keys are UI's), then the drop of what nobody took.
static std::vector<uint16_t> present(bool takes) {
    keys_taken = false;
    MkwUiInput in{};
    std::vector<uint16_t> keys;
    if (takes) take_keys(in, keys, true);
    ui_drop_untaken_keys();
    return keys;
}
int main() {
    present(true);   // (the menu open)
    menu_open = false;
    ui_debug_vk['K'].store(true);   // (a mod's debug page key: mods_debug_keys', not the drop's)
    for (int i = 0; i < 100; i++) {   // (in play: walking, jumping)
        queue['W'] = queue['A'] = queue['S'] = queue['D'] = queue[' '] = 1;
        queue['K'] = queue[0x70] = 1;
        present(false);
        CHECK(queue['K'] == 1 && queue[0x70] == 1);   // (left for their own readers: the debug page, menu_tick)
    }
    menu_open = true;
    queue['K'] = 0;
    CHECK(present(true).empty());   // (nothing pressed in play reaches the page)
    // (the menu opened again, a key pressed between its last present without the keyboard and its first with it)
    menu_open = false;
    queue['W'] = 1;
    present(false);
    menu_open = true;
    queue['D'] = 1;
    const std::vector<uint16_t> keys = present(true);
    CHECK(keys.size() == 1 && keys[0] == 'D');   // (the fresh press kept, the one from play gone)
    puts("keys pressed in play are dropped, a press as the menu takes the keyboard is kept");
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    args = p.parse_args()
    src_ui = (ROOT / "gpu/vk/vk_ui.cpp").read_text(encoding="utf-8")
    fn = block(src_ui, "static void take_keys(MkwUiInput& in, std::vector<uint16_t>& keys, bool hosting)")
    nav = block(src_ui, "static uint32_t nav_of(int vk)")
    # (what take_keys calls: the keys UI hears, and a key with its moves, when vk_ui.cpp has them)
    for sig in ("static bool ui_hears(int vk, bool listens)",
                "static void put_key(MkwUiInput& in, std::vector<uint16_t>& keys, int vk)"):
        if sig in src_ui:
            nav += "\n" + block(src_ui, sig)
    # (without the drop, as before the fix, the check runs and fails on what reaches the page)
    sig = "void ui_drop_untaken_keys()"
    drop = "static void ui_drop_untaken_keys() {}"
    if sig in src_ui:
        drop = block(src_ui, sig)
        tick = block((ROOT / "gpu/vk/vk_menu.cpp").read_text(encoding="utf-8"), "void menu_tick()")
        assert "ui_drop_untaken_keys()" in tick, "menu_tick drops the keys nobody took"
    with tempfile.TemporaryDirectory(prefix="ui-stale-keys-") as tmp:
        src = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / ("fixture.exe" if sys.platform == "win32" else "fixture")
        src.write_text(PREFIX + nav + "\n" + fn + "\n" + drop + "\n" + FIXTURE, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++17", "-Wall", "-Wextra", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the menu opens without the keys pressed in play")


if __name__ == "__main__":
    main()
