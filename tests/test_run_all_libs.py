"""tests/run_all.py's libraries and what a test reads: RUN_ALL_LIBS, {lib:NAME} and RUN_ALL_READS as the runner reads
them, the glob match and --changed's use of them (the SPIR-V fixtures' own sources too), --build-libs' rule that every
library ends up in its folder (found in LONGSHOT_TEST_LIBS: copied; a missing tool: a failure), and
tests/check_libs.py's key (the same for the same compiler, flags and files wherever the tree is; another for a changed
file or flag), find() and prune(), and run_bounded() (the compiles' and the archiver's runs: stopped at the deadline
with every process they started). No compiler runs: the compiler's identity is a stand-in.

python -I -B tests/test_run_all_libs.py
"""
import importlib.util
import os
from pathlib import Path
import re
import sys
import tempfile
import textwrap
import time
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("run_all", ROOT / "tests" / "run_all.py")
run_all = importlib.util.module_from_spec(spec)
spec.loader.exec_module(run_all)
sys.path.insert(0, str(ROOT / "tests"))
import check_libs  # noqa: E402

TOOLS = {k: None for k in ("cc", "cxx", "cxx_command", "clang", "vulkan_headers", "spirv_headers", "spirv_val",
                           "glslang", "dav1d", "cargo", "windres", "llvm_mc", "llvm_nm", "cmake")}


class Declarations(unittest.TestCase):
    def read(self, source):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "test_x.py")
            with open(path, "w", encoding="utf-8") as f:
                f.write(textwrap.dedent(source))
            return run_all.read_declarations(path, "tests/test_x.py", TOOLS)

    def bad(self, source, *words):
        with self.assertRaises(run_all.DeclarationError) as e:
            self.read(source)
        for w in ("tests/test_x.py:",) + words:
            self.assertIn(w, str(e.exception))

    def test_libs_declared_and_named(self):
        d = self.read('RUN_ALL_LIBS = ["sirit"]\nRUN_ALL_ARGS = ["--lib", "{lib:recompiler}"]\n')
        self.assertEqual(d["libs"], ["recompiler", "sirit"])
        self.assertEqual(d["args"], ["--lib", "{lib:recompiler}"])
        self.assertEqual(self.read('RUN_ALL_ARGS = ["--lib", "{lib:sirit}"]\n')["libs"], ["sirit"])

    def test_unknown_library(self):
        self.bad('RUN_ALL_LIBS = ["nope"]\n', "unknown library", "'nope'")
        self.bad('RUN_ALL_ARGS = ["--lib", "{lib:nope}"]\n', "unknown library", "{lib:nope}")
        self.bad('RUN_ALL_LIBS = "sirit"\n', "list of strings")

    def test_reads(self):
        self.assertEqual(self.read('RUN_ALL_READS = ["gpu/vk/eden/**", "docs/*.md"]\n')["reads"],
                         ["gpu/vk/eden/**", "docs/*.md"])
        self.bad('RUN_ALL_READS = ["/etc/x"]\n', "globs of the checkout's paths")
        self.bad('RUN_ALL_READS = ["../x/**"]\n', "globs of the checkout's paths")
        self.bad('RUN_ALL_READS = [""]\n', "list of strings")


class Reads(unittest.TestCase):
    def test_glob(self):
        m = run_all.glob_match
        self.assertTrue(m("gpu/vk/eden/**", "gpu/vk/eden/a/b.cpp"))
        self.assertTrue(m("gpu/**/b.cpp", "gpu/b.cpp"))
        self.assertTrue(m("docs/*.md", "docs/a.md"))
        self.assertFalse(m("docs/*.md", "docs/dev/a.md"))
        self.assertFalse(m("gpu/vk/eden/**", "gpu/vk/edenx/a.cpp"))
        self.assertTrue(m("tests/x?.py", "tests/x1.py"))

    def test_changed_picks_by_reads_and_libraries(self):
        with tempfile.TemporaryDirectory() as tmp:
            for name in ("test_a.py", "test_b.py", "test_c.py"):
                Path(tmp, name).write_text("# nothing named\n", encoding="utf-8")
            tests = ["test_a.py", "test_b.py", "test_c.py"]
            decl = {"reads": [], "libs": []}
            reads = {"test_a.py": run_all.reads_of(dict(decl, reads=["docs/dev/**"])),
                     "test_b.py": run_all.reads_of(dict(decl, libs=["sirit"])),
                     "test_c.py": run_all.reads_of(decl)}
            with mock.patch.object(run_all, "ROOT", tmp):
                self.assertEqual(run_all.reads_changed(tests, ["docs/dev/standards.md"], reads), (["test_a.py"], False))
                self.assertEqual(run_all.reads_changed(tests, ["gpu/vk/sirit/src/sirit.cpp"], reads),
                                 (["test_b.py"], False))
                self.assertEqual(run_all.reads_changed(tests, ["gpu/vk/sirit/include/sirit/sirit.h"], reads),
                                 (["test_b.py"], False))
                self.assertEqual(run_all.reads_changed(tests, ["website/x.ts"], reads), ([], False))
                self.assertEqual(run_all.reads_changed(tests, ["docs/dev/standards.md"]), ([], False))   # (no reads)

    def test_every_library_has_its_folders(self):
        for name in check_libs.LIBS:
            self.assertTrue(check_libs.sources(name), name)
            for f in check_libs.folders(name):
                self.assertTrue((ROOT / f).is_dir(), (name, f))
        self.assertIn("gpu/vk/eden/shader_recompiler/frontend/maxwell/**", check_libs.reads("recompiler_maxwell"))
        self.assertNotIn("gpu/vk/eden/shader_recompiler/frontend/maxwell/**", check_libs.reads("recompiler"))


