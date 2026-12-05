"""Sprint (host/nn_hid.c, the Controls page's line, the sprint-walk system mod's Sprint setting, gpu/vk/settings/sprint.cpp): a
control past the Switch's buttons with keys and gamepad inputs that sets the game's dash input in Link's flags, the game's own
run after a roll, while held or from a press to the next with its Toggle. Off by default.

Its bindings and layout are the game's (game/crates/binds' tests; longshot-game's settings_now tests hold them over a
restart). Here the sources are checked: read_input reads Sprint's key and gamepad input (and a test run's SPRINT, which
never reaches the game), npad_states hands the mod its input only with the row on, the setting is the mod's (sprint=, off
by default), the game lays the controls out when it changes, and the Controls page has Sprint's line.
What the game does with Sprint's input (the dash input while held or toggled, ended by Link's state, ZL, standing still
or the host's reset, kept through a roll; A never added; in a conversation the left stick's press handed to the game as
LS) is the sprint-walk system mod's (game/mods/sprint-walk's machine.rs and its hooks.rs, with
their tests).

python -I -B tests/test_sprint.py
"""
import os
import re
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))   # (devtools.mod_manifest: a mod's mod.toml)
from devtools import mod_manifest  # noqa: E402
from compiler_command import compiler_command, windows_arguments  # noqa: E402, F401  (test_walk_key takes compiler_command from here)
import test_bound_keys  # noqa: E402  (the helper that cuts code out of a source)





class SprintTests(unittest.TestCase):
    def test_windows_compiler_arguments(self):
        self.assertEqual(windows_arguments(r'clang -I"C:\Program Files\SDK"'),
                         ["clang", r"-IC:\Program Files\SDK"])
        self.assertEqual(windows_arguments(r'"C:\Program Files\LLVM\clang.exe" -DNAME="a b"'),
                         [r"C:\Program Files\LLVM\clang.exe", "-DNAME=a b"])
        self.assertEqual(windows_arguments(r'clang "C:\dir\\" "a\"b"'),
                         ["clang", "C:\\dir\\", 'a"b'])

    def test_sources(self):
        hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
        read = test_bound_keys.block(hid, "static void read_input(")
        self.assertIn("bound_down(HOS_KEY_SPRINT, captured)", read, "read_input does not read Sprint's keys")
        self.assertEqual(read.count("sprint_now = pad_sprint_down();"), 2,
                         "read_input does not read Sprint's gamepad input, in front and behind another window")
        npad = test_bound_keys.block(hid, "static void npad_states(")
        # (the read takes the game's bindings first, keeps that copy, then reads Sprint's row with it)
        enabled = "sprint_frame = binds.sprint != 0;"
        self.assertLess(read.index("binds_load();"), read.index("input_snapshot_active = 1;"))
        self.assertLess(read.index("input_snapshot_active = 1;"), read.index(enabled))
        self.assertLess(read.index(enabled), read.index("bound_down(HOS_KEY_SPRINT, captured)"))
        self.assertLess(npad.index("read_input(&buttons, &taps, stick);"), npad.index("const int sprint_enabled = sprint_frame;"))
        self.assertIn("const int sprint_down = (sprint_enabled ? sprint_now : 0) | (sprint_enabled && synthetic_sprint ? SPRINT_KEY : 0);",
                      npad, "Sprint runs without the Controls tab's Sprint row on")
        self.assertIn("buttons = hos_sprint_input(buttons, sprint_enabled,", npad,
                      "npad_states does not give Sprint the buttons as the game will get them")
        # (a script's or the bridge's SPRINT: Sprint's key for a test run, never a button the game or the cheats see)
        self.assertIn('{"SPRINT", B_SPRINT}', test_bound_keys.block(hid, "static int parse_presses(const char *s, int64_t base_ms, int live) {"),
                      "HOS_INPUT_SCRIPT has no SPRINT")
        control = (ROOT / "host" / "control.c").read_text(encoding="utf-8")
        self.assertIn('{"SPRINT", 48, 0, 0}', control, "the control bridge has no SPRINT")
        self.assertIn("enum { B_SPRINT = 48 };", hid, "the bridge's SPRINT bit is not nn_hid.c's")
        self.assertIn("& ~(pad_after_menu | hud_pad_mask());", test_bound_keys.block(hid, "static int pad_sprint_down("),
                      "Sprint's gamepad input fires with the HUD shortcut's, which owns its inputs")
        took = npad.index("const int synthetic_sprint = buttons >> B_SPRINT & 1;")
        self.assertLess(npad.index("read_input(&buttons, &taps, stick);"), took)
        self.assertLess(took, npad.index("buttons &= ~(1ULL << B_SPRINT);"))
        self.assertLess(npad.index("buttons &= ~(1ULL << B_SPRINT);"), npad.index("hos_hid_buttons = buttons;"),
                        "SPRINT reaches the game's buttons or the cheats")
        # (the Sprint row is the sprint-walk system mod's setting, sprint=, off by default, on the Controls tab; the game
        # lays the controls out for it)
        game = (ROOT / "game" / "crates" / "longshot-game" / "src" / "settings_now.rs").read_text(encoding="utf-8")
        self.assertIn("t.sprint_layout(on)", game, "the game no longer lays the controls out for Sprint")
        rows = (ROOT / "game" / "mods" / "sprint-walk" / "src" / "settings.rs").read_text(encoding="utf-8")
        self.assertIn('pub const SPRINT: &str = "sprint";', rows, "the Sprint setting does not save as sprint=")
        self.assertIn("pub const SPRINT: u16 = 97;", rows, "the Sprint setting is not HOS_OPT_SPRINT's for input movies")
        manifest = mod_manifest.read(ROOT / "game" / "mods" / "sprint-walk")
        sprint_row = next(s for s in manifest["settings"] if s["id"] == "sprint")
        self.assertEqual((sprint_row["type"], sprint_row.get("default")), ("toggle", False), "Sprint is not off by default")
        self.assertEqual(sprint_row["legacyId"], 97)
        table = (ROOT / "game" / "crates" / "binds" / "src" / "lib.rs").read_text(encoding="utf-8")
        names = table[table.index("pub const NAMES"):].split("];")[0]
        # (#2434 f: the Controls page's bindings are system/controls' bind_<name>, the game writing their lines)
        binds = [s for s in mod_manifest.read(ROOT / "game" / "mods" / "controls")["settings"] if s.get("type") == "binding"]
        self.assertEqual(sorted(re.findall(r'"(\w+)"', names)), sorted(s["id"][5:] for s in binds),
                         "the menu's bindings are other names than the game's table has")
        self.assertEqual(re.findall(r'"(\w+)"', names)[-1], "sprint", "Sprint's lines are not pad_sprint and key_sprint")
        sprint_bind = next((s for s in binds if s["id"] == "bind_sprint"), None)
        self.assertTrue(sprint_bind and sprint_bind["label"] == "Sprint" and sprint_bind.get("pad") is True,
                        "the Controls page has no Sprint row with a controller column (pad_sprint)")
        api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
        self.assertIn("HOS_KEY_TOGGLE_HUD, HOS_KEY_SPRINT, HOS_KEY_N };", api,
                      "Sprint is not the control after the HUD shortcut")


