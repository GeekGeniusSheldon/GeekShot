"""Every setting a system mod declares has a place in the Insert menu (#2434), so a new row can't go missing.

The menu (game/mods/menu/src/layout.ts) names rows by key on each tab and page; a row it does not name goes where its
declaration's `place` says (view.ts laidOut). A setting with neither went to the page "mods", which the menu never
draws as rows (the Mods tab's body is system/mods-tab's): a native (area) system mod has no page of its own on the Mods
tab, so its row was nowhere, and a script system mod's was only on its own page there. Discord's rows, four shadow
tuning rows and the mod inspector's Corner line were missing that way. Checked here, for each system mod's setting:

- layout.ts names it, or its `place` names a tab or page of layout.ts (never "mods");
- a place's `section` is a heading of that tab or page, and its `after`/`before` a row or link on it (named there, or placed
  there by any system mod);
- unless it is on NOT_ROWS with why (the game's own state, or a kind the menu draws elsewhere).

No game. python -I -B tests/test_system_settings_placed.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from devtools import mod_manifest  # noqa: E402

LAYOUT = ROOT / "game" / "mods" / "menu" / "src" / "layout.ts"

# (a system mod's setting that is no row of the menu, and why: each looked at when it is added)
NOT_ROWS = {
    "dlss5_custom": "the game's own state: the DLSS 5 preset row's Custom gives it back (settings/dlss5.rs)",
}
# (kinds the menu has no input for: a keybind is rebound on the Mods tab's Keybinds page, every mod's together)
NOT_ROW_KINDS = {"keybind"}


def fail(message):
    print("FAIL: " + message)
    sys.exit(1)


def panels():
    """{tab or page key: (the row keys it names, its headings' keys)} of layout.ts"""
    text = LAYOUT.read_text(encoding="utf-8")
    starts = [(m.start(), m.group(1)) for m in re.finditer(r'\{ key: "([a-z0-9_]+)", label: "[^"]*", entries: \[', text)]
    out = {}
    for i, (at, key) in enumerate(starts):
        body = text[at:starts[i + 1][0] if i + 1 < len(starts) else len(text)]
        rows = set(re.findall(r'^\s*"([^"]+)",\s*$', body, re.M))
        headings = set(re.findall(r'\{ heading: "([a-z0-9_]+)"', body))
        # (a link is a line of its page too: an anchor, as sprint-walk's before the Controls page's)
        rows |= set(re.findall(r'\{ link: "([a-z0-9_]+)"', body))
        out[key] = (rows, headings)
    return out


def main():
    layout = panels()
    if len(layout) < 10 or "graphics" not in layout or "debug" not in layout:
        fail("read only %d tabs and pages from layout.ts" % len(layout))
    named = {k for rows, _ in layout.values() for k in rows}
    decls = []
    for folder in sorted((ROOT / "game" / "mods").iterdir()):
        if not mod_manifest.has(folder):
            continue
        m = mod_manifest.read(folder)
        if "system" not in m:
            continue
        decls.extend((m["id"], s) for s in m.get("settings", []))
    if len(decls) < 100:
        fail("read only %d system mods' settings" % len(decls))
    # (the rows each tab and page holds: named there, or placed there)
    on = {k: set(rows) for k, (rows, _) in layout.items()}
    for _, s in decls:
        p = s.get("place")
        if p and p.get("tab") in on:
            on[p["tab"]].add(s["id"])
    bad = []
    for mod, s in decls:
        key, p = s["id"], s.get("place")
        if key in NOT_ROWS or s.get("type") in NOT_ROW_KINDS or key in named:
            continue
        if not p:
            bad.append("%s: %s has no place and layout.ts does not name it: no tab shows it" % (mod, key))
            continue
        tab = p.get("tab", "")
        if tab not in layout or tab == "mods":
            bad.append("%s: %s's place's tab %r is no tab or page of layout.ts" % (mod, key, tab))
            continue
        if p.get("section") and p["section"] not in layout[tab][1]:
            bad.append("%s: %s's section %r is no heading of %s" % (mod, key, p["section"], tab))
        for anchor in ("after", "before"):
            if p.get(anchor) and p[anchor] not in on[tab]:
                bad.append("%s: %s's %s %r is no row of %s" % (mod, key, anchor, p[anchor], tab))
    if bad:
        fail("system mods' settings the menu does not show:\n  " + "\n  ".join(bad))
    for key in NOT_ROWS:
        if not any(s["id"] == key for _, s in decls):
            fail("NOT_ROWS: %s is no system mod's setting any more: take it off" % key)
    print("PASS: %d system mods' settings, each in the menu or on NOT_ROWS" % len(decls))
    return 0


if __name__ == "__main__":
    sys.exit(main())
