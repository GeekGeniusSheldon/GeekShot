"""The Insert menu's mouse: the window lets it go while the menu is open and takes it back after (the game asks,
hos_window_menu_mouse: WM_APP + 8, host/display.c and host/posix/display_sdl.c), and the free mouse reaches the renderer's
UI input (MkwVkHost.pointer, host/rx_backend.c); a page's rows are hit-tested by the mods' UI.

    python -I -B tests/test_menu_hit.py
"""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from vk_host_members import host_table  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent))


ROOT = Path(__file__).resolve().parents[1]


def read(*parts):
    return ROOT.joinpath(*parts).read_text(encoding="utf-8")


def sources():
    api, backend = read("gpu", "vk", "vk_api.h"), read("host", "rx_backend.c")
    win, sdl = read("host", "display.c"), read("host", "posix", "display_sdl.c")
    glue = read("game", "crates", "longshot-game", "src", "menu_input.rs")
    if "host::menu_mouse(free, esc_opened)" not in glue or "PostMessageA(hwnd, WM_APP + 8, free != 0" not in win:
        raise SystemExit("the menu does not tell the window it opened or closed")
    if "int (*pointer)(MkwVkPointer *out);" not in api or host_table(backend).get("pointer") != "hos_mouse_pointer":
        raise SystemExit("the free mouse does not reach the renderer")
    for name, src in (("display.c", win), ("display_sdl.c", sdl)):
        if "int hos_mouse_pointer(MkwVkPointer *out)" not in src:
            raise SystemExit(name + ": no hos_mouse_pointer")
        if "WM_APP + 8" not in src or "captured_before_menu" not in src:
            raise SystemExit(name + ": the menu does not release the mouse and give the capture back")
    # (a click with the menu open, or over a UI window with the mouse free, is the UI's: it never captures the mouse for the
    #  game; what a click over a UI window does on both hosts is tests/test_display_pointer.py's)
    loop = sdl[sdl.index("void hos_display_loop(void) {"):]   # (the game window's events, not a pop-out window's)
    down = loop[loop.index("case HOS_SDL_EV_MOUSE_DOWN:"):]
    down = down[:down.index("break;")]
    if ("if (menu_open || (!(bit & (HOS_MOUSE_X1 | HOS_MOUSE_X2)) && ui_owns(e.x, e.y, &due)) ||" not in down
            or "} else {\n                        ui_held &= ~bit;" not in down
            or "else if (renderer && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) {\n                            mouse_capture(1);" not in down):
        raise SystemExit("display_sdl.c: a click with the menu open captures the mouse")
    down = win[win.index("case WM_LBUTTONDOWN:"):]
    down = down[:down.index("return 0;")]
    if ("if (ui_owns(w, lp, &due))" not in down or "static int ui_owns_at(HWND w, POINT at, int *due) {\n    RECT rc;\n    if (due) *due = 0;\n    return menu_open ||" not in win
            or "else if (renderer && !__atomic_load_n(&mouse_captured, __ATOMIC_RELAXED)) mouse_capture(w, 1);" not in down):
        raise SystemExit("display.c: a click with the menu open captures the mouse")


def main():
    argparse.ArgumentParser(description=__doc__).parse_args()
    sources()
    print("PASS: the menu's mouse")


if __name__ == "__main__":
    main()
