# A profile folder (HOS_PROFILE=1) carries the renderer's symbols (host/profiling.c writes them, never the game
# module's), so scripts/profiling names a tester's zip anywhere.
import os
import shutil
import subprocess
import unittest

from tests.py.support import between, block, read, tmpdir
from profiling import folder, symbols

DRIVER = r'''
#include <elf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define MAX_PATH 4096
#define SEP_S "/"
#define DWORD unsigned
#define WINAPI
static char prof_dir[MAX_PATH + 64];
static void in_dir(char *out, size_t cap, const char *name) { snprintf(out, cap, "%%s" SEP_S "%%s", prof_dir, name); }
%s
int main(int argc, char **argv) {
    snprintf(prof_dir, sizeof prof_dir, "%%s", argv[1]);
    symbols_collect();
    return 0;
}
'''
VK = "int vk_alpha(int x) { return x + 1; }\nint vk_beta(int x) { return vk_alpha(x) * 2; }\n"
VK_CPP = "namespace mkwvk { int gamma(int x) { return x - 1; } }\n"
GAME = "int game_secret_fn(int x) { return x ^ 0x5a; }\n"
CUT = ("static void symbols_note(const char *why) {", "static DWORD WINAPI symbols_thread(void *p) {")


class ProfileSymbols(unittest.TestCase):
    def test_sources(self):
        prof = read("host/profiling.c")
        self.assertIn("CreateThread(NULL, 0, symbols_thread, NULL, 0, NULL);", block(prof, "void hos_profiling_start(void)"))
        cut = between(prof, *CUT)
        self.assertNotRegex(cut, r'"longshot(\.exe|\.map|\.so)?"|longshot\.exe|longshot\.map')
        self.assertIn('"longshot_vk.so"', cut)
        self.assertIn('"longshot_vk.map"', cut)

    @unittest.skipIf(os.name == "nt" or not all(map(shutil.which, ("gcc", "g++", "nm"))), "Linux, gcc, g++ and nm")
    def test_written_and_read(self):
        tmp = tmpdir(self)
        (tmp / "driver.c").write_text(DRIVER % between(read("host/profiling.c"), *CUT), encoding="utf-8")
        game = tmp / "game"
        game.mkdir()
        subprocess.run(["gcc", "-Wall", "-Werror", "-o", str(game / "driver"), str(tmp / "driver.c")], check=True)

        def run(prof):
            prof.mkdir()
            subprocess.run([str(game / "driver"), str(prof)], check=True, capture_output=True)
            return (prof / "symbols").read_text(encoding="utf-8")

        def shared(cc, src, out):
            c = tmp / ("src.cpp" if cc == "g++" else "src.c")
            c.write_text(src)
            subprocess.run([cc, "-shared", "-fPIC", "-O0", "-o", str(out), str(c)], check=True, capture_output=True)
        text = run(tmp / "p0")
        self.assertTrue(text.startswith("# no symbols: ") and text.count("\n") == 1, text)
        self.assertFalse(symbols.has_symbols_file(str(tmp / "p0" / "symbols")))
        shared("gcc", VK, game / "a.so")
        shared("g++", VK + VK_CPP, game / "longshot_vk.so")
        shared("gcc", GAME, game / "longshot")
        text = run(tmp / "p1")
        self.assertTrue(text.startswith("# module longshot_vk.so\n"))
        self.assertNotIn("game_secret_fn", text)
        rows = [x.split(" ", 1) for x in text.splitlines() if not x.startswith("#")]
        offs = [int(a, 16) for a, _ in rows]
        self.assertTrue(rows and offs == sorted(offs))
        nm = subprocess.run(["nm", "--defined-only", str(game / "longshot_vk.so")], capture_output=True, text=True,
                            check=True).stdout.splitlines()
        want = sorted((int(x.split()[0], 16), x.split()[2]) for x in nm if x.split()[1] in "tTwW")
        self.assertEqual(sorted((int(a, 16), n) for a, n in rows), want)
        self.assertTrue(any(n.startswith("_ZN5mkwvk5gammaEi") for _, n in rows))
        beta = next(int(a, 16) for a, n in rows if n.startswith("_Z7vk_beta"))
        names = symbols.Names(str(tmp / "p1"))
        self.assertIn(names.frame("longshot_vk.so+%x" % (beta + 1)), ("longshot_vk:vk_beta(int)", "longshot_vk:vk_beta"))
        self.assertEqual(names.frame("longshot+10"), "longshot+10")
        self.assertEqual(folder.default_maps(str(tmp / "p1")), str(tmp / "p1"))
        if shutil.which("c++filt"):
            gamma = next(int(a, 16) for a, n in rows if "gamma" in n)
            self.assertIn("mkwvk::gamma", names.frame("longshot_vk.so+%x" % gamma))
