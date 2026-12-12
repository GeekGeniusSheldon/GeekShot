# The HOS_HLE_STATS report as perf.py cpu --calls reads it (scripts/profiling/cpu.py): counts per block with other lines
# in between, full names kept distinct, complete blocks only, the counter window matched to native frames and samples.
# The C side that writes it is host/tests/profile/hle_stats.cpp.
import contextlib
import io
import json
import unittest

from tests.py.support import load, tmpdir
from profiling import cpu as rep
LOCK = "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"
LONG_NAME = "_ZN2nn5audio42SetI3dl2ReverbLateReverbDecayHighFrequencyRatioEPNS0_15I3dl2ReverbTypeEf"
A = "_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_9EventTypeE"
B = "_ZN2nn2os25InitializeMultiWaitHolderEPNS0_19MultiWaitHolderTypeEPNS0_10ThreadTypeE"
# (a report as host/hos_hostcall.c logs it, another thread's line between its head and rows)
REPORT = ("hle: 115 calls of 3 functions in 5.500000000 s; begin_ns=1000000000 end_ns=6500000000\n"
          "vcores: another thread's line\n"
          "hle: 60 %s;\nhle: 40 %s;\nhle: 15 %s;\n" % (A, B, LONG_NAME))
ORIGIN = 1000000000


class Report(unittest.TestCase):
    def setUp(self):
        self.t = tmpdir(self)

    def test_a_report_read_with_another_line_in_between(self):
        (self.t / "game.log").write_text(REPORT)
        rates, secs = rep.hle_calls(str(self.t), blocks=1)
        self.assertEqual(secs, 5.5)
        self.assertEqual({k: round(v * secs) for k, v in rates.items()}, {A: 60, B: 40, LONG_NAME: 15})

    def test_full_names_kept_distinct(self):
        self.assertTrue(A[:64] == B[:64] and A != B)
        for name in (LONG_NAME, A, B):
            self.assertEqual(rep.calls_key("imp_" + name), name)

    def test_an_hle_body_not_inlined_is_named_as_its_imp_entry(self):
        (self.t / "longshot.map").write_text(
            "Preferred load address is 0000000140000000\n"
            " 0001:00001000       hle_%s 0000000140002000 f   nn_os_sync.o\n"
            " 0001:00001100       imp_%s 0000000140002100 f   nn_os_sync.o\n" % (LOCK, LOCK))
        self.assertEqual([n for n, _ in rep.load_map(str(self.t / "longshot.map"))[1]], ["imp_" + LOCK] * 2)

    def block(self, begin, end, count):
        return ("hle: %d calls of 1 functions in %.9f s; begin_ns=%d end_ns=%d\nhle: %d %s;\n"
                % (count, end - begin, ORIGIN + begin * 10**9, ORIGIN + end * 10**9, count, A))

    def frames(self, rows):
        (self.t / "presents.csv").write_text("return_ns,interval_ns\n" + "".join("%d,%d\n" % r for r in rows))

    def test_the_counter_window_matched_to_frames_and_samples(self):
        t = self.t
        log = "".join(self.block(s, s + 5, 5000 if s < 15 else 300) for s in range(0, 30, 5))
        (t / "game.log").write_text(log + "hle: 100 calls of 2 functions in 5 s\nhle: 20 partial;\n")
        self.assertEqual(rep.hle_calls(str(t), blocks=1), ({A: 60.0}, 5), "an incomplete final report was included")
        times = sorted(set(range(36)) | {i + 0.5 for i in range(15, 30)})
        rows = [(ORIGIN, 0)]
        for s in times[1:]:
            end = ORIGIN + round(s * 1e9)
            rows.append((end, end - rows[-1][0]))
        self.frames(rows)
        for invalid in ([], {"counter_window": None}, {"counter_window": []}):
            (t / "load.json").write_text(json.dumps(invalid))
            with self.assertRaisesRegex(ValueError, "must be an object"):
                rep.hle_measurement(str(t))
        (t / "load.json").write_text(json.dumps(dict(window_present_s=[12, 32])))
        measured = rep.hle_measurement(str(t))
        self.assertEqual((measured["calls"], measured["frames"], measured["seconds"]), ({A: 900}, 30, 15))
        self.assertEqual(measured["span"], (ORIGIN + 15 * 10**9, ORIGIN + 30 * 10**9), "loading entered the counter window")
        (t / "load.json").write_text(json.dumps(dict(counter_window=dict(analysis_window_ns=[ORIGIN + 12 * 10**9,
                                                                                            ORIGIN + 32 * 10**9]))))
        self.assertEqual(rep.hle_measurement(str(t)), measured)   # (the QPC window, when there, decides)
        for change in (-10**8, 10**8):   # (a native frame gap or overlap)
            broken = list(rows)
            i = next(i for i, r in enumerate(broken) if r[0] == ORIGIN + 20 * 10**9)
            broken[i] = broken[i][0], broken[i][1] + change
            self.frames(broken)
            self.assertRaises(ValueError, rep.hle_measurement, str(t))
        self.frames([r for r in rows if r[0] < ORIGIN + 30 * 10**9])
        self.assertRaises(ValueError, rep.hle_measurement, str(t))   # (frames not covering the span)
        self.frames(rows)
        (t / "game.log").write_text("hle: 1 calls of 1 functions in 5 s\nhle: 1 legacy;\n")
        self.assertRaises(ValueError, rep.hle_measurement, str(t))   # (no clock boundaries)
        (t / "game.log").write_text(log)
        stack = "# t0_ns %d\n" % ORIGIN + "".join(
            "%d MainThread|longshot.exe+%s\n" % (ms, "2000" if 15000 <= ms <= 30000 else "2100") for ms in range(0, 35001, 500))
        (t / "all.txt").write_text(stack)

        class Names:
            game_detail = False

            def of(self, frame):
                return "imp_" + (A if frame.endswith("2000") else B), "nn_os_sync.o", "longshot.exe", "os/sync"

            def blocked(self, _, named=()):
                return False

        costs = rep.hle_sampled_costs(str(t), Names(), measured)
        self.assertEqual(set(costs), {A})
        self.assertAlmostEqual(costs[A], 15000000 / 900, places=8)
        (t / "all.txt").write_text(stack.replace("# t0_ns %d\n" % ORIGIN, ""))
        self.assertFalse(rep.hle_sampled_costs(str(t), Names(), measured), "stacks with no clock origin were used")
        (t / "all.txt").write_text("# t0_ns %d\n0 MainThread|\n20000 MainThread|longshot.exe+2000\n35000 MainThread|\n" % ORIGIN)
        self.assertFalse(rep.hle_sampled_costs(str(t), Names(), measured), "empty stacks gave false clock coverage")
        (t / "all.txt").write_text(stack)
        (t / "longshot.map").write_text(
            "Preferred load address is 0000000140000000\n"
            " 0001:00001000 imp_%s 0000000140002000 f nn_os_sync.o\n"
            " 0001:00001100 imp_%s 0000000140002100 f nn_os_sync.o\n" % (A, B))
        cli = load("scripts/perf.py", "perf_cli_hle")
        args = cli.parser().parse_args(["cpu", str(t), "--maps", str(t), "--calls", str(t), "--out", str(t / "report.md")])
        with contextlib.redirect_stdout(io.StringIO()):
            rep.run(args)
        text = (t / "report.md").read_text()
        self.assertIn("estimated occupancy us/call", text)
        self.assertIn("30 | 16666.67 |", text, "the CLI used another window's ms/frame")


if __name__ == "__main__":
    unittest.main()
