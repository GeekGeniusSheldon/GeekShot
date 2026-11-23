"""The hook compiler's emit with the kit's own lifter (nx2/hooks.py over third_party/a64-kit's a64_lift.Lifter and
nx2/chunks.py write), over a small made-up image, game-free:

  - parity gate 1's half that needs no game: the files written with hooks.install()'s wrapper and a site table present
    with no sites are byte for byte the files written without either;
  - a site at a function's entry: the hook is the function's first line, before the locals the lift loads (A64_LOCAL_REGS
    on), and the function keeps its locals; a site after an instruction: the hook follows that instruction's C (the kit's
    Lifter.after). Every other function's text is as without the sites.

Needs a C++ compiler for the translator (a64emit.cpp, built into a temporary folder, as tests/test_spawn_emit.py does):
skipped without one.

python -I -B tests/test_hooks_emit.py [--cxx clang++]
"""
import argparse
import contextlib
import importlib.util
import io
import os
import platform
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import kit  # noqa: E402,F401  (a64-kit on the path)
import build_emit  # noqa: E402
import a64_lift  # noqa: E402
import chunks  # noqa: E402
import hooks  # noqa: E402

BASE = 0x80001000
FUNCS = 40
BUILD = "0123456789abcdef0123456789abcdef01234567"


def function(i):
    """A function's words: arithmetic, a load and a store, a float add, a loop in some, a call of the next, a return"""
    words = [0x91000400 | (i << 10),   # add x0, x0, #i
             0xf9400022,               # ldr x2, [x1]
             0xf9000402,               # str x2, [x0, #8]
             0x1e212800]               # fadd s0, s0, s1
    if i % 3 == 1:
        words += [0xf1000463, 0x54ffffe1]   # subs x3, x3, #1; b.ne back to it
    if i + 1 < FUNCS:
        words.append(("bl", i + 1))
    return words + [0xd65f03c0]   # ret


