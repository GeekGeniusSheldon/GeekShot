# The profiling mode (HOS_PROFILE=1, host/profiling.c), without the game: its packed sample writer reads back as plain,
# perf.py report finds a stutter and what ran in it (report, trace, speedscope), and the mode's wiring in the host.
import collections
import gzip
import json
import os
import re
import shutil
import subprocess
import sys
import unittest
from pathlib import Path

from tests.py.support import ROOT, between, block, tmpdir
from profiling import folder, report, samples

PLAIN = [
    "# t0_ns 1000000000",
    "0 sead::MainThread|longshot+10;longshot+20",
    "0 Presentation_Thread|libc.so.6+5;longshot+30",
    "2 sead::MainThread|longshot+10;longshot+20",
    "2 Presentation_Thread|libc.so.6+5;longshot+40",
    "4 sead::MainThread|longshot+10;longshot+20",
]

DRIVER = r'''
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
static int env_on(const char *name) { return getenv(name) != NULL; }
%s
int main(int argc, char **argv) {
    FILE *in = fopen(argv[1], "r"), *out = fopen(argv[2], "w");
    char line[1024];
    while (fgets(line, sizeof line, in)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0] == '#') fprintf(out, "%%s\n", line);
        else hos_sample_write(out, line);
    }
    fclose(out);
    return 0;
}
'''