class Fixtures(unittest.TestCase):
    """--changed picks a SPIR-V fixture for its own files, the sources its CMakeLists.txt names outside its folder and
    its library's folders, and for nothing else"""

    def test_picked_by_what_each_reads(self):
        got = run_all.fixtures_changed
        self.assertEqual(got(["tests/global_load_16_ir.cpp"]), ["tests/global_load_16"])
        self.assertEqual(got(["tests/native_suatom.cpp"]), ["tests/native_suatom"])
        self.assertEqual(got(["tests/f2i_immediate/fixture.cpp"]), ["tests/f2i_immediate"])
        self.assertEqual(got(["tests/global_load_16/CMakeLists.txt"]), ["tests/global_load_16"])
        self.assertEqual(got(["gpu/vk/sirit/src/sirit.cpp"]), [f[0] for f in run_all.SPIRV_FIXTURES])
        self.assertEqual(got(["gpu/vk/eden/shader_recompiler/frontend/maxwell/decode.cpp"]),
                         ["tests/global_load_16", "tests/native_suatom", "tests/f2i_immediate"])
        self.assertEqual(got(["gpu/vk/vk_draw.cpp", "docs/dev/x.md", "tests/test_other.py"]), [])

    def test_every_source_a_fixture_names_is_read(self):
        # (what its CMakeLists.txt names under ${REPO_ROOT}: a source outside its folder that --changed would miss)
        for f in run_all.SPIRV_FIXTURES:
            text = (ROOT / f[0] / "CMakeLists.txt").read_text(encoding="utf-8")
            named = set(re.findall(r'\$\{REPO_ROOT\}/([\w./-]+\.(?:cpp|h|hpp))', text))
            shader = re.search(r'set\(SHADER "\$\{REPO_ROOT\}/([\w./-]+)"\)', text)
            impl = re.search(r'set\(IMPL "\$\{SHADER\}/([\w./-]+)"\)', text)
            for m in re.findall(r'\$\{(SHADER|IMPL)\}/([\w./-]+\.cpp)', text):
                base = shader.group(1) + ("/" + impl.group(1) if m[0] == "IMPL" else "")
                named.add(base + "/" + m[1])
            self.assertTrue(named, f[0])
            for rel in named:
                self.assertTrue((ROOT / rel).is_file(), (f[0], rel))
                self.assertTrue(any(run_all.glob_match(g, rel) for g in run_all.fixture_reads(f)), (f[0], rel))