class SprintWiringTests(unittest.TestCase):
    """npad_states hands Sprint's input to game.h's hos_sprint_input (the sprint-walk system mod's: what it does with it,
    the dash input while held or toggled and ended by Link's state, is its own tests' (machine.rs) and
    the mod's hooks.rs's)"""

    def test_wiring(self):
        hid = (ROOT / "host" / "nn_hid.c").read_text(encoding="utf-8")
        npad = test_bound_keys.block(hid, "static void npad_states(")
        self.assertIn("const int sprint_toggle = sprint_enabled && sprint_toggle_frame;", npad)
        self.assertIn("buttons = hos_sprint_input(buttons, sprint_enabled, sprint_down & (SPRINT_KEY | SPRINT_PAD),", npad,
                      "npad_states does not hand Sprint's input to the sprint-walk mod (hos_sprint_input)")
        self.assertLess(npad.index("buttons = hold_toggle_apply("), npad.index("buttons = hos_sprint_input("),
                        "Sprint must see the buttons as the game will get them")
        self.assertIn("SPRINT_L3", test_bound_keys.block(hid, "static int pad_sprint_down("),
                      "Sprint does not say when its gamepad input is the left stick's press")
        for gone in ("hos_sprint_press_mask", "sprint_step(", "sprint_toggle_step(", "SPRINT_ROLL_GAP_MS"):
            self.assertNotIn(gone, hid, "the old Sprint, A held without its press, is still in host/nn_hid.c")
        # (#2434 f: the Controls page's Toggle column is the game's: host-sys bindings.rs has_toggle, Sprint's among
        # them, its line toggle_sprint= kept by the game as the controls' own)
        bindings = (ROOT / "game" / "crates" / "host-sys" / "src" / "bindings.rs").read_text(encoding="utf-8")
        self.assertIn("|| button == SPRINT", bindings, "the Controls page has no Toggle for Sprint")
        self.assertIn("pub const SPRINT: i32 = 31;", bindings, "host-sys's Sprint is not HOS_KEY_SPRINT")
        # (#2434 d: the game owns the file: an older one (below options_version 7, toggle_sprint= not 1) gets Sprint's
        # Toggle on as it moves, longshot-game options_store.rs migrate)
        store = (ROOT / "game" / "crates" / "longshot-game" / "src" / "options_store.rs").read_text(encoding="utf-8")
        migrate = store[store.index("pub fn migrate("):]
        migrate = migrate[:migrate.index("\n}\n")]
        self.assertIn("v < 7", migrate, "the Sprint move is not tied to the files below options_version 7")
        self.assertIn('values.insert("bind_sprint".to_owned(), Saved::Int(1));', migrate,
                      "an older file does not get Sprint's Toggle on")
        # (the host reads Sprint and its Toggle from the game's settings with each read)
        self.assertIn("sprint_toggle_frame = binds.sprint_toggle != 0;", hid, "the host cannot see Sprint's Toggle")


if __name__ == "__main__":
    raise SystemExit(unittest.main(verbosity=1))
