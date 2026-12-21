# scripts/longshot_builder.py build: the flags rustc is given for longshot-builder, read as cargo reads them (no
# network, no Rust, nothing compiled: the toolchain, the crates and cargo are stubbed).
from tests.py import support
from tests.py.support import ROOT, tmpdir
import contextlib
import io
import os
import re
import shlex
import subprocess
import tempfile
import unittest
from unittest import mock

def load(name, path):
    return support.load(path, name)

lb = load("longshot_builder_under_test", ROOT / "scripts" / "longshot_builder.py")

def rustc_flags(env):
    if "CARGO_ENCODED_RUSTFLAGS" in env:
        return env["CARGO_ENCODED_RUSTFLAGS"].split("\x1f") if env["CARGO_ENCODED_RUSTFLAGS"] else []
    return env.get("RUSTFLAGS", "").split()

def cc_flags(env, key):
    # cc reads *FLAGS as whitespace-separated flags unless asked for shell words.
    if env.get("CC_SHELL_ESCAPED_FLAGS", "") in ("", "0", "false", "no"):
        return re.findall(r"[^ \t\n\r\f]+", env[key])
    return shlex.split(env[key])

def pairs(flags):
    return [flags[i:i + 2] for i in range(len(flags) - 1)]

def links_refused():
    with tempfile.TemporaryDirectory() as d:
        try:
            os.symlink(os.path.join(d, "to"), os.path.join(d, "l"))
        except OSError as e:
            return "links need a privilege on this Windows (%s)" % e
    return None

class Build(unittest.TestCase):
    def setUp(self):
        self.dir = str(tmpdir(self))

    def build(self, target, folder):
        exe = ".exe" if os.name == "nt" else ""
        mingw = os.path.join(folder, "llvm-mingw")
        clang = os.path.join(folder, "llvm", "bin", "clang" + exe)   # (linux: the bundle's clang, which links with lld)
        sysroot = os.path.join(folder, "sysroot")
        for f in (os.path.join(mingw, "bin", "x86_64-w64-mingw32-clang" + exe), clang):
            os.makedirs(os.path.dirname(f), exist_ok=True)
            open(f, "wb").close()
            os.chmod(f, 0o755)
        os.makedirs(os.path.join(sysroot, "usr", "lib"), exist_ok=True)
        work = os.path.join(folder, "work")
        calls = []
        def run(cmd, cwd=None, env=None, **kw):
            calls.append((cmd, dict(env)))
            made = os.path.join(work, "target", lb.TARGETS[target], "dist", lb.NAMES[target])
            os.makedirs(os.path.dirname(made), exist_ok=True)
            with open(made, "wb") as f:
                f.write(b"program")
            return subprocess.CompletedProcess(cmd, 0)
        with mock.patch.object(lb, "RUST_DIR", os.path.join(folder, "checkout", "builder")), \
                mock.patch.object(lb.rust_toolchain, "toolchain", lambda cache, std: os.path.join(folder, "rust", "bin")), \
                mock.patch.object(lb, "offline_cargo_home", lambda cache, work: os.path.join(work, "cargo-home")), \
                mock.patch.object(lb, "shaderc_lib", lambda target, cache: os.path.join(cache, "shaderc", target)), \
                mock.patch.object(lb, "problems", lambda data, target, this_pc=False: []), \
                mock.patch.object(lb.subprocess, "run", run), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            rc = lb.main(["build", "--target", target, "--llvm-mingw", mingw, "--linker", clang, "--sysroot", sysroot,
                          "--cache", os.path.join(folder, "cache"), "--work", work,
                          "--out", os.path.join(folder, "out", lb.NAMES[target])])
        self.assertEqual(rc, 0)
        (cmd, env), = calls
        self.assertEqual(env["SHADERC_LIB_DIR"], os.path.join(folder, "cache", "shaderc", target))
        if target == "linux":
            under = lb.TARGETS[target].replace("-", "_")
            for key in ("CFLAGS_", "CXXFLAGS_"):
                self.assertEqual(cc_flags(env, key + under), ["--sysroot=" + sysroot])
        return rustc_flags(env), os.path.join(folder, "checkout", "builder"), work, sysroot

    def check(self, target, folder):
        if target == "linux" and (why := links_refused()):
            self.skipTest(why)
        flags, rust, work, sysroot = self.build(target, folder)
        self.assertIn("--remap-path-prefix=%s=rust" % rust, flags)
        self.assertIn("--remap-path-prefix=%s=crates" % os.path.join(work, "crates"), flags)
        if target == "windows":
            for want in (["-C", "target-feature=+crt-static"], ["-C", "link-arg=-Wl,--no-insert-timestamp"],
                         ["-C", "link-arg=-l:libc++.a"], ["-C", "link-arg=-l:libc++abi.a"]):
                self.assertIn(want, pairs(flags))
        else:
            for want in (["-C", "link-arg=-Wl,--build-id=none"], ["-C", "link-arg=--sysroot=%s" % sysroot],
                         ["-C", "link-arg=-fuse-ld=lld"], ["-C", "link-arg=-l:libstdc++.a"]):
                self.assertIn(want, pairs(flags))
        self.assertEqual([f for f in flags if len(f) < 2], [], "flags of one character")
        return flags

    def test_the_flags(self):
        for target in ("windows", "linux"):
            with self.subTest(target):
                self.check(target, os.path.join(self.dir, target))

    def test_a_folder_with_a_space(self):
        for target in ("windows", "linux"):
            with self.subTest(target):
                self.check(target, os.path.join(self.dir, "Portable Programs & (Jane's) " + target))

    def test_linux_sysroot_keeps_inherited_flags(self):
        under = lb.TARGETS["linux"].replace("-", "_")
        other = "CXXFLAGS_" + lb.TARGETS["windows"].replace("-", "_")
        if os.name == "nt":
            other = other.upper()
        for mode, want in (("0", '-DNAME="example"'), ("1", "-DNAME=example")):
            before = {"CC_SHELL_ESCAPED_FLAGS": mode, "CFLAGS": '-DNAME="example"', other: '-DNAME="example"'}
            with self.subTest(mode=mode), mock.patch.dict(os.environ, before), mock.patch.object(lb.os, "symlink"):
                _, extra = lb.linux_link("clang", "folder with spaces", self.dir, under)
                env = {**os.environ, **extra}
                for key in ("CFLAGS", other):
                    self.assertEqual(cc_flags(env, key), [want])

    def test_the_pcs_own_flags_are_not_read(self):
        with mock.patch.dict(os.environ, {"RUSTFLAGS": "--cfg pc", "CARGO_ENCODED_RUSTFLAGS": "--cfg=pc"}):
            flags = self.check("windows", os.path.join(self.dir, "pc"))
        self.assertNotIn("pc", flags)
        self.assertNotIn("--cfg=pc", flags)

