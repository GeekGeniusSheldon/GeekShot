# The builder's file service and the confined game's file layer run for real (the policy alone is build_core::files_rules'
# tests): on Linux under Landlock, through host/hos_file_linux.c and the link's wraps; cross-built with llvm-mingw and run
# under Wine (or on Windows itself), through host/hos_file_windows.c. The programs are host/tests/sandbox/programs/.
# A case skips when its tool is missing (clang, ld.lld, cargo, LONGSHOT_MINGW, wine); LS_STRICT=1 makes that a failure.
# LONGSHOT_BUILD_CORE_EXAMPLES names a cargo target folder where build-core's Linux examples are built already, from this
# checkout (CI's tests job builds them in one step before the checks): debug/examples/files_serve_linux and
# libfiles_client_linux.a, game/examples/libfiles_client_linux.a. Unset, the case builds them with cargo.
import os
import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

from tests.py.support import ROOT, tmpdir

PROGRAMS = ROOT / "host/tests/sandbox/programs"
TARGET = Path(os.environ.get("CARGO_TARGET_DIR") or ROOT / "target")
TARGET = TARGET if TARGET.is_absolute() else ROOT / TARGET
BUILT = os.environ.get("LONGSHOT_BUILD_CORE_EXAMPLES")
WINDOWS = os.name == "nt"


def need(test, ok, why):
    if not ok:
        if os.environ.get("LS_STRICT"):
            test.fail("missing: " + why)
        test.skipTest("needs " + why)


def cargo(test, example, *args, env=None):
    r = subprocess.run(["cargo", "build", "--quiet", "-p", "build-core", "--example", example, *args], cwd=ROOT, env=env,
                       capture_output=True, text=True, errors="replace", timeout=1800)
    test.assertEqual(r.returncode, 0, "%s did not build:\n%s" % (example, r.stderr[-3000:]))


def verdict(test, r):
    out = r.stdout.replace("\r", "")
    bad = [line for line in out.splitlines() if line.startswith("FAIL")]
    test.assertFalse(bad or r.returncode or "checks " not in out, "%s\n%s" % (out[-3000:], r.stderr[-2000:]))
    return out


