"""The overlays (the mods' UI with the start-up screen and the FPS counter, the menu) over the window's image: menu_record draws
them on the painter in one frame and one recording, the mods' UI (the start-up screen is the game side's: one of its screens;
the FPS counter the system mod fps-counter's, #2434) over the game and under the menu; nothing at all (no painter's
frame, no render pass, only ui::idle letting old textures go) while none shows.

python -I -B tests/test_fps_overlay_order.py [--cxx g++] [--source path/to/vk_menu.cpp]
Executes the real menu_record with recording stubs; no GPU or game data.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402

ROOT = Path(__file__).resolve().parents[1]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    p.add_argument("--source", type=Path, default=ROOT / "gpu/vk/vk_menu.cpp")
    a = p.parse_args()
    fn = block(a.source.read_text(encoding="utf-8"), "void menu_record(")
    colour_mode = 2 if "int colour_vision" in fn else 0
    fixture = f"#define EXPECTED_COLOUR_MODE {colour_mode}\n" + r'''#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
using VkCommandBuffer = int;
std::atomic<bool> open_now{false}, startup_on{false};
std::string calls;
bool can_draw = true;
float ease_step = 0;
int64_t prof_now() { return 1000; }
namespace paint { struct List; }
namespace ui {
struct Ctx { paint::List* d = nullptr; };
bool begin(uint32_t, uint32_t) { calls += "b"; return can_draw; }
void idle() { calls += "i"; }
void record(VkCommandBuffer cmd, uint32_t index, uint32_t w, uint32_t h, int colour_mode = 0) {
    CHECK(cmd == 1 && index == 2 && w == 640 && h == 360);
    CHECK(colour_mode == EXPECTED_COLOUR_MODE);
    calls += "r";
}
}
namespace mkwvk::rec {   // (RX_VK_RECORDER: the boundary before each painter's recording, logged as "d")
enum Bound { B_DIRECT };
void boundary(Bound) { calls += "d"; }
}
ui::Ctx ui_ctx(uint32_t, uint32_t) { return {}; }
void draw_menu(ui::Ctx&) { calls += "m"; }
bool ui_on = false;   // (vk_ui.h: UI's frame has something: drawn over the game, under the menu)
bool ui_shown() { return ui_on; }
void ui_draw(paint::List*) { calls += "2"; }
''' + fn + r'''
int main() {
    for (bool startup : {false, true}) for (bool menu : {false, true})
    for (bool can : {true, false}) for (bool ui : {false, true}) {
        ui_on = ui;
        open_now = menu;
        startup_on = startup;
        can_draw = can;
        calls.clear();
        menu_record(1, 2, 640, 360);
        if (!startup && !menu && !ui) {   // (nothing shows: no painter's frame at all, only the reaping)
            CHECK(calls == "i");
            continue;
        }
        if (!can) { CHECK(calls == "b"); continue; }                           // (no painter here: nothing recorded)
        std::string want = "b";
        if (ui) want += "2";
        if (menu) want += "m";
        want += "dr";   // (the recorder boundary right before the recording)
        CHECK(calls == want);
    }
    std::printf("PASS: one painter's frame and recording for whatever shows, in order, nothing while nothing shows\n");
}
'''
    with tempfile.TemporaryDirectory(prefix="fps-overlay-") as tmp:
        cpp = Path(tmp) / "fixture.cpp"
        exe = Path(tmp) / "fixture"
        if colour_mode:
            fixture = fixture.replace("menu_record(1, 2, 640, 360)", "menu_record(1, 2, 640, 360, EXPECTED_COLOUR_MODE)")
        cpp.write_text(fixture, encoding="utf-8")
        subprocess.run([a.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
