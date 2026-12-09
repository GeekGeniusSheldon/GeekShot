"""Compile and run the Quality preset Auto (this PC)'s choice and its measuring in play (gpu/vk/auto_settings.h; no game/GPU),
and check that the renderer reports them as facts (its capabilities and status) and makes no rule of its own: the preset row
reaches Auto, the hardware is read once the window is known, and the game's engine_rules keeps the rules.

python -I -B tests/test_auto_settings.py [--cxx g++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "g++"]

ROOT = Path(__file__).resolve().parents[1]
import sys  # noqa: E402
sys.path.insert(0, str(ROOT / "tests"))
from menu_model_fixture import menu_sources  # noqa: E402
from area_settings import setting  # noqa: E402


def need(where, text, needles):
    for needle in needles:
        if needle not in text:
            raise SystemExit(where + " no longer has: " + needle)


# Cut the comments out of a function's text before pinning it: a promise written as prose would otherwise pass a check
# that is supposed to be about code. (No string literal in these functions holds a slash-slash.)
def comments_out(text):
    out, i = [], 0
    while i < len(text):
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = len(text) if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i)
            i = len(text) if j < 0 else j + 2
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def body(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def check_source():
    menu = menu_sources(ROOT)   # (vk_menu.cpp and its modules, their rows as table lines, #1633)
    # (#2434 f: the row is system/graphics' declaration, Auto (this PC) its last choice)
    preset = setting("quality_preset")
    if not preset or preset.get("options", [])[-1:] != ["Auto (this PC)"] or len(preset["options"]) != 7:
        raise SystemExit("system/graphics: the Quality preset row does not end in Auto (this PC), its seventh")
    # (the renderer reports the facts, Auto's choice and this PC's fingerprint in its capabilities, what it measured in play
    # in its status; the rules are the game's: longshot-game engine_rules auto_chooses, auto_resolution_for and auto_tune,
    # held by its tests, and settings_now.rs take_facts)
    need("vk_menu.cpp", menu, ["::auto_settings::choose(hw)", "auto_fp = ::auto_settings::fingerprint(hw, props.vendorID, props.deviceID);",
                               "out->auto_fingerprint = auto_fp;", "::auto_settings::measure(auto_tuning,",
                               "out->auto_load = auto_load.load(std::memory_order_relaxed);"])
    for gone in ("hand_line(", "auto_chosen", "apply_auto", "apply_preset", "game_options_load"):
        if gone in menu:
            raise SystemExit("vk_menu.cpp: %s is back: the game makes Auto (this PC)'s rules and keeps its lines" % gone)
    need("settings/options.h", (ROOT / "gpu/vk/settings/options.h").read_text(encoding="utf-8"), ["constexpr int kAutoPreset = 6;"])
    if "constexpr int kAutoPreset" in menu:
        raise SystemExit("vk_menu.cpp defines kAutoPreset again: vk_menu.h has it")
    # (Auto never sets the Output resolution: host/hos_main.c reads it at boot, before the card is known, so a size chosen here
    # only applied at the next start, and a new install's first close of the menu asked to restart for it)
    if "output_w" in (ROOT / "gpu/vk/auto_settings.h").read_text(encoding="utf-8"):
        raise SystemExit("auto_settings.h: Auto sets the Output resolution (a new install's first menu close asks to restart)")
    if "auto_output" in menu:
        raise SystemExit("auto_output= is written again (Auto sets no Output resolution)")
    tune = comments_out(body(menu, "void auto_tune_measure(double gpu_ms, double draws, double fps) {"))
    # (measured only under Auto, Frame generation off: the windows gathered again when the picture changes)
    need("auto_tune_measure", tune, ["s.quality_preset != kAutoPreset || framegen_running()", "auto_tuning = {}"])
    # (the kill switch is a bool in switches.def, so it is read with the switches' one rule: env_on_or, which takes
    #  0, off, false, no and an empty value all as off. env_int reads only a number and ignores the words, so a player
    #  or a bug report setting RX_VK_AUTO_TUNE=off would leave a desktop's row stepping and a Deck's measuring running,
    #  while the switch's own table says that value stops it)
    if "env_on_or(\"RX_VK_AUTO_TUNE\", 1)" not in tune:
        raise SystemExit("auto_tune_measure: RX_VK_AUTO_TUNE is not read with the switches' bool rule (env_on_or), "
                         "so off, false and no would not stop the measuring or the stepping")
    if "env_int(\"RX_VK_AUTO_TUNE\"" in tune:
        raise SystemExit("auto_tune_measure: RX_VK_AUTO_TUNE is read as a number again: env_int ignores off, false and no")
    # (a Steam Deck's row is never stepped in play: from the row Auto gives it the ladder has one way to go, so on a Deck
    # the verdict is measured and logged for the bug report and never published - choose()'s Deck rule, auto_settings.h
    # publish_load, the guard on its answer, and this return are what keep the Deck's default a default. Comments are cut
    # first, so none of these can be satisfied by prose. In order: the verdict said, the predicate asked, the guard's
    # return, then the store and its serial bump. And the publish happens exactly once: a second store or bump somewhere
    # else in the function would step a Deck's ladder past this gate)
    need("auto_tune_measure", tune, ["const bool publish = ::auto_settings::publish_load(auto_choice.deck, load);",
                                     "if (last_said != (int)load) last_said = (int)load, logf(",
                                     "if (!publish) return;", "auto_load.store((uint8_t)load",
                                     "auto_load_serial.fetch_add(1"])
    said_at = tune.index("last_said = (int)load")
    gate, ret = tune.index("publish_load(auto_choice.deck, load)"), tune.index("if (!publish) return;")
    store, serial = tune.index("auto_load.store((uint8_t)load"), tune.index("auto_load_serial.fetch_add(1")
    if not (gate < said_at < ret and ret < store < serial):
        raise SystemExit("auto_tune_measure: the order through the Deck's gate is gone: the verdict must be said and the "
                         "predicate asked before the guard's return, and the store and its serial after it")
    if tune.count("auto_load.store(") != 1 or tune.count("auto_load_serial.fetch_add(") != 1:
        raise SystemExit("auto_tune_measure: the verdict is published more than once: a Deck's ladder could be stepped "
                         "around the gate")
    if "publish" not in tune[gate:ret]:
        raise SystemExit("auto_tune_measure: the return does not guard the predicate's answer")
    # (the guard and the publish are one run of statements with nothing between them: wrap the return in another
    # condition, or put the store ahead of it, and this stops matching, which is the point - a Deck's ladder is stepped
    # by these two lines and by nothing else in the function)
    if not re.search(r"if \(!publish\) return;\s*auto_load\.store\(\(uint8_t\)load[^;]*;\s*"
                      r"auto_load_serial\.fetch_add\(1[^;]*;", tune):
        raise SystemExit("auto_tune_measure: the guard's return and the publish are no longer one run of statements, so "
                         "something other than the Deck's gate can step the row")
    # (the Deck's block says its piece and goes on measuring: a return in there means a Deck never gets a verdict said,
    # which is the line a Deck bug report needs)
    deck_block = body(tune, "if (auto_choice.deck != ::gpu_clock::kNotDeck) {")
    if "return" in deck_block:
        raise SystemExit("auto_tune_measure: the Deck's block returns instead of going on to measure and say the verdict")
    measured_at = tune.index("::auto_settings::measure(auto_tuning,")
    if not (tune.index("if (auto_choice.deck != ::gpu_clock::kNotDeck) {") < measured_at < gate):
        raise SystemExit("auto_tune_measure: the measurement is no longer between the Deck's block and the publish gate, "
                         "so a Deck can stop being measured")
    # (and the gate is the only one: another condition on the publish - a handheld test, a device check - would stop
    # publishing on machines this rule says nothing about)
    if re.search(r"(handheld|integrated|deck_variant|kNotDeck)", tune[ret:]):
        raise SystemExit("auto_tune_measure: the publish is guarded by something besides the Deck's own answer, so a "
                         "non-Deck PC stops having its verdict published")
    # (the row the game is handed is the row Auto chose: caps.cpp is the one place it crosses into the game)
    caps = (ROOT / "gpu/vk" / "settings" / "caps.cpp").read_text(encoding="utf-8")
    need("caps.cpp", caps, ["out->auto_resolution = (uint8_t)std::clamp(auto_choice.resolution, 0, ur::kValues - 1);"])
    if "auto_resolution = 0" in caps or re.search(r"auto_resolution = [^;(]*deck", caps):
        raise SystemExit("caps.cpp: the Render resolution the game is given is no longer the row Auto chose")
    # (the tiers' own Render resolution in auto_settings.h is the game's presets': engine_rules PRESETS' first column)
    rules = (ROOT / "game/crates/longshot-game/src/engine_rules.rs").read_text(encoding="utf-8")
    table = rules[rules.index("pub const PRESETS"):]
    tiers = [line.split("[")[1].split(",")[0] for line in table[:table.index("\n];")].splitlines()[1:6]]
    if "constexpr int kTierResolution[] = {0, %s};" % ", ".join(tiers) not in (ROOT / "gpu/vk/auto_settings.h").read_text(encoding="utf-8"):
        raise SystemExit("auto_settings.h kTierResolution is not engine_rules PRESETS' Render resolutions: %s" % tiers)
    # (a Deck's picture is the row Deck players pick by hand: 100%, and its picture is the panel's own 1280x800 because a
    # Deck's Output resolution is its screen (output.rs default_size, settings_now.rs output_fact leaves a handheld start
    # alone). The docked arms in tests/test_auto_handheld.py and test_auto_settings.cpp hold the outcome; there is no
    # percentage table copied out of the game here to keep in step)
    header = (ROOT / "gpu/vk/auto_settings.h").read_text(encoding="utf-8")
    need("auto_settings.h choose", body(header, "inline Choice choose(const Hardware& h) {"),
         ["c.resolution = RES_FULL;"])
    # (a preset chosen through the game, the bridge or a mod runs the game's copy of these rules: longshot-game
    # engine_rules.rs preset_lines, whose tests check the Upscaler comes first and the Output resolution never)
    main = (ROOT / "gpu/vk/vk_main.cpp").read_text(encoding="utf-8")
    need("vk_main.cpp", main, ["auto_profile();   // (the Quality preset Auto (this PC)", "auto_for_gpu(p, hw);",
                               "hw.mesh_native = dev.mesh_capable;", "hw.mesh_as_compute = dev.mesh_capable && !dev.mesh_shader;"])
    # (the card's mesh shaders from its feature query, before the Mesh shaders mode turns them off for this run)
    if not main.index("dev.mesh_capable = m.meshShader && m.taskShader;") < main.index(
            "if (mesh_mode_used == 2) dev.mesh_shader = false;"):
        raise SystemExit("vk_main.cpp: dev.mesh_capable must be read before the Mesh shaders mode is applied")
    need("vk_replay.cpp", (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8"), ["auto_tune_measure(gpu_ms, draws, 120.0 / secs);"])
    api = (ROOT / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    need("vk_api.h", api, ["#define MKWVK_WINDOW_VERSION 3", "void (*desktop_size)(void *window, int *width, int *height);"])
    host = (ROOT / "host/posix/display_sdl.c").read_text(encoding="utf-8")
    need("host/posix/display_sdl.c", host, ["refresh_mhz, desktop_size};"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="auto-settings-") as tmp:
        exe = Path(tmp) / "auto-settings"
        subprocess.run([args.cxx, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/test_auto_settings.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