class GameRust(unittest.TestCase):
    def setUp(self):
        self.dir = str(tmpdir(self))

    def env(self, target, notices=0):
        work = os.path.join(self.dir, target, "work")
        calls = []
        self.notices = []
        def run(cmd, cwd=None, env=None, **kw):
            if any("rust_notices.py" in str(c) for c in cmd):
                self.notices.append((cmd, dict(env)))
                return subprocess.CompletedProcess(cmd, notices)
            calls.append(dict(env))
            made = os.path.join(work, "target", lb.GAME_RUST_TARGETS[target], "game", "liblongshot_rs.a")
            os.makedirs(os.path.dirname(made), exist_ok=True)
            with open(made, "wb") as f:
                f.write(b"!<arch>\n")
            return subprocess.CompletedProcess(cmd, 0)
        with mock.patch.object(lb.rust_toolchain, "toolchain", lambda cache, t: os.path.join(self.dir, "rust", "bin")), \
                mock.patch.object(lb, "offline_cargo_home", lambda cache, work: os.path.join(work, "cargo-home")), \
                mock.patch.object(lb, "shaderc_lib", lambda target, cache: os.path.join(cache, "shaderc", target)), \
                mock.patch.object(lb.subprocess, "run", run), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            rc = lb.main(["game-rust", "--target", target, "--cache", os.path.join(self.dir, "cache"), "--work", work,
                          "--out", os.path.join(self.dir, target, "out")])
        self.assertEqual(rc, 0)
        env, = calls
        return env

    def test_the_rust_crates_notices_are_made_in_the_tree_offline_and_their_failure_fails_the_release(self):
        env = self.env("linux")
        (cmd, nenv), = self.notices
        self.assertEqual(cmd[cmd.index("--out") + 1], os.path.join(lb.ROOT, "assets", "licenses", "rust-crates.txt"))
        self.assertEqual(nenv.get("CARGO_NET_OFFLINE"), "true")
        self.assertEqual(nenv["CARGO_HOME"], env["CARGO_HOME"], "the vendored crates")
        with self.assertRaises(SystemExit):
            self.env("windows", notices=1)

    def test_the_release_s_cloth_kernels_are_named_x86_64_v3(self):
        for target in ("linux", "windows"):
            with self.subTest(target):
                env = self.env(target)
                self.assertEqual(env.get("LONGSHOT_CLOTH_CPU"), "x86-64-v3")
                flags = rustc_flags(env)
                self.assertIn("--remap-path-prefix=%s=longshot" % lb.ROOT, flags)
                self.assertFalse([f for f in flags if "target-cpu" in f], flags)

