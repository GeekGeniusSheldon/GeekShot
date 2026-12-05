"""Compile the real pointer mailbox and both hosts' sampling/consumer functions; no SDL, window or game required.

The mocks reject SDL calls on the renderer thread. The threaded stress checks complete
samples while changing dimensions; clicks and fractional wheel motion are consumed once.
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
    template = template.replace("/* ACTUAL_SDL_ADAPTER */", function(adapter, "void hos_sdl_mouse_position("))
    for name, source, signatures in (
        ("WINDOWS", win, ("int hos_mouse_pointer(", "static void pointer_publish_at(", "static void pointer_update(", "static void mouse_capture(", "int hos_mouse_game_pointer(", "static uint32_t button_bit(", "static void game_menu_press(", "static void menu_press(", "static void menus_mouse(", "static void menu_mouse(")),
        ("SDL", sdl, ("int hos_mouse_pointer(", "static void pointer_publish_at(", "static void pointer_update(", "static void drawable_size(", "static uint32_t sdl_button_bit(", "void hos_posix_post_message(", "static void menu_mouse(")),
    ):
        # The current baseline lacks pointer_update: retain its actual consumer for the causal comparison.
        functions = [function(source, sig) for sig in signatures if sig in source]
        template = template.replace("/* ACTUAL_" + name + " */", "\n".join(functions))
    start = win.index("    case WM_MOUSEMOVE:")
    end = win.index("    case WM_MOUSEWHEEL:", start)
    template = template.replace("/* ACTUAL_MOVE */", "LRESULT move_event(HWND w, UINT msg, LPARAM lp = 0) { (void)lp; switch(msg) {" + win[start:end] + "} return 0; }")
    start = win.index("    case WM_MOUSEWHEEL:")
    end = win.index("    case WM_RBUTTONDOWN:", start)
    template = template.replace("/* ACTUAL_WHEEL */", "LRESULT wheel_event(HWND w, WPARAM wp) { switch((int)WM_MOUSEWHEEL) {" + win[start:end] + "} return 0; }")
    # (the buttons' messages but the left one's down: the right, middle and side buttons, and every button's up)
    start = win.index("    case WM_RBUTTONDOWN:", win.index("    case WM_MOUSEWHEEL:"))   # (the window procedure's)
    end = win.index("    case WM_APP + 8:", start)
    template = template.replace("/* ACTUAL_BUTTONS */", "LRESULT button_event(HWND w, UINT msg, WPARAM wp, LPARAM lp) { switch(msg) {" + win[start:end] + "} return 0; }")
    start = sdl.index("                case HOS_SDL_EV_MOUSE_DOWN:")
    end = sdl.index("                case HOS_SDL_EV_MOUSE_UP:", start)
    template = template.replace("/* ACTUAL_DOWN */", "void down(float x, float y, int button = 1) { HosSdlEvent e{};e.x=x;e.y=y;e.button=button; switch((int)HOS_SDL_EV_MOUSE_DOWN) {" + sdl[start:end] + "} pointer_update(0,0); }")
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
        header_root = args.source if (args.source / "host/display_pointer.h").is_file() else ROOT
        includes = ["-I" + str(header_root), "-I" + str(ROOT)]
        if os.name != "nt":
            includes.append("-I" + str(ROOT / "host/posix"))
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
                        "-pthread", *includes, str(unit), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == "__main__":
    main()
