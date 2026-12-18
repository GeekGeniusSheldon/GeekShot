"""The camera hooks and the Motion page for custom gyro aiming."""
from pathlib import Path
import tomllib
import unittest

ROOT = Path(__file__).resolve().parents[2]


class GyroAim(unittest.TestCase):
    def test_camera_hooks(self):
        with (ROOT / "game/sites/sites.toml").open("rb") as f:
            sites = {row["name"]: row for row in tomllib.load(f)["site"]}
        engine = (ROOT / "game/crates/game-core/src/engine.rs").read_text(encoding="utf-8")
        for name, callback, offset, args in [
            ("camera.gyroStick", "gyro_stick", 0x15C,
             ["x20:ptr:camera", "w21:u32:cameraFlags", "s1:f32:stickX", "s0:f32:stickY"]),
            ("camera.gyroActivity", "gyro_activity", 0x1F4, ["w8:u32:flags"]),
        ]:
            hook = sites[name]
            self.assertEqual(hook["builds"]["e0f3ccfa"], {"fn": "f_8039c300", "offset": offset})
            self.assertEqual(hook["args"], args)
            self.assertEqual((hook["at"], hook["shape"], hook["thread"]), ("before", "filter", "serial"))
            slot = (offset - hook["signature_offset"]) // 4
            self.assertTrue(0 <= slot < len(hook["signature"].split()))
            self.assertIn(f'site: "{name}", handler: Handler::C(host_sys::sites::{callback}())', engine)

    def test_motion_settings(self):
        with (ROOT / "game/mods/controls/mod.toml").open("rb") as f:
            rows = {row["id"]: row for row in tomllib.load(f)["settings"]}
        defaults = {
            "motion_style": 0, "gyro_active": 0, "gyro_space": 0, "horizontal_sensitivity": 20,
            "vertical_sensitivity": 20, "gyro_dead_zone": 0, "gyro_tightening": 15, "touchpad_pauses_gyro": True,
        }
        order = -1
        for key, default in defaults.items():
            row = rows[key]
            self.assertEqual(row["default"], default, key)
            self.assertEqual(row["abi"], ["host"], key)
            self.assertEqual(row["store"], "options", key)
            self.assertEqual(row["place"]["tab"], "motion", key)
            self.assertGreater(row["place"]["order"], order, key)
            self.assertEqual(row.get("hideWhen"), None if key == "motion_style" else "motion_style != 1", key)
            order = row["place"]["order"]
        # (Original's rows hide together, and only where Original never runs: Custom with Gyro active Always. With When
        #  the game allows, Original still aims between the items, so its rows stay)
        for key in ("motion_sensitivity_x", "motion_sensitivity_y", "invert_motion_x", "invert_motion_y", "motion_deadzone"):
            self.assertEqual(rows[key].get("hideWhen"), "motion_style == 1 && gyro_active == 0", key)
        recalibrate = rows["recalibrate_gyro"]
        self.assertEqual(recalibrate["type"], "button")
        self.assertNotIn("store", recalibrate)
        self.assertNotIn("hideWhen", recalibrate)
        self.assertEqual([v["text"] for v in recalibrate["textWhen"]],
                         ["Set it down", "Done", "No motion controller", "Motion controls are off",
                          "Calibration interrupted", "Start"])
