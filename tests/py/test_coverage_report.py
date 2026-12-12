# scripts/coverage/cover.py report and compare count what a run folder says (cover_dll.c's cover.bin), on any OS.
import shutil
import struct
import subprocess
import sys
import unittest

from tests.py.support import ROOT, tmpdir

FNS = [("f_80000000", 100, 1000, 500), ("f_80000100", 200, 350000, 0), ("f_80000200", 300, 3000, 1500),
       ("f_80000300", 400, 4000, 30000), ("f_80000400", 500, 5000, 0)]
START_MS = 1_700_000_000_000


def write_run(folder, firsts, marks=()):
    folder.mkdir()
    (folder / "fns.txt").write_text("".join("%x %d %s\n" % (0x1000 + i * 0x100, f[1], f[0]) for i, f in enumerate(FNS)))
    (folder / "cover.bin").write_bytes(b"LSCOV1\0\0" + struct.pack("<QII", START_MS, len(firsts), sum(1 for t in firsts if t))
                                       + struct.pack("<%dI" % len(firsts), *firsts))
    (folder / "run.json").write_text('{"started": %.3f}' % (START_MS / 1000))
    (folder / "marks.txt").write_text("".join("%.1f %s\n" % m for m in marks))
    return str(folder)


class Cover(unittest.TestCase):
    def cover(self, *args):
        r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/coverage/cover.py"), *args],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        return r.stdout

    def setUp(self):
        self.tmp = tmpdir(self)
        self.csize = self.tmp / "csize.txt"
        self.csize.write_text("".join("%s %d\n" % (n, c) for n, _, c, _ in FNS))

    def test_the_dll_writes_the_header_read(self):
        dll = (ROOT / "scripts/coverage/cover_dll.c").read_text(encoding="utf-8")
        self.assertIn('WriteFile(h, "LSCOV1\\0\\0", 8, &w, NULL) && WriteFile(h, &start_unix_ms, 8, &w, NULL)', dll)
        self.assertIn("uint32_t head[2] = {n, (uint32_t)seen};", dll)

    def test_nothing_ran(self):
        run = write_run(self.tmp / "zero", [0] * len(FNS), marks=[(1.0, "initial snapshot")])
        out = self.cover("report", run, "--csize", str(self.csize), "--compiler-s", "1000")
        for line in ("Functions that ran: 0 of 5 = 0.0%; their host code 0.0 of 0.0 MB = 0.0%",
                     "Their lifted C: 0.0 of 0.3 MB = 0.0%", "~0 of the 1000 -O1 compiler-s",
                     "by 'initial snapshot' (1 s): 0 functions, host 0.0 MB, C 0.0 MB"):
            self.assertIn(line, out)
        self.assertNotIn("100 ms windows with new functions:", out)
        self.assertEqual((self.tmp / "zero/covered.txt").read_bytes(), b"")
        self.assertEqual((self.tmp / "zero/report.txt").read_text(encoding="utf-8"), out)
        out = self.cover("report", run)
        self.assertIn("Functions that ran: 0 of 5 = 0.0%", out)
        self.assertNotIn("Their lifted C:", out)

    def test_one_function_and_its_compile_window(self):
        run = write_run(self.tmp / "one", [100] + [0] * (len(FNS) - 1))
        (self.tmp / "one.txt").write_text("f_80000000 1000\n")
        for compiler_s, median, count in (("0.1", "0.10", 0), ("0.2", "0.20", 1)):
            out = self.cover("report", run, "--csize", str(self.tmp / "one.txt"), "--compiler-s", compiler_s)
            self.assertIn("Functions that ran: 1 of 5 = 20.0%", out)
            self.assertIn("100 ms windows with new functions: 1; their est. -O1 compile time: median %s s, 99th pct %s s, "
                          "max %s s; windows over 0.1 s of compiling: %d" % (median, compiler_s, compiler_s, count), out)
            self.assertIn("0.1: 1 / 0 / " + compiler_s, out)
            self.assertEqual((self.tmp / "one/covered.txt").read_text(), "f_80000000 100\n")

    def test_report_and_compare(self):
        run_a = write_run(self.tmp / "a", [t for *_, t in FNS], marks=[(1.0, "title screen"), (20.0, "in play (file loaded)")])
        out = self.cover("report", run_a, "--csize", str(self.csize), "--compiler-s", "1000")
        model = lambda s: s + s * s // 350000  # noqa: E731
        k_all, k_ran = sum(model(c) for _, _, c, _ in FNS), model(1000) + model(3000) + model(4000)
        for line in ("Functions that ran: 3 of 5 = 60.0%; their host code 0.0 of 0.0 MB = 53.3%",
                     "Their lifted C: 0.0 of 0.3 MB = 2.2%",
                     "%.1f%% = ~%.0f of the 1000 -O1 compiler-s" % (100.0 * k_ran / k_all, 1000.0 * k_ran / k_all),
                     "by 'title screen' (1 s): 1 functions", "by 'in play (file loaded)' (20 s): 2 functions",
                     "New functions per minute: 0:3"):
            self.assertIn(line, out)
        got = [x.split() for x in (self.tmp / "a/covered.txt").read_text().splitlines()]
        self.assertEqual(got, [["f_80000000", "500"], ["f_80000200", "1500"], ["f_80000300", "30000"]])
        self.assertEqual((self.tmp / "a/report.txt").read_text(encoding="utf-8").strip(), out.strip())
        run_b = write_run(self.tmp / "b", [400, 2000, 1600, 0, 70000])
        out = self.cover("compare", run_a, run_b, "--csize", str(self.csize), "--compiler-s", "1000")
        self.assertIn("listed run: 3 functions; played run: 4; played but not listed: 2 (50.0%", out)
        self.assertIn("misses per minute: 0:1 1:1", out)