class Image:
    def __init__(self):
        self.code, self.hooks = {}, {}
        starts, at = [], BASE
        for i in range(FUNCS):
            starts.append(at)
            at += 4 * (len(function(i)) + 1)
        for i, start in enumerate(starts):
            for k, w in enumerate(function(i) + [0xd503201f]):
                pc = start + 4 * k
                if isinstance(w, tuple):
                    w = 0x94000000 | (((starts[w[1]] - pc) // 4) & 0x3ffffff)
                self.code[pc] = w
        self.entries = set(starts)
        self.starts = starts
        self.names = {}

    def in_code(self, pc):
        return pc in self.code

    def word(self, pc):
        return self.code[pc]

    def read(self, addr, size):
        return b"".join(self.code.get(a, 0).to_bytes(4, "little") for a in range(addr, addr + size, 4))[:size]


def write(gen, prepare=None):
    """chunks.write with one process over a fresh lifter (prepare(L) first): the files' bytes by name, and the lifter"""
    L = a64_lift.Lifter(Image())
    L.discover()
    if prepare:
        prepare(L)
    with contextlib.redirect_stdout(io.StringIO()):
        chunks.write(L, gen, gen, jobs=1)
    texts = {}
    for name in sorted(os.listdir(gen)):
        if name.endswith((".c", ".h")):
            texts[name] = Path(gen, name).read_bytes()
    return texts, L


def function_text(texts, e):
    head = "void f_%08x(Ctx *__restrict A64_NOESC c) {\n" % e
    for t in texts.values():
        s = t.decode("utf-8")
        if head in s:
            at = s.index(head)
            end = s.find("\nvoid f_", at + len(head))
            return s[at:end if end >= 0 else len(s)]
    raise AssertionError("f_%08x is in no file" % e)


class HooksEmitTests(unittest.TestCase):
    tmp = None

    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location("test_fpx_sticky", ROOT / "tests" / "test_fpx_sticky.py")
        fpx = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(fpx)
        if platform.machine().lower() not in ("x86_64", "amd64"):
            raise unittest.SkipTest("not an x86-64 host")
        cxx = fpx.compiler(ARGS.cxx, "CXX", ("clang++", "g++", "c++"), "clang++")
        if not cxx:
            raise unittest.SkipTest("no C++ compiler")
        cls.tmp = tempfile.TemporaryDirectory(prefix="longshot-hooks-emit-")
        dll = os.path.join(cls.tmp.name, "a64emit.dll" if os.name == "nt" else "liba64emit.so")
        fpx.build([cxx, "-std=c++20", "-O0", "-shared", "-Wno-everything", "-o", dll,
                   os.path.join(str(ROOT), "third_party", "a64-kit", "lift", "a64emit.cpp")]
                  + fpx.target_flags(cxx, cls.tmp.name) + ([] if os.name == "nt" else ["-fPIC"]), "a64emit")
        build_emit.build = lambda force=False: dll

    @classmethod
    def tearDownClass(cls):
        import a64emit
        if a64emit._lib is not None:
            import _ctypes
            (_ctypes.FreeLibrary if os.name == "nt" else _ctypes.dlclose)(a64emit._lib._handle)
            a64emit._lib = None
        if cls.tmp:
            cls.tmp.cleanup()

    def folder(self, name):
        path = os.path.join(self.tmp.name, name)
        os.makedirs(path)
        return path

    def test_the_emit(self):
        with mock.patch.dict(os.environ, {"A64_LOCAL_REGS": "4"}):
            plain, L0 = write(self.folder("plain"))
            starts = sorted(L0.funcs)
            self.assertTrue(any(b"x0_" in t for t in plain.values()), "no function was given locals")
            with mock.patch.object(a64_lift.Lifter, "emit_function", a64_lift.Lifter.emit_function), \
                    mock.patch.object(hooks, "_installed", False):
                hooks.install()   # (the wrapper nx2/lift.py installs, undone after this block)
                game = os.path.join(self.tmp.name, "game")
                os.makedirs(os.path.join(game, BUILD))
                # (the sites' definitions beside the builds' folder, and this build's locations: no site in either)
                Path(self.tmp.name, "sites.toml").write_text('format = 2\n', encoding="utf-8")
                Path(game, BUILD, "locations.toml").write_text('format = 2\nbuild = "%s"\n' % BUILD, encoding="utf-8")
                empty, _ = write(self.folder("empty"),
                                 lambda L: self.assertEqual(hooks.apply(L, None, BUILD, game=game, log=lambda *_: None), 0))
                self.assertEqual(sorted(plain), sorted(empty))
                for f in plain:
                    self.assertEqual(plain[f], empty[f], "%s differs with an empty site table" % f)

                entry_f, after_f = starts[4], starts[7]   # (f 4 has a loop; f 7 has a loop as well, the point is before it)
                sites = hooks.parse_table(
                    'format = 1\nbuild = "%s"\n'
                    '[[site]]\nname = "test.enter"\ndoc = "d"\nfunction = "f_%08x"\nsignature = "d503201f"\n'
                    'shape = "event"\nthread = "worker"\n'
                    '[[site]]\nname = "test.after"\ndoc = "d"\nfunction = "f_%08x"\nat = "after"\noffset = 4\n'
                    'signature = "d503201f"\nshape = "event"\nthread = "worker"\n' % (BUILD, entry_f, after_f), "t", BUILD)

                def place(L):
                    found = {"test.enter": entry_f, "test.after": after_f}
                    hooks.place(sites, L, found, log=lambda *_: None)
                    L.no_local.add(after_f)   # (what nx2/guest_locals.py keep_spliced does in the lift)
                hooked, _ = write(self.folder("hooked"), place)
        enter = function_text(hooked, entry_f)
        head = "void f_%08x(Ctx *__restrict A64_NOESC c) {\n" % entry_f
        self.assertTrue(enter.startswith(head + hooks.line(sites[0]) + "\n"), "the entry hook is not the first line")
        self.assertRegex(enter, r"\n    uint64_t x\d+_ = c->x\[", "the hooked function lost its locals")
        self.assertEqual(enter.replace(hooks.line(sites[0]) + "\n", "", 1), function_text(plain, entry_f),
                         "the entry hook changed the function's own text")
        after = function_text(hooked, after_f)
        ldr = re.search(r"\n[^\n]*recomp_load64\(c,[^\n]*\n", after)
        self.assertIsNotNone(ldr, "the load at +4 is not in the function")
        self.assertTrue(after[ldr.end():].startswith(hooks.line(sites[1])), "the hook does not follow the instruction at +4")
        for e in starts:
            if e not in (entry_f, after_f):
                self.assertEqual(function_text(hooked, e), function_text(plain, e), "f_%08x changed" % e)


    def test_the_forms_inside_a_function(self):
        """before, replace and branch, by nx2/fastfp.py's copy of the kit's emit (the one nx2/lift.py installs)"""
        import fastfp
        with mock.patch.dict(os.environ, {"A64_LOCAL_REGS": "4"}), \
                mock.patch.object(a64_lift.Lifter, "emit_function", fastfp.emit_function), \
                mock.patch.object(hooks, "_installed", False):
            hooks.install()
            plain, L0 = write(self.folder("forms-plain"))
            starts = sorted(L0.funcs)
            f = starts[4]   # (function 4: add, ldr, str, fadd, subs, b.ne back to the subs, bl, ret)
            sites = hooks.parse_table(
                'format = 1\nbuild = "%s"\n' % BUILD + "".join(
                    '[[site]]\nname = "test.%s"\ndoc = "d"\nfunction = "f_%08x"\nat = "%s"\noffset = %d\n'
                    'signature = "d503201f"\nshape = "event"\nthread = "worker"\n' % (n, f, at, off)
                    for n, at, off in (("before", "before", 8), ("replace", "replace", 4), ("branch", "branch", 20))),
                "t", BUILD)
            hooked, L1 = write(self.folder("forms-hooked"),
                               lambda L: hooks.place(sites, L, {s.name: f for s in sites}, log=lambda *_: None))
        self.assertIn(f, L1.no_local)
        text = function_text(hooked, f)
        before, replace, branch = (hooks.line(s) for s in sites)
        i = text.index(replace)
        self.assertTrue(text[i + len(replace):].lstrip("\n").startswith("    c->x[2]=recomp_load64("),
                        "the replaced load is the else of the site's if")
        self.assertIn("    } }\n" + before, text[i:], "the replace's else is closed, and the before site follows: before the str")
        self.assertTrue(text[text.index(before) + len(before):].lstrip("\n").startswith("    recomp_store64("),
                        "the before site is not right before the str")
        taken = branch.replace(hooks.GOTO, "goto L_%08x;" % (f + 16))
        self.assertIn(taken + "\nif (", text, "the branch site does not take the b.ne's own target, before its test")
        for e in starts:
            if e != f:
                self.assertEqual(function_text(hooked, e), function_text(plain, e), "f_%08x changed" % e)

    def test_allow_jump_and_a_replaced_call(self):
        """allow around a branch's test, a jump to another instruction (made a label), a call replaced"""
        import fastfp
        with mock.patch.dict(os.environ, {"A64_LOCAL_REGS": "4"}), \
                mock.patch.object(a64_lift.Lifter, "emit_function", fastfp.emit_function), \
                mock.patch.object(hooks, "_installed", False):
            hooks.install()
            plain, L0 = write(self.folder("more-plain"))
            starts = sorted(L0.funcs)
            fa, fc, fj = starts[7], starts[10], starts[13]   # (each: add, ldr, str, fadd, subs, b.ne back, bl, ret)
            sites = hooks.parse_table(
                'format = 1\nbuild = "%s"\n' % BUILD + "".join(
                    '[[site]]\nname = "test.%s"\ndoc = "d"\nfunction = "f_%08x"\nat = "%s"\noffset = %d\n%s'
                    'signature = "d503201f"\nshape = "event"\nthread = "worker"\n' % (n, f, at, off, extra)
                    for n, f, at, off, extra in (("allow", fa, "allow", 20, ""), ("call", fc, "replace", 24, ""),
                                                 ("jump", fj, "jump", 8, "to = 16\n"))),
                "t", BUILD)
            by = {s.name: s for s in sites}
            found = {"test.allow": fa, "test.call": fc, "test.jump": fj}
            hooked, L1 = write(self.folder("more-hooked"), lambda L: hooks.place(sites, L, found, log=lambda *_: None))
        self.assertTrue({fa, fc, fj} <= L1.no_local)
        allow = function_text(hooked, fa)
        self.assertIn(hooks.line(by["test.allow"]).replace(hooks.COND, "(!c->z)").replace(
            hooks.THEN, "{ goto L_%08x; }" % (fa + 16)), allow, "the b.ne's test and goto are not inside the allow site's if")
        self.assertNotIn("if (!c->z) { goto", allow, "the b.ne's own if is still there")
        call = function_text(hooked, fc)
        replaced = hooks.call_replaced(hooks.line(by["test.call"]), fc + 24, starts[11])
        self.assertIn("hos_site_callee = 0x%xULL; hos_site_fn_" % starts[11], replaced, "the bl's callee is not told the callback")
        i = call.index(replaced)
        tail = call[i + len(replaced):]
        self.assertTrue(tail.startswith("\nc->x[30] = 0x%xULL; " % (fc + 28)), "the bl is not the else of the replaced call's if")
        self.assertLess(tail.index("f_%08x(c);" % starts[11]), tail.index("\n    } }\n"), "the else is not closed after the bl")
        jump = function_text(hooked, fj)
        self.assertIn(hooks.line(by["test.jump"]).replace(hooks.GOTO, "goto L_%08x;" % (fj + 16)), jump)
        self.assertIn("L_%08x:;" % (fj + 16), jump, "the jump's target is not a label")
        self.assertLess(jump.index(hooks.line(by["test.jump"])[:40]), jump.index("recomp_store64("),
                        "the jump site is not before the str at +8")
        for e in starts:
            if e not in (fa, fc, fj):
                self.assertEqual(function_text(hooked, e), function_text(plain, e), "f_%08x changed" % e)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--cxx")
    ARGS, rest = ap.parse_known_args()
    unittest.main(argv=[sys.argv[0]] + rest)
