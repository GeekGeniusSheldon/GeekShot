"""The Quality preset row says what its presets set (game/mods/graphics/mod.toml against
game/crates/longshot-game/src/engine_rules.rs): each tier's hint names the Render resolution it asks for, and the other
one DLSS, FSR 4 and XeSS get where their slider has no such stop; the help says Auto (this PC) picks the Upscaler too.
Every translation of the hints names the same shares. No game, no compiler.

Run with: python -I tests/test_quality_preset_text.py
"""
import json
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))   # (devtools.mod_manifest: a mod's mod.toml)
from devtools import mod_manifest  # noqa: E402

RULES = ROOT / "game" / "crates" / "longshot-game" / "src" / "engine_rules.rs"


def table(source, name):
    """The integers of the rules' constant `name`, row by row for a table of rows."""
    body = re.search(r"const %s: [^=]*= (.*?);\n" % name, source, re.S)[1]
    body = re.sub(r"//[^\n]*", "", body)
    rows = re.findall(r"\[([\d\s,]+)\]", body)
    values = [[int(v) for v in row.split(",") if v.strip()] for row in rows]
    return values if body.count("[") > 1 else values[0]


class QualityPresetText(unittest.TestCase):
    def setUp(self):
        manifest = mod_manifest.read(ROOT / "game" / "mods" / "graphics")
        self.row = {row["id"]: row for row in manifest["settings"]}["quality_preset"]
        source = RULES.read_text(encoding="utf-8")
        self.shares = {}   # (the hint's place: the share the tier asks for, and the one a slider with no such stop gets)
        percent, slider = table(source, "PERCENT"), [None]
        slider = [percent[v] for v in table(source, "SLIDER")]
        for tier, row in enumerate(table(source, "PRESETS"), start=1):
            asked = percent[row[0]]
            self.shares[tier] = (asked, min(slider, key=lambda s: abs(s - asked)))

    def test_each_hint_names_the_shares_its_preset_sets(self):
        for tier, (asked, slid) in self.shares.items():
            hint = self.row["hints"][tier]
            with self.subTest(preset=self.row["options"][tier]):
                self.assertEqual(sorted(set(re.findall(r"(?<!Sharpness )\b(\d+)%", hint))),
                                 sorted({str(asked), str(slid)}), hint)
                if slid != asked:
                    for name in ("DLSS", "FSR 4", "XeSS"):
                        self.assertIn(name, hint)

    def test_the_help_says_auto_picks_the_upscaler(self):
        self.assertIn('vec![("dlss", auto.upscaler)]', RULES.read_text(encoding="utf-8"), "Auto sets the Upscaler")
        self.assertRegex(self.row["help"], r"except that %s picks" % re.escape(self.row["options"][6]))
        self.assertNotIn("Upscaler and Frame generation stay yours", self.row["help"])

    def test_the_help_says_native_aa_stays_at_full_size(self):
        # (no preset changes a chosen DLAA or native AA, and those draw at the full size whatever Render resolution holds)
        self.assertIn("full_scale(upscaler) ? 100", (ROOT / "gpu" / "vk" / "upscaler_rows.h").read_text(encoding="utf-8"))
        self.assertIn("DLAA", self.row["help"])
        # (Auto (this PC) sets the Upscaler, so it does replace a chosen DLAA: the promise is the other presets' alone)
        self.assertRegex(self.row["help"], r"The other presets keep a chosen DLAA")
        for path in sorted((ROOT / "game" / "mods" / "menu" / "strings").glob("*.json")):
            with self.subTest(language=path.stem):
                self.assertIn("DLAA", json.loads(path.read_text(encoding="utf-8")).get(self.row["help"], ""))

    def test_every_translation_names_the_upscaler_as_its_row_does(self):
        for path in sorted((ROOT / "game" / "mods" / "menu" / "strings").glob("*.json")):
            words = json.loads(path.read_text(encoding="utf-8"))
            with self.subTest(language=path.stem):
                self.assertIn(words["Upscaler"], words.get(self.row["help"], ""))

    def test_every_translation_names_the_same_shares(self):
        tables = sorted((ROOT / "game" / "mods" / "menu" / "strings").glob("*.json"))
        self.assertTrue(tables)
        for path in tables:
            words = json.loads(path.read_text(encoding="utf-8"))
            for text in [self.row["help"], *self.row["hints"]]:
                with self.subTest(language=path.stem, text=text):
                    self.assertTrue(words.get(text), "no translation")
                    self.assertEqual(re.findall(r"\d+(?=\s?%)", words[text]), re.findall(r"\d+(?=\s?%)", text))
            with self.subTest(language=path.stem):
                self.assertIn(words[self.row["options"][6]], words[self.row["help"]])


if __name__ == "__main__":
    unittest.main()
