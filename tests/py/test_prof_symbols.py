# The profile readers (scripts/perf.py, scripts/profiling/symbols.py) name frames and threads from Windows maps and
# Linux ELF builds, and name a Windows build's code as a Linux one's (demangled, waits told from running).
import json
import os
import shutil
import subprocess
import sys
import unittest
from types import SimpleNamespace
from unittest import mock

from tests.py.support import ROOT, tmpdir
from profiling import symbols

PROBE = r'''
#define _GNU_SOURCE
#include <link.h>
#include <stdio.h>
#include <stdint.h>
__attribute__((noinline)) int f_80001000(int x) { return x * 3 + 1; }
__attribute__((noinline)) int prof_symbol_probe(int x) { return f_80001000(x) + 2; }
static int first(struct dl_phdr_info *i, size_t n, void *out) { (void)n; *(uintptr_t *)out = i->dlpi_addr; return 1; }
int main(void) {
    uintptr_t base = 0;
    dl_iterate_phdr(first, &base);
    printf("%lx %lx\n", (unsigned long)((uintptr_t)&f_80001000 - base), (unsigned long)((uintptr_t)&prof_symbol_probe - base));
    return prof_symbol_probe(1) == 6 ? 0 : 1;
}
'''
WAIT = "_ZNSt3__118condition_variable4waitERNS_11unique_lockINS_5mutexEEE"
MAP = """ Address         Publics by Value              Rva+Base               Lib:Object

 0001:00000000       _ZN5mkwvk12_GLOBAL__N_14waitEyy 0000000180001000     vk_vk_replay.o
 0001:00000100       %s 0000000180001100     libc++:condition_variable.cpp.obj
 0001:00000200       vk_record_frame            0000000180001200     vk_vk_replay.o
 0001:00000300       imp__ZN2nn2os13WaitLightEventEPNS0_14LightEventTypeE 0000000180001300     vk_vk_replay.o
""" % WAIT


def perf(*args, maps=None):
    env = dict(os.environ, RX_MAPS=str(maps)) if maps else None
    r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/perf.py"), *map(str, args)], capture_output=True,
                       text=True, encoding="utf-8", env=env)
    assert r.returncode == 0, r.stdout + r.stderr
    return r.stdout