class BuildLibs(unittest.TestCase):
    """--build-libs (strict): every library asked for ends up in its folder, or the run fails; an ordinary run keeps
    its fallback (the check compiles the sources itself)"""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.out = os.path.join(self.tmp.name, "out")
        self.lines = []
        for target, value in ((run_all, "LIB_PATHS"), (run_all, "PREP_STOPPED")):
            patch = mock.patch.object(target, value, type(getattr(target, value))())
            patch.start()
            self.addCleanup(patch.stop)

        def built(name, cxx, headers, folder=None, jobs_=None, deadline=None):
            path = Path(folder or os.path.join(self.tmp.name, "cache"), "k" * 32, "lib%s.a" % name)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"!<arch>\n")
            return str(path)
        self.build = mock.MagicMock(side_effect=built)
        for name, value in (("available", lambda cxx: True), ("build", self.build),
                            ("key", lambda name, cxx, headers=None: "k" * 32),
                            ("compiler_identity", lambda cxx: "made-up")):
            patch = mock.patch.object(check_libs, name, value)
            patch.start()
            self.addCleanup(patch.stop)

    def libs(self, names, strict=True, out=None, prebuilt=None, **tools):
        t = dict(TOOLS, **dict({"cxx": "c++", "spirv_headers": "h"}, **tools))
        return run_all.build_libs(set(names), t, 2, out=out if out is not None else self.out, prebuilt=prebuilt,
                                  say=self.lines.append, strict=strict)

    def test_built_into_the_folder(self):
        self.assertEqual(self.libs(["sirit", "recompiler_ir"]), [])
        for name in ("sirit", "recompiler_ir"):
            self.assertTrue(run_all.LIB_PATHS[name].startswith(self.out + os.sep), run_all.LIB_PATHS[name])

    def test_a_missing_tool_fails_it_and_not_an_ordinary_run(self):
        self.assertEqual(self.libs(["sirit", "recompiler_ir"], spirv_headers=None), ["sirit"])
        self.assertEqual(self.libs(["sirit"], strict=False, spirv_headers=None), [])
        with mock.patch.object(check_libs, "available", lambda cxx: False):
            self.assertEqual(self.libs(["sirit", "recompiler_ir"]), ["recompiler_ir", "sirit"])
            self.assertEqual(self.libs(["sirit"], strict=False), [])

    def test_one_found_elsewhere_is_copied_in(self):
        prebuilt = os.path.join(self.tmp.name, "prebuilt")
        os.makedirs(os.path.join(prebuilt, "k" * 32))
        Path(prebuilt, "k" * 32, "libsirit.a").write_bytes(b"!<arch>\nfrom the build job\n")
        self.assertEqual(self.libs(["sirit"], prebuilt=prebuilt), [])
        self.assertEqual(run_all.LIB_PATHS["sirit"], os.path.join(self.out, "k" * 32, "libsirit.a"))
        self.assertEqual(Path(run_all.LIB_PATHS["sirit"]).read_bytes(), b"!<arch>\nfrom the build job\n")
        self.build.assert_not_called()
        run_all.LIB_PATHS.clear()   # (an ordinary run takes it where it is)
        self.assertEqual(self.libs(["sirit"], strict=False, prebuilt=prebuilt), [])
        self.assertEqual(run_all.LIB_PATHS["sirit"], os.path.join(prebuilt, "k" * 32, "libsirit.a"))

    def test_one_left_outside_the_folder_fails(self):
        elsewhere = os.path.join(self.tmp.name, "elsewhere", "libsirit.a")
        os.makedirs(os.path.dirname(elsewhere))
        Path(elsewhere).write_bytes(b"!<arch>\n")
        self.build.side_effect = lambda *a, **k: elsewhere
        self.assertEqual(self.libs(["sirit"]), ["sirit"])
        self.assertTrue(any("not in " + self.out in line for line in self.lines), self.lines)


