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
sys.path.insert(0, str(Path(__file__).resolve().parent))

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
static uint32_t reserved_keys[8];
static void reserve(int vk, bool on) { reserved_keys[vk >> 5] = on ? reserved_keys[vk >> 5] | 1u << (vk & 31) : reserved_keys[vk >> 5] & ~(1u << (vk & 31)); }
#define MKW_UI_OUT_LISTENS 2048u
std::atomic<uint32_t> asked{0};
[[maybe_unused]] static bool keys_taken;   // (vk_ui.cpp's: whether this present's take_keys ran)
'''

FIXTURE = r'''
/// One present, as ui_tick runs it: take_keys while the keys are UI's, then the drop of what nobody took.
static std::vector<uint16_t> present(bool takes) {
    keys_taken = false;
    MkwUiInput in{};
    std::vector<uint16_t> keys;
    if (takes) take_keys(in, keys);
    drop_untaken_keys();
    return keys;
}
int main() {
    present(true);   // (the menu open)
    reserve('K', true), reserve(0x70, true);   // (the game's own this present: a debug page's key and F1)
    for (int i = 0; i < 100; i++) {   // (in play: walking, jumping)
        queue['W'] = queue['A'] = queue['S'] = queue['D'] = queue[' '] = 1;
        queue['K'] = queue[0x70] = 1;
        present(false);
        CHECK(queue['K'] == 1 && queue[0x70] == 1);   // (left for the game)
    }
    reserve('K', false);
    queue['K'] = 0;
    CHECK(present(true).empty());   // (nothing pressed in play reaches the page)
    // (the menu opened again, a key pressed between its last present without the keyboard and its first with it)
    queue['W'] = 1;
    present(false);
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
    # (take_keys and what it calls: the keys UI hears, and a key with its moves; the drop at ui_tick's end)
    fn = "".join(block(src_ui, sig) + "\n" for sig in (
        "static uint32_t nav_of(int vk)", "static bool reserved(int vk)", "static bool ui_hears(int vk, bool listens)",
        "static void put_key(MkwUiInput& in, std::vector<uint16_t>& keys, int vk)",
        "static void take_keys(MkwUiInput& in, std::vector<uint16_t>& keys)", "static void drop_untaken_keys()"))
    assert "~DropUntaken() { drop_untaken_keys(); }" in block(src_ui, "void ui_tick()"), "ui_tick drops the keys nobody took"
    with tempfile.TemporaryDirectory(prefix="ui-stale-keys-") as tmp:
        src = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / ("fixture.exe" if sys.platform == "win32" else "fixture")
        src.write_text(PREFIX + fn + "\n" + FIXTURE, encoding="utf-8")
        subprocess.run([args.cxx, "-std=c++17", "-Wall", "-Wextra", str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("PASS: the menu opens without the keys pressed in play")


if __name__ == "__main__":
    main()