class Linux(unittest.TestCase):
    """The service and the game's client (builder_link's, as build-core's examples), linked with LINUX_FILE_WRAPS"""

    def test_files_under_landlock(self):
        need(self, sys.platform.startswith("linux"), "Linux")
        for tool in ("clang", "ld.lld") + (() if BUILT else ("cargo",)):
            need(self, shutil.which(tool), tool)
        text = (ROOT / "builder/crates/build-compile/src/lib.rs").read_text(encoding="utf-8")
        m = re.search(r"pub const LINUX_FILE_WRAPS: \[&str; \d+\] = \[(.*?)\];", text, re.S)
        self.assertTrue(m, "no LINUX_FILE_WRAPS in build-compile's lib.rs")
        names = re.findall(r'"(\w+)"', m.group(1))
        for n in ("open64", "fopen", "opendir", "rename", "mkstemp"):
            self.assertIn(n, names)
        target = Path(BUILT) if BUILT else TARGET
        if not BUILT:
            for example, profile in (("files_serve_linux", "dev"), ("files_client_linux", "dev"), ("files_client_linux", "game")):
                cargo(self, example, "--profile", profile)
        server = target / "debug/examples/files_serve_linux"
        clients = {False: target / "debug/examples/libfiles_client_linux.a", True: target / "game/examples/libfiles_client_linux.a"}
        for f in (server, *clients.values()):
            self.assertTrue(f.is_file(), "%s not built (LONGSHOT_BUILD_CORE_EXAMPLES=%s)" % (f, BUILT or ""))
        # (every file call an archive the game links leaves undefined is wrapped, or known not to need it: what --wrap does
        # not list stays the system's, and Landlock refuses it)
        unwrapped = {"link", "linkat", "symlink", "symlinkat", "tmpfile", "tmpfile64", "mkdtemp", "mkfifo", "mkfifoat"}
        candidates = unwrapped | {"mkstemps", "mkstemps64", "mkostemps", "mkostemps64", "scandir", "scandir64", "nftw", "nftw64",
                                  "ftw", "ftw64", "mknod", "mknodat", "name_to_handle_at", "open_by_handle_at"}
        nm = shutil.which("llvm-nm") or shutil.which("nm")
        cxx = subprocess.run(["clang", "-print-file-name=libstdc++.a"], capture_output=True, text=True).stdout.strip()
        for a in [p for p in [Path(cxx)] if p.is_file()] + list(clients.values()):
            out = subprocess.run([nm, "-u", "--format=just-symbols", str(a)], capture_output=True, text=True).stdout
            und = {line.split("@")[0].strip() for line in out.splitlines() if line.strip() and not line.endswith(":")}
            self.assertEqual(sorted(und & candidates - set(names) - unwrapped), [], "%s: file calls neither wrapped nor known" % a)
        tmp = tmpdir(self)
        addon = tmp / "lib/libaddon.so"   # (not beside the program: what is there is the program's own)
        addon.parent.mkdir()
        (tmp / "bin").mkdir()
        subprocess.run(["clang", "-std=gnu11", "-O1", "-Wall", "-Werror", "-fPIC", "-shared", "-fuse-ld=lld",
                        str(PROGRAMS / "addon_linux.c"), "-o", str(addon)], check=True, timeout=120)
        for lto in ([], ["-flto=thin"]):   # (once plainly, once as the game's: thin LTO, the client of its profile)
            child = tmp / "bin" / ("child-lto" if lto else "child")
            subprocess.run(["clang", "-std=gnu11", "-O1", "-Wall", "-Werror", "-fuse-ld=lld", *lto, "-I", str(ROOT / "host"),
                            "-I", str(ROOT / "game"), str(PROGRAMS / "files_linux.c"), str(ROOT / "host/hos_file_linux.c"),
                            str(clients[bool(lto)]), "-o", str(child), *["-Wl,--wrap=%s" % n for n in names],
                            *["-Wl,--export-dynamic-symbol=%s" % n for n in names], str(addon), "-Wl,-rpath,$ORIGIN/../lib",
                            "-lpthread", "-ldl", "-lm"], check=True, timeout=300)
            undefined = subprocess.run([nm, "--undefined-only", str(child)], capture_output=True, text=True).stdout
            self.assertNotIn("__wrap_", undefined, "a wrap left undefined in the link")
            files = tmp / "files"
            shutil.rmtree(files, ignore_errors=True)
            (files / "game/cache").mkdir(parents=True)
            (files / "outside").mkdir()
            (files / "game/image.bin").write_bytes(b"image bytes")
            (files / "game/language.txt").write_bytes(b"en")
            (files / "outside/secret.txt").write_bytes(b"secret")
            r = subprocess.run([str(server), str(files), str(child), str(files)], capture_output=True, text=True,
                               errors="replace", timeout=120, env=dict(os.environ, FILES_TEST_LIBRARY=str(addon)))
            need(self, r.returncode != 77, "a kernel with Landlock")
            verdict(self, r)
            self.assertEqual((files / "game/language.txt").read_bytes(), b"fr", "language.txt not written in place")


