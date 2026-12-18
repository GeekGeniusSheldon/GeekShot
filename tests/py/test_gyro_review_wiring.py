"""Cross-language ABI and menu fixtures for the Custom gyro review."""
import json
from pathlib import Path
import re
import tomllib
import unittest

ROOT = Path(__file__).resolve().parents[2]

def read(name):
    return (ROOT / name).read_text(encoding="utf-8")

class GyroReviewWiringTests(unittest.TestCase):
    def test_review_address_table_is_complete(self):
        host = read("host/gyro_aim.c")
        sites = tomllib.loads(read("game/sites/sites.toml"))
        rust = read("game/crates/game-core/src/locations.rs")
        expected = {
            "camera.gyroActorManager": 0x84C9E0D0,
            "camera.gyroLinkClass": 0x84B6DFC0,
            "camera.gyroGlobalStep": 0x84D61FC8,
        }
        actual = {x["name"]: x["builds"]["e0f3ccfa"]["data"]
                  for x in sites["location"] if x["name"] in expected}
        self.assertEqual(actual, expected)
        for name in expected:
            self.assertIn(f'"{name}"', host)
            self.assertIn(f'{name.replace(".", "_")} = "{name}"', rust)

    def test_calibration_caps_abi_matches(self):
        c = read("game/settings_caps.h")
        rust = read("game/crates/host-sys/src/settings_link.rs")
        self.assertEqual(
            re.search(r"#define LS_CAPS_LAYOUT (\d+)u", c)[1],
            re.search(r"pub const CAPS_LAYOUT: u32 = (\d+);", rust)[1],
        )
        self.assertIn("uint8_t gyro_calibration;", c)
        self.assertIn("pub gyro_calibration: u8", rust)

    def test_distinct_calibration_rows_and_motion_help_in_all_catalogs(self):
        controls = {row["id"]: row for row in tomllib.loads(read("game/mods/controls/mod.toml"))["settings"]}
        status = {row.get("when"): row["text"] for row in controls["recalibrate_gyro"]["textWhen"]}
        # (no controller, motion off and an interrupted calibration each say something of their own)
        texts = [status[f"status.gyroCalibration == {n}"] for n in (3, 4, 5)]
        self.assertTrue(all(texts))
        self.assertEqual(len(set(texts)), 3)
        help_text = controls["motion_style"]["help"]
        catalogs = sorted((ROOT / "game/mods/menu/strings").glob("*.json"))
        self.assertEqual(len(catalogs), 13)
        for lang in catalogs:
            with self.subTest(lang=lang.name):
                strings = json.loads(lang.read_text(encoding="utf-8"))
                for text in (help_text, *texts):
                    self.assertTrue(strings.get(text), f"{lang.name} lacks {text!r}")

if __name__ == "__main__":
    unittest.main()
