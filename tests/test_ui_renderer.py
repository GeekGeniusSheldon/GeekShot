"""UI's drawer (gpu/vk/vk_ui.cpp, the mods' UI drawn on the renderer's painter, vk_paint.h; its contract
docs/dev/reference/ui-draw-list.md), game-free:

  - the C twins of the draw list and the input (gpu/vk/ui_draw.h) compiled as C and as C++, their static_asserts holding
    the sizes and offsets the Rust twins (game/crates/ui/src/draw.rs, input.rs) test too;
  - the wiring, in the source: nothing with a host that has no UI; the Insert menu's page asked for at UI's first tick
    with the menu open, not only by a draw of it (headless, the menu is drawn only into a shot); MkwVkHost's three members of
    version 64 after 56's, and host/rx_backend.c's table filling them; UI drawn inside the painter's frame under the menu, its
    tick first in menu_tick; only changed pages and fresh images uploaded, no pipeline of its own; the
    switch's row.

python -I -B tests/test_ui_renderer.py [--cxx g++]
"""
import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402
from vk_host_members import api_version, host_members, host_sets, host_table, in_order  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu/vk"


class Checks:
    def __init__(self):
        self.failures = []

    def true(self, what, ok, detail=""):
        if not ok:
            self.failures.append(what + ("\n    " + str(detail)[:1500] if detail else ""))

    def eq(self, what, got, want):
        self.true(what, got == want, "got %r, want %r" % (got, want))


def check_header_compiles(cxx, tmp, c):
    """ui_draw.h as C (game.h's way) and as C++, its static_asserts held; and the numbers the Rust twins test"""
    src = tmp / "ui_draw_check.c"
    src.write_text('#include "ui_draw.h"\nint main(void) { return MKW_UI_VERSION == 8u ? 0 : 1; }\n', encoding="utf-8")
    for lang, std in (("c", "c11"), ("c++", "c++17")):
        r = subprocess.run([cxx, "-x", lang, "-std=" + std, "-fsyntax-only", "-Wall", "-Wextra", "-Werror", "-I", str(VK), str(src)],
                           capture_output=True, text=True, timeout=120)
        c.true("ui_draw.h compiles as %s, its sizes held" % lang, r.returncode == 0, r.stdout + r.stderr)
    draw = (ROOT / "game/crates/ui/src/draw.rs").read_text(encoding="utf-8")
    for line in ("size_of::<Quad>(), 112", "size_of::<Vertex>(), 24", "size_of::<Clip>(), 48", "size_of::<Batch>(), 20",
                 "size_of::<Page>(), 48", "size_of::<Image>(), 24", "pub const VERSION: u32 = 8;"):
        c.true("draw.rs: its twins hold %s, as ui_draw.h" % line, line in draw)
    header = (VK / "ui_draw.h").read_text(encoding="utf-8")
    c.true("ui_draw.h: the frame is 144 bytes, as draw.rs's FrameC (24 + 9 pointers + 10 counts + the roots' pointer)",
           "sizeof(MkwUiFrame) == 144" in header and "size_of::<FrameC>(), 24 + 9 * 8 + 10 * 4 + 8" in draw)
    for name, value in (("SHAPE", "0u"), ("SHADOW", "1u"), ("MASK", "2u"), ("IMAGE", "3u"), ("GRADIENT", "4u")):
        c.true("ui_draw.h: MKW_UI_QUAD_%s is %s, as draw.rs's" % (name, value), "#define MKW_UI_QUAD_%s %s" % (name, value) in header)