def member(name, body):
    header = b"%-16s%-12s%-6s%-6s%-8s%-10d`\n" % (name, b"0", b"0", b"0", b"644", len(body))
    return header + body + b"\n" * (len(body) & 1)

def library(bodies):
    names = b"a_long_member_name.o/\n"
    symbols = b"".join(b"s%d\0" % i for i in range(len(bodies)))
    size = 4 + 4 * len(bodies) + len(symbols)
    at = 8 + 60 + size + (size & 1) + len(member(b"//", names))
    offsets = []
    members = []
    for i, body in enumerate(bodies):
        offsets.append(at)
        members.append(member(b"m%d/" % i, body))
        at += len(members[-1])
    table = len(bodies).to_bytes(4, "big") + b"".join(o.to_bytes(4, "big") for o in offsets) + symbols
    return b"!<arch>\n" + member(b"/", table) + member(b"//", names) + b"".join(members)

class StripArchive(unittest.TestCase):
    ELF, COFF, IMPORT = b"\x7fELF", b"\x64\x86", b"\0\0\xff\xff"

    def test_the_objects_are_replaced_and_the_symbol_table_follows(self):
        bodies = [self.ELF + b"code" + b"debug" * 9, self.IMPORT + b"a.dll", self.COFF + b"cod" + b"debug" * 5]
        got = lb.strip_archive(library(bodies), lambda body: body.replace(b"debug", b""))
        self.assertEqual(got, library([self.ELF + b"code", bodies[1], self.COFF + b"cod"]))

    def test_what_it_does_not_know_is_refused(self):
        for bad in (b"not a library", library([b"BC\xc0\xde"]), library([self.ELF])[:100],
                    b"!<arch>\n" + member(b"/", b"\0" * 4) + member(b"/", b"\0" * 4)):
            with self.subTest(bad[:20]), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                lb.strip_archive(bad, lambda body: body)

class OfflineCargoHome(unittest.TestCase):

    def test_the_source_is_the_directory(self):
        with tempfile.TemporaryDirectory() as work, \
                mock.patch.object(lb.rust_toolchain, "vendor_crates", lambda cache, into, lock: os.makedirs(into)):
            home = lb.offline_cargo_home(os.path.join(work, "cache"), work)
            with open(os.path.join(home, "config.toml"), encoding="utf-8") as f:
                text = f.read()
        self.assertEqual(text, '[source.crates-io]\nreplace-with = "pinned"\n\n[source.pinned]\ndirectory = "%s"\n'
                         % os.path.join(work, "crates").replace("\\", "/"))

class WindowsImportsTest(unittest.TestCase):

    def problems(self, imports):
        with mock.patch.object(lb.rust_toolchain, "pe_info", return_value=(0x8664, imports, None)):
            return lb.problems(b"MZ", "windows")

    def test_the_controllers_dlls_are_part_of_windows(self):
        self.assertEqual(self.problems(["kernel32.dll", "hid.dll", "setupapi.dll", "cfgmgr32.dll", "winusb.dll"]), [])

    def test_a_dll_windows_does_not_have_is_refused(self):
        self.assertEqual(self.problems(["sdl2.dll"]),
                         ["needs sdl2.dll, which is not part of Windows: a player would need it installed"])