GAME = r"""
#include <stdio.h>
#define F(name) __attribute__((noinline, used)) int name(int x)
F(f_80000000) { return x + 1; }
F(f_80000100) { return x * 3; }
F(f_80000200) { return x - 7; }
F(f_80000300) { return x ^ 5; }
int main(int argc, char **argv) {
    (void)argv;
    volatile int k = argc;
    int r = f_80000000(k);
    for (int i = 0; i < 1000; i++) r = f_80000200(r);
    if (k > 100) r += f_80000100(r) + f_80000300(r);
    printf("result %d\n", r);
    return 0;
}
"""


@unittest.skipUnless(sys.platform == "win32" and shutil.which("clang") and shutil.which("llvm-nm"),
                     "cover.py run hooks the Windows game (clang and llvm-nm)")
class CoverRun(unittest.TestCase):
    def test_marks_exactly_the_functions_that_ran(self):
        tmp = tmpdir(self)
        (tmp / "game").mkdir()
        (tmp / "game.c").write_text(GAME)
        exe = tmp / "game" / "longshot-game.exe"
        subprocess.run(["clang", "-O1", "-o", str(exe), str(tmp / "game.c")], check=True)
        self.assertEqual(subprocess.run([str(exe)], capture_output=True, text=True).stdout.strip(), "result -6998")
        out = tmp / "run"
        r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/coverage/cover.py"), "run", str(tmp / "game"),
                            "--out", str(out), "--seconds", "60", "--force", "--cc", shutil.which("clang"),
                            "--nm", shutil.which("llvm-nm")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                           timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        for line in ("the game ended (exit code 0x0)", "cover: 4 lifted functions (4 names)", "Functions that ran: 2 of 4"):
            self.assertIn(line, r.stdout)
        self.assertEqual([x.split()[0] for x in (out / "covered.txt").read_text().splitlines()], ["f_80000000", "f_80000200"])
        log = (out / "cover.bin.log").read_text(errors="replace")
        self.assertIn("4 functions marked", log)
        self.assertIn("exit, 2 functions ran", log)