class ProfilingMode(unittest.TestCase):
    def test_packed_format(self):
        cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
        if not cc:
            self.skipTest("no C compiler")
        src = (ROOT / "host/profiling.c").read_text(encoding="utf-8")
        d = tmpdir(self)
        (d / "driver.c").write_text(DRIVER % src[src.index(between(src, "static uint64_t *pk_keys;", "\n")):], encoding="utf-8")
        (d / "plain.txt").write_text("\n".join(PLAIN) + "\n", encoding="utf-8")
        exe = str(d / "t")
        subprocess.run([cc, "-std=c11", "-Wall", str(d / "driver.c"), "-o", exe], check=True)
        env = dict(os.environ, HOS_SAMPLE_PACKED="1")
        subprocess.run([exe, str(d / "plain.txt"), str(d / "packed.txt")], check=True, env=env)
        packed = (d / "packed.txt").read_text(encoding="utf-8").splitlines()
        self.assertEqual(sum(1 for x in packed if x.startswith("s ")), 3)
        self.assertIn("0 sead::MainThread|=1", packed)
        self.assertIn("4 sead::MainThread|=1", packed)
        self.assertEqual([x.rstrip("\n") for x in samples.lines(str(d / "packed.txt"))], PLAIN)
        env.pop("HOS_SAMPLE_PACKED")
        subprocess.run([exe, str(d / "plain.txt"), str(d / "same.txt")], check=True, env=env)
        self.assertEqual((d / "same.txt").read_text(encoding="utf-8").splitlines(), PLAIN)

    def test_report(self):
        t = str(tmpdir(self))
        game = Path(t) / "game"
        d = game / "logs" / "profile-20261116-120000"
        d.mkdir(parents=True)
        t0 = 1_000_000_000
        at, pres, frames = t0, [], []
        for i in range(60):
            ms = 120.0 if i == 40 else 16.7
            at += int(ms * 1e6)
            pres.append("%d,%d,%d,0,0,0,0" % (i + 1, at, int(ms * 1e6) if i else 0))
            frames.append((i + 1, ms, at))
        (d / "presents.csv").write_text("frame,return_ns,interval_ns,present_begin_ns,renderer_begin_ns,renderer_end_ns,"
                                        "vcore_back_ns\n" + "\n".join(pres) + "\n", encoding="utf-8")
        cols = ["frame", "ms", "pipe_wait_ms", "translate_ms", "game_ms", "pace_ms", "main_cpu_ms", "main_blocked_ms",
                "main_vcore_ms", "at_ns"]
        rows = [",".join(cols)]
        for n, ms, a in frames:
            slow = ms > 100
            rows.append(",".join(str(x) for x in (n, ms, 90.0 if slow else 0.0, 0.0, 10.0, 6.0, 8.0, 100.0 if slow else 5.0,
                                                  0.0, a)))
        (d / "frames.csv").write_text("\n".join(rows) + "\n", encoding="utf-8")
        lines, stacks = ["# t0_ns %d" % t0], {}
        for ms in range(18, int((at - t0) / 1e6), 2):   # (from the first present, the run's 0 s)
            in_slow = frames[40][2] - 120e6 <= t0 + ms * 1e6 <= frames[40][2]
            for th, st in (("sead::MainThread", "libc.so.6+5;longshot+99" if in_slow else "longshot+10;longshot+20"),
                           ("ARes_Loading_0", "longshot+77" if in_slow else "libc.so.6+5;longshot+99")):
                if st not in stacks:
                    stacks[st] = len(stacks) + 1
                    lines.append("s %d %s" % (stacks[st], st))
                lines.append("%d %s|=%d" % (ms, th, stacks[st]))
        (d / "all.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        wait_end = frames[40][2] - 10_000_000
        (d / "events.txt").write_text("%d vcore_wait 80.0 ms from %d: ARes_Loading_0 (priority 26) waited for a core: given by "
                                      "sead::MainThread\n" % (wait_end, wait_end - 80_000_000), encoding="utf-8")
        cpu_at = list(range(t0, at, 1_000_000_000)) + [at]
        (d / "cpu.csv").write_text("t_ns,process_cpu_ns,rss_mb,available_mb,pc_speed_pct,pc_busy_pct,game_pct,faults_s,disk_in_mb_s,"
                                   "plugged_in,power_mode\n" + "".join(
            "%d,%d,%d,%d,%s\n" % (c, (c - t0) * 2, 1000 + i, 8000 - i if i % 2 else 0,
                                  ("112.0,30.0,20.0,500.0,40.0" if i else ",,,,") + (",0,battery saver" if c == at else ",1,balanced"))
            for i, c in enumerate(cpu_at)), encoding="utf-8")
        (d / "process.json").write_text(json.dumps({"env": {"HOS_PROFILE": "1", "HOS_SAMPLE_ALL": str(d / "all.txt")}}),
                                        encoding="utf-8")
        (d / "game.log").write_text("[hos host] prof: threads in 5 s: sead::MainThread 60%; ARes_Loading_0 12%;\n",
                                    encoding="utf-8")
        out = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/perf.py"), "report", str(d), "--maps", str(t)],
                             capture_output=True, text=True, encoding="utf-8")
        self.assertTrue(out.returncode == 0, "perf.py report failed:\n" + out.stdout + out.stderr)
        rep = (d / "report.md").read_text(encoding="utf-8")
        self.assertTrue("**Frames:** 60 in" in rep or "**Frames:** 59 in" in rep, "the frame count is not in the report")
        self.assertTrue("1 frames of 50 ms or more" in rep, "the stutter is not counted")
        self.assertTrue("### 120.0 ms at" in rep, "the stutter is not listed")
        self.assertTrue("pipe_wait_ms 90.0" in rep, "the stutter's trace columns are not named")
        self.assertTrue("ARes_LoadingN running 100 %" in rep, "what ran in the stutter is not named")
        self.assertTrue("**Virtual core:** 80.0 ms wait" in rep, "the long wait for a virtual core is not put in its stutter")
        self.assertTrue("`longshot+10`" in rep or "`longshot+20`" in rep, "the main thread's hot code is not listed")
        self.assertTrue(str(d) not in rep and t not in rep, "the report names this PC's folders")
        load = json.loads((d / "load.json").read_text(encoding="utf-8"))
        self.assertTrue(abs(load["window_cores"] - 2.0) < 0.01, "load.json's cores are not cpu.csv's: %r" % load)
        # (cpu.csv's memory over the window, medians, each of its own rows: the window's two rows have 1001 and 1002 MB in RAM,
        # the first 7999 MB to spare and the second no figure for it)
        self.assertEqual(load.get("window_memory"), {"rss_mb": 1001.5, "avail_mb": 7999, "window_s": 0.1}, "load.json's window_memory")
        self.assertIn("**The PC itself:** its processors' speed 112 % of nominal", rep)
        self.assertIn("plugged in, power mode balanced", rep)
        self.assertTrue("**Browse it:**" in rep, "the report does not point to the trace and the flame graphs")
        with gzip.open(d / "trace.json.gz", "rt", encoding="utf-8") as f:
            trace = json.load(f)["traceEvents"]
        self.assertTrue(any(e.get("name") == "STUTTER 120 ms" and e["ph"] == "X" for e in trace), "the trace has no slice for the stutter")
        self.assertTrue(any(e.get("ph") == "M" and e["args"].get("name") == "ARes_Loading_0" for e in trace), "the trace has no track for a thread")
        self.assertTrue(any(e.get("name") == "ARes_Loading_0 waited 80.0 ms" for e in trace), "the trace has no slice for the virtual-core wait")
        self.assertTrue(any(e.get("name") == "processor speed %" and e["args"] == {"of nominal": 112.0} for e in trace),
             "the trace has no counter of the processor's speed")
        for name, args in (("processors busy %", {"every program": 30.0, "the game": 20.0}), ("page faults a second", {"the game": 500.0}),
                           ("read from the disk, MB a second", {"every program": 40.0})):
            self.assertTrue(any(e.get("name") == name and e["ph"] == "C" and e["args"] == args for e in trace), "the trace has no counter: " + name)
        self.assertEqual([e["name"] for e in trace if e["ph"] == "i"],   # (the power as the run began, and each change of it)
                         ["plugged in, power mode balanced", "on battery, power mode battery saver"])
        depth = collections.Counter()
        for e in trace:   # (every slice a sample opened is closed, on its own thread)
            if e["ph"] in "BE":
                depth[e["tid"]] += 1 if e["ph"] == "B" else -1
                self.assertTrue(depth[e["tid"]] >= 0, "a slice ends that was not open")
        self.assertTrue(not any(depth.values()), "slices are left open at the end of the trace")
        scope = json.loads((d / "speedscope.json").read_text(encoding="utf-8"))
        names = [pr["name"] for pr in scope["profiles"]]
        self.assertTrue("every thread, running" in names and "sead::MainThread" in names, "speedscope.json lacks its profiles: %r" % names)
        frames = [f["name"] for f in scope["shared"]["frames"]]
        main = scope["profiles"][names.index("sead::MainThread")]
        self.assertTrue(abs(sum(main["weights"]) - 2.0 * len([l for l in lines if l.split("|")[0].endswith("sead::MainThread")])) < 0.01,
             "speedscope's weights are not the samples at 2 ms each")
        self.assertTrue("longshot+10" in frames, "speedscope.json does not name the main thread's frames")


    def test_pc_line(self):
        # (issue 4440: a processor that slowed down is said; an older profile, without the columns, says nothing)
        names = ("t_ns",) + folder.PC_COLUMNS + ("plugged_in", "power_mode")

        def rows(cells):
            return [folder.pc_row(dict(zip(names, ("%d" % (i * 10 ** 9),) + c))) for i, c in enumerate(cells)]

        def sec(ns):
            return ns / 1e9

        good, slow = ("112", "30", "20", "500", "40", "1", "balanced"), ("46", "35", "28", "900", "120", "0", "battery saver")
        line = report.pc_line(rows([good] * 10 + [slow] * 4 + [good] * 6), sec)
        self.assertIn("112 % of nominal (median; 46 % in the slowest second)", line)
        self.assertIn("**The processor slowed down** in 4 of the 20 seconds", line)
        self.assertIn("first at 10 s", line)
        self.assertIn("plugged in, power mode balanced, then on battery, power mode battery saver", line)
        self.assertNotIn("slowed down", report.pc_line(rows([good] * 20), sec))
        idle = ("46", "5") + slow[2:]   # (little to do: slower by itself)
        self.assertNotIn("slowed down", report.pc_line(rows([good] * 10 + [idle] * 4), sec))
        self.assertIn("itself:** all its processors 30 % busy", report.pc_line(rows([("",) + good[1:]] * 3), sec))   # (a value not known is left out)
        # (the load not known: slower says nothing of why, and the game's part is said alone)
        blind = [c[:1] + ("",) + c[2:] for c in [good] * 10 + [slow] * 4]
        self.assertNotIn("slowed down", report.pc_line(rows(blind), sec))
        self.assertNotIn("slowed down", report.pc_line(rows([good] * 10 + blind[10:]), sec))
        self.assertIn("the game 22 % of all its processors on average (28 % at most)", report.pc_line(rows(blind), sec))
        self.assertIn("itself:** the game 20 %", report.pc_line(rows([("", "", "20", "", "", "", "")] * 3), sec))
        # (unplugged and plugged in again: it ends plugged in)
        self.assertIn("plugged in, power mode balanced, then on battery, power mode battery saver, then plugged in, power mode balanced.",
                      report.pc_line(rows([good] * 3 + [slow] * 3 + [good] * 3), sec))
        self.assertIn("then plugged in, power mode balanced, then 4 more changes, then on battery, power mode battery saver.",
                      report.pc_line(rows([good, slow] * 4), sec).split("**The processor slowed")[0])
        self.assertIsNone(report.pc_line([folder.pc_row({"t_ns": "1", "available_mb": "8000"})], sec))
        source = (ROOT / "host/profiling.c").read_text(encoding="utf-8")   # (the columns the game writes are the ones read)
        self.assertEqual(tuple(re.findall(r'\{PC_\w+, "(\w+)"\}', source)), folder.PC_COLUMNS)
        self.assertIn(",plugged_in,power_mode", source)

    def test_sources(self):
        main = (ROOT / "host/hos_main.c").read_text(encoding="utf-8")
        self.assertTrue(len(re.findall(r"\n    hos_profiling_env\(\);", main)) == 2, "HOS_PROFILE=1 is not read in both mains")
        gone = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
        self.assertTrue(re.search(r'^GONE\(HOS_RECORD_STUTTERS, "[^"]*", "[^"]*HOS_PROFILE=1', gone, re.M),
             "HOS_RECORD_STUTTERS does not name what took its place")
        self.assertTrue("record_stutters_env" not in main, "HOS_RECORD_STUTTERS is still read")
        prof = (ROOT / "host/profiling.c").read_text(encoding="utf-8")
        env = block(prof, "void hos_profiling_env(void)")
        self.assertTrue('env_on("HOS_PROFILE")' in env and 'set_default("HOS_SAMPLE_ALL", path);' in env, "the mode does not sample")
        for name in ("HOS_SAMPLE_PACKED", "HOS_PRESENT_TRACE", "RX_VK_FRAME_TRACE", "HOS_PROFILE_EVERY", "HOS_THREAD_TIMES",
                     "RX_VK_PASS_TIMING"):
            self.assertTrue('set_default("%s"' % name in env, "the mode does not set " + name)
        self.assertTrue("if (getenv(name)) return;" in block(prof, "static void set_default(const char *name, const char *value)"),
             "the mode replaces a switch already set")
        for path in ("host/posix/prof.c", "host/mkw_glue.c"):
            src = (ROOT / path).read_text(encoding="utf-8")
            self.assertTrue("hos_profiling_start();" in block(src, "void hos_prof_start(void) {"), path + ": the mode's thread is not started")
            self.assertTrue("else hos_sample_write(out, line);" in block(src, "static DWORD WINAPI sample_all_thread(void *p)"),
                 path + ": the sampler does not write through hos_sample_write")
        replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
        self.assertTrue('getenv("HOS_PROFILE_DIR")' in replay and "host->now_ns ? host->now_ns() : 0" in replay,
             "the frame trace is not in the folder, or not on the host's clock")
        threads = (ROOT / "host/hos_thread.c").read_text(encoding="utf-8")
        self.assertTrue('hos_profiling_event("vcore_wait' in block(threads, "static void vc_long_wait(HosThread *t, int64_t waited, int how, unsigned m)"),
             "a long wait for a virtual core is not an event")
        for module, reader in (("analyses.py", "samples.records("), ("chain.py", "samples.lines("), ("cpu.py", "samples.records("),
                               ("report.py", "samples.timed("), ("trace.py", "samples.timed(")):
            self.assertTrue(reader in (ROOT / "scripts/profiling" / module).read_text(encoding="utf-8"),
                 module + " does not read packed samples")
        sample_reader = (ROOT / "scripts/profiling/samples.py").read_text(encoding="utf-8")
        for name in ("records", "timed"):
            body = sample_reader.split("def %s(path):" % name, 1)[-1].split("\ndef ", 1)[0]
            self.assertTrue("for line in lines(path):" in body, "samples.%s does not read packed samples" % name)
