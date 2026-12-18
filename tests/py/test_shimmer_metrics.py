"""scripts/shimmer.py & `dev.py shimmer`: temporal-shimmer metrics, 860M readback guard, presents.csv parity, and A/A gate.

    python -I -X utf8 -m unittest tests.py.test_shimmer_metrics   (or: mise run test -- py -R shimmer)
"""
import importlib.util
import io
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock
import zlib

ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "scripts" / "devtools" / "shimmer.py"
WRAPPER_SCRIPT = ROOT / "scripts" / "shimmer.py"
DEV_SCRIPT = ROOT / "scripts" / "dev.py"


def load_shimmer():
    if not SCRIPT.is_file():
        raise AssertionError(f"missing {SCRIPT}")
    spec = importlib.util.spec_from_file_location("shimmer", SCRIPT)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def write_png(path: Path, width: int, height: int, pixels_rgb: bytes, color_type: int = 2,
              filter_types: list[int] | None = None, extra_raw: bytes = b"") -> None:
    bpp = 3 if color_type == 2 else 4
    assert len(pixels_rgb) == width * height * bpp

    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    def paeth(a: int, b: int, c: int) -> int:
        p = a + b - c
        pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
        if pa <= pb and pa <= pc:
            return a
        return b if pb <= pc else c

    raw = bytearray()
    stride = width * bpp
    prev = bytes(stride)
    for y in range(height):
        row = pixels_rgb[y * stride:(y + 1) * stride]
        ftype = filter_types[y % len(filter_types)] if filter_types else 0
        raw.append(ftype)
        if ftype == 0:
            raw.extend(row)
        elif ftype == 1:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                raw.append((row[i] - left) & 0xFF)
        elif ftype == 2:
            for i in range(stride):
                raw.append((row[i] - prev[i]) & 0xFF)
        elif ftype == 3:
            for i in range(stride):
                left = row[i - bpp] if i >= bpp else 0
                raw.append((row[i] - ((left + prev[i]) >> 1)) & 0xFF)
        elif ftype == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                raw.append((row[i] - paeth(a, b, c)) & 0xFF)
        else:
            raise ValueError(f"unsupported test filter {ftype}")
        prev = row
    if extra_raw:
        raw.extend(extra_raw)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, color_type, 0, 0, 0)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw))) + chunk(b"IEND", b"")
    path.write_bytes(data)


def gray_rgb(values: list[int]) -> bytes:
    out = bytearray()
    for v in values:
        c = max(0, min(255, int(v)))
        out.extend((c, c, c))
    return bytes(out)


def checkerboard(w: int, h: int, lo: int, hi: int, invert: bool = False) -> list[int]:
    return [hi if ((x + y + int(invert)) % 2 == 0) else lo for y in range(h) for x in range(w)]


def write_presents_csv(path: Path, intervals_ms: list[float], include_zero_first: bool = True,
                       start_frame: int = 1) -> None:
    lines = ["frame,return_ns,interval_ns"]
    t_ns = 1_000_000_000
    frame = start_frame
    if include_zero_first:
        lines.append(f"{frame},{t_ns},0")
        frame += 1
    for ms in intervals_ms:
        dt = int(round(ms * 1_000_000))
        t_ns += dt
        lines.append(f"{frame},{t_ns},{dt}")
        frame += 1
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


