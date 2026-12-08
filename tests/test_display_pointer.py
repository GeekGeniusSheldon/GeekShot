"""Compile the real pointer mailbox and both hosts' sampling/consumer functions; no SDL, window or game required.

The mocks reject SDL calls on the renderer thread. The threaded stress checks complete
samples while changing dimensions; clicks and fractional wheel motion are consumed once.
A click or the wheel where a mod's UI window is drawn (the renderer's tell_hits, MkwVkHost.ui_hits) is the UI's alone,
tested at the event's own point as it comes, with no hover first: with a game menu open, and in play while the mouse is
not the camera's; once the camera has it, the camera's. Its owner is chosen once, and its release (latched, as its
press) goes with it.
python -I -B tests/test_display_pointer.py [--cxx g++] [--source repository]
"""
import argparse
import os
import re
from pathlib import Path
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    parser.add_argument("--source", type=Path, default=ROOT)
    args = parser.parse_args()
    win = (args.source / "host/display.c").read_text(encoding="utf-8")
    sdl = (args.source / "host/posix/display_sdl.c").read_text(encoding="utf-8")
    adapter = (ROOT / "host/hos_sdl.c").read_text(encoding="utf-8")
    template = (ROOT / "tests/display_pointer_test.cpp").read_text(encoding="utf-8")
    # (the mailbox's header as the source has it; one before the latched release (main) takes this checkout's, whose
    #  MkwVkPointer the fixture reads: the handlers under test are still the source's own)
    mailbox = args.source / "host/display_pointer.h"
    header_root = args.source if mailbox.is_file() and "released" in mailbox.read_text(encoding="utf-8") else ROOT
    # (what the headers the fixture builds with have, for a source of another day (main, an earlier head): the cases'
    #  calls adapted to it, so it compiles and its own handlers are what fail or pass)
    api = (header_root / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    sdl_h = (header_root / "host/hos_sdl.h").read_text(encoding="utf-8")
    waiting = "uint32_t height, uint32_t waiting)" in api   # (MkwVkHost.ui_hits tells the press waiting for its answer)
    wheel_point = "wheel_x, wheel_y" in api   # (MkwVkPointer has the wheel's own point)
    adapt = ["#define UI_HITS_ARGS(r, n, w, h, wait) " + ("r, n, w, h, wait" if waiting else "r, n, w, h"),
             "#define WHEEL_X(o) " + ("(o).wheel_x" if wheel_point else "(o).x"),
             "#define WHEEL_Y(o) " + ("(o).wheel_y" if wheel_point else "(o).y")]
    template = template.replace("/* ACTUAL_SDL_ADAPTER */", function(adapter, "void hos_sdl_mouse_position("))
    for name, source, signatures in (
        ("WINDOWS", win, ("int hos_mouse_pointer(", "static void pointer_publish_to(", "static void pointer_publish_at(", "static void pointer_update_to(", "static void pointer_update(", "static void mouse_capture(", "int hos_mouse_game_pointer(", "static uint32_t button_bit(", "static void game_menu_press(", "static void menu_press(", "static void pointer_release(", "static void menus_mouse(", "static void menu_mouse(")),
        ("SDL", sdl, ("int hos_mouse_pointer(", "static void pointer_publish_with(", "static void pointer_publish_at(", "static void pointer_update(", "static void drawable_size(", "static uint32_t sdl_button_bit(", "void hos_posix_post_message(",
                      # (a game screen's mouse on Linux: let go and given back, its buttons the game's controls)
                      "int hos_mouse_screen_buttons(", "static void screen_buttons_tell(", "static void menu_mouse(", "static void game_menu_mouse(",
                      "void hos_mouse_game_menu(void)", "void hos_mouse_game_menu_gone(void)", "static void game_menu_take(")),
    ):
        # The current baseline lacks pointer_update: retain its actual consumer for the causal comparison.
        functions = [function(source, sig) for sig in signatures if sig in source]
        if name == "SDL" and "static void game_menu_mouse(" not in source:
            # (a host before Linux's game screens (#3501's parent): the game's word goes nowhere and the screen names no
            #  press, so its own handlers are what the screen cases run and fail on)
            functions.append("void hos_mouse_game_menu(void) {}\nvoid hos_mouse_game_menu_gone(void) {}\n"
                             "static void game_menu_take(void) {}\n"
                             "int hos_mouse_screen_buttons(uint32_t *d) { *d = 0; return 0; }")
        # (where a click is the UI's: the host's block whole, its state and its tests, ahead of what uses it; a host
        #  before it (--source at main) has none: a stand-in that keeps nothing, so its own handlers are what is tested)
        if "/* (longshot, MkwVkHost.ui_hits" in source:
            start = source.index("/* (longshot, MkwVkHost.ui_hits")
            end = source.index("/* Publish client coordinates" if name == "WINDOWS" else "/* SDL's window/mouse queries", start)
            # (a function the block holds (the renderer's read of the pointer, beside the press it waits on) once)
            functions = [f for f in functions if f.split("{", 1)[0] not in source[start:end]]
            functions.insert(0, source[start:end])
        else:
            functions.insert(0, "void hos_display_ui_hits(const float *r, uint32_t n, uint32_t w, uint32_t h" + (", uint32_t a" if waiting else "")
                             + ") { (void)r, (void)n, (void)w, (void)h" + (", (void)a" if waiting else "") + "; }")
        template = template.replace("/* ACTUAL_" + name + " */", "\n".join(functions))
    # (the renderer's side: what hands the host the rectangles, MkwVkHost.ui_hits, and the table entry that wires it; a
    #  renderer before it hands nothing over)
    ui_source = (args.source / "gpu/vk/vk_ui.cpp").read_text(encoding="utf-8")
    told_waiting = "uint32_t th, bool waiting)" in ui_source
    adapt.append("#define TELL_HITS(o, w, h, wait) " + ("vkui::tell_hits(o, w, h, wait)" if told_waiting else "(vkui::tell_hits(o, w, h), (void)(wait))"))
    if "static void tell_hits(" in ui_source:
        template = template.replace("/* ACTUAL_TELL_HITS */", function(ui_source, "static void tell_hits("))
        if ".ui_hits = hos_display_ui_hits," not in (args.source / "host/rx_backend.c").read_text(encoding="utf-8"):
            raise SystemExit("FAIL: host/rx_backend.c does not give the renderer hos_display_ui_hits (MkwVkHost.ui_hits)")
    else:
        template = template.replace("/* ACTUAL_TELL_HITS */", "static void tell_hits(const MkwUiOutput&, uint32_t, uint32_t) { (void)host; }")
    template = template.replace("/* ADAPT */", "\n".join(adapt))
    start = win.index("    case WM_MOUSEMOVE:")
    end = win.index("    case WM_MOUSEWHEEL:", start)
    template = template.replace("/* ACTUAL_MOVE */", "LRESULT move_event(HWND w, UINT msg, LPARAM lp = 0) { (void)lp; switch(msg) {" + win[start:end] + "} return 0; }")
    start = win.index("    case WM_MOUSEWHEEL:")
    end = win.index("    case WM_RBUTTONDOWN:", start)
    # (the wheel's message carries the screen's point it turned at: wheel_event gives the cursor's, wheel_event_at another)
    template = template.replace("/* ACTUAL_WHEEL */", "LRESULT wheel_event_at(HWND w, WPARAM wp, LPARAM lp) { (void)lp; switch((int)WM_MOUSEWHEEL) {" + win[start:end] + "} return 0; }\n"
                                "LRESULT wheel_event(HWND w, WPARAM wp) { return wheel_event_at(w, wp, MAKELPARAM(cursor_x, cursor_y)); }")
    # (the buttons' messages but the left one's down: the right, middle and side buttons, and every button's up)
    start = win.index("    case WM_RBUTTONDOWN:", win.index("    case WM_MOUSEWHEEL:"))   # (the window procedure's)
    end = win.index("    case WM_APP + 8:", start)
    template = template.replace("/* ACTUAL_BUTTONS */", "LRESULT button_event(HWND w, UINT msg, WPARAM wp, LPARAM lp) { switch(msg) {" + win[start:end] + "} return 0; }")
    # (the left button's down, the window procedure's: the Insert menu's, a UI window's, a game menu's or the camera's)
    start = re.search(r"\n    case WM_LBUTTONDOWN:(?! case)", win).start() + 1   # (its own case, not a pop-out's list)
    end = win.index("    case WM_KEYDOWN:", start)
    template = template.replace("/* ACTUAL_LEFT */", "LRESULT left_event(HWND w, LPARAM lp) { switch((int)WM_LBUTTONDOWN) {" + win[start:end] + "} return 0; }")
    start = sdl.index("                case HOS_SDL_EV_MOUSE_DOWN:")
    end = sdl.index("                case HOS_SDL_EV_MOUSE_UP:", start)
    template = template.replace("/* ACTUAL_DOWN */", "void down(float x, float y, int button = 1) { HosSdlEvent e{};e.x=x;e.y=y;e.button=button; switch((int)HOS_SDL_EV_MOUSE_DOWN) {" + sdl[start:end] + "} pointer_update(0,0); }")
    # (a button's up and the wheel, as the window's events come: their cases whole)
    start = sdl.index("                case HOS_SDL_EV_MOUSE_UP:")
    end = sdl.index("                case HOS_SDL_EV_MOUSE_WHEEL:", start)
    template = template.replace("/* ACTUAL_UP */", "void up(float x, float y, int button = 1) { HosSdlEvent e{};e.x=x;e.y=y;e.button=button; switch((int)HOS_SDL_EV_MOUSE_UP) {" + sdl[start:end] + "} }")
    start = end
    end = sdl.index("                case HOS_SDL_EV_MOUSE_MOTION:", start)
    # (wheel_ev: an event with no point of its own (an SDL2 before 2.26); wheel_ev_at: one with it (SDL3))
    template = template.replace("/* ACTUAL_SDL_WHEEL */", "void wheel_ev_with(HosSdlEvent e) { switch((int)HOS_SDL_EV_MOUSE_WHEEL) {" + sdl[start:end] + "} }\n"
                                "void wheel_ev(float notches) { HosSdlEvent e{};e.wheel=notches;wheel_ev_with(e); }\n"
                                + ("[[maybe_unused]] void wheel_ev_at(float notches, float x, float y) { HosSdlEvent e{};e.wheel=notches;e.x=x;e.y=y;e.at=1;wheel_ev_with(e); }"
                                 if "int at;" in sdl_h else   # (an event with no point of its own: the wheel as it comes there)
                                 "[[maybe_unused]] void wheel_ev_at(float notches, float, float) { wheel_ev(notches); }"))
    # (the mouse's motion, its case whole: the camera's while it has the mouse, the free pointer's otherwise)
    start = sdl.index("                case HOS_SDL_EV_MOUSE_MOTION:")
    end = sdl.index("                case HOS_SDL_EV_", start + 40)
    template = template.replace("/* ACTUAL_SDL_MOTION */", "void motion(float x, float y, float dx, float dy) { HosSdlEvent e{};e.x=x;e.y=y;e.dx=dx;e.dy=dy; switch((int)HOS_SDL_EV_MOUSE_MOTION) {" + sdl[start:end] + "} }")
    # (the window losing the focus, its case whole: what a game screen's presses become then)
    start = sdl.index("                case HOS_SDL_EV_FOCUS_LOST:")
    end = sdl.index("                case HOS_SDL_EV_", start + 40)
    template = template.replace("/* ACTUAL_SDL_FOCUS_LOST */", "void focus_lost() { switch((int)HOS_SDL_EV_FOCUS_LOST) {" + sdl[start:end] + "} }")
    if "static void pointer_update(" not in sdl:
        template = template[:template.index("int main() {")] + "int main() { MkwVkPointer p{}; std::thread t([&] { int w, h; sdl::hos_mouse_pointer(&p); sdl::drawable_size(sdl::window, &w, &h); }); t.join(); }"
    # (#3226: the renderer passes the pointer's buttons on to the UI page masked by MKW_UI_BUTTONS, the side buttons' bits
    #  with them; a mask of the first three, & 7u, would drop them before a Keybind sees them, and no fixture runs ui_tick.
    #  The UI page's pointer: each line that gives in.buttons a pointer's held buttons, the in.pressed line after it, and
    #  in.released. Other reads of the pointer, such as a modal game screen's right click, are not the page's)
    ui = (args.source / "gpu/vk/vk_ui.cpp").read_text(encoding="utf-8").splitlines()
    held = [i for i, line in enumerate(ui) if "in.buttons = " in line and "ptr" in line and "held" in line]
    lines = [ui[j] for i in held for j in (i, i + 1)] + [line for line in ui if "in.released = " in line and "ptr" in line]
    if (len(held) < 2 or any("in.pressed = " not in ui[i + 1] for i in held)
            or any("MKW_UI_BUTTONS" not in line or re.search(r"&\s*(0x)?7u?\b", line) for line in lines)):
        raise SystemExit("FAIL: gpu/vk/vk_ui.cpp passes the pointer's buttons on without the side buttons: " + repr(lines))
    with tempfile.TemporaryDirectory(prefix="display-pointer-") as temp:
        unit, exe = Path(temp) / "fixture.cpp", Path(temp) / "fixture.exe"
        unit.write_text(template, encoding="utf-8")
        includes = ["-I" + str(header_root), "-I" + str(ROOT)]
        if os.name != "nt":
            includes.append("-I" + str(ROOT / "host/posix"))
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-pthread", *includes, str(unit), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == "__main__":
    main()