def check_wiring(c):
    ui = (VK / "vk_ui.cpp").read_text(encoding="utf-8")
    for fn in ("void ui_tick() {", "void ui_draw(paint::List* dl) {"):
        body = block(ui, fn)
        c.true("vk_ui.cpp: %s does nothing with a host that has no UI (its first line)" % fn.split("(")[0],
               body.split("\n")[1].strip().startswith("if (!usable()"), body[:300])
    tex = block(ui, "void take_textures(const MkwUiFrame& f) {")
    c.true("vk_ui.cpp: a page uploads its dirty rect alone, an image only when fresh",
           "(int)p.dirty[0], (int)p.dirty[1], (int)p.dirty[2], (int)p.dirty[3], p.pixels" in tex
           and "if (!im.fresh || !im.rgba) continue;" in tex)
    draw = block(ui, "void ui_draw(paint::List* dl) {")
    c.true("vk_ui.cpp: a frame with the same lists takes no texture change again",
           "if (!f->same || f->serial != serial_taken)" in draw)
    c.true("vk_ui.cpp: no pipeline of its own (the painter's lists, vk_paint.cpp)",
           "vkCmd" not in ui and "VkPipeline" not in ui)
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    record = block(menu, "void menu_record(")
    overlays = block(menu, "void draw_overlays(")
    c.true("vk_menu.cpp: UI drawn in the overlays' frame, before the menu (under it)",
           "draw_overlays(c, ui, open);" in record
           and 0 <= overlays.index("ui_draw(c.d);") < overlays.index("if (open) draw_menu(c);"), overlays[:400])
    c.true("vk_menu.cpp: a frame of UI's begins a painter's frame (its textures are taken each present)",
           "!open && !ui) {" in record)
    tick = block(menu, "void menu_tick() {")
    c.true("vk_menu.cpp: UI's tick first (its window's keys before the menu reads its own)",
           tick[tick.index("{") + 1:].lstrip().startswith("ui_tick();"))
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    # (version 64's after version 56's, the last before them; later versions' after them: tests/vk_host_members.py)
    c.true("vk_api.h: version 64's three members together in MkwVkHost, after version 56's",
           in_order(host_members(api), ["game_world_models", "ui_present", "ui_theme", "ui_font"]))
    c.true("vk_api.h: MKWVK_API_VERSION 64 or later", api_version(api) >= 64)
    c.true("vk_api.h: version 66's input method and clipboard together, after version 65's",
           in_order(host_members(api), ["engine_text", "text_compose", "text_area", "clipboard_put"]))
    backend = (ROOT / "host/rx_backend.c").read_text(encoding="utf-8")
    c.true("host/rx_backend.c: vk_host sets them to the game side's",
           not host_sets(host_table(backend), [("ui_present", "game_ui_present"), ("ui_theme", "game_ui_theme"),
                                               ("ui_font", "game_ui_font")]))
    c.true("host/rx_backend.c: and version 65's and 66's to theirs",
           not host_sets(host_table(backend), [("engine_text", "game_engine_text"), ("text_compose", "host_text_compose"),
                                               ("text_area", "host_text_area"), ("clipboard_put", "host_clipboard_put")]))
    game = (ROOT / "game/game.h").read_text(encoding="utf-8")
    for decl in ("const struct MkwUiFrame *game_ui_present(", "void game_ui_theme(int theme);",
                 "void game_ui_font(const unsigned char *data, size_t len);"):
        c.true("game/game.h declares %s" % decl, decl in game)


def check_menu_page_asked_at_once(c):
    """The Insert menu's page is asked for at UI's first tick with the menu open, not only by a draw of the menu: headless,
    the menu is drawn only into a shot (RX_VK_SHOT_MENU), so a page asked for by the draw alone was laid out after the
    first shot, which said "The menu is starting." however long after Insert it was taken"""
    ui = (VK / "vk_ui.cpp").read_text(encoding="utf-8")
    menu = (VK / "vk_menu.cpp").read_text(encoding="utf-8")
    tick = block(ui, "void ui_tick() {")
    asks, reads = tick.find("menu_host_ask("), tick.find("const bool asked_host")
    c.true("vk_ui.cpp: ui_tick asks for the menu's page itself (menu_host_ask) while the menu is open, before it reads the ask",
           0 <= asks < reads, tick[:600])
    has = "void menu_host_ask(" in menu and "void host_rects(" in menu
    c.true("vk_menu.cpp: menu_host_ask and host_rects, the hosted page's rects worked out without a draw", has)
    if has:
        c.true("vk_menu.cpp: menu_host_ask asks for system/menu's page at host_rects' rects",
               "host_rects(" in block(menu, "void menu_host_ask(") and "ui_host(" in block(menu, "void menu_host_ask("))
        c.true("vk_menu.cpp: the draw asks at the same rects (host_rects), so the page asked for early is not laid out again",
               "host_rects(" in block(menu, "void draw_options("))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    cxx = shutil.which(a.cxx)
    if not cxx:
        raise SystemExit("C++ compiler not found: " + a.cxx)
    c = Checks()
    with tempfile.TemporaryDirectory(prefix="ui-renderer-") as tmp:
        check_header_compiles(cxx, Path(tmp), c)
    check_wiring(c)
    check_menu_page_asked_at_once(c)
    if c.failures:
        print("FAIL: " + "\n".join(c.failures))
        sys.exit(1)
    print("PASS: UI's drawer (the draw list's C twins, the wiring)")


if __name__ == "__main__":
    main()