class Windows(unittest.TestCase):
    """Cross-built with llvm-mingw (LONGSHOT_MINGW), run under Wine; on Windows, run as they are"""

    def setUp(self):
        mingw = os.environ.get("LONGSHOT_MINGW")
        self.clang = Path(mingw or "", "bin", "x86_64-w64-mingw32-clang" + (".exe" if WINDOWS else ""))
        need(self, mingw and self.clang.exists(), "LONGSHOT_MINGW (llvm-mingw's folder)")
        self.mingw = Path(mingw)
        self.wine = None if WINDOWS else shutil.which("wine")
        need(self, WINDOWS or self.wine, "wine")
        self.tmp = tmpdir(self)
        for dll in ("libunwind.dll", "libc++.dll", "libwinpthread-1.dll"):   # (the llvm-mingw runtime the programs load)
            if (self.mingw / "x86_64-w64-mingw32/bin" / dll).exists():
                shutil.copy2(self.mingw / "x86_64-w64-mingw32/bin" / dll, self.tmp / dll)

    def cc(self, *args):
        subprocess.run([str(self.clang), "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-fno-optimize-sibling-calls",
                        "-I", str(ROOT / "host"), "-I", str(ROOT / "game"), "-I", str(ROOT / "builder/rt"), *args],
                       cwd=self.tmp, check=True, timeout=300)

    def win(self, p):
        return str(p) if WINDOWS else "Z:" + str(p).replace("/", "\\")

    def run_exe(self, *argv, path=None):
        env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
        if WINDOWS:
            env["PATH"] = os.pathsep.join([str(path or self.tmp), env["PATH"], str(self.clang.parent)])
            return subprocess.run([str(a) for a in argv], cwd=self.tmp, env=env, capture_output=True, text=True,
                                  errors="replace", timeout=300)
        env.update(WINEDEBUG="-all", WINEPREFIX=str(self.tmp / "prefix"), WINEDLLOVERRIDES="mscoree,mshtml=")
        if path:
            env["WINEPATH"] = self.win(path)
        try:
            return subprocess.run([self.wine, *map(str, argv)], cwd=self.tmp, env=env, capture_output=True, text=True,
                                  errors="replace", timeout=300)
        finally:   # (Wine's own processes ended and waited for)
            for how in ("-k", "-w"):
                subprocess.run(["wineserver", how], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, timeout=60)

    def test_builder_files(self):
        """The service holds the roots (a game folder read, its cache\\ written, its language.txt written in place) and
        serves the child on the pipe it made, as the builder does; every native open of the child refused"""
        need(self, shutil.which("cargo"), "cargo")
        targets = subprocess.run(["rustup", "target", "list", "--installed"], capture_output=True, text=True).stdout \
            if shutil.which("rustup") else "x86_64-pc-windows-gnullvm"
        need(self, "x86_64-pc-windows-gnullvm" in targets, "the Rust target x86_64-pc-windows-gnullvm")
        env = dict(os.environ, PATH=str(self.mingw / "bin") + os.pathsep + os.environ.get("PATH", ""))
        for example in ("files_serve_wine", "files_client_wine"):
            cargo(self, example, "--target", "x86_64-pc-windows-gnullvm", env=env)
        out = TARGET / "x86_64-pc-windows-gnullvm/debug/examples"
        shutil.copy2(out / "files_serve_wine.exe", self.tmp / "serve.exe")
        self.cc(str(PROGRAMS / "files_windows.c"), str(ROOT / "host/hos_file_windows.c"), str(out / "libfiles_client_wine.a"),
                "-o", "child.exe", *["-l" + lib for lib in ("ws2_32", "ntdll", "userenv", "bcrypt", "advapi32", "synchronization",
                                                             "dbghelp", "setupapi", "winusb", "hid", "unwind", "ole32")])
        files = self.tmp / "files"
        (files / "game/cache").mkdir(parents=True)
        (files / "outside").mkdir()
        (files / "game/image.bin").write_bytes(b"image bytes")
        (files / "game/language.txt").write_bytes(b"en")
        (files / "outside/secret.txt").write_bytes(b"secret")
        r = self.run_exe(self.tmp / "serve.exe", self.win(files), self.win(self.tmp / "child.exe"))
        self.assertIn("dropped 1", verdict(self, r))   # (a malformed request: refused, the connection dropped)
        self.assertFalse((files / "outside/e.bin").exists() or (files / "game/new.txt").exists(), "a file made outside the roots")

    def test_confined_refusals(self):
        """ProgramData answered where Windows refuses it (#3085); refusals said with who asked (#3109)"""
        addon = self.tmp / "addon"
        addon.mkdir()   # (not in the program's folder: what is there is the game's own)
        self.cc("-shared", str(PROGRAMS / "addon_windows.c"), "-o", "addon/addon.dll", "-Wl,--out-implib,libaddon.a")
        self.cc("-shared", "-DPLUGIN", str(PROGRAMS / "addon_windows.c"), "-o", "sl.test.dll", "-Wl,--out-implib,libplugin.a")
        if WINDOWS:
            self.cc("-shared", "-DSHELL", str(PROGRAMS / "addon_windows.c"), "-o", "addon/windows.storage.dll")
            for i in range(4):
                (addon / ("denied%d.dll" % i)).mkdir()
        self.cc(str(PROGRAMS / "confined_windows.c"), str(ROOT / "host/hos_file_windows.c"), "libaddon.a", "libplugin.a",
                "-o", "child.exe", "-lshell32", "-lole32", "-luuid")
        verdict(self, self.run_exe(self.tmp / "child.exe", self.win(addon), *(["native"] if WINDOWS else []), path=addon))


if __name__ == "__main__":
    unittest.main()
