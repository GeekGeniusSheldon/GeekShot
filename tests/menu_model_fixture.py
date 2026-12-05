"""For the checks that read the renderer's side of the settings by its text (#1633, #2434): what was one file is
gpu/vk/settings/ (the snapshots, appliers, actions, capabilities and the present's tick) with vk_stats.cpp, vk_startup.cpp,
vk_drs.cpp and vk_auto.cpp. Every setting is declared by its area mod (game/mods/<area>/mod.toml, read with
tests/area_settings.py) and drawn by the menu system mod; the Insert menu's own state and input are the game's (api
services/menu_input.rs). Standard library only.

    sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
    from menu_model_fixture import menu_sources, renderer_text

renderer_text(root): the text of those shared files. menu_sources(root): that, settings/module.h's, every settings/*.cpp's
and the game's texts for the renderer's reason codes, for a check that looks for an applier, a tx_ text or a lock by its
text.
"""
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SHARED = ("settings/settings.cpp", "settings/caps.cpp", "settings/actions.cpp", "settings/tick.cpp",
          "settings/bug_report.cpp", "vk_stats.cpp", "vk_startup.cpp", "vk_drs.cpp", "vk_auto.cpp")


def _vk(root):
    return Path(root or ROOT) / "gpu" / "vk"


def renderer_text(root=None):
    vk = _vk(root)
    return "\n".join((vk / name).read_text(encoding="utf-8-sig") for name in SHARED)


def menu_sources(root=None):
    vk = _vk(root)
    reasons = vk.parents[1] / "game/crates/api/src/services/renderer_reasons.rs"
    others = [p for p in sorted((vk / "settings").glob("*.cpp")) if "settings/" + p.name not in SHARED]
    return "\n".join([renderer_text(root)] + [p.read_text(encoding="utf-8")
                                              for p in [vk / "settings/module.h", reasons] + others])


def unbroken(text):
    """text as it is: the shared files have no breaks out of a namespace a cut span could cross"""
    return text