class ShimmerMetricsTests(unittest.TestCase):
    def setUp(self):
        self.shimmer = load_shimmer()
        self.tmp = tempfile.TemporaryDirectory(prefix="longshot-shimmer-")
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_static_vs_pan_vs_flicker(self):
        w, h = 8, 8
        static = [checkerboard(w, h, 40, 200, invert=False) for _ in range(5)]
        m_static = self.shimmer.measure_frames(static, w, h)
        self.assertEqual(m_static["luma_mad"], 0.0)
        self.assertEqual(m_static["oscillation_index"], 0.0)
        self.assertEqual(m_static["edge_variance"], 0.0)

        # Monotonic ramp simulates steady pan/fade: luma changes each frame, but zero sign-flip oscillation.
        ramp = [[20 + t * 25] * (w * h) for t in range(5)]
        m_ramp = self.shimmer.measure_frames(ramp, w, h)
        self.assertAlmostEqual(m_ramp["luma_mad"], 25.0, places=5)
        self.assertEqual(m_ramp["oscillation_index"], 0.0)
        self.assertEqual(m_ramp["edge_variance"], 0.0)

        # Inverting checkerboard simulates high-frequency temporal edge shimmer.
        flicker = [checkerboard(w, h, 40, 200, invert=(t % 2 == 1)) for t in range(5)]
        m_flicker = self.shimmer.measure_frames(flicker, w, h)
        self.assertAlmostEqual(m_flicker["luma_mad"], 160.0, places=5)
        self.assertAlmostEqual(m_flicker["oscillation_index"], 160.0, places=5)
        self.assertGreater(m_flicker["edge_variance"], 1000.0)

        # Translating bright stripe: constant-speed motion produces dark->bright->dark per-pixel
        # sign flips, showing oscillation_index is a per-pixel signal that can respond to moving edges.
        stripe = []
        for t in range(5):
            col = 1 + t
            stripe.append([220 if x == col else 20 for _y in range(h) for x in range(w)])
        m_stripe = self.shimmer.measure_frames(stripe, w, h)
        self.assertGreater(m_stripe["oscillation_index"], 0.0)

    def test_roi_isolation_and_streaming_png_parity(self):
        w, h = 12, 8
        frames = []
        d = self.root / "roi_shots"
        d.mkdir()
        for t in range(4):
            px = []
            for y in range(h):
                for x in range(w):
                    if x < 6 and y < 6:
                        px.append(220 if (x + y + t) % 2 == 0 else 20)
                    else:
                        px.append(100)
            frames.append(px)
            write_png(d / f"vk_{t + 1:06d}.png", w, h, gray_rgb(px))

        left = self.shimmer.measure_frames(frames, w, h, roi=(0, 0, 6, 6))
        right = self.shimmer.measure_frames(frames, w, h, roi=(6, 0, 6, 6))
        left_dir = self.shimmer.measure_dir(d, roi=(0, 0, 6, 6))
        right_dir = self.shimmer.measure_dir(d, roi=(6, 0, 6, 6))
        for k in ("luma_mad", "oscillation_index", "edge_variance"):
            self.assertAlmostEqual(left[k], left_dir[k], places=3)
            self.assertAlmostEqual(right[k], right_dir[k], places=3)
        self.assertGreater(left["oscillation_index"], 100.0)
        self.assertGreater(left["edge_variance"], 1000.0)
        self.assertEqual(right["oscillation_index"], 0.0)
        self.assertEqual(right["edge_variance"], 0.0)

        with self.assertRaises(ValueError):
            self.shimmer.measure_frames(frames[:2], w, h)
        with self.assertRaises(ValueError):
            self.shimmer.measure_frames(frames, w, h, roi=(10, 0, 4, 6))
        with self.assertRaises(ValueError):
            self.shimmer.measure_frames(frames, w, h, roi=(0, 0, 0, 6))

    def test_png_directory_measure_and_natural_order(self):
        d = self.root / "shots"
        d.mkdir()
        w, h = 6, 6
        for idx, val in [(1, 20), (2, 120), (10, 20), (11, 120)]:
            write_png(d / f"vk_{idx}.png", w, h, gray_rgb([val] * (w * h)))
        ordered = self.shimmer.list_frame_pngs(d)
        self.assertEqual([self.shimmer._frame_number(p) for p in ordered], [1, 2, 10, 11])
        m = self.shimmer.measure_dir(d)
        self.assertEqual(m["frames"], 4)
        self.assertEqual(m["frame_range"], [1, 11])
        self.assertAlmostEqual(m["oscillation_index"], 100.0, places=3)

    def test_capture_mode_guard_for_860m_readback_skew(self):
        self.shimmer.validate_capture_mode(stationary=True, fps_cap=None)
        self.shimmer.validate_capture_mode(stationary=True, fps_cap=30)
        self.shimmer.validate_capture_mode(stationary=True, fps_cap=1000)
        self.shimmer.validate_capture_mode(stationary=True, fps_cap=1000, no_pacing=True)
        self.shimmer.validate_capture_mode(stationary=False, fps_cap=30)

        with self.assertRaisesRegex(ValueError, "30"):
            self.shimmer.validate_capture_mode(stationary=False, fps_cap=None)
        with self.assertRaisesRegex(ValueError, "30"):
            self.shimmer.validate_capture_mode(stationary=False, fps_cap=60)
        with self.assertRaisesRegex(ValueError, "30"):
            self.shimmer.validate_capture_mode(stationary=False, fps_cap=1000)
        with self.assertRaisesRegex(ValueError, "HOS_NO_PACING"):
            self.shimmer.validate_capture_mode(stationary=False, fps_cap=30, no_pacing=True)
        for bad_cap in (-1, 0, 24, 29, 1001):
            with self.assertRaisesRegex(ValueError, "30"):
                self.shimmer.validate_capture_mode(stationary=True, fps_cap=bad_cap)
            with self.assertRaisesRegex(ValueError, "30"):
                self.shimmer.validate_capture_mode(stationary=False, fps_cap=bad_cap)

    def test_presents_csv_step_parity_and_capture_window(self):
        csv_a = self.root / "presents_a.csv"
        csv_b = self.root / "presents_b.csv"
        csv_skew = self.root / "presents_skew.csv"
        write_presents_csv(csv_a, [33.3] * 150 + [33.4] * 60 + [33.3] * 15)
        write_presents_csv(csv_b, [33.4] * 150 + [33.5] * 60 + [33.4] * 15)
        # 150 normal warmup rows mask 60 skewed capture rows unless filtered to the capture window (frames 152..211).
        write_presents_csv(csv_skew, [33.3] * 150 + [48.0] * 60 + [33.3] * 15)

        ok = self.shimmer.check_presents_parity(csv_a, csv_b, range_a=(152, 211), range_b=(152, 211))
        self.assertTrue(ok["ok"], ok)
        self.assertEqual((ok["count_a"], ok["count_b"]), (59, 59))

        bad = self.shimmer.check_presents_parity(csv_a, csv_skew, range_a=(152, 211), range_b=(152, 211))
        self.assertFalse(bad["ok"], bad)
        self.assertGreater(bad["rel_diff"], 0.25)

        # Row entering the first captured frame (frame 10 for PNGs 10..12) is checked for coverage
        # but excluded from median parity so an outlier gap from uncaptured frame 9 cannot skew parity.
        csv_enter_a = self.root / "enter_a.csv"
        csv_enter_b = self.root / "enter_b.csv"
        csv_enter_a.write_text(
            "frame,return_ns,interval_ns\n"
            "10,1500000000,500000000\n"
            "11,1533300000,33300000\n"
            "12,1566700000,33400000\n",
            encoding="utf-8",
        )
        csv_enter_b.write_text(
            "frame,return_ns,interval_ns\n"
            "10,1033300000,33300000\n"
            "11,1066600000,33300000\n"
            "12,1100000000,33400000\n",
            encoding="utf-8",
        )
        enter_ok = self.shimmer.check_presents_parity(
            csv_enter_a, csv_enter_b, range_a=(10, 12), range_b=(10, 12), require_complete=True,
        )
        self.assertTrue(enter_ok["ok"], enter_ok)
        self.assertEqual((enter_ok["count_a"], enter_ok["count_b"]), (2, 2))
        self.assertAlmostEqual(enter_ok["median_ms_a"], 33.35, places=2)
        self.assertAlmostEqual(enter_ok["median_ms_b"], 33.35, places=2)

        csv_missing_first = self.root / "missing_first.csv"
        csv_missing_first.write_text(
            "frame,return_ns,interval_ns\n"
            "11,1066600000,33300000\n"
            "12,1100000000,33400000\n",
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "incomplete present trace"):
            self.shimmer.read_present_intervals_ms(csv_missing_first, frame_range=(10, 12), require_complete=True)

        # Empty and truncated CSVs raise ValueError.
        empty_csv = self.root / "empty.csv"
        empty_csv.write_text("frame,return_ns,interval_ns\n1,1000,0\n", encoding="utf-8")
        with self.assertRaises(ValueError):
            self.shimmer.check_presents_parity(csv_a, empty_csv)

        trunc_csv = self.root / "trunc.csv"
        trunc_csv.write_text("frame,return_ns,interval_ns\n1,1000,0\n2,2000\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "truncated"):
            self.shimmer.read_present_intervals_ms(trunc_csv)

    def test_aa_repeatability_gate_under_10_percent(self):
        m_a = {"luma_mad": 10.0, "oscillation_index": 8.0, "edge_variance": 200.0}
        m_b_ok = {"luma_mad": 10.4, "oscillation_index": 8.3, "edge_variance": 210.0}
        m_b_bad = {"luma_mad": 10.2, "oscillation_index": 9.5, "edge_variance": 205.0}

        res_ok = self.shimmer.check_aa_repeatability(m_a, m_b_ok, max_rel_diff=0.10)
        self.assertTrue(res_ok["ok"], res_ok)

        res_zero = self.shimmer.check_aa_repeatability(
            {"luma_mad": 0.0, "oscillation_index": 0.0, "edge_variance": 0.0},
            {"luma_mad": 0.0, "oscillation_index": 0.0, "edge_variance": 0.0},
        )
        self.assertTrue(res_zero["ok"], res_zero)

        res_bad = self.shimmer.check_aa_repeatability(m_a, m_b_bad, max_rel_diff=0.10)
        self.assertFalse(res_bad["ok"], res_bad)
        self.assertIn("oscillation_index", res_bad["failures"])

    def test_pure_python_png_filters_and_oversized_idat(self):
        w, h = 8, 6
        d = self.root / "pure_py_shots"
        d.mkdir()
        frames = []
        for t in range(4):
            px = []
            for y in range(h):
                for x in range(w):
                    px.append((30 + x * 17 + y * 23 + (90 if (x + y + t) % 2 == 0 else 0)) & 0xFF)
            frames.append(px)
            # Cycle all five PNG scanline filter types (None, Sub, Up, Average, Paeth).
            write_png(d / f"vk_{t + 1:06d}.png", w, h, gray_rgb(px), filter_types=[0, 1, 2, 3, 4])

        ref_full = self.shimmer.measure_frames(frames, w, h)
        ref_roi = self.shimmer.measure_frames(frames, w, h, roi=(2, 1, 4, 4))
        with mock.patch.object(self.shimmer, "_np", None), mock.patch.object(self.shimmer, "_Image", None):
            py_full = self.shimmer.measure_dir(d)
            py_roi = self.shimmer.measure_dir(d, roi=(2, 1, 4, 4))
            for k in ("luma_mad", "oscillation_index", "edge_variance"):
                self.assertAlmostEqual(ref_full[k], py_full[k], places=3)
                self.assertAlmostEqual(ref_roi[k], py_roi[k], places=3)

            # Oversized decompressed IDAT payload must raise when decoding the full image (roi=None).
            bad_png = self.root / "oversized.png"
            write_png(bad_png, w, h, gray_rgb(frames[0]), extra_raw=b"\x00")
            with self.assertRaisesRegex(ValueError, "unexpected decompressed PNG size"):
                self.shimmer.read_png_luma(bad_png, roi=None)

    def test_cli_env_merge_and_dev_py_hook(self):
        w, h = 6, 6
        dir_a = self.root / "run_a"
        dir_b = self.root / "run_b"
        dir_c = self.root / "run_c"
        for d, hi in [(dir_a, 200), (dir_b, 204), (dir_c, 250)]:
            d.mkdir()
            for t in range(4):
                px = checkerboard(w, h, 40, hi, invert=(t % 2 == 1))
                write_png(d / f"vk_{t + 2:06d}.png", w, h, gray_rgb(px))
        write_presents_csv(dir_a / "presents.csv", [33.3, 33.4, 33.3, 33.3])
        write_presents_csv(dir_b / "presents.csv", [33.4, 33.3, 33.5, 33.4])
        # dir_c intentionally has no presents.csv to test asymmetric presents rejection.

        # Standalone analyze
        r = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), "analyze", str(dir_a), "--json"],
                           capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        data = json.loads(r.stdout)
        self.assertGreater(data["oscillation_index"], 100.0)

        # dev.py shimmer compare --aa (passing A/A)
        r_ok = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare",
                               str(dir_a), str(dir_b), "--aa", "--json"],
                              capture_output=True, text=True)
        self.assertEqual(r_ok.returncode, 0, r_ok.stderr)
        cmp_ok = json.loads(r_ok.stdout)
        self.assertTrue(cmp_ok["aa"]["ok"])
        self.assertTrue(cmp_ok["presents_parity"]["ok"])

        # Asymmetric presents.csv (dir_a has one, dir_c does not) or single --presents-a must exit 2.
        r_asym = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare",
                                 str(dir_a), str(dir_c), "--json"],
                                capture_output=True, text=True)
        self.assertEqual(r_asym.returncode, 2, r_asym.stderr)

        write_presents_csv(dir_c / "presents.csv", [33.3, 33.4, 33.3, 33.3])
        # Failing A/A >10% exits 1.
        r_bad = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare",
                                str(dir_a), str(dir_c), "--aa", "--json"],
                               capture_output=True, text=True)
        self.assertEqual(r_bad.returncode, 1, r_bad.stderr)

        # Guard blocks --moving --fps-cap 60, --moving --fps-cap 0, --moving --fps-cap 24, --fps-cap 24,
        # --fps-cap -1, --fps-cap 1001, --env HOS_FPS_MAX=0/24/1001, --moving --env HOS_FPS_MAX=120/1000,
        # and reserved capture-control keys in --env.
        for extra in (["--moving", "--fps-cap", "60"], ["--moving", "--fps-cap", "0"],
                      ["--moving", "--fps-cap", "24"], ["--fps-cap", "24"],
                      ["--fps-cap", "-1"], ["--fps-cap", "1001"],
                      ["--env", "HOS_FPS_MAX=0"], ["--env", "HOS_FPS_MAX=24"], ["--env", "HOS_FPS_MAX=1001"],
                      ["--moving", "--fps-cap", "30", "--env", "HOS_FPS_MAX=120"],
                      ["--moving", "--fps-cap", "30", "--env", "HOS_FPS_MAX=1000"],
                      ["--moving", "--fps-cap", "30", "--env", "HOS_NO_PACING=1"],
                      ["--moving", "--fps-cap", "30", "--env", "hos_no_pacing=true"],
                      ["--env", "RX_VK_SHOT_EVERY=1"], ["--env", "RX_VK_SHOT_FROM=1"],
                      ["--env", "RX_VK_SHOT_TO=60"], ["--env", "RX_VK_SHOTS=foo"],
                      ["--env", "RX_VK_SHOT_GO=foo"], ["--env", "HOS_PRESENT_TRACE=foo"],
                      ["--env", "HOS_ENV_FILE=foo"],
                      ["--runs", "0"], ["--frames", "2"], ["--warmup", "-1"]):
            r_block = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                                      *extra, "--dry-run"],
                                     capture_output=True, text=True)
            self.assertNotEqual(r_block.returncode, 0, f"expected failure for {extra}")

        # Stationary uncapped capture via --fps-cap 0 or --env HOS_FPS_MAX=1000 sets HOS_FPS_MAX=1000.
        for extra in (["--fps-cap", "0"], ["--env", "HOS_FPS_MAX=1000"]):
            r_uncap = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                                      *extra, "--dry-run"],
                                     capture_output=True, text=True)
            self.assertEqual(r_uncap.returncode, 0, r_uncap.stderr)
            plan_u = json.loads(r_uncap.stdout)
            self.assertEqual(plan_u["fps_cap"], 1000)
            self.assertEqual(plan_u["runs"][0]["env"]["HOS_FPS_MAX"], "1000")
            self.assertEqual(plan_u["runs"][0]["env"]["RX_VK_AUTO_PRESET"], "0")
            self.assertEqual(plan_u["runs"][0]["env"]["HOS_ENV_FILE"], plan_u["runs"][0]["env_file"])

        # --env LONGSHOT_SET preserves escaped commas intact (including trailing `\,`) and appends
        # SKIP_TITLE as a separate entry with explicit precedence.
        raw_set = r"mod/a:label=hello\, world,mod/b:note=skip_title_screen=0"
        r_allow = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                                  "--moving", "--fps-cap", "30",
                                  "--env", f"LONGSHOT_SET={raw_set}", "--dry-run"],
                                 capture_output=True, text=True)
        self.assertEqual(r_allow.returncode, 0, r_allow.stderr)
        plan = json.loads(r_allow.stdout)
        env0 = plan["runs"][0]["env"]
        self.assertEqual(env0["LONGSHOT_SET"], f"{raw_set},{self.shimmer.SKIP_TITLE}")
        self.assertEqual(env0["HOS_FPS_MAX"], "30")
        self.assertEqual(env0["RX_VK_AUTO_PRESET"], "0")
        self.assertIn("HOS_PRESENT_TRACE", env0)
        self.assertIn("HOS_ENV_FILE", env0)

        trailing_escaped = r"mod/a:label=hello\,"
        r_trail = subprocess.run([sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                                  "--moving", "--fps-cap", "30",
                                  "--env", f"LONGSHOT_SET={trailing_escaped}", "--dry-run"],
                                 capture_output=True, text=True)
        self.assertEqual(r_trail.returncode, 0, r_trail.stderr)
        plan_t = json.loads(r_trail.stdout)
        self.assertEqual(plan_t["runs"][0]["env"]["LONGSHOT_SET"], f"{trailing_escaped},{self.shimmer.SKIP_TITLE}")

        # Direct _merge_longshot_set edge cases matching run_set.rs's `\,`-only escape grammar.
        self.assertEqual(self.shimmer._merge_longshot_set(""), self.shimmer.SKIP_TITLE)
        self.assertEqual(self.shimmer._merge_longshot_set(" , , "), self.shimmer.SKIP_TITLE)
        self.assertEqual(
            self.shimmer._merge_longshot_set(r",mod/a:label=hello\,, "),
            f"{trailing_escaped},{self.shimmer.SKIP_TITLE}",
        )
        self.assertEqual(
            self.shimmer._merge_longshot_set(r"mod/a:path=C:\dir\\,"),
            rf"mod/a:path=C:\dir\\,,{self.shimmer.SKIP_TITLE}",
        )
        self.assertEqual(
            self.shimmer._merge_longshot_set("mod/a:path=C:\\dir\\"),
            f"mod/a:path=C:\\dir\\ ,{self.shimmer.SKIP_TITLE}",
        )

        # Stale PNGs in --out are refused by _check_clean_run_dir.
        with self.assertRaisesRegex(ValueError, "stale PNGs"):
            self.shimmer._check_clean_run_dir({
                "shots": str(dir_a),
                "go_file": str(self.root / "none.go"),
                "presents_csv": str(self.root / "none.csv"),
                "env_file": str(self.root / "none.env"),
            })

    def test_contiguous_sequence_and_complete_presents_coverage(self):
        w, h = 6, 6
        gap_dir = self.root / "gap_shots"
        gap_dir.mkdir()
        for idx in (10, 11, 13, 14):
            write_png(gap_dir / f"vk_{idx:06d}.png", w, h, gray_rgb([80] * (w * h)))
        with self.assertRaisesRegex(ValueError, "non-contiguous"):
            self.shimmer.measure_dir(gap_dir, require_contiguous=True)

        dup_dir = self.root / "dup_shots"
        dup_dir.mkdir()
        for name in ("a_000010.png", "b_000010.png", "a_000011.png", "a_000012.png"):
            write_png(dup_dir / name, w, h, gray_rgb([80] * (w * h)))
        with self.assertRaisesRegex(ValueError, "duplicate"):
            self.shimmer.measure_dir(dup_dir, require_contiguous=True)

        good_dir = self.root / "good_shots"
        good_dir.mkdir()
        for idx in (10, 11, 12, 13):
            write_png(good_dir / f"vk_{idx:06d}.png", w, h, gray_rgb([80] * (w * h)))
        # Partial capture (fewer than requested) and extra frames (more than requested) are both rejected.
        with self.assertRaisesRegex(ValueError, "expected 6"):
            self.shimmer.measure_dir(good_dir, require_contiguous=True, expected_frames=6)
        with self.assertRaisesRegex(ValueError, "expected 3"):
            self.shimmer.measure_dir(good_dir, require_contiguous=True, expected_frames=3)
        res = self.shimmer.measure_dir(good_dir, require_contiguous=True, expected_frames=4)
        self.assertEqual(res["frame_range"], [10, 13])

        # Incomplete presents.csv (missing frame 12 inside 10..13) is rejected when require_complete=True.
        inc_csv = self.root / "incomplete.csv"
        inc_csv.write_text(
            "frame,return_ns,interval_ns\n10,1000000000,33300000\n11,1033300000,33300000\n13,1099900000,33300000\n",
            encoding="utf-8",
        )
        with self.assertRaisesRegex(ValueError, "incomplete present trace"):
            self.shimmer.read_present_intervals_ms(inc_csv, frame_range=(10, 13), require_complete=True)

    def test_compare_rejects_incompatible_captures(self):
        # Two static captures with different dimensions or lengths must NOT pass --aa.
        d1 = self.root / "cmp_6x6_4"
        d2 = self.root / "cmp_8x6_4"
        d3 = self.root / "cmp_6x6_5"
        d4 = self.root / "cmp_6x6_gap"
        for d, w, h, idxs in (
            (d1, 6, 6, [10, 11, 12, 13]),
            (d2, 8, 6, [10, 11, 12, 13]),
            (d3, 6, 6, [10, 11, 12, 13, 14]),
            (d4, 6, 6, [10, 11, 13, 14]),
        ):
            d.mkdir()
            for idx in idxs:
                write_png(d / f"vk_{idx:06d}.png", w, h, gray_rgb([100] * (w * h)))

        for other, msg in ((d2, "dimensions"), (d3, "frame count"), (d4, "non-contiguous")):
            r = subprocess.run([sys.executable, "-I", "-B", str(SCRIPT), "compare",
                                str(d1), str(other), "--aa", "--json"],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 2, f"expected exit 2 for {msg}: {r.stdout} {r.stderr}")
            self.assertIn(msg, r.stderr)

        m1 = self.shimmer.measure_dir(d1, roi=(0, 0, 4, 4), require_contiguous=True)
        m2 = self.shimmer.measure_dir(d1, roi=(1, 0, 4, 4), require_contiguous=True)
        with self.assertRaisesRegex(ValueError, "ROI"):
            self.shimmer.validate_comparable_captures(m1, m2)

    def test_capture_uses_timing_queue_and_empty_env_file(self):
        # Runtime dir has a stray longshot_env.txt; capture must still pass an empty HOS_ENV_FILE and --mode timing.
        scripts_dir = str(ROOT / "scripts")
        if scripts_dir not in sys.path:
            sys.path.insert(0, scripts_dir)
        import longshot_bridge
        from devtools import gametests

        rt = self.root / "fake_rt"
        exe = Path(gametests.longshot_exe(str(rt)))
        exe.parent.mkdir(parents=True, exist_ok=True)
        exe.write_bytes(b"")
        (rt / "longshot_env.txt").write_text("RX_VK_SHOT_FROM=1\nRX_VK_SHOT_TO=5\n", encoding="utf-8")
        out_dir = self.root / "cap_out"

        captured_calls = []

        class FakeBridge:
            def __init__(self, run_env, extra_frames):
                self.run_env = run_env
                self.extra_frames = extra_frames
                self.closed = False

            def request(self, op, **kwargs):
                if op == "wait" and kwargs.get("event") == "present" and Path(self.run_env["RX_VK_SHOT_GO"]).exists():
                    shots = Path(self.run_env["RX_VK_SHOTS"])
                    n = 4 + self.extra_frames
                    for idx in range(10, 10 + n):
                        write_png(shots / f"vk_{idx:06d}.png", 6, 6, gray_rgb([100] * 36))
                    write_presents_csv(Path(self.run_env["HOS_PRESENT_TRACE"]), [33.3] * (10 + n), start_frame=1)
                return {"ok": True}

            def close(self):
                self.closed = True

        class FakeSession:
            def __init__(self, run_env, extra_frames):
                self.run_env = run_env
                self.extra_frames = extra_frames
                self.bridge = None

            def connect(self):
                self.bridge = FakeBridge(self.run_env, self.extra_frames)
                return self.bridge

            def stop(self, **kwargs):
                pass

        extra_holder = [3]

        def fake_start(runtime, **kwargs):
            captured_calls.append(kwargs)
            env_file = Path(kwargs["env"]["HOS_ENV_FILE"])
            self.assertTrue(env_file.is_file())
            self.assertEqual(env_file.read_text(encoding="utf-8"), "")
            return FakeSession(kwargs["env"], extra_holder[0])

        # Gate-pad trimming: frames + 3 raw shots trim cleanly to exact 4 contiguous shots.
        args_list = [
            "capture", "--runtime", str(rt), "--out", str(out_dir),
            "--frames", "4", "--warmup", "0", "--runs", "1", "--fps-cap", "0",
        ]
        with mock.patch.object(longshot_bridge, "start_session", side_effect=fake_start):
            rc = self.shimmer.main(args_list)
        self.assertEqual(rc, 0)
        self.assertEqual(len(captured_calls), 1)
        wrapper = captured_calls[0]["wrapper"]
        self.assertIn("--mode", wrapper)
        self.assertEqual(wrapper[wrapper.index("--mode") + 1], "timing")
        self.assertEqual(captured_calls[0]["env"]["HOS_FPS_MAX"], "1000")
        kept = self.shimmer.list_frame_pngs(out_dir / "run_1" / "shots")
        self.assertEqual([self.shimmer._frame_number(p) for p in kept], [10, 11, 12, 13])

        # Partial capture (< requested frames) and > max_extra excess frames both fail with exit 2.
        for bad_extra, sub in ((-1, "cap_partial"), (self.shimmer.CAPTURE_MAX_EXTRA + 1, "cap_excess")):
            extra_holder[0] = bad_extra
            bad_args = [
                "capture", "--runtime", str(rt), "--out", str(self.root / sub),
                "--frames", "4", "--warmup", "0", "--runs", "1", "--fps-cap", "0",
            ]
            with mock.patch.object(longshot_bridge, "start_session", side_effect=fake_start), \
                 mock.patch.object(self.shimmer, "PUBLISH_WAIT_TIMEOUT", 0.15):
                self.assertEqual(self.shimmer.main(bad_args), 2)

        # Direct finalize_capture_window rejects gaps in raw shots before trimming.
        gap_raw = self.root / "gap_raw"
        gap_raw.mkdir()
        for idx in (10, 11, 13, 14, 15):
            write_png(gap_raw / f"vk_{idx:06d}.png", 6, 6, gray_rgb([100] * 36))
        with self.assertRaisesRegex(ValueError, "non-contiguous"):
            self.shimmer.finalize_capture_window(gap_raw, expected_frames=4)

    def test_env_guard_case_insensitive(self):
        # Lowercase and mixed-case --env keys must not bypass reserved capture keys or HOS_FPS_MAX guards.
        for extra in (
            ["--env", "rx_vk_shots=foo"],
            ["--env", "Rx_Vk_Shot_Go=bar"],
            ["--env", "hos_env_file=baz"],
            ["--env", "Hos_Present_Trace=qux"],
            ["--env", "hos_fps_max=24"],
            ["--env", "Hos_Fps_Max=1001"],
            ["--moving", "--fps-cap", "30", "--env", "hos_fps_max=120"],
        ):
            r_block = subprocess.run(
                [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture", *extra, "--dry-run"],
                capture_output=True, text=True,
            )
            self.assertNotEqual(r_block.returncode, 0, f"expected case-insensitive rejection for {extra}")

        # Lowercase/mixed-case longshot_set and hos_fps_max normalize onto the canonical uppercase keys.
        r_ok = subprocess.run(
            [
                sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                "--env", "longshot_set=mod/a:flag=1", "--env", "Hos_Fps_Max=1000", "--dry-run",
            ],
            capture_output=True, text=True,
        )
        self.assertEqual(r_ok.returncode, 0, r_ok.stderr)
        plan = json.loads(r_ok.stdout)
        env0 = plan["runs"][0]["env"]
        self.assertEqual(plan["fps_cap"], 1000)
        self.assertEqual(env0["HOS_FPS_MAX"], "1000")
        self.assertNotIn("Hos_Fps_Max", env0)
        self.assertEqual(env0["LONGSHOT_SET"], f"mod/a:flag=1,{self.shimmer.SKIP_TITLE}")
        self.assertNotIn("longshot_set", env0)

    def test_lazy_backend_import_and_wrapper(self):
        # Importing devtools.shimmer must not eagerly import numpy or PIL (keeps dev.py startup fast).
        probe = (
            "import sys; sys.path.append(sys.argv[1]); "
            "from devtools import shimmer; "
            "assert 'numpy' not in sys.modules and 'PIL' not in sys.modules, "
            "('numpy' in sys.modules, 'PIL' in sys.modules)"
        )
        r = subprocess.run(
            [sys.executable, "-I", "-B", "-c", probe, str(ROOT / "scripts")],
            capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 0, r.stderr)

        # Standalone scripts/shimmer.py wrapper still works.
        r_wrap = subprocess.run(
            [sys.executable, "-I", "-B", str(WRAPPER_SCRIPT), "--help"],
            capture_output=True, text=True,
        )
        self.assertEqual(r_wrap.returncode, 0, r_wrap.stderr)
        self.assertIn("analyze", r_wrap.stdout)
        self.assertIn("compare", r_wrap.stdout)
        self.assertIn("capture", r_wrap.stdout)

    def test_compare_requires_frame_column_and_complete_coverage(self):
        w, h = 6, 6
        dir_a = self.root / "f1_a"
        dir_b = self.root / "f1_b"
        for d in (dir_a, dir_b):
            d.mkdir()
            for idx in (10, 11, 12, 13):
                write_png(d / f"vk_{idx:06d}.png", w, h, gray_rgb([100] * (w * h)))
        # Trace A is missing frame 12; trace B lacks the frame column entirely.
        (dir_a / "presents.csv").write_text(
            "frame,return_ns,interval_ns\n"
            "10,1000000000,33300000\n"
            "11,1033300000,33300000\n"
            "13,1099900000,33300000\n",
            encoding="utf-8",
        )
        (dir_b / "presents.csv").write_text(
            "return_ns,interval_ns\n"
            "1000000000,33300000\n"
            "1033300000,33300000\n"
            "1066600000,33300000\n",
            encoding="utf-8",
        )
        r = subprocess.run(
            [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare", str(dir_a), str(dir_b), "--json"],
            capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 2, f"expected exit 2 when trace lacks frame/coverage: {r.stdout} {r.stderr}")

        # Even when trace A is complete, trace B missing the frame column must still fail.
        (dir_a / "presents.csv").write_text(
            "frame,return_ns,interval_ns\n"
            "10,1000000000,33300000\n"
            "11,1033300000,33300000\n"
            "12,1066600000,33300000\n"
            "13,1099900000,33300000\n",
            encoding="utf-8",
        )
        r2 = subprocess.run(
            [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare", str(dir_a), str(dir_b), "--json"],
            capture_output=True, text=True,
        )
        self.assertEqual(r2.returncode, 2, f"expected exit 2 when trace B lacks frame column: {r2.stdout} {r2.stderr}")
        self.assertIn("missing frame column", r2.stderr)

    def test_rejects_non_finite_and_out_of_range_limits(self):
        m_a = {"luma_mad": 10.0, "oscillation_index": 8.0, "edge_variance": 200.0}
        m_b = {"luma_mad": 20.0, "oscillation_index": 16.0, "edge_variance": 400.0}
        for bad in (float("nan"), float("inf"), float("-inf"), 0.0, -0.1, 1.5):
            with self.assertRaises(ValueError):
                self.shimmer.check_aa_repeatability(m_a, m_b, max_rel_diff=bad)

        csv_a = self.root / "lim_a.csv"
        write_presents_csv(csv_a, [33.3, 33.4, 33.3])
        for bad in (float("nan"), float("inf"), float("-inf"), 0.0, -0.1, 1.5):
            with self.assertRaises(ValueError):
                self.shimmer.check_presents_parity(csv_a, csv_a, max_rel_diff=bad)

        w, h = 6, 6
        dir_a = self.root / "lim_dir_a"
        dir_b = self.root / "lim_dir_b"
        for d, hi in ((dir_a, 200), (dir_b, 250)):
            d.mkdir()
            for t in range(4):
                write_png(d / f"vk_{t + 10:06d}.png", w, h, gray_rgb(checkerboard(w, h, 40, hi, invert=(t % 2 == 1))))
        for flag in ("--max-aa-diff", "--max-step-diff"):
            for val in ("nan", "inf", "-inf", "0", "-0.1", "1.5"):
                rc_cmp = subprocess.run(
                    [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "compare",
                     str(dir_a), str(dir_b), "--aa", flag, val, "--json"],
                    capture_output=True, text=True,
                )
                self.assertEqual(rc_cmp.returncode, 2, f"compare accepted {flag} {val}: {rc_cmp.stdout}")
                rc_cap = subprocess.run(
                    [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                     flag, val, "--dry-run"],
                    capture_output=True, text=True,
                )
                self.assertEqual(rc_cap.returncode, 2, f"capture accepted {flag} {val}: {rc_cap.stdout}")

    def test_capture_validates_save_name_before_output_path(self):
        for bad_save in ("../escape", "a/b", "a\\b", "BadSave", "", "no-such-repo-save-xyz"):
            r = subprocess.run(
                [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture",
                 "--save", bad_save, "--dry-run"],
                capture_output=True, text=True,
            )
            self.assertEqual(r.returncode, 2, f"expected exit 2 for --save {bad_save!r}: {r.stdout}")

        # F7: non-dry-run capture must reject invalid or unknown saves (including when repo_save_names() is empty)
        # before deriving or creating any output directory or empty.env.
        scripts_dir = str(ROOT / "scripts")
        if scripts_dir not in sys.path:
            sys.path.insert(0, scripts_dir)
        import longshot_bridge
        from devtools import common

        fake_runs = self.root / "f7_runs"
        fake_runs.mkdir()
        err_buf = io.StringIO()
        with mock.patch.object(common, "dev_path", return_value=str(fake_runs)), \
             mock.patch.object(sys, "stderr", err_buf):
            rc_bad = self.shimmer.main(["capture", "--save", "../escape", "--runs", "1"])
        self.assertEqual(rc_bad, 2)
        self.assertIn("invalid --save", err_buf.getvalue())
        self.assertEqual(list(fake_runs.iterdir()), [], "invalid --save must not create output dirs")

        out_empty = self.root / "f7_empty_saves_out"
        err_buf2 = io.StringIO()
        with mock.patch.object(longshot_bridge, "repo_save_names", return_value=[]), \
             mock.patch.object(sys, "stderr", err_buf2):
            rc_empty = self.shimmer.main([
                "capture", "--save", "kokiri-start", "--out", str(out_empty), "--runs", "1", "--dry-run",
            ])
        self.assertEqual(rc_empty, 2, "must reject --save when repo_save_names() is empty")
        self.assertIn("invalid --save", err_buf2.getvalue())
        self.assertFalse(out_empty.exists(), "rejected --save must not create --out directory")

        # F4: mixed-case duplicate --env keys must honor exact CLI argument order (not dict first-insertion order),
        # match C env_value_off whitespace rules, and reject Python underscore int literals in HOS_FPS_MAX.
        for bad_args in (
            ["capture", "--moving", "--fps-cap", "30",
             "--env", "HOS_NO_PACING=1", "--env", "hos_no_pacing=0", "--env", "HOS_NO_PACING=1", "--dry-run"],
            ["capture", "--moving", "--fps-cap", "30",
             "--env", "HOS_FPS_MAX=120", "--env", "hos_fps_max=30", "--env", "HOS_FPS_MAX=120", "--dry-run"],
            ["capture", "--moving", "--fps-cap", "30", "--env", "HOS_NO_PACING=\n0", "--dry-run"],
            ["capture", "--moving", "--fps-cap", "30", "--env", "HOS_FPS_MAX=3_0", "--dry-run"],
        ):
            err_f4 = io.StringIO()
            with mock.patch.object(sys, "stderr", err_f4):
                rc_f4 = self.shimmer.main(bad_args)
            self.assertEqual(rc_f4, 2, f"expected exit 2 for {bad_args}: {err_f4.getvalue()}")

        # Moving capture allows explicit HOS_NO_PACING=0 (including after an earlier =1), stationary allows =1.
        for extra in (["--moving", "--fps-cap", "30", "--env", "HOS_NO_PACING=0"],
                      ["--moving", "--fps-cap", "30", "--env", "HOS_NO_PACING=1", "--env", "hos_no_pacing=0"],
                      ["--fps-cap", "0", "--env", "HOS_NO_PACING=1"]):
            r_ok = subprocess.run(
                [sys.executable, "-I", "-B", str(DEV_SCRIPT), "shimmer", "capture", *extra, "--dry-run"],
                capture_output=True, text=True,
            )
            self.assertEqual(r_ok.returncode, 0, f"expected exit 0 for {extra}: {r_ok.stderr}")

    def test_capture_waits_for_async_png_publication_and_reports_phase_errors(self):
        scripts_dir = str(ROOT / "scripts")
        if scripts_dir not in sys.path:
            sys.path.insert(0, scripts_dir)
        import longshot_bridge
        from devtools import gametests

        rt = self.root / "fake_rt_f56"
        exe = Path(gametests.longshot_exe(str(rt)))
        exe.parent.mkdir(parents=True, exist_ok=True)
        exe.write_bytes(b"")

        # F5: PNGs published asynchronously by a background writer thread after the 15-frame drain wait.
        out_async = self.root / "cap_async"
        stopped_before_publish = [False]

        class AsyncBridge:
            def __init__(self, run_env):
                self.run_env = run_env
                self.writer = None

            def request(self, op, **kwargs):
                if op == "wait" and kwargs.get("event") == "present" and kwargs.get("frames") == 15:
                    shots = Path(self.run_env["RX_VK_SHOTS"])
                    trace = Path(self.run_env["HOS_PRESENT_TRACE"])
                    write_presents_csv(trace, [33.3] * 14, start_frame=1)

                    def publish_later():
                        time.sleep(0.15)
                        for idx in range(10, 14):
                            target = shots / f"vk_{idx:06d}.png"
                            tmp = shots / f".vk_{idx:06d}.png.tmp"
                            write_png(tmp, 6, 6, gray_rgb([100] * 36))
                            tmp.replace(target)

                    self.writer = threading.Thread(target=publish_later, daemon=True)
                    self.writer.start()
                return {"ok": True}

            def close(self):
                pass

        class AsyncSession:
            def __init__(self, run_env):
                self.run_env = run_env

            def connect(self):
                return AsyncBridge(self.run_env)

            def stop(self, **kwargs):
                if len(self.shimmer_list(Path(self.run_env["RX_VK_SHOTS"]))) < 4:
                    stopped_before_publish[0] = True

            shimmer_list = staticmethod(self.shimmer.list_frame_pngs)

        with mock.patch.object(
            longshot_bridge, "start_session", side_effect=lambda _rt, **kw: AsyncSession(kw["env"]),
        ):
            rc = self.shimmer.main([
                "capture", "--runtime", str(rt), "--out", str(out_async),
                "--frames", "4", "--warmup", "0", "--runs", "1", "--fps-cap", "0",
            ])
        self.assertEqual(rc, 0)
        self.assertFalse(stopped_before_publish[0], "session.stop() ran before PNGs were published")

        # F6: start_session raising longshot_bridge.Failed reports run and launch phase without traceback.
        err_buf = io.StringIO()
        with mock.patch.object(
            longshot_bridge, "start_session", side_effect=longshot_bridge.Failed("no such save", 2),
        ), mock.patch.object(sys, "stderr", err_buf):
            rc_launch = self.shimmer.main([
                "capture", "--runtime", str(rt), "--out", str(self.root / "cap_fail_launch"),
                "--frames", "4", "--warmup", "0", "--runs", "1", "--fps-cap", "0",
            ])
        self.assertEqual(rc_launch, 2)
        self.assertIn("run 1", err_buf.getvalue())
        self.assertIn("launch", err_buf.getvalue())

        # F6: stop failure in finally must not hide the original wait_in_play failure.
        class FailingBridge:
            def request(self, op, **kwargs):
                if op == "wait" and kwargs.get("event") == "in_play":
                    raise longshot_bridge.Failed("timed out waiting for in_play", 1)
                return {"ok": True}

            def close(self):
                pass

        class FailingStopSession:
            def connect(self):
                return FailingBridge()

            def stop(self, **kwargs):
                raise longshot_bridge.Failed("stop failed", 1)

        err_buf2 = io.StringIO()
        with mock.patch.object(
            longshot_bridge, "start_session", return_value=FailingStopSession(),
        ), mock.patch.object(sys, "stderr", err_buf2):
            rc_play = self.shimmer.main([
                "capture", "--runtime", str(rt), "--out", str(self.root / "cap_fail_play"),
                "--frames", "4", "--warmup", "0", "--runs", "1", "--fps-cap", "0",
            ])
        self.assertEqual(rc_play, 2)
        self.assertIn("wait_in_play", err_buf2.getvalue())
        self.assertIn("timed out waiting for in_play", err_buf2.getvalue())


if __name__ == "__main__":
    unittest.main()