class Key(unittest.TestCase):
    def tree(self, base, text="int x;\n"):
        """a made-up tree with Sirit's folders, and SPIR-V headers beside it"""
        for d in ("gpu/vk/sirit/src/instructions", "gpu/vk/sirit/include/sirit", "headers/spirv/unified1"):
            Path(base, d).mkdir(parents=True, exist_ok=True)
        Path(base, "gpu/vk/sirit/src/sirit.cpp").write_text(text, encoding="utf-8")
        Path(base, "gpu/vk/sirit/src/instructions/a.cpp").write_text("int a;\n", encoding="utf-8")
        Path(base, "gpu/vk/sirit/include/sirit/sirit.h").write_text("#pragma once\n", encoding="utf-8")
        Path(base, "headers/spirv/unified1/spirv.hpp").write_text("// v1\n", encoding="utf-8")
        return Path(base), Path(base, "headers")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        patch = mock.patch.object(check_libs, "compiler_identity", lambda cxx: "made-up " + cxx)
        patch.start()
        self.addCleanup(patch.stop)

    def key(self, tree, headers, cxx="c++", extra=()):
        return check_libs.key("sirit", cxx, headers, tree, extra)

    def test_stable_and_path_independent(self):
        one, h1 = self.tree(os.path.join(self.tmp.name, "one"))
        two, h2 = self.tree(os.path.join(self.tmp.name, "two"))
        self.assertEqual(self.key(one, h1), self.key(one, h1))
        self.assertEqual(self.key(one, h1), self.key(two, h2))   # (another checkout, the same files)
        self.assertRegex(self.key(one, h1), r"^[0-9a-f]{32}$")

    def test_what_changes_it(self):
        tree, headers = self.tree(self.tmp.name)
        first = self.key(tree, headers)
        self.assertNotEqual(self.key(tree, headers, cxx="g++"), first)          # (the compiler)
        self.assertNotEqual(self.key(tree, headers, extra=["-DX"]), first)      # (a flag)
        Path(tree, "gpu/vk/sirit/include/sirit/sirit.h").write_text("#pragma once\n// changed\n", encoding="utf-8")
        second = self.key(tree, headers)
        self.assertNotEqual(second, first)                                      # (a header)
        Path(headers, "spirv/unified1/spirv.hpp").write_text("// v2\n", encoding="utf-8")
        third = self.key(tree, headers)
        self.assertNotEqual(third, second)                                      # (the SPIR-V headers)
        Path(tree, "gpu/vk/sirit/src/new.cpp").write_text("int n;\n", encoding="utf-8")
        self.assertNotEqual(self.key(tree, headers), third)                     # (a new source)

    def test_needs_the_headers(self):
        tree, _ = self.tree(self.tmp.name)
        with self.assertRaises(check_libs.LibError):
            self.key(tree, None)

    def test_find_and_prune(self):
        folder = os.path.join(self.tmp.name, "libs")
        k = "a" * 32
        self.assertIsNone(check_libs.find("sirit", k, folder))
        os.makedirs(os.path.join(folder, k))
        Path(folder, k, "libsirit.a").write_bytes(b"!<arch>\n")
        self.assertEqual(check_libs.find("sirit", k, folder), os.path.join(folder, k, "libsirit.a"))
        old = "b" * 32
        os.makedirs(os.path.join(folder, old))
        half = os.path.join(folder, "cccccccc.sirit.x1y2")
        os.makedirs(half)
        os.makedirs(os.path.join(folder, "not-ours"))
        then = time.time() - 30 * 86400
        for path in (os.path.join(folder, old), half, os.path.join(folder, "not-ours")):
            os.utime(path, (then, then))
        self.assertEqual(check_libs.prune(folder), 1)
        self.assertTrue(os.path.isdir(os.path.join(folder, k)))
        self.assertFalse(os.path.exists(os.path.join(folder, old)))
        self.assertFalse(os.path.exists(half))
        self.assertTrue(os.path.isdir(os.path.join(folder, "not-ours")))

    def test_inputs_without_an_archiver_are_the_sources(self):
        tree, headers = self.tree(self.tmp.name)
        with mock.patch.object(check_libs, "available", lambda cxx: False):
            got = check_libs.inputs("sirit", "c++", headers, given=None, tree=tree)
        self.assertEqual(sorted(Path(p).name for p in got), ["a.cpp", "sirit.cpp"])

    def test_given_archive_is_for_this_checkout_only(self):
        archive = Path(self.tmp.name, "libsirit.a")
        archive.write_bytes(b"!<arch>\n")
        self.assertEqual(check_libs.inputs("sirit", "c++", "h", given=str(archive)), [str(archive)])
        other, headers = self.tree(os.path.join(self.tmp.name, "other"))
        with mock.patch.object(check_libs, "available", lambda cxx: False):   # (another tree: its own sources)
            got = check_libs.inputs("sirit", "c++", headers, given=str(archive), tree=other)
        self.assertNotIn(str(archive), got)


@unittest.skipIf(os.name == "nt", "the libraries are POSIX only")
class Bounded(unittest.TestCase):
    def test_a_run_ends_as_it_ends(self):
        r = check_libs.run_bounded(["sh", "-c", "echo out; echo err >&2; exit 3"], 30)
        self.assertEqual((r.returncode, r.stdout), (3, b"out\nerr\n"))

    def test_stopped_at_the_deadline_with_what_it_started(self):
        with tempfile.TemporaryDirectory() as d:
            pid_file = os.path.join(d, "pid")
            start = time.monotonic()
            # (a wrapper that starts the real work and waits, as the compile cache's does)
            r = check_libs.run_bounded(["sh", "-c", 'sleep 60 & echo $! > "$0"; wait', pid_file], 1)
            self.assertLess(time.monotonic() - start, 30)
            self.assertEqual(r.returncode, 1)
            self.assertIn(b"deadline", r.stdout)
            pid = int(Path(pid_file).read_text())
            for _ in range(50):
                try:
                    os.kill(pid, 0)
                except ProcessLookupError:
                    break
                if Path("/proc/%d/stat" % pid).exists() and Path("/proc/%d/stat" % pid).read_text().split()[2] == "Z":
                    break   # (killed, not yet reaped by its parent: init's)
                time.sleep(0.1)
            else:
                self.fail("the started process outlived the deadline")

    def test_none_starts_after_the_deadline(self):
        r = check_libs.run_bounded(["sh", "-c", "exit 0"], 0)
        self.assertEqual(r.returncode, 1)
        self.assertIn(b"deadline", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=1)
