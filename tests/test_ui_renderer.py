"""UI's drawer (gpu/vk/vk_ui.cpp, the mods' UI drawn on the renderer's painter, vk_paint.h; its contract
docs/dev/reference/ui-draw-list.md), game-free:

  - the C twins of the draw list and the input (gpu/vk/ui_draw.h) compiled as C and as C++, their static_asserts holding
    the sizes and offsets the Rust twins (game/crates/ui/src/draw.rs, input.rs) test too;
  - the wiring, in the source: nothing with a host that has no UI; the game's page drawn last
    with the menu open, not only by a draw of it (headless, the menu is drawn only into a shot); MkwVkHost's three members of
    version 64 after 56's, and host/rx_backend.c's table filling them; UI drawn inside the painter's frame under the menu, its
    tick first in renderer_tick; only changed pages and fresh images uploaded, no pipeline of its own; the
    switch's row.

python -I -B tests/test_ui_renderer.py [--cxx clang++]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from menu_model_fixture import renderer_text   # noqa: E402
from srccut import between, block   # noqa: E402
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
    """ui_draw.h as C (game.h's way) and as C++, its static_asserts and MKW_UI_VERSION held at compile time; and the numbers
    the Rust twins test"""
    src = tmp / "ui_draw_check.c"
    src.write_text('#include "ui_draw.h"\n#ifdef __cplusplus\nstatic_assert(MKW_UI_VERSION == 16u, "draw.rs VERSION");\n'
                   '#else\n_Static_assert(MKW_UI_VERSION == 16u, "draw.rs VERSION");\n#endif\nint main(void) { return 0; }\n',
                   encoding="utf-8")
    for lang, std in (("c", "c11"), ("c++", "c++17")):
        r = subprocess.run([cxx, "-x", lang, "-std=" + std, "-fsyntax-only", "-Wall", "-Wextra", "-Werror", "-I", str(VK), str(src)],
                           capture_output=True, text=True, timeout=120)
        c.true("ui_draw.h compiles as %s, its sizes held" % lang, r.returncode == 0, r.stdout + r.stderr)
    draw = (ROOT / "game/crates/ui/src/draw.rs").read_text(encoding="utf-8")
    for line in ("size_of::<Quad>(), 112", "size_of::<Vertex>(), 24", "size_of::<Clip>(), 48", "size_of::<Batch>(), 20",
                 "size_of::<Page>(), 48", "size_of::<Image>(), 24", "pub const VERSION: u32 = 16;"):
        c.true("draw.rs: its twins hold %s, as ui_draw.h" % line, line in draw)
    header = (VK / "ui_draw.h").read_text(encoding="utf-8")
    c.true("ui_draw.h: the frame is 144 bytes, as draw.rs's FrameC (24 + 9 pointers + 10 counts + the roots' pointer)",
           "sizeof(MkwUiFrame) == 144" in header and "size_of::<FrameC>(), 24 + 9 * 8 + 10 * 4 + 8" in draw)
    for name, value in (("SHAPE", "0u"), ("SHADOW", "1u"), ("MASK", "2u"), ("IMAGE", "3u"), ("GRADIENT", "4u")):
        c.true("ui_draw.h: MKW_UI_QUAD_%s is %s, as draw.rs's" % (name, value), "#define MKW_UI_QUAD_%s %s" % (name, value) in header)


def check_wiring(c):
    ui = (VK / "vk_ui.cpp").read_text(encoding="utf-8")
    for fn in ("void ui_tick() {", "static void draw_ui(paint::List* dl, bool draw_popouts) {"):
        body = block(ui, fn)
        c.true("vk_ui.cpp: %s does nothing with a host that has no UI (its first line)" % fn.split("(")[0],
               body.split("\n")[1].strip().startswith("if (!usable()"), body[:300])
    tex = block(ui, "void take_textures(const MkwUiFrame& f) {")
    c.true("vk_ui.cpp: a page uploads its dirty rect alone, an image only when fresh",
           "(int)p.dirty[0], (int)p.dirty[1], (int)p.dirty[2], (int)p.dirty[3], p.pixels" in tex
           and "if (!im.fresh || !im.rgba) continue;" in tex)
    draw = block(ui, "static void draw_ui(paint::List* dl, bool draw_popouts) {")
    c.true("vk_ui.cpp: a frame with the same lists takes no texture change again",
           "if (!f->same || f->serial != serial_taken)" in draw)
    c.true("vk_ui.cpp: with the menu closed, ui_draw draws a hosted root (and what goes over it) only for the debug page "
           "in play, and says once when it drops one for more than two presents",
           "&& (!closed || !debug)))" in draw and "debug_hosted.load(" in draw and "stray_hosted > 2 && !stray_logged" in draw,
           draw[:600])
    tick = block(ui, "void ui_tick() {")
    c.true("vk_ui.cpp: the present's start with the game says whether a debug page is hosted in play (ui_draw's one hosted "
           "root with no page of the game's over the input)", "debug_hosted.store((shell & MKW_UI_SHELL_DEBUG) != 0" in ui)
    c.true("vk_ui.cpp: ui_draw paints nothing of its own (no fill of a bar beside a picture not the window's shape: "
           "nothing outside the menu's cards and banner)",
           "AddRect" not in draw and "PathFill" not in draw, draw[:400])
    c.true("vk_ui.cpp: no pipeline of its own (the painter's lists, vk_paint.cpp)",
           "vkCmd" not in ui and "VkPipeline" not in ui)
    c.true("vk_ui.cpp: UI's frame draws the game's page last, over the rest",
           draw.rstrip().rstrip("}").rstrip().endswith("if (ui_modal() && ui_hosted()) draw_hosted(dl, f);"), draw[-300:])
    menu = renderer_text()
    record = block(menu, "void record_overlays(")
    c.true("tick.cpp: a frame of UI's begins a painter's frame (its textures are taken each present)",
           "!start && !ui_has && !test) {" in record
           and record.index("ui::idle();") < record.index("if (!ui::begin(w, h)) return;")
           < record.index("ui_draw(ui::frame_list());") < record.index("draw_test_context(w, h);"), record[:400])
    tick = block(menu, "void renderer_tick() {")
    c.true("tick.cpp: UI's tick first", tick[tick.index("{") + 1:].lstrip().startswith("ui_tick();"), tick[:300])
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
                 "void game_ui_font(const uint8_t *data, size_t len);"):
        c.true("game/game.h declares %s" % decl, decl in game)


def check_cursor(c):
    """UI's cursor shapes (MkwUiOutput.cursor, MkwVkHost.cursor of version 88): the C names as input.rs's numbers; the
    renderer telling the host only a change; the host's table filling it; each system's list of cursors one per shape, in
    their order, made once and set by the window's thread (SDL's system cursors, Windows' IDC_*)"""
    import re
    header = (VK / "ui_draw.h").read_text(encoding="utf-8")
    rust = (ROOT / "game/crates/ui/src/input.rs").read_text(encoding="utf-8")
    rust = rust[rust.index("pub mod cursor {"):]
    names = re.findall(r"#define MKW_UI_CURSOR_(\w+) (\d+)u", header)
    c.true("ui_draw.h: nine MKW_UI_CURSOR_* shapes", len(names) == 9, names)
    for name, value in names:
        c.true("ui_draw.h: MKW_UI_CURSOR_%s is %s, as input.rs's cursor::%s" % (name, value, name),
               "pub const %s: u32 = %s;" % (name, value) in rust)
    ui = (VK / "vk_ui.cpp").read_text(encoding="utf-8")
    tick = block(ui, "void ui_tick() {")
    c.true("vk_ui.cpp: the cursor's shape told the host only when it changed, on a host of version 88",
           "if (out.cursor != cursor_told && host->version >= 88 && host->cursor) host->cursor(cursor_told = out.cursor);"
           in tick)
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    c.true("vk_api.h: version 88's cursor after version 85's builder_bug_report",
           in_order(host_members(api), ["builder_bug_report", "cursor"]) and api_version(api) >= 88)
    backend = (ROOT / "host/rx_backend.c").read_text(encoding="utf-8")
    for windows in (True, False):
        c.true("host/rx_backend.c: vk_host's cursor is hos_display_cursor (%s)" % ("Windows" if windows else "Linux"),
               host_table(backend, windows).get("cursor") == "hos_display_cursor")
    sdl = (ROOT / "host/hos_sdl.c").read_text(encoding="utf-8")
    shape = block(sdl, "void hos_sdl_cursor_shape(int shape) {")
    # (SDL3's SDL_SystemCursor and SDL2's: DEFAULT 0, TEXT 1, CROSSHAIR 3, NWSE 5, EW 7, NS 8, MOVE 9, NOT_ALLOWED 10, POINTER 11)
    sdl_of = {"DEFAULT": 0, "POINTER": 11, "TEXT": 1, "NOT_ALLOWED": 10, "EW_RESIZE": 7, "NS_RESIZE": 8,
              "NWSE_RESIZE": 5, "MOVE": 9, "CROSSHAIR": 3}
    want = "{%s}" % ", ".join(str(sdl_of[n]) for n, _ in sorted(names, key=lambda x: int(x[1])))
    c.true("host/hos_sdl.c: SDL's system cursor for each shape, in their order", want in shape, shape[:400])
    c.true("host/hos_sdl.c: each made once (kept), set with SDL_SetCursor",
           "if (!made[shape]) made[shape] =" in shape and "SetCursor)(made[shape])" in shape)
    linux = (ROOT / "host/posix/display_sdl.c").read_text(encoding="utf-8")
    apply = block(linux, "static void cursor_apply(void) {")
    c.true("host/posix/display_sdl.c: the shape set by the window's turn only when it changed, the arrow while hidden or captured",
           "hide || __atomic_load_n(&mouse_captured, __ATOMIC_RELAXED) ?\n                      0 :" in apply
           and "if (shape != cursor_shape_set)" in apply, apply)
    win = (ROOT / "host/display.c").read_text(encoding="utf-8")
    of = block(win, "static HCURSOR cursor_of(LONG shape) {")
    idc = {"DEFAULT": "IDC_ARROW", "POINTER": "IDC_HAND", "TEXT": "IDC_IBEAM", "NOT_ALLOWED": "IDC_NO",
           "EW_RESIZE": "IDC_SIZEWE", "NS_RESIZE": "IDC_SIZENS", "NWSE_RESIZE": "IDC_SIZENWSE", "MOVE": "IDC_SIZEALL",
           "CROSSHAIR": "IDC_CROSS"}
    got = re.findall(r"IDC_\w+", of[:of.index("};")])
    c.eq("host/display.c: Windows' cursor for each shape, in their order", got,
         [idc[n] for n, _ in sorted(names, key=lambda x: int(x[1]))])
    c.true("host/display.c: each loaded once", "if (!loaded[shape]) loaded[shape] = LoadCursor(" in of)
    setc = win[win.index("case WM_SETCURSOR:"):]
    setc = setc[:setc.index("case WM_MOVE:")]
    c.true("host/display.c: WM_SETCURSOR hides it first, else UI's shape over the client area",
           0 <= setc.index("SetCursor(NULL);") < setc.index("SetCursor(cursor_of(cursor_shape));"), setc)


def check_popouts(c, cxx, tmp):
    """The pop-out windows (MkwVkHost version 94): the host's three members after version 93's texture packs, set to each
    system's display file's; the renderer offering the pop-out box only with a host of version 99 that says it can, routing
    a popped-out window's pointer and keys to UI as that window's, and drawing its root into its own picture (never over
    the game's); each host routing a pop-out window's events to it, never to the game window (closing one never ends the
    game), and none under gamescope"""
    api = (VK / "vk_api.h").read_text(encoding="utf-8")
    c.true("vk_api.h: version 94's popouts_able, popouts and popout_show after version 93's texture packs",
           in_order(host_members(api), ["game_texture_replacements_generation", "popouts_able", "popouts", "popout_show"])
           and api_version(api) >= 99)
    backend = (ROOT / "host/rx_backend.c").read_text(encoding="utf-8")
    for windows in (True, False):
        t = host_table(backend, windows)
        c.true("host/rx_backend.c: vk_host's pop-out members are hos_display_* (%s)" % ("Windows" if windows else "Linux"),
               t.get("popouts_able") == "hos_display_popouts_able" and t.get("popouts") == "hos_display_popouts"
               and t.get("popout_show") == "hos_display_popout_show")
    ui = (VK / "vk_ui.cpp").read_text(encoding="utf-8")
    tick = block(ui, "void ui_tick() {")
    c.true("vk_ui.cpp: the pop-out box offered only by a host with version 99's input contract, never headless",
           "!dev.offscreen && host->version >= 99 && host->popouts" in tick
           and "if (pop_host && host->popouts_able()) in.flags |= MKW_UI_IN_POPOUTS;" in tick)
    c.true("vk_ui.cpp: a popped-out window's pointer and keys are its own (pointer_in, focus_in)",
           "in.pointer_in = pop_ptr->key;" in tick and "in.focus_in = pop_focus ? pop_focus->key : 0;" in tick)
    draw = block(ui, "static void draw_ui(paint::List* dl, bool draw_popouts) {")
    pop = draw.find("if (g.kind == MKW_UI_ROOT_POPOUT) {")
    c.true("vk_ui.cpp: a popped-out root drawn into its own picture, before anything draws it over the game's",
           0 <= pop < draw.find("draw_batches(dl, f, g.first, g.count);") and "if (draw_popouts) draw_popout(f, g);" in draw[pop:pop + 120])
    c.true("vk_ui.cpp: only the live draw may publish popouts",
           "draw_ui(dl, true);" in ui and "draw_ui(dl, false);" in block(ui, "void ui_draw_capture("))
    paint = (VK / "vk_paint.cpp").read_text(encoding="utf-8")
    collect = block(paint, "void popouts_collect(void (*show)(uint64_t, const void*, uint32_t, uint32_t, uint32_t)) {")
    c.true("vk_paint.cpp: a pop-out's picture read once its present's fence has signaled, the newest done one alone, with "
           "buffers for one at every present slot and a done one not collected yet",
           "constexpr int kPopReads = kPresentSlotsMax + 1;" in paint and "reads[kPopReads];" in paint
           and "r->at = presents, r->w = p.w, r->h = p.h, r->fence = pop_fence;" in paint
           and "if (r.fence && vkWaitForFences(dev.device, 1, &r.fence, VK_TRUE, 0) == VK_SUCCESS) r.fence = VK_NULL_HANDLE;"
           in collect and "if (!r.fence && (!newest || r.at > newest->at)) newest = &r;" in collect
           and "if (newest->at > p.shown_at) {" in collect
           and "if (r.at >= 0 && r.fence == fence) r.fence = VK_NULL_HANDLE;" in block(paint, "void popouts_fence_done(VkFence fence) {"))
    present = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    done, reset = present.find("    ui::popouts_fence_done(f.done);"), present.find("vkResetFences(dev.device, 1, &f.done)")
    c.true("vk_replay.cpp: the present marks the pop-outs' reads of a frame slot's fence done before it resets that fence, "
           "and gives them its fence", 0 <= done < reset and "    ui::popouts_fence(f.done);" in present)
    sdl = (ROOT / "host/posix/display_sdl.c").read_text(encoding="utf-8")
    loop =block(sdl, "void hos_display_loop(void) {")
    route, close = loop.find("if (popout_event(&e)) continue;"), loop.find("case HOS_SDL_EV_CLOSE:")
    c.true("host/posix/display_sdl.c: a pop-out window's events are its own, before the game window's (its close is not the game's)",
           0 <= route < close)
    c.true("host/posix/display_sdl.c: none under gamescope",
           "GAMESCOPE_WAYLAND_DISPLAY" in block(sdl, "int hos_display_popouts_able(void) {"))
    # (Pause in background: a focused pop-out keeps the game in front, as the process's own windows do on Windows)
    ev = block(sdl, "static int popout_event(const HosSdlEvent *e) {")
    w32 = block((ROOT / "host/posix/win32_posix.c").read_text(encoding="utf-8"), "HWND GetForegroundWindow(void) {")
    c.true("host/posix/display_sdl.c: a pop-out's focus gained, lost or closed published ([4]) before the pause logic wakes",
           0 <= ev.find("if (focus_moved) pop_focus_publish();") < ev.find("if (focus_moved) hos_background_focus_changed();")
           and "hos_posix_window[4]" in block(sdl, "static void pop_focus_publish(void) {")
           and "window_state()[0]" in w32 and "window_state()[4]" in w32)
    turn = block(sdl, "static void popouts_turn(void) {")
    # (what the swaps do is tests/test_popout_handoff.py's; here, that the turn uses them)
    taken = turn[turn.find("pop_take(p, &pw, &ph)"):turn.find("ReleaseSRWLockExclusive(&pop_lock);", turn.find("pop_take(p, &pw, &ph)"))]
    c.true("host/posix/display_sdl.c: a picture is taken by swapping buffers, no allocation or copy per picture",
           "pop_take(p, &pw, &ph)" in turn and "p->shown = 1;" in taken
           and "malloc" not in taken and "memcpy" not in taken)
    c.true("host/posix/display_sdl.c: a closed pop-out frees both its buffers", "free(p->pix), free(p->spare);" in turn)
    exposed = ev[ev.find("case HOS_SDL_EV_EXPOSED:"):ev.find("break;", ev.find("case HOS_SDL_EV_EXPOSED:"))]
    c.true("host/posix/display_sdl.c: an uncovered or restored pop-out shows its newest picture again (pop_expose)",
           "pop_expose(p);" in exposed and "if (p->pix) p->fresh = 1;" not in exposed)
    win =(ROOT / "host/display.c").read_text(encoding="utf-8")
    proc = block(win, "static LRESULT CALLBACK pop_wndproc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {")
    show = block(win, "void hos_display_popout_show(uint64_t key, const void *bgra, uint32_t w, uint32_t h, uint32_t stride) {")
    c.true("host/display.c: a paint message that could not be posted clears fresh, so the next picture posts again",
           "if (to && !PostMessageW(to, WM_APP + 18, 0, 0)) {" in show
           and 0 <= show.find("if (to && !PostMessageW(") < show.find("if (p) p->fresh = 0;"))
    paint = block(win, "static void pop_paint(HWND w) {")
    held = paint[paint.find("AcquireSRWLockExclusive(&pop_lock);"):paint.find("ReleaseSRWLockExclusive(&pop_lock);")]
    c.true("host/display.c: a pop-out's picture is swapped out under the lock and premultiplied after it is let go "
           "(a present handing the next picture never waits for the per-pixel loop)",
           "pic = pop_take(p, &pw, &ph);" in held and "for (size_t i = 0" not in held
           and "const uint8_t *s = pic;" in paint and "pop_dib(p, mem, pw, ph)" in paint)
    sync = block(win, "static void popouts_sync(void) {")
    c.true("host/display.c: a closed pop-out frees both its buffers and deletes its DIB",
           "free(p->pix), free(p->spare);" in sync and "if (p->dib) DeleteObject(p->dib);" in sync)
    c.true("host/display.c: a pop-out window's close hides it and tells UI, never ends the game",
           "p->close = 1" in proc and "hos_window_closed_exit" not in proc)
    # (a text field in a pop-out takes Ctrl+V and Shift+Insert as the game window's does: the clipboard's first line)
    c.true("host/display.c: a pop-out window's paste puts the clipboard's first line in its text, read before the lock",
           0 <= proc.find("clipboard_line(w, paste, MKW_VK_POPOUT_TEXT)") < proc.find("p->text[p->ntext++] = paste[i];"))
    c.true("host/posix/display_sdl.c: a pop-out window's paste puts the clipboard's first line in its text",
           "(e->key == 'v' && (e->mod & 0xC0)) || (e->scancode == 73 && (e->mod & 3))" in ev
           and "pop_text_utf8(&pops[i], t, 1);" in ev
           and "if (first_line && (c == '\\n' || c == '\\r')) break;" in block(sdl, "static void pop_text_utf8("))
    check_popout_on_top(c, sdl, win, cxx, tmp)


def check_popout_on_top(c, sdl, win, cxx, tmp):
    """A Window's popOutOnTop (MKW_UI_VERSION 15): the ask's flag, MKW_UI_POPOUT_ON_TOP, as the Rust twin's, at byte 44 of
    the ask in both; each host asking its system window to stay above ordinary windows from its making, and asking the one
    open again when it changes: Windows records it once SetWindowPos took it (a refusal tried again, a few times) and keeps
    a sync asked until its message is posted; SDL's adapter, run on SDL2 and SDL3 stand-ins"""
    header = (VK / "ui_draw.h").read_text(encoding="utf-8")
    rust = (ROOT / "game/crates/ui/src/input.rs").read_text(encoding="utf-8")
    draw = (ROOT / "game/crates/ui/src/draw.rs").read_text(encoding="utf-8")
    c.true("ui_draw.h: MKW_UI_POPOUT_ON_TOP is 1u, the ask's flags where its padding was, as input.rs's popout::ON_TOP",
           "#define MKW_UI_POPOUT_ON_TOP 1u" in header and "uint32_t ntitle;\n    uint32_t flags;" in header
           and "pub const ON_TOP: u32 = 1;" in rust
           and "flags: if self.on_top { popout::ON_TOP } else { 0 }," in rust)
    c.true("ui_draw.h and draw.rs: the ask's flags at byte 44, asserted in both",
           "offsetof(MkwUiPopoutAsk, flags) == 44" in header
           and "assert_eq!(std::mem::offset_of!(crate::input::PopoutAskC, flags), 44);" in draw)
    asks = block(win, "int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {")
    c.true("host/display.c: the ask's MKW_UI_POPOUT_ON_TOP read, a change a new ask (top_gen) syncing the windows with "
           "tries of its own",
           "const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;" in asks
           and "if (p->on_top != top) p->on_top = top, p->top_tries = 0, p->top_gen++, sync = 1;" in asks)
    c.true("host/display.c: a sync stays asked until its message is in the queue, one message at a time (a failed post: "
           "posted again on the next present)",
           "if (sync) pop_sync_asked = 1;" in asks and "const int post = pop_sync_asked && !pop_sync_queued && hwnd;" in asks
           and "if (post && !PostMessageA(hwnd, WM_APP + 17, 0, 0)) {" in asks and "pop_sync_queued = 0;" in asks)
    sync = block(win, "static void popouts_sync(void) {")
    ok = sync.find("if (ok) p->topped = top;")
    c.true("host/display.c: made topmost when asked; the one open set topmost or not when it changes, never activated; "
           "what SetWindowPos took recorded even when the mod asked otherwise meanwhile, a refusal logged and counted only "
           "for its ask while that is still the current one (top_gen), and asked again while the window is not as last "
           "asked, up to POP_TOP_TRIES",
           0 <= sync.find("pop_sync_asked = pop_sync_queued = 0;") < sync.find("for (int i = 0; i < POP_MAX; i++) {")
           and "(top ? WS_EX_TOPMOST : 0)" in sync
           and "retop = p->topped != top && p->top_tries < POP_TOP_TRIES;" in sync
           and 0 <= sync.find("SetWindowPos(made, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);") < ok
           and "if (p->w == made) {" in sync[max(ok - 200, 0):ok] and "if (p->w == made && p->on_top == top)" not in sync
           and "const uint32_t top_gen = p->top_gen;" in sync and "if (p->top_gen == top_gen) {" in sync
           and "if (p->on_top == top) {" not in sync and "else tries = ++p->top_tries;" in sync
           and "if (p->topped != p->on_top && p->top_tries < POP_TOP_TRIES) pop_sync_asked = 1;" in sync
           and "GetLastError()" in sync[max(ok - 400, 0):ok]
           and "p->w = nw, p->topped = top;" in sync, sync[:400])
    sasks = block(sdl, "int hos_display_popouts(const struct MkwUiPopoutAsk *want, uint32_t nwant, MkwVkPopout *got, uint32_t max) {")
    turn = block(sdl, "static void popouts_turn(void) {")
    on, show = turn.find("const int got = hos_sdl_window_on_top(w, top);"), turn.find("if (first) hos_sdl_show_window(w);")
    c.true("host/posix/display_sdl.c: the ask's MKW_UI_POPOUT_ON_TOP set on its window when it changes, before it is first "
           "shown; no such ask said once, without SDL's error; a refusal said with it and asked again, up to POP_TOP_TRIES "
           "for its ask (pop_top_*, run below)",
           "const int top = (want[a].flags & MKW_UI_POPOUT_ON_TOP) != 0;" in sasks and "pop_top_ask(&p->top, top);" in sasks
           and "retop = pop_top_take(&p->top, &top, &top_gen, &top_was);" in turn
           and "if (p->w == w) tries = pop_top_refused(&p->top, top_gen, top_was);" in turn and 0 <= on < show
           and "if (got < 0 && top && !unasked_said)" in turn and "else if (!got)" in turn
           and "hos_sdl_error()" not in turn[on:turn.find("else if (!got)")])
    sdlc = (ROOT / "host/hos_sdl.c").read_text(encoding="utf-8")
    c.true("host/hos_sdl.c: SDL_SetWindowAlwaysOnTop optional",
           '*(FARPROC *)&f.SetWindowAlwaysOnTop = GetProcAddress(m, "SDL_SetWindowAlwaysOnTop");' in sdlc)
    check_sdl_on_top_runs(c, sdlc, sdl, cxx, tmp)


# (the adapter run on SDL2 and SDL3 stand-ins: f, version and CALL as hos_sdl.c has them)
ON_TOP_FIXTURE = r"""
#include <stdint.h>
#include <stdio.h>
#include <string.h>
static int version;
static struct { void *SetWindowAlwaysOnTop, *GetCurrentVideoDriver; } f;
#define CALL(type, fn) ((type)f.fn)
static const char *driver = "x11";
static const char *current_driver(void) { return driver; }
static void *got_window;
static int got_on, calls, sdl3_says = 1;
static _Bool sdl3_set(void *w, _Bool on) { got_window = w, got_on = on, calls++; return sdl3_says; }   /* (SDL3: bool back) */
static void sdl2_set(void *w, int on) { got_window = w, got_on = on, calls++; }                     /* (SDL2: nothing back) */
@@CUT@@
@@TOP@@
static int bad;
static void check(const char *what, int ok) { if (!ok) printf("FAIL: SDL%d: %s\n", version, what), bad = 1; }
static void reset(void) { got_window = NULL, got_on = -1, calls = 0; }
int main(void) {
    int window;
    f.GetCurrentVideoDriver = (void *)current_driver;
    for (version = 2; version <= 3; version++) {
        void *set = version == 3 ? (void *)sdl3_set : (void *)sdl2_set;
        f.SetWindowAlwaysOnTop = set, driver = "x11";
        for (int on = 1; on >= 0; on--) {
            reset();
            const int r = hos_sdl_window_on_top(&window, on);
            check(on ? "on: asked of the open window, 1" : "off: asked of the open window, 1",
                  r == 1 && calls == 1 && got_window == &window && got_on == on);
        }
        reset();
        check("no window: 0, nothing asked", hos_sdl_window_on_top(NULL, 1) == 0 && calls == 0);
        driver = "wayland", reset();
        check("native Wayland: -1 (no such ask), nothing asked", hos_sdl_window_on_top(&window, 1) == -1 && calls == 0);
        driver = "x11", f.SetWindowAlwaysOnTop = NULL, reset();
        check("no SDL_SetWindowAlwaysOnTop: -1 (no such ask), a window like any", hos_sdl_window_on_top(&window, 1) == -1 && calls == 0);
    }
    version = 3, f.SetWindowAlwaysOnTop = (void *)sdl3_set, sdl3_says = 0, reset();
    check("refused: 0, SDL's answer passed on", hos_sdl_window_on_top(&window, 1) == 0 && calls == 1);

    /* (display_sdl.c's ask, as popouts_turn uses it: take, ask SDL without the lock, a refusal handed back) */
    int on, was, r;
    uint32_t gen;
    PopTop a = {0};
    pop_top_ask(&a, 1);
    for (int i = 1; i <= POP_TOP_TRIES; i++) {   /* (SDL3 refuses every time) */
        check("an ask: taken while it has tries", pop_top_take(&a, &on, &gen, &was) == 1 && on == 1 && was == 0);
        r = hos_sdl_window_on_top(&window, on);
        check("refused: its try counted, the window as it was", r == 0 && pop_top_refused(&a, gen, was) == i && a.set == 0);
    }
    check("POP_TOP_TRIES refusals: that ask asked no more", pop_top_take(&a, &on, &gen, &was) == 0);
    pop_top_ask(&a, 0), pop_top_ask(&a, 1);
    check("a new ask of the same value: tries of its own", a.tries == 0 && pop_top_take(&a, &on, &gen, &was) == 1);

    PopTop b = {0};   /* (BeanBot's L13: an ON ask in flight, the mod turns it off and on again meanwhile) */
    pop_top_ask(&b, 1);
    check("the ON ask taken", pop_top_take(&b, &on, &gen, &was) == 1 && on == 1 && b.set == 1);
    pop_top_ask(&b, 0), pop_top_ask(&b, 1);   /* (two presents while SDL is asked) */
    r = hos_sdl_window_on_top(&window, on);
    check("its refusal counts no try of the newer ask, the window as it was", r == 0 && pop_top_refused(&b, gen, was) == 0
          && b.tries == 0 && b.set == 0);
    for (int i = 1; i <= POP_TOP_TRIES; i++) {
        check("the newer ask: asked again", pop_top_take(&b, &on, &gen, &was) == 1 && on == 1);
        check("the newer ask: POP_TOP_TRIES tries of its own", pop_top_refused(&b, gen, was) == i);
    }
    check("the newer ask: asked no more after its own tries", pop_top_take(&b, &on, &gen, &was) == 0);

    sdl3_says = 1;
    PopTop c = {0};
    pop_top_ask(&c, 1);
    check("taken by SDL: asked once", pop_top_take(&c, &on, &gen, &was) == 1 && hos_sdl_window_on_top(&window, on) == 1
          && pop_top_take(&c, &on, &gen, &was) == 0);
    pop_top_ask(&c, 0);
    check("turned off: asked off", pop_top_take(&c, &on, &gen, &was) == 1 && on == 0 && was == 1);
    return bad;
}
"""


def check_sdl_on_top_runs(c, sdlc, sdl, cxx, tmp):
    cut = "\n".join((block(sdlc, "const char *hos_sdl_video_driver(void) {"), block(sdlc, "int hos_sdl_window_on_top(void *window, int on) {")))
    enum = next(line for line in sdl.splitlines() if line.startswith("enum { POP_MAX = "))
    top = "\n".join((enum, between(sdl, "typedef struct PopTop {", "/* (pop_lock) its mod's ask this present"),
                     block(sdl, "static void pop_top_ask(PopTop *t, int on) {"),
                     block(sdl, "static int pop_top_take(PopTop *t, int *on, uint32_t *gen, int *was) {"),
                     block(sdl, "static int pop_top_refused(PopTop *t, uint32_t gen, int was) {")))
    src, exe = tmp / "sdl_on_top.c", tmp / ("sdl_on_top" + (".exe" if os.name == "nt" else ""))
    src.write_text(ON_TOP_FIXTURE.replace("@@CUT@@", cut).replace("@@TOP@@", top), encoding="utf-8")
    r = subprocess.run([cxx, "-x", "c", "-std=gnu11", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)],
                       capture_output=True, text=True, timeout=120)
    c.true("host/hos_sdl.c: hos_sdl_window_on_top compiles with its SDL stand-ins", r.returncode == 0, r.stdout + r.stderr)
    if r.returncode == 0:
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        c.true("host/hos_sdl.c: hos_sdl_window_on_top on SDL2 and SDL3 stand-ins: the open window given each value, SDL3's "
               "refusal passed on, no such ask (old SDL, native Wayland) -1 with nothing asked; host/posix/display_sdl.c's "
               "pop_top_*: an ask's refusals counted up to POP_TOP_TRIES, a refusal of an older ask none of a newer one's "
               "(OFF to ON while SDL3 was asked), an ask SDL took asked once", r.returncode == 0, r.stdout + r.stderr)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default=os.environ.get("CXX") or ("g++" if shutil.which("g++") else "clang++"),
                   help="the C++ compiler (it compiles the C fixture too, with -x c): $CXX, else g++, else clang++")
    a = p.parse_args()
    cxx = shutil.which(a.cxx)
    if not cxx:
        raise SystemExit("C++ compiler not found: " + a.cxx)
    c = Checks()
    with tempfile.TemporaryDirectory(prefix="ui-renderer-") as tmp:
        check_header_compiles(cxx, Path(tmp), c)
        check_wiring(c)
        check_cursor(c)
        check_popouts(c, cxx, Path(tmp))
    if c.failures:
        print("FAIL: " + "\n".join(c.failures))
        sys.exit(1)
    print("PASS: UI's drawer (the draw list's C twins, the wiring)")


if __name__ == "__main__":
    main()
