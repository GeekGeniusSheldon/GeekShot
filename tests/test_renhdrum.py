"""RenHDrum, built into the game: third_party/renhdrum's sources unmodified, compiled by game/crates/renhdrum into
longshot-rs, its Opus encoder the libopus the game already compiles, and called by host/rumble_renhdrum.c.

    python -I -B tests/test_renhdrum.py
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(*parts):
    return ROOT.joinpath(*parts).read_text(encoding="utf-8").replace("\r", "")


class Ships(unittest.TestCase):
    def test_the_source(self):
        here = ROOT / "third_party" / "renhdrum"
        for f in ("Cargo.toml", "src/lib.rs", "src/ffi.rs", "include/renhdrum.h", "NOTICE", "LICENSE-MIT",
                  "LICENSE-APACHE"):
            self.assertTrue((here / f).is_file(), f)
        note = read("third_party", "renhdrum", "PROVENANCE.md")
        self.assertIn("upstream: https://github.com/trzz1214/RenHDrum/archive/refs/tags/v0.7.1.tar.gz", note)
        self.assertRegex(note, r"\nupstream-sha256: [0-9a-f]{64}\n")
        self.assertRegex(read("third_party", "renhdrum", "Cargo.toml"), r"(?m)^\[dependencies\]\n\s*(^\[|\Z)",
                         "RenHDrum gained a dependency: add it to game/crates/renhdrum/Cargo.toml and review its licence")

    def test_the_game_builds_it(self):
        crate = read("game", "crates", "renhdrum", "Cargo.toml")
        self.assertIn('path = "../../../third_party/renhdrum/src/lib.rs"', crate)
        self.assertIn("build = false", crate)   # (upstream's build.rs would compile a second libopus into the game)
        version = re.search(r'(?m)^version = "([^"]+)"', read("third_party", "renhdrum", "Cargo.toml")).group(1)
        self.assertIn('version = "%s"' % version, crate)
        self.assertIn("renhdrum.workspace = true", read("longshot-rs", "Cargo.toml"))
        self.assertIn("pub use renhdrum;", read("longshot-rs", "src", "lib.rs"))
        # (a change of its sources makes the game's Rust be built again)
        self.assertIn('"third_party/renhdrum/src"', read("builder", "crates", "build-compile", "src", "rust_store.rs"))

    def test_the_game_s_libopus_serves_it(self):
        # (its Bluetooth speaker encodes with libopus: the one the game compiles has the encoder, the same release)
        self.assertIn("src/opus_encoder.c", read("third_party", "opus", "sources.txt").split())
        self.assertIn('.define("PACKAGE_VERSION", "\\"1.5.2\\"")', read("third_party", "renhdrum", "build.rs"))
        self.assertIn("libopus 1.5.2", read("third_party", "opus", "PROVENANCE.md"))

    def test_the_host_calls_what_the_header_declares(self):
        header = read("third_party", "renhdrum", "include", "renhdrum.h")
        self.assertIn("#define RENHDRUM_VERSION 0x000701", header)
        module = read("host", "rumble_renhdrum.c")
        self.assertIn('#include "../third_party/renhdrum/include/renhdrum.h"', module)
        bound = re.findall(r"^\s*X\([^,]+, (\w+), \(", module, re.M)
        self.assertGreater(len(bound), 40)
        for name in bound:
            self.assertIn("renhdrum_%s(" % name, header)
        # (and is defined: a declaration alone would first fail at a player's link)
        sources = "".join(p.read_text(encoding="utf-8") for p in (ROOT / "third_party" / "renhdrum" / "src").rglob("*.rs"))
        for name in bound:
            self.assertRegex(sources, r"\bfn renhdrum_%s\b" % name)
        for word in ("LoadLibrary", "GetProcAddress", "dlopen"):
            self.assertNotIn(word, module, "RenHDrum is linked, never loaded")


if __name__ == "__main__":
    unittest.main()
