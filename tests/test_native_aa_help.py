"""The Insert menu says how to get the upscalers' anti-aliasing at full size (game/mods/graphics/mod.toml): DLAA and the
native AA modes are Render resolution's 100%, and that row is hidden while Dynamic resolution is on. The Upscaler row, always
shown and what a search for anti-aliasing then finds, names the way there: both rows by their labels, and the share. Every
translation of that help names them in its own language's labels. No game, no compiler.

Run with: python -I tests/test_native_aa_help.py
"""
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))   # (devtools.mod_manifest: a mod's mod.toml)
from devtools import mod_manifest  # noqa: E402


class NativeAaHelp(unittest.TestCase):
    def setUp(self):
        manifest = mod_manifest.read(ROOT / "game" / "mods" / "graphics")
        rows = {row["id"]: row for row in manifest["settings"]}
        self.upscaler, self.dynamic, self.share = rows["dlss"], rows["dynamic_resolution"], rows["resolution"]

    def test_the_share_is_hidden_while_dynamic_resolution_is_on(self):
        # (why the way there needs saying, and what it tells the player to do)
        self.assertEqual(self.share["shownIf"], "dynamic_resolution")
        self.assertEqual(self.share["shownIn"], [0])
        self.assertIn("100%", self.share["options"])

    def test_the_upscaler_help_names_the_way_to_full_size(self):
        text = self.upscaler["help"]
        for part in ("anti-aliasing", "DLAA", self.dynamic["label"], self.share["label"], "100%"):
            self.assertIn(part, text)

    def test_every_translation_names_it_in_its_own_words(self):
        tables = sorted((ROOT / "game" / "mods" / "menu" / "strings").glob("*.json"))
        self.assertTrue(tables)
        for path in tables:
            with self.subTest(language=path.stem):
                table = json.loads(path.read_text(encoding="utf-8"))
                text = table.get(self.upscaler["help"])
                self.assertTrue(text, "the help has no translation")
                for part in ("DLAA", table[self.dynamic["label"]], table[self.share["label"]], "100%"):
                    self.assertIn(part, text)


if __name__ == "__main__":
    unittest.main()
