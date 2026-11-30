"""Menu size is Small, Medium or Large, Medium by default, whatever the input:

    python -I -B tests/test_menu_size.py [--cxx g++]

It was Auto by default, Large in fullscreen at 1080 lines and up while a controller opened the menu: the menu changed size
with the input that opened it. And the banner's version (at its right; the logo and the name at its left), too long beside
five tabs for a source build, shrinks to fit at Small and Medium (vk_ui_theme.h fit_px) instead of going. gpu/vk/vk_ui_theme.h's unit and fit_px cut out
and compiled; the rest read from the source and the interface area mod's declaration. Game-free.
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block   # noqa: E402
from menu_model_fixture import menu_sources  # noqa: E402
from area_settings import setting  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cxx", "{cxx}"]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cxx", default="g++")
    a = p.parse_args()
    ui = (ROOT / "gpu/vk/vk_ui_theme.h").read_text(encoding="utf-8")
    menu = menu_sources()   # (vk_menu.cpp and its modules' rows, #1633)
    header = (ROOT / "gpu/vk/vk_menu.h").read_text(encoding="utf-8")

    check("int menu_size = 2;" in header, "Menu size is not Medium by default")
    # (#2434 f: the row is the interface area mod's declaration; the renderer takes it as 1 to 3, menu_settings.cpp)
    row = setting("menu_size")
    check(row is not None and row.get("options") == ["Small", "Medium", "Large"] and row.get("first") == 1
          and row.get("default") == 1, "the Menu size row is not Small to Large (saved 1 to 3), Medium by default")
    check("take_setting(opts.menu_size, now.menu_size, 1, 3);" in menu, "the renderer does not take Menu size as 1 to 3")
    check("auto_pad" not in menu and "auto_large" not in menu, "Menu size still follows the input")
    store = (ROOT / "game/crates/longshot-game/src/options_store.rs").read_text(encoding="utf-8")
    check('doc.value_text("menu_size").is_some_and(|t| atoi(t) == 0)' in store and 'set(values, "menu_size", 2);' in store,
          "an options file's menu_size=0 (Auto) does not load as Medium (options_store.rs)")

    # (the banner is the game side's now: the menu's frame, longshot-game screens/menu_frame.rs, at the menu's unit)
    frame = (ROOT / "game/crates/longshot-game/src/screens/menu_frame.rs").read_text(encoding="utf-8")
    view = menu[menu.index("int menu_startup_view(LsStartupView* out) {"):]
    check("version_text(LONGSHOT_VERSION)" in view and 'getenv("LONGSHOT_BUILD_NAME")' in view,
          "the banner's version (as players see it, version_text) and a run's LONGSHOT_BUILD_NAME are not handed over")
    check('"Longshot"' in frame and "LOGO_SRC" in frame and "&f.version" in frame and "&f.run_name" in frame,
          "the banner is not the Longshot logo and name at its left, the version and the run's name at its right")
    check("menu_unit_now(th, &in.menu_unit, &in.menu_safe)" in (ROOT / "gpu/vk/vk_ui.cpp").read_text(encoding="utf-8"),
          "the menu's frame is not laid out at the Menu size's unit")

    src = "#include <cmath>\n#include <cstdio>\n#include <cstring>\n" + block(ui, "inline float unit(") + "\n" + \
          "template <class Width>\n" + block(ui, "float fit_px(") + r'''
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
// (a stand-in font: a text n characters long, 0.5 em a character, its glyphs rounded up to whole pixels as an atlas's are)
static float width_of(int n, float px) { return n * std::ceil(px * 0.5f); }
int main() {
    {   // (shrink to fit: at its size when it fits; else the largest half-point step that fits; 0 below the least)
        const float s = 1.5f, px = 15 * s;   // (Medium at 1080 lines)
        auto release = [](float p) { return width_of(16, p); };   // ("Hookshot v2.0.12": as it was)
        CHECK(fit_px(px, 10 * s, 0.5f * s, 317, release) == px);
        auto source = [](float p) { return width_of(35, p); };    // ("Hookshot v2.0.11-821-g7b81752-dirty")
        const float f = fit_px(px, 10 * s, 0.5f * s, 317, source);
        CHECK(f > 0 && f < px && source(f) <= 317 && source(f + 0.5f * s) > 317);   // (the largest step that fits)
        CHECK(std::fabs(f / (0.5f * s) - std::round(f / (0.5f * s))) < 1e-3f);    // (on a step)
        CHECK(fit_px(px, 10 * s, 0.5f * s, 100, source) == 0);   // (it would be under 10 points: not drawn)
        CHECK(fit_px(px, px, 0.5f * s, 317, source) == 0);        // (Large: at its size or not at all)
        CHECK(fit_px(px, px, 0.5f * s, 317, release) == px);
        CHECK(fit_px(px, 10 * s, 0.5f * s, 0, source) == 0 && fit_px(px, 10 * s, 0, 317, source) == 0);
        auto rounding = [](float p) { return 8 * std::ceil(p * 0.5f) + 3; };   // (rounding past the first guess: steps on down)
        const float g = fit_px(px, 10 * s, 0.5f * s, 70, rounding);
        CHECK(g > 0 && rounding(g) <= 70);
    }
    float m = 0;
    CHECK(unit(1080, 2, &m) == 1080 / 720.0f * 0.9f && m == 1080 * 0.025f);    // (Medium)
    CHECK(unit(1080, 0, &m) == 1080 / 720.0f * 0.9f && m == 1080 * 0.025f);    // (an older file's Auto, or anything else: Medium)
    CHECK(unit(1080, 7, &m) == 1080 / 720.0f * 0.9f);
    CHECK(unit(2160, 3, &m) == 2160 / 720.0f * 1.2f && m == 2160 * 0.05f);   // (Large)
    CHECK(unit(720, 1, &m) == 720 / 720.0f * 0.78f);   // (Small)
    printf("menu size: Small, Medium, Large; Medium otherwise, whatever the input; the version shrinks to fit but at Large\n");
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="menu-size-") as tmp:
        path = Path(tmp) / "menu_size.cpp"
        path.write_text(src, encoding="utf-8")
        exe = Path(tmp) / "menu_size.exe"
        subprocess.run([a.cxx, "-std=c++17", "-Wall", "-Werror", "-o", str(exe), str(path)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        check(r.returncode == 0, "menu_size.cpp: " + r.stderr.strip())
    print("ok")


if __name__ == "__main__":
    main()
