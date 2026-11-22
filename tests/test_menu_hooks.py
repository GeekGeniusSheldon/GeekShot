"""The game's menus' mouse (host/oot_menu.c) and the button prompts changed while the game runs (host/prompts.c) hook five
functions of the lifted game at their entries, hook sites of the supported build's table (host/game/sites/<build id>/sites.toml, with
host/oot_sites.c's callbacks), as the text patches they replaced (nx2/oot_patches.py, deleted) put each call first:

- menu.focus, a menu screen's handler of a pane getting the focus (f_802ed660): hos_oot_menu_focus with the screen, the pane
  and the caller's return address;
- menu.update, a menu screen's update (f_802f1380): hos_oot_menu_tick with the screen;
- text.boxDraw, a text box's draw (f_8152b670): hos_prompts_text_draw with the box;
- text.boxLayout, its layout (f_8152aec0): hos_prompts_text_layout with the box;
- font.glyphRender, FreeType's ft_smooth_render (f_81680c60): hos_prompts_glyph with the glyph slot (x1).

Each hook goes on into the function (it only looks), and nx2/oot_patches.py no longer names the functions. Only the
supported build has a table, so another build's lift gets none of them, as the patches were the supported build's only.

python -I -B tests/test_menu_hooks.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import check, site, callback, gone, hooks  # noqa: E402

SITES = (
    ("menu.focus", "f_802ed660", "hos_site_menu_focus", "hos_oot_menu_focus(c, c->x[0], c->x[1], c->x[30]);"),
    ("menu.update", "f_802f1380", "hos_site_menu_update", "hos_oot_menu_tick(c, c->x[0]);"),
    ("text.boxDraw", "f_8152b670", "hos_site_text_box_draw", "hos_prompts_text_draw(c->x[0]);"),
    ("text.boxLayout", "f_8152aec0", "hos_site_text_box_layout", "hos_prompts_text_layout(c->x[0]);"),
    ("font.glyphRender", "f_81680c60", "hos_site_glyph_render", "hos_prompts_glyph(c->x[1]);"),
)


def main():
    sites_def = (Path(__file__).resolve().parents[1] / "host" / "game" / "sites.def").read_text(encoding="utf-8")
    for name, function, fn, call in SITES:
        x = site(name, function)
        check("return;" not in hooks.line(x), "%s's hook returns from the function" % name)
        check(call + "\n    return 0;" in callback("int %s(" % fn), "%s does not call %s" % (name, call))
        check('"%s", %s)' % (name, fn) in sites_def, "%s's slot does not name %s" % (name, fn))
        if function != "f_802f1380":   # (main's gameplay HUD wrapper of the update stays a text patch: below)
            gone(function[2:])
    gone("hos_oot_menu_", "hos_prompts_")
    patches = (Path(__file__).resolve().parents[1] / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    check("MENU_TICK_HEAD = \"void f_802f1380(" in patches and "hos_gameplay_hud_screen(c," in patches and
          "hos_oot_menu_tick" not in patches,
          "nx2/oot_patches.py names f_802f1380 other than as the gameplay HUD wrapper's MENU_TICK_HEAD")
    print("PASS: the menus', the text boxes' (draw, layout) and the glyphs' hooks are entry sites calling the host as the patches did")


if __name__ == "__main__":
    main()