class Symbols(unittest.TestCase):
    def test_elf_names_stay_distinct(self):
        names = ["mkwvk::(anonymous namespace)::build_descriptors(int)",
                 "mkwvk::(anonymous namespace)::texture_view_of(unsigned int)",
                 "mkwvk::Recorder::operator()(int)", "mkwvk::Recorder::operator()(float)"]
        out = "\n".join("%016x t %s" % (0x1000 + i * 16, n) for i, n in enumerate(names))
        with mock.patch.object(symbols.subprocess, "run", return_value=SimpleNamespace(stdout=out)):
            self.assertEqual(symbols.load_elf("synthetic.so"), ([0x1000, 0x1010, 0x1020, 0x1030], names))

    def test_windows_map_threads(self):
        tmp = tmpdir(self)
        (tmp / "win").mkdir()
        (tmp / "win/longshot.map").write_text(
            " Address         Publics by Value              Rva+Base               Lib:Object\n\n"
            " 0001:00000000       f_80002000                 0000000140001000 f   code.obj\n"
            " 0001:00000100       f_80002400                 0000000140001100 f   code.obj\n")
        (tmp / "all.txt").write_text("".join("%d sead::MainThread|longshot.exe+1010;longshot.exe+1110\n" % (2 * i)
                                             for i in range(1, 6)))
        self.assertIn("100.0%  sead::MainThread", perf("threads", tmp / "all.txt", maps=tmp / "win"))

    @unittest.skipIf(os.name == "nt" or not shutil.which("cc") or not shutil.which("nm"), "needs cc and nm")
    def test_linux_elf(self):
        tmp = tmpdir(self)
        maps = tmp / "linux"
        maps.mkdir()
        (tmp / "probe.c").write_text(PROBE)
        subprocess.run(["cc", "-O1", "-fPIE", "-pie", "-o", str(maps / "longshot"), str(tmp / "probe.c")], check=True)
        r = subprocess.run([str(maps / "longshot")], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0)
        lifted, probe = (int(x, 16) for x in r.stdout.split())
        lines = []
        for i in range(1, 9):
            lines.append("%d sead::MainThread|longshot+%x;longshot+%x;libc.so.6+2a1ca\n" % (2 * i, lifted + 2, probe + 4))
            lines.append("%d Presentation_Thread|libc.so.6+98d61;longshot+%x\n" % (2 * i, probe + 4))
        (tmp / "all.txt").write_text("".join(lines))
        out = perf("threads", tmp / "all.txt", maps=maps)
        self.assertIn("100.0%  sead::MainThread", out)
        self.assertIn("0.0%  Presentation_Thread", out)
        addrs, names = symbols.load_symbols(str(maps))["longshot"]
        self.assertEqual(addrs[names.index("prof_symbol_probe")], probe)

    def test_map_names(self):
        mp = tmpdir(self) / "longshot_vk.map"
        mp.write_text(MAP, encoding="utf-8")
        _, names = symbols.load_map(str(mp), 0x180000000)
        self.assertIn("vk_record_frame", names)
        self.assertIn("imp__ZN2nn2os13WaitLightEventEPNS0_14LightEventTypeE", names)
        if not symbols.demangler():
            self.skipTest("no llvm-cxxfilt or c++filt")
        self.assertIn("mkwvk::(anonymous namespace)::wait(unsigned long long, unsigned long long)", names)
        self.assertTrue(next(n for n in names if "condition_variable" in n).startswith("std::__1::condition_variable::wait("))

    def test_waits(self):
        wait = "std::__1::condition_variable::wait(std::__1::unique_lock<std::__1::mutex>&)"
        self.assertTrue(symbols.waiting("ntdll.dll", ["ntdll.dll", "longshot_vk:" + wait, "longshot_vk:vk_record_frame"]))
        for frame in ("longshot_vk:std::__1::__libcpp_condvar_timedwait(void**, void**, timespec*)", "longshot:sleep_away",
                      "longshot_vk:mkwvk::(anonymous namespace)::wait(unsigned long long, unsigned long long)"):
            self.assertTrue(symbols.waiting("ntdll.dll", ["ntdll.dll", frame]), frame)
        self.assertFalse(symbols.waiting("ntdll.dll", ["ntdll.dll", "longshot_vk:mkwvk::(anonymous namespace)::record(int)"]))

    def test_report_threads_table(self):
        t = tmpdir(self)
        d = t / "game" / "logs" / "profile-20261117-020000"
        d.mkdir(parents=True)
        t0 = 1_000_000_000
        pres = ["%d,%d,%d,0,0,0,0" % (i + 1, t0 + (i + 1) * 16_700_000, 16_700_000) for i in range(30)]
        (d / "presents.csv").write_text("frame,return_ns,interval_ns,present_begin_ns,renderer_begin_ns,renderer_end_ns,"
                                        "vcore_back_ns\n" + "\n".join(pres) + "\n", encoding="utf-8")
        lines = ["# t0_ns %d" % t0, "s 1 longshot_vk.dll+10", "s 2 longshot.exe+20"]
        for ms in range(18, 500, 2):
            lines += ["%d mkw_vk_replay|=1" % ms, "%d sead::MainThread|=2" % ms]
        (d / "all.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        (d / "process.json").write_text(json.dumps({"env": {"HOS_PROFILE": "1"}}), encoding="utf-8")
        (d / "game.log").write_text("[hos host] prof: threads in 5 s: sead::MainThread 34%; mkw_vk replay 36%;\n",
                                    encoding="utf-8")
        perf("report", d, "--maps", t, "--no-trace")
        rows = [r for r in (d / "report.md").read_text(encoding="utf-8").splitlines() if r.startswith("| mkw_vk")]
        self.assertEqual(len(rows), 1)
        cells = [c.strip() for c in rows[0].strip("|").split("|")]
        self.assertEqual(cells[1], "36")
        self.assertNotEqual(cells[3], "0")
