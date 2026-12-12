"""tests/test.py reads its tools' output (cargo's, Ninja's here) as the UTF-8 they write, and keeps it as UTF-8, whatever
the system's code page: on Windows (cp1252) a byte it can't map stopped the Rust part before any test ran, and a
build's diagnostic with a character cp1252 has none for stopped the C/C++ part as it saved ninja.log.txt"""
import os
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

from tests.py.support import load

runner = load("tests/test.py", "ls_test_runner_text")

# (Á is C3 81 in UTF-8: 0x81 has no character in cp1252; Δ and 雪 have none of their own there)
DESCRIPTION = "Á Δ"
METADATA = '{"packages": [{"name": "a", "description": "%s"}], "workspace_members": [], "resolve": null}' % DESCRIPTION
NINJA = "[1/1] Building CXX object x.obj\nFAILED: x.obj\nx.cpp:1:1: error: romfs_雪 not found\n"


def fake_tool(folder, name, text, code=0):
    """A program `name` that prints text as UTF-8 bytes and exits with code"""
    script = Path(folder) / (name + ".py")
    script.write_text("import sys\nsys.stdout.buffer.write(%r.encode('utf-8'))\nsys.exit(%d)\n" % (text, code),
                      encoding="utf-8")
    if os.name == "nt":
        tool = Path(folder) / (name + ".cmd")
        tool.write_text('@"%s" -I "%s" %%*\n' % (sys.executable, script), encoding="utf-8")
    else:
        tool = Path(folder) / name
        tool.write_text('#!/bin/sh\nexec "%s" -I "%s" "$@"\n' % (sys.executable, script), encoding="utf-8")
        tool.chmod(0o755)
    return str(tool)


class RustPartReadsCargoAsUtf8(unittest.TestCase):
    def test_metadata_with_text_the_code_page_cannot_hold(self):
        seen = []

        def changed_crates(meta, changed):   # (what the runner made of cargo's text, then the runner's own answer)
            seen.extend(p["description"] for p in meta["packages"])
            return real(meta, changed)
        real = runner.changed_crates
        with tempfile.TemporaryDirectory() as tmp:
            cargo = fake_tool(tmp, "cargo", METADATA)
            a = types.SimpleNamespace(changed=True, base="origin/main", strict=False, R=None, coverage=False)
            results = []
            with mock.patch.object(runner, "which", lambda *names: cargo if "cargo" in names else None), \
                    mock.patch.object(runner, "changed_files", lambda base: set()), \
                    mock.patch.object(runner, "changed_crates", changed_crates):
                runner.run_rust(a, results)
        self.assertEqual(seen, [DESCRIPTION], "cargo's text as it wrote it")
        self.assertEqual([(r[0], r[1], r[3]) for r in results], [("Rust", "ok", "nothing changed")])


class CppPartKeepsNinjaAsUtf8(unittest.TestCase):
    def test_a_failed_build_with_text_the_code_page_cannot_hold(self):
        with tempfile.TemporaryDirectory() as tmp:
            ninja = fake_tool(tmp, "ninja", NINJA, code=1)
            build = Path(tmp) / "build"
            build.mkdir()
            a = types.SimpleNamespace(coverage=False, build=str(build), strict=False, mutants=False, L=None, R=None,
                                      jobs=0, changed=True, junit=None)
            results = []
            # (one check, nothing relinked: the part ends after the build, "nothing changed")
            with mock.patch.object(runner, "which", lambda *names: ninja if "ninja" in names else None), \
                    mock.patch.object(runner, "configure", lambda *args: None), \
                    mock.patch.object(runner, "selection", lambda *args: []), \
                    mock.patch.object(runner, "no_gpu", lambda: []), \
                    mock.patch.object(runner, "listed", lambda build, filters: {"x": (None, set())}), \
                    mock.patch.object(runner, "executables", lambda build: {}), \
                    mock.patch.object(runner, "last_failed", lambda build: set()), \
                    mock.patch.object(runner, "say", lambda *args: None):
                runner.run_cpp(a, [], results, 1)
            log = (build / "ninja.log.txt").read_bytes().decode("utf-8")
        self.assertEqual(log.replace("\r\n", "\n"), NINJA, "Ninja's output saved as it wrote it")
        self.assertEqual([(r[0], r[1]) for r in results], [("C/C++ build", "FAIL"), ("C/C++", "ok")])


if __name__ == "__main__":
    unittest.main()
