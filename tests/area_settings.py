"""The game's settings as the checks read them (#2434): the area mods' declarations (game/mods/<area>/mod.toml, the
settings' owner since the cutover) and a stand-in for host/game_settings.h's HOS_SETTING in the checks that compile host
code alone.

    from area_settings import setting, HOS_SETTING_C
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from devtools import mod_manifest  # noqa: E402
AREAS = ["audio", "controls", "developer", "gameplay", "graphics", "interface"]


def settings():
    """{key: (area, declaration)} of every area mod's settings"""
    out = {}
    for area in AREAS:
        m = mod_manifest.read(ROOT / "game" / "mods" / area)
        for s in m.get("settings", []):
            out[s["id"]] = (area, s)
    return out


def setting(key):
    """The declaration of `key` (its .ini key), or None when no area mod declares it"""
    found = settings().get(key)
    return found[1] if found else None


def abi_field(key):
    """`key`'s field of LsSettings (game/settings_abi.h, generated from the declarations), or None"""
    text = (ROOT / "game" / "settings_abi.h").read_text(encoding="utf-8")
    return key if f" {key};" in text or f" {key}[" in text else None


# HOS_SETTING(field, id, otherwise) as a check's cut of host code reads it: the field must be one of the game's snapshot
# (LsSettings: a misspelt or missing field does not compile) and the value is the check's own stand-in's for the old
# row number, named rx_option after the renderer's call that once answered it (gone, #2434 f: the host reads the
# snapshot), so a check that sets a setting by its number keeps doing so.
HOS_SETTING_C = (
    '#include "%s"\n' % (ROOT / "game" / "settings_abi.h").as_posix()
    + "#define HOS_SETTING(field, id, otherwise) \\\n"
    "    ((void)sizeof(((const LsSettings *)0)->field), rx_option((id), (otherwise)))\n"
    # (host/game_settings.h's other readers, as a fixture has them: the menu's hold its rx_option(1), no snapshot, the
    # Controls page's Toggle column its rx_option(HOS_OPT_HOLD_TOGGLE, 54))
    "int rx_option(int id, int otherwise);\n"
    "int hos_input_held(void) { return rx_option(1, 0); }\n"
    "const LsSettings *game_settings(void) { return 0; }\n"
    "uint32_t hos_hold_toggles(const LsSettings *s) { (void)s; return (uint32_t)rx_option(54, 0); }\n"
)
