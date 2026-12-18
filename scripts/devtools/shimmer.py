"""Temporal-shimmer & upscaler visual-regression harness (`scripts/devtools/shimmer.py` / `dev.py shimmer`).

Pure Python standard library (with optional Pillow/NumPy acceleration); Linux and Windows.
Without NumPy, the pure-Python Laplacian on 1280x720 x 60 frames takes minutes; install
NumPy+Pillow or pass `--roi x,y,w,h` to scope analysis to a smaller crop.

    python -I -X utf8 scripts/shimmer.py analyze DIR [--roi x,y,w,h] [--json]
    python -I -X utf8 scripts/shimmer.py compare DIR_A DIR_B [--roi x,y,w,h]
        [--presents-a CSV] [--presents-b CSV] [--aa] [--max-aa-diff 0.10] [--max-step-diff 0.10] [--json]
    python -I -X utf8 scripts/shimmer.py capture [--runtime DIR] [--save NAME] [--frames 60] [--warmup 60]
        [--runs 2] [--fps-cap 30] [--moving] [--roi x,y,w,h] [--env K=V ...] [--window] [--dry-run]

Metrics (ROI-scoped Rec.709 luma, [0..255]):
  - luma_mad:          mean absolute frame-to-frame luma difference.
  - oscillation_index: 3-frame sign-flip magnitude min(|d1|, |d2|) where d1*d2 < 0
                       (rejects per-pixel monotonic changes; can respond to moving edges).
  - edge_variance:     mean per-pixel temporal variance of the signed 4-neighbour Laplacian response.

860M readback-skew guard:
  Consecutive frame capture via RX_VK_SHOT_GO (with RX_VK_SHOT_EVERY=999999 suppressing warmup shots)
  adds +11-16 ms/frame readback stalls on iGPUs, skewing camera-pan step sizes across upscalers.
  Moving-camera captures therefore require --fps-cap <= 30 with pacing enabled; stationary captures
  are always allowed.
"""
import argparse
from array import array
import csv
import json
import math
import os
from pathlib import Path
import re
import statistics
import struct
import sys
import time
import zlib

PNG_SIG = b"\x89PNG\r\n\x1a\n"
FRAME_NUM_RE = re.compile(r"(\d+)")
AA_METRICS = ("luma_mad", "oscillation_index", "edge_variance")
MIN_HOST_FPS_CAP = 30
MAX_MOVING_FPS_CAP = 30
UNCAPPED_FPS_MAX = 1000
CAPTURE_GATE_PAD = 4
CAPTURE_MAX_EXTRA = 16
PUBLISH_WAIT_TIMEOUT = 30.0
PUBLISH_POLL_INTERVAL = 0.05
SKIP_TITLE = "system/skip-title:skip_title_screen=1"

_UNSET = object()
_np = _UNSET
_Image = _UNSET


def _fast_backends():
    """Import numpy and PIL.Image lazily so importing dev.py/shimmer pays zero startup cost."""
    global _np, _Image
    if _np is _UNSET or _Image is _UNSET:
        try:
            import numpy as np
            from PIL import Image
        except ImportError:
            np = None
            Image = None
        if _np is _UNSET:
            _np = np
        if _Image is _UNSET:
            _Image = Image
    return _np, _Image


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _validate_roi(width: int, height: int, roi: tuple[int, int, int, int]) -> tuple[int, int, int, int]:
    x, y, w, h = roi
    if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > width or y + h > height:
        raise ValueError(f"ROI {roi} out of bounds for {width}x{height}")
    return x, y, w, h


def _read_png_luma_pil(path: Path, roi: tuple[int, int, int, int] | None):
    np, image = _fast_backends()
    with image.open(path) as im:
        width, height = im.size
        if roi is not None:
            x, y, w, h = _validate_roi(width, height, roi)
            im = im.crop((x, y, x + w, y + h))
        else:
            w, h = width, height
        if im.mode == "L":
            arr = np.asarray(im, dtype=np.float32)
        else:
            rgb = np.asarray(im.convert("RGB"), dtype=np.float32)
            arr = rgb[..., 0] * 0.2126 + rgb[..., 1] * 0.7152 + rgb[..., 2] * 0.0722
        return width, height, w, h, arr


def read_png_luma(path: Path, roi: tuple[int, int, int, int] | None = None):
    """Decode an 8-bit non-interlaced PNG (Gray/RGB/RGBA) to (full_w, full_h, w, h, luma_array)."""
    np, image = _fast_backends()
    if np is not None and image is not None:
        return _read_png_luma_pil(Path(path), roi)

    data = Path(path).read_bytes()
    if len(data) < 33 or data[:8] != PNG_SIG:
        raise ValueError(f"{path}: not a PNG file")
    pos = 8
    width = height = bit_depth = color_type = interlace = -1
    idat = bytearray()
    while pos + 8 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, pos)
        pos += 8
        if pos + length + 4 > len(data):
            raise ValueError(f"{path}: truncated PNG chunk {kind!r}")
        payload = data[pos:pos + length]
        pos += length + 4
        if kind == b"IHDR":
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack(">IIBBBBB", payload)
            if comp != 0 or filt != 0 or interlace != 0:
                raise ValueError(f"{path}: unsupported PNG compression/filter/interlace")
        elif kind == b"IDAT":
            idat.extend(payload)
        elif kind == b"IEND":
            break
    if width <= 0 or height <= 0 or bit_depth != 8 or color_type not in (0, 2, 6):
        raise ValueError(f"{path}: unsupported PNG format ({width}x{height} depth={bit_depth} type={color_type})")

    if roi is not None:
        rx, ry, rw, rh = _validate_roi(width, height, roi)
    else:
        rx, ry, rw, rh = 0, 0, width, height

    bpp = {0: 1, 2: 3, 6: 4}[color_type]
    stride = width * bpp
    y_end = ry + rh
    needed = y_end * (stride + 1)
    # Stop decompressing once past the ROI's last scanline (saves work on cropped captures).
    # Request one extra byte when decoding the full image so oversized deflate payloads are caught.
    decomp = zlib.decompressobj()
    max_read = needed + 1 if y_end == height else needed
    raw = decomp.decompress(bytes(idat), max_read)
    if len(raw) < max_read:
        raw += decomp.flush()
    if len(raw) < needed or (y_end == height and len(raw) != height * (stride + 1)):
        raise ValueError(f"{path}: unexpected decompressed PNG size {len(raw)}")

    x0_b = rx * bpp
    x1_b = (rx + rw) * bpp
    prev = bytearray(stride)
    luma = array("f")
    idx = 0
    for y in range(y_end):
        ftype = raw[idx]
        idx += 1
        row_slice = raw[idx:idx + stride]
        idx += stride
        if ftype == 0:
            row = row_slice
        else:
            buf = bytearray(row_slice)
            if ftype == 1:
                for i in range(bpp, stride):
                    buf[i] = (buf[i] + buf[i - bpp]) & 0xFF
            elif ftype == 2:
                for i in range(stride):
                    buf[i] = (buf[i] + prev[i]) & 0xFF
            elif ftype == 3:
                for i in range(stride):
                    left = buf[i - bpp] if i >= bpp else 0
                    buf[i] = (buf[i] + ((left + prev[i]) >> 1)) & 0xFF
            elif ftype == 4:
                for i in range(stride):
                    a = buf[i - bpp] if i >= bpp else 0
                    b = prev[i]
                    c = prev[i - bpp] if i >= bpp else 0
                    buf[i] = (buf[i] + _paeth(a, b, c)) & 0xFF
            else:
                raise ValueError(f"{path}: unsupported PNG filter {ftype}")
            row = buf
        prev = row
        if y < ry:
            continue
        sub = row[x0_b:x1_b]
        if bpp == 1:
            luma.extend(sub)
        else:
            r_b = sub[0::bpp]
            g_b = sub[1::bpp]
            b_b = sub[2::bpp]
            luma.extend(0.2126 * r + 0.7152 * g + 0.0722 * b for r, g, b in zip(r_b, g_b, b_b))
    return width, height, rw, rh, luma


def parse_roi(text: str | None) -> tuple[int, int, int, int] | None:
    if not text:
        return None
    parts = [p.strip() for p in text.split(",")]
    if len(parts) != 4:
        raise ValueError(f"ROI must be x,y,w,h; got {text!r}")
    x, y, w, h = (int(p) for p in parts)
    if x < 0 or y < 0 or w <= 0 or h <= 0:
        raise ValueError(f"ROI x,y must be >= 0 and w,h > 0; got {(x, y, w, h)}")
    return (x, y, w, h)


def crop_luma(frame, width: int, height: int, roi: tuple[int, int, int, int]) -> array:
    x, y, w, h = _validate_roi(width, height, roi)
    out = array("f")
    for row in range(y, y + h):
        start = row * width + x
        out.extend(frame[start:start + w])
    return out


class _ShimmerAccumulator:
    """Streaming 3-frame sliding-window accumulator for luma_mad, oscillation_index, and edge_variance."""

    def __init__(self, width: int, height: int):
        self.width = width
        self.height = height
        self.n_px = width * height
        self.n_frames = 0
        self.mad_sum = 0.0
        self.osc_sum = 0.0
        self.prev2 = None
        self.prev1 = None
        self.has_lap = width >= 3 and height >= 3
        self.use_np = False
        self.lap_sum = None
        self.lap_sq = None

    def _init_lap(self, use_np: bool) -> None:
        self.use_np = use_np
        if not self.has_lap:
            return
        if use_np:
            np, _ = _fast_backends()
            shape = (self.height - 2, self.width - 2)
            self.lap_sum = np.zeros(shape, dtype=np.float64)
            self.lap_sq = np.zeros(shape, dtype=np.float64)
        else:
            n_int = (self.width - 2) * (self.height - 2)
            self.lap_sum = array("d", [0.0]) * n_int
            self.lap_sq = array("d", [0.0]) * n_int

    def add(self, frame) -> None:
        np, _ = _fast_backends()
        is_np = np is not None and isinstance(frame, np.ndarray)
        if self.n_frames == 0:
            self._init_lap(is_np)
        if is_np:
            f = frame
            if self.prev1 is not None:
                self.mad_sum += float(np.abs(f - self.prev1).sum(dtype=np.float64))
            if self.prev2 is not None:
                d1 = self.prev1 - self.prev2
                d2 = f - self.prev1
                flip = (d1 * d2) < 0.0
                if np.any(flip):
                    self.osc_sum += float(np.minimum(np.abs(d1[flip]), np.abs(d2[flip])).sum(dtype=np.float64))
            if self.has_lap:
                lap = (4.0 * f[1:-1, 1:-1] - f[1:-1, :-2] - f[1:-1, 2:]
                       - f[:-2, 1:-1] - f[2:, 1:-1]).astype(np.float64)
                self.lap_sum += lap
                self.lap_sq += lap * lap
            self.prev2, self.prev1 = self.prev1, f
        else:
            f = frame if isinstance(frame, array) else array("f", frame)
            if self.prev1 is not None:
                self.mad_sum += sum(abs(b - a) for a, b in zip(self.prev1, f))
            if self.prev2 is not None:
                osc = 0.0
                for p, c, n in zip(self.prev2, self.prev1, f):
                    d1 = c - p
                    d2 = n - c
                    if d1 * d2 < 0.0:
                        a1, a2 = abs(d1), abs(d2)
                        osc += a1 if a1 < a2 else a2
                self.osc_sum += osc
            if self.has_lap:
                w = self.width
                ls = self.lap_sum
                lsq = self.lap_sq
                k = 0
                for y in range(1, self.height - 1):
                    row_off = y * w
                    for x in range(1, w - 1):
                        idx = row_off + x
                        lap = 4.0 * f[idx] - f[idx - 1] - f[idx + 1] - f[idx - w] - f[idx + w]
                        ls[k] += lap
                        lsq[k] += lap * lap
                        k += 1
            self.prev2, self.prev1 = self.prev1, f
        self.n_frames += 1

    def finish(self, roi: tuple[int, int, int, int] | None = None) -> dict:
        if self.n_frames < 3:
            raise ValueError(f"need at least 3 frames for shimmer analysis; got {self.n_frames}")
        luma_mad = self.mad_sum / ((self.n_frames - 1) * self.n_px)
        oscillation_index = self.osc_sum / ((self.n_frames - 2) * self.n_px)
        if self.has_lap:
            if self.use_np:
                np, _ = _fast_backends()
                mean = self.lap_sum / self.n_frames
                var = np.maximum(self.lap_sq / self.n_frames - mean * mean, 0.0)
                edge_variance = float(var.mean())
            else:
                n = self.n_frames
                var_sum = 0.0
                for s, sq in zip(self.lap_sum, self.lap_sq):
                    mean = s / n
                    var = sq / n - mean * mean
                    if var > 0.0:
                        var_sum += var
                edge_variance = var_sum / len(self.lap_sum)
        else:
            edge_variance = 0.0
        return {
            "frames": self.n_frames,
            "width": self.width,
            "height": self.height,
            "roi": list(roi) if roi is not None else None,
            "luma_mad": luma_mad,
            "oscillation_index": oscillation_index,
            "edge_variance": edge_variance,
        }


def measure_frames(frames, width: int, height: int,
                   roi: tuple[int, int, int, int] | None = None) -> dict:
    """Compute ROI-scoped luma_mad, 3-frame sign-flip oscillation_index, and Laplacian edge_variance."""
    if len(frames) < 3:
        raise ValueError(f"need at least 3 frames for shimmer analysis; got {len(frames)}")
    expected = width * height
    rw, rh = (roi[2], roi[3]) if roi is not None else (width, height)
    if roi is not None:
        _validate_roi(width, height, roi)
    acc = _ShimmerAccumulator(rw, rh)
    for i, f in enumerate(frames):
        if len(f) != expected:
            raise ValueError(f"frame {i} has {len(f)} pixels, expected {expected}")
        acc.add(crop_luma(f, width, height, roi) if roi is not None else f)
    return acc.finish(roi=roi)


def _frame_number(path: Path) -> int | None:
    m = FRAME_NUM_RE.findall(path.stem)
    return int(m[-1]) if m else None


def _frame_sort_key(path: Path) -> tuple[int, str]:
    num = _frame_number(path)
    return (num if num is not None else -1, path.name)


def list_frame_pngs(directory: Path) -> list[Path]:
    d = Path(directory)
    if not d.is_dir():
        raise ValueError(f"not a directory: {d}")
    pngs = [p for p in d.iterdir() if p.is_file() and p.suffix.lower() == ".png" and "_made" not in p.stem]
    return sorted(pngs, key=_frame_sort_key)


def validate_frame_sequence(pngs: list[Path], directory: Path | str = "",
                            expected_frames: int | None = None) -> tuple[int, int]:
    """Verify PNG filenames form a complete, duplicate-free, consecutive frame sequence."""
    label = f"{directory}: " if directory else ""
    if len(pngs) < 3:
        raise ValueError(f"{label}need at least 3 PNG frames; found {len(pngs)}")
    nums: list[int] = []
    for p in pngs:
        num = _frame_number(p)
        if num is None:
            raise ValueError(f"{label}{p.name} has no frame number")
        nums.append(num)
    if expected_frames is not None and len(nums) != expected_frames:
        raise ValueError(f"{label}expected {expected_frames} frames, got {len(nums)}")
    seen: set[int] = set()
    for num in nums:
        if num in seen:
            raise ValueError(f"{label}duplicate frame number {num}")
        seen.add(num)
    for prev, curr in zip(nums, nums[1:]):
        if curr != prev + 1:
            raise ValueError(f"{label}non-contiguous frame sequence: frame {prev} followed by {curr}")
    return nums[0], nums[-1]


def finalize_capture_window(shots_dir: Path, expected_frames: int,
                            max_extra: int = CAPTURE_MAX_EXTRA) -> tuple[int, int]:
    """Validate raw RX_VK_SHOT_GO shots are contiguous within [expected_frames, expected_frames + max_extra]
    and trim trailing gate-pad frames so shots_dir holds the exact contiguous window."""
    raw_pngs = list_frame_pngs(shots_dir)
    validate_frame_sequence(raw_pngs, directory=shots_dir)
    if len(raw_pngs) < expected_frames:
        raise ValueError(f"{shots_dir}: partial capture: expected {expected_frames} frames, got {len(raw_pngs)}")
    if len(raw_pngs) > expected_frames + max_extra:
        raise ValueError(
            f"{shots_dir}: unexpected extra frames: expected {expected_frames} (+<= {max_extra} gate pad), "
            f"got {len(raw_pngs)}"
        )
    for extra in raw_pngs[expected_frames:]:
        extra.unlink()
    return validate_frame_sequence(list_frame_pngs(shots_dir), directory=shots_dir, expected_frames=expected_frames)


def measure_dir(directory: Path, roi: tuple[int, int, int, int] | None = None,
                require_contiguous: bool = False,
                expected_frames: int | None = None) -> dict:
    pngs = list_frame_pngs(directory)
    if len(pngs) < 3:
        raise ValueError(f"{directory}: need at least 3 PNG frames; found {len(pngs)}")
    if require_contiguous or expected_frames is not None:
        validate_frame_sequence(pngs, directory=directory, expected_frames=expected_frames)
    acc = None
    full_w = full_h = 0
    nums: list[int] = []
    for p in pngs:
        fw, fh, rw, rh, luma = read_png_luma(p, roi=roi)
        if acc is None:
            full_w, full_h = fw, fh
            acc = _ShimmerAccumulator(rw, rh)
        elif (fw, fh) != (full_w, full_h):
            raise ValueError(f"{p}: size {fw}x{fh} does not match first frame {full_w}x{full_h}")
        acc.add(luma)
        num = _frame_number(p)
        if num is not None:
            nums.append(num)
    res = acc.finish(roi=roi)
    res["dir"] = str(directory)
    res["full_width"] = full_w
    res["full_height"] = full_h
    res["frame_range"] = [min(nums), max(nums)] if len(nums) == len(pngs) else None
    return res


def validate_comparable_captures(ma: dict, mb: dict) -> None:
    """Reject comparing captures with mismatched dimensions, ROI, frame count, or non-contiguous ranges."""
    size_a = (ma.get("full_width", ma["width"]), ma.get("full_height", ma["height"]))
    size_b = (mb.get("full_width", mb["width"]), mb.get("full_height", mb["height"]))
    if size_a != size_b:
        raise ValueError(f"mismatched frame dimensions: A={size_a[0]}x{size_a[1]} vs B={size_b[0]}x{size_b[1]}")
    if (ma["width"], ma["height"]) != (mb["width"], mb["height"]):
        raise ValueError(f"mismatched cropped dimensions: A={ma['width']}x{ma['height']} vs B={mb['width']}x{mb['height']}")
    if ma.get("roi") != mb.get("roi"):
        raise ValueError(f"mismatched ROI: A={ma.get('roi')!r} vs B={mb.get('roi')!r}")
    if ma["frames"] != mb["frames"]:
        raise ValueError(f"mismatched frame count: A={ma['frames']} vs B={mb['frames']}")
    for label, m in (("A", ma), ("B", mb)):
        fr = m.get("frame_range")
        if not fr or len(fr) != 2 or (fr[1] - fr[0] + 1) != m["frames"]:
            raise ValueError(f"run {label} does not span {m['frames']} consecutive frames (frame_range={fr!r})")


def _env_value_on(value: str) -> bool:
    """Match gpu/vk/compat/longshot_env.h env_on(): off for '', 0, false, off, no (any case)."""
    return (value or "").lstrip(" \t").rstrip(" \t\r\n").lower() not in ("", "0", "false", "off", "no")


def _validate_rel_limit(name: str, value: float) -> float:
    if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value) or value <= 0.0 or value > 1.0:
        raise ValueError(f"{name} must be a finite fraction in (0, 1]; got {value!r}")
    return float(value)


def validate_capture_mode(stationary: bool, fps_cap: int | None, no_pacing: bool = False) -> None:
    """Reject moving-camera captures without a 30 FPS cap or with pacing disabled, and any cap outside 30..1000."""
    if fps_cap is not None and (fps_cap < MIN_HOST_FPS_CAP or fps_cap > UNCAPPED_FPS_MAX):
        raise ValueError(
            f"fps_cap must be between {MIN_HOST_FPS_CAP} and {UNCAPPED_FPS_MAX} "
            f"(host fps_of maps <{MIN_HOST_FPS_CAP} to 60); got {fps_cap}"
        )
    if not stationary and no_pacing:
        raise ValueError(
            "moving-camera capture requires host pacing to stay enabled; "
            "cannot combine --moving with HOS_NO_PACING"
        )
    if not stationary and (fps_cap is None or fps_cap > MAX_MOVING_FPS_CAP):
        raise ValueError(
            f"moving-camera RX_VK_SHOT_GO capture requires fps_cap <= {MAX_MOVING_FPS_CAP} "
            f"(got {fps_cap!r}) to prevent iGPU readback-stall step skew; use stationary mode or --fps-cap 30"
        )


def read_present_intervals_ms(path: Path, frame_range: tuple[int, int] | None = None,
                              require_complete: bool = False) -> list[float]:
    with open(path, encoding="utf-8", newline="") as f:
        reader = csv.DictReader(f)
        if not reader.fieldnames or "interval_ns" not in reader.fieldnames:
            raise ValueError(f"{path}: missing interval_ns column")
        if frame_range is not None and "frame" not in reader.fieldnames:
            raise ValueError(f"{path}: frame_range requested but missing frame column")
        lo, hi = frame_range if frame_range is not None else (None, None)
        intervals: list[int] = []
        seen_frames: set[int] = set()
        for idx, row in enumerate(reader):
            raw_iv = row.get("interval_ns")
            if raw_iv is None or raw_iv == "":
                raise ValueError(f"{path}: truncated row {idx + 1} (missing interval_ns)")
            fr = None
            if frame_range is not None:
                raw_fr = row.get("frame")
                if raw_fr is None or raw_fr == "":
                    raise ValueError(f"{path}: truncated row {idx + 1} (missing frame)")
                fr = int(raw_fr)
                if fr < lo or fr > hi:
                    continue
                if require_complete and fr in seen_frames:
                    raise ValueError(f"{path}: duplicate frame {fr} in present trace")
                seen_frames.add(fr)
            val = int(raw_iv)
            if idx == 0 and val == 0:
                continue  # First present has no preceding interval (scripts/profiling/cpu.py).
            if val <= 0:
                raise ValueError(f"{path}: non-positive interval_ns {val} at row {idx + 1}")
            # Each CSV row records the interval ending at `frame`, so row `lo` measures the gap
            # from uncaptured frame `lo - 1`. Keep it in `seen_frames` for coverage checks, but
            # compute parity only from intervals between captured frames (`lo + 1 .. hi`).
            if frame_range is not None and fr == lo:
                continue
            intervals.append(val)
    if require_complete and frame_range is not None:
        expected = set(range(lo, hi + 1))
        missing = sorted(expected - seen_frames)
        if missing:
            raise ValueError(
                f"{path}: incomplete present trace for frames {lo}..{hi} "
                f"(missing {len(missing)} frame(s), first missing: {missing[0]})"
            )
    if not intervals:
        raise ValueError(f"{path}: no valid present intervals" + (f" in frames {frame_range}" if frame_range else ""))
    return [ns / 1e6 for ns in intervals]


def check_presents_parity(path_a: Path, path_b: Path, max_rel_diff: float = 0.10,
                          range_a: tuple[int, int] | None = None,
                          range_b: tuple[int, int] | None = None,
                          require_complete: bool = False) -> dict:
    """Assert two captures ran with matching median present frame-step intervals."""
    max_rel_diff = _validate_rel_limit("max_rel_diff", max_rel_diff)
    a = read_present_intervals_ms(Path(path_a), frame_range=range_a, require_complete=require_complete)
    b = read_present_intervals_ms(Path(path_b), frame_range=range_b, require_complete=require_complete)
    med_a = statistics.median(a)
    med_b = statistics.median(b)
    rel_diff = abs(med_a - med_b) / max(med_a, med_b)
    return {
        "ok": rel_diff <= max_rel_diff,
        "median_ms_a": med_a,
        "median_ms_b": med_b,
        "rel_diff": rel_diff,
        "max_rel_diff": max_rel_diff,
        "count_a": len(a),
        "count_b": len(b),
        "range_a": list(range_a) if range_a is not None else None,
        "range_b": list(range_b) if range_b is not None else None,
    }


def check_aa_repeatability(metrics_a: dict, metrics_b: dict, max_rel_diff: float = 0.10) -> dict:
    """Assert identical A/A runs agree within <max_rel_diff (default 10%) on every shimmer metric."""
    max_rel_diff = _validate_rel_limit("max_rel_diff", max_rel_diff)
    diffs: dict[str, float] = {}
    failures: list[str] = []
    for key in AA_METRICS:
        va, vb = float(metrics_a[key]), float(metrics_b[key])
        denom = max(abs(va), abs(vb))
        rel = 0.0 if denom <= 1e-9 else abs(va - vb) / denom
        diffs[key] = rel
        if rel >= max_rel_diff:
            failures.append(key)
    return {
        "ok": not failures,
        "max_rel_diff": max_rel_diff,
        "diffs": diffs,
        "failures": failures,
    }


def _find_presents(shot_dir: Path) -> Path | None:
    for candidate in (shot_dir / "presents.csv", shot_dir.parent / "presents.csv"):
        if candidate.is_file():
            return candidate
    return None


def cmd_analyze(args) -> int:
    try:
        roi = parse_roi(args.roi)
        res = measure_dir(Path(args.dir), roi=roi)
    except (OSError, ValueError, zlib.error, struct.error) as e:
        print(f"shimmer analyze: {e}", file=sys.stderr)
        return 2
    if args.json:
        print(json.dumps(res, indent=2))
    else:
        print(
            f"frames={res['frames']} {res['width']}x{res['height']} "
            f"luma_mad={res['luma_mad']:.4f} oscillation_index={res['oscillation_index']:.4f} "
            f"edge_variance={res['edge_variance']:.4f}"
        )
    return 0


def _resolve_presents_pair(args) -> tuple[Path | None, Path | None]:
    explicit = bool(args.presents_a or args.presents_b)
    pa = Path(args.presents_a) if args.presents_a else _find_presents(Path(args.dir_a))
    pb = Path(args.presents_b) if args.presents_b else _find_presents(Path(args.dir_b))
    if explicit or (pa is not None) != (pb is not None):
        if pa is None or not pa.is_file():
            raise ValueError(f"missing presents.csv for run A: {pa or args.dir_a}")
        if pb is None or not pb.is_file():
            raise ValueError(f"missing presents.csv for run B: {pb or args.dir_b}")
    return pa, pb


def cmd_compare(args) -> int:
    try:
        max_aa_diff = _validate_rel_limit("--max-aa-diff", args.max_aa_diff)
        max_step_diff = _validate_rel_limit("--max-step-diff", args.max_step_diff)
        roi = parse_roi(args.roi)
        pa, pb = _resolve_presents_pair(args)
        ma = measure_dir(Path(args.dir_a), roi=roi, require_contiguous=True)
        mb = measure_dir(Path(args.dir_b), roi=roi, require_contiguous=True)
        validate_comparable_captures(ma, mb)
        parity = None
        if pa and pb:
            ra = tuple(ma["frame_range"])
            rb = tuple(mb["frame_range"])
            parity = check_presents_parity(
                pa, pb, max_rel_diff=max_step_diff, range_a=ra, range_b=rb,
                require_complete=True,
            )
    except (OSError, ValueError, zlib.error, struct.error) as e:
        print(f"shimmer compare: {e}", file=sys.stderr)
        return 2

    aa = check_aa_repeatability(ma, mb, max_rel_diff=max_aa_diff) if args.aa else None
    out = {"a": ma, "b": mb, "presents_parity": parity, "aa": aa}
    ok = True
    if parity is not None and not parity["ok"]:
        ok = False
    if aa is not None and not aa["ok"]:
        ok = False

    if args.json:
        print(json.dumps(out, indent=2))
    else:
        for label, m in (("A", ma), ("B", mb)):
            print(
                f"{label}: frames={m['frames']} luma_mad={m['luma_mad']:.4f} "
                f"oscillation={m['oscillation_index']:.4f} edge_var={m['edge_variance']:.4f}"
            )
        if parity is not None:
            print(
                f"presents_parity: {'PASS' if parity['ok'] else 'FAIL'} "
                f"(A={parity['median_ms_a']:.2f}ms B={parity['median_ms_b']:.2f}ms "
                f"diff={parity['rel_diff'] * 100:.1f}%)"
            )
        if aa is not None:
            print(
                f"aa_repeatability: {'PASS' if aa['ok'] else 'FAIL'} "
                f"(diffs={', '.join(f'{k}={v * 100:.1f}%' for k, v in aa['diffs'].items())})"
            )
    return 0 if ok else 1


def _parse_env_pairs(items: list[str]) -> list[tuple[str, str]]:
    pairs: list[tuple[str, str]] = []
    for item in items or []:
        if "=" not in item:
            raise ValueError(f"--env expects KEY=VALUE; got {item!r}")
        k, v = item.split("=", 1)
        if not k:
            raise ValueError(f"--env key cannot be empty; got {item!r}")
        pairs.append((k, v))
    return pairs


def _strip_unescaped_edge_commas(text: str) -> str:
    """Strip whitespace and unescaped edge separator commas while keeping escaped `\\,` intact."""
    s = (text or "").strip()
    while s.startswith(","):
        s = s[1:].lstrip()
    while s.endswith(",") and not s.endswith(r"\,"):
        s = s[:-1].rstrip()
    return s


def _merge_longshot_set(extra_val: str) -> str:
    # Preserve the supplied LONGSHOT_SET intact (including values ending in escaped commas `\,`)
    # and append SKIP_TITLE last so run_set.rs's later-entry-wins rule gives skip_title_screen=1
    # explicit precedence without letting a trailing backslash swallow the separator comma.
    current = _strip_unescaped_edge_commas(extra_val)
    if not current:
        return SKIP_TITLE
    sep = " ," if current.endswith("\\") else ","
    return f"{current}{sep}{SKIP_TITLE}"


RESERVED_CAPTURE_ENV = frozenset({
    "RX_VK_SHOT_EVERY",
    "RX_VK_SHOT_FROM",
    "RX_VK_SHOT_TO",
    "RX_VK_SHOTS",
    "RX_VK_SHOT_GO",
    "HOS_PRESENT_TRACE",
    "HOS_ENV_FILE",
})


def timing_queue_wrapper(desc: str, name: str = "shimmer") -> list[str]:
    """Run a shimmer capture in the PC job queue's timing mode for the whole game run."""
    scripts_dir = str(Path(__file__).resolve().parents[1])
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    from devtools import common
    return [
        sys.executable, "-I", os.path.join(common.SCRIPTS, "dev.py"), "queue", "run", name,
        "--mode", "timing", "--desc", desc, "--",
    ]


def build_capture_plan(args) -> dict:
    if args.runs < 1:
        raise ValueError(f"--runs must be >= 1; got {args.runs}")
    if args.frames < 3:
        raise ValueError(f"--frames must be >= 3; got {args.frames}")
    if args.warmup < 0:
        raise ValueError(f"--warmup must be >= 0; got {args.warmup}")
    max_aa_diff = _validate_rel_limit("--max-aa-diff", args.max_aa_diff)
    max_step_diff = _validate_rel_limit("--max-step-diff", args.max_step_diff)
    stationary = not args.moving
    roi = parse_roi(args.roi)
    extra_env = _parse_env_pairs(args.env)
    reserved_clash = sorted({k for k, _ in extra_env if k.upper() in RESERVED_CAPTURE_ENV})
    if reserved_clash:
        raise ValueError(f"--env cannot override reserved capture key(s): {', '.join(reserved_clash)}")

    fps_max_vals = [v for k, v in extra_env if k.upper() == "HOS_FPS_MAX"]
    if fps_max_vals:
        raw_fps_max = fps_max_vals[-1]
        if not re.fullmatch(r"\s*[+-]?[0-9]+\s*", raw_fps_max):
            raise ValueError(f"--env HOS_FPS_MAX must be an integer; got {raw_fps_max!r}")
        effective_fps_cap = int(raw_fps_max)
    elif args.fps_cap == 0:
        # --fps-cap 0 is the CLI shorthand for uncapped; host fps_of requires 1000 (0 maps to 60).
        effective_fps_cap = UNCAPPED_FPS_MAX
    else:
        effective_fps_cap = args.fps_cap
    no_pacing_vals = [v for k, v in extra_env if k.upper() == "HOS_NO_PACING"]
    no_pacing = bool(no_pacing_vals and _env_value_on(no_pacing_vals[-1]))
    validate_capture_mode(stationary=stationary, fps_cap=effective_fps_cap, no_pacing=no_pacing)

    scripts_dir = str(Path(__file__).resolve().parents[1])
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import longshot_bridge
    from devtools import build, common, gametests

    save = args.save
    known_saves = longshot_bridge.repo_save_names()
    if not isinstance(save, str) or not longshot_bridge.REPO_SAVE_NAME.fullmatch(save) or save not in known_saves:
        avail = ", ".join(known_saves) if known_saves else "none"
        raise ValueError(f"invalid --save {save!r} (available repo saves: {avail})")

    runtime = os.path.abspath(args.runtime or build.default_runtime())
    stamp = time.strftime("%Y%m%d-%H%M%S")
    folder = os.path.abspath(args.out) if args.out else os.path.join(
        common.dev_path("runs"), "shimmer", f"{stamp}-{save}"
    )
    base_env = dict(gametests.COMMON_ENV)
    base_env.update({
        "LONGSHOT_SET": SKIP_TITLE,
        "HOS_AUDIO_MUTE": "1",
        "HOS_SYSTEM_MODS_OFF": "discord",
        "HOS_WINDOW_NOACTIVATE": "1",
        "RX_VK_AUTO_PRESET": "0",
        "HOS_FPS_MAX": str(effective_fps_cap),
        # RX_VK_SHOT_GO captures every present while the file exists; large SHOT_EVERY suppresses warmup shots.
        "RX_VK_SHOT_EVERY": "999999",
    })
    for k, v in extra_env:
        ku = k.upper()
        if ku == "LONGSHOT_SET":
            base_env["LONGSHOT_SET"] = _merge_longshot_set(v)
        elif ku == "HOS_FPS_MAX":
            base_env["HOS_FPS_MAX"] = str(effective_fps_cap)
        elif ku == "HOS_NO_PACING":
            base_env["HOS_NO_PACING"] = v
        else:
            base_env[k] = v

    runs = []
    for i in range(1, args.runs + 1):
        run_dir = os.path.join(folder, f"run_{i}")
        shots_dir = os.path.join(run_dir, "shots")
        go_file = os.path.join(run_dir, "shot.go")
        presents_csv = os.path.join(run_dir, "presents.csv")
        env_file = os.path.join(run_dir, "empty.env")
        run_env = dict(
            base_env,
            RX_VK_SHOTS=shots_dir,
            RX_VK_SHOT_GO=go_file,
            HOS_PRESENT_TRACE=presents_csv,
            HOS_ENV_FILE=env_file,
        )
        runs.append({
            "index": i,
            "dir": run_dir,
            "shots": shots_dir,
            "go_file": go_file,
            "presents_csv": presents_csv,
            "env_file": env_file,
            "env": run_env,
        })
    return {
        "runtime": runtime,
        "save": save,
        "folder": folder,
        "frames": args.frames,
        "warmup": args.warmup,
        "timeout": args.timeout,
        "stationary": stationary,
        "fps_cap": effective_fps_cap,
        "headless": not args.window,
        "roi": list(roi) if roi is not None else None,
        "max_aa_diff": max_aa_diff,
        "max_step_diff": max_step_diff,
        "runs": runs,
    }


def wait_for_published_pngs(shots_dir: Path, expected_frames: int,
                            timeout: float | None = None,
                            poll_interval: float = PUBLISH_POLL_INTERVAL) -> list[Path]:
    """Wait with a bounded deadline for detached PNG writer threads to publish consecutive shots."""
    limit = PUBLISH_WAIT_TIMEOUT if timeout is None else timeout
    deadline = time.monotonic() + max(0.0, limit)
    last_count = 0
    while True:
        pngs = list_frame_pngs(shots_dir)
        last_count = len(pngs)
        if last_count >= expected_frames:
            try:
                validate_frame_sequence(pngs, directory=shots_dir)
                return pngs
            except ValueError:
                pass
        if time.monotonic() >= deadline:
            raise TimeoutError(
                f"timed out after {limit:.1f}s waiting for {expected_frames} consecutive PNGs in "
                f"{shots_dir} (found {last_count})"
            )
        time.sleep(min(poll_interval, max(0.0, deadline - time.monotonic())))


def _check_clean_run_dir(run: dict) -> None:
    shots = Path(run["shots"])
    if shots.is_dir() and any(p.suffix.lower() == ".png" for p in shots.iterdir()):
        raise ValueError(f"stale PNGs in {shots}; use a fresh --out directory")
    for key in ("go_file", "presents_csv", "env_file"):
        if key in run and Path(run[key]).exists():
            raise ValueError(f"stale capture artifact {run[key]}; use a fresh --out directory")


def cmd_capture(args) -> int:
    try:
        plan = build_capture_plan(args)
    except ValueError as e:
        print(f"shimmer capture: {e}", file=sys.stderr)
        return 2

    if args.dry_run:
        print(json.dumps(plan, indent=2))
        return 0

    scripts_dir = str(Path(__file__).resolve().parents[1])
    if scripts_dir not in sys.path:
        sys.path.insert(0, scripts_dir)
    import longshot_bridge
    from devtools import gametests

    if not os.path.isfile(gametests.longshot_exe(plan["runtime"])):
        print(f"shimmer capture: no runtime at {plan['runtime']}", file=sys.stderr)
        return 2

    try:
        for run in plan["runs"]:
            _check_clean_run_dir(run)
    except ValueError as e:
        print(f"shimmer capture: {e}", file=sys.stderr)
        return 2

    roi = tuple(plan["roi"]) if plan["roi"] else None
    results = []
    for run in plan["runs"]:
        phase = "prepare"
        session = None
        run_exc: Exception | None = None
        try:
            os.makedirs(run["shots"], exist_ok=True)
            Path(run["env_file"]).write_text("", encoding="utf-8")
            phase = "launch"
            with gametests.without_switches():
                session = longshot_bridge.start_session(
                    plan["runtime"],
                    run=os.path.join(run["dir"], "game"),
                    repo_save=plan["save"],
                    env=run["env"],
                    ready="present",
                    headless=plan["headless"],
                    timeout=1800,
                    wrapper=timing_queue_wrapper(
                        f"shimmer {plan['save']} run {run['index']}", f"shimmer-run-{run['index']}"
                    ),
                )
            phase = "connect"
            bridge = session.connect()
            try:
                phase = "wait_in_play"
                longshot_bridge.check(bridge.request("wait", timeout=plan["timeout"], event="in_play"))
                if plan["warmup"] > 0:
                    phase = "warmup"
                    longshot_bridge.check(
                        bridge.request("wait", timeout=max(30, plan["warmup"] / 5), event="present", frames=plan["warmup"])
                    )
                phase = "capture"
                Path(run["go_file"]).write_text("go\n", encoding="utf-8")
                try:
                    wait_frames = plan["frames"] + CAPTURE_GATE_PAD
                    longshot_bridge.check(
                        bridge.request("wait", timeout=max(60, wait_frames / 2), event="present", frames=wait_frames)
                    )
                finally:
                    if os.path.exists(run["go_file"]):
                        os.unlink(run["go_file"])
                phase = "drain"
                longshot_bridge.check(bridge.request("wait", timeout=30, event="present", frames=15))
                phase = "publish_wait"
                wait_for_published_pngs(
                    Path(run["shots"]),
                    expected_frames=plan["frames"],
                    timeout=max(PUBLISH_WAIT_TIMEOUT, plan["frames"] * 0.5) if PUBLISH_WAIT_TIMEOUT >= 1.0 else PUBLISH_WAIT_TIMEOUT,
                )
            finally:
                try:
                    bridge.close()
                except (longshot_bridge.Failed, OSError) as close_err:
                    print(
                        f"shimmer capture: run {run['index']} warning: bridge close failed: {close_err}",
                        file=sys.stderr,
                    )
        except (longshot_bridge.Failed, OSError, TimeoutError, ValueError) as e:
            run_exc = e
        finally:
            if session is not None:
                try:
                    session.stop(timeout=30, terminate=True)
                except (longshot_bridge.Failed, OSError) as stop_err:
                    if run_exc is None:
                        phase = "stop"
                        run_exc = stop_err
                    else:
                        print(
                            f"shimmer capture: run {run['index']} warning: stop failed after {phase} error: {stop_err}",
                            file=sys.stderr,
                        )
        if run_exc is not None:
            print(f"shimmer capture: run {run['index']} failed during {phase}: {run_exc}", file=sys.stderr)
            return 2
        try:
            finalize_capture_window(Path(run["shots"]), expected_frames=plan["frames"])
            res = measure_dir(
                Path(run["shots"]),
                roi=roi,
                require_contiguous=True,
                expected_frames=plan["frames"],
            )
            read_present_intervals_ms(
                Path(run["presents_csv"]),
                frame_range=tuple(res["frame_range"]),
                require_complete=True,
            )
            results.append(res)
        except (OSError, ValueError, zlib.error, struct.error) as e:
            print(f"shimmer capture: run {run['index']} analysis failed: {e}", file=sys.stderr)
            return 2

    summary: dict = {"plan": plan, "runs": results}
    ok = True
    if len(results) >= 2:
        try:
            ra0 = tuple(results[0]["frame_range"])
            parities = []
            aas = []
            for idx in range(1, len(results)):
                validate_comparable_captures(results[0], results[idx])
                rai = tuple(results[idx]["frame_range"])
                parity = check_presents_parity(
                    Path(plan["runs"][0]["presents_csv"]),
                    Path(plan["runs"][idx]["presents_csv"]),
                    max_rel_diff=plan["max_step_diff"],
                    range_a=ra0,
                    range_b=rai,
                    require_complete=True,
                )
                aa = check_aa_repeatability(results[0], results[idx], max_rel_diff=plan["max_aa_diff"])
                parities.append(parity)
                aas.append(aa)
                ok = ok and parity["ok"] and aa["ok"]
        except (OSError, ValueError) as e:
            print(f"shimmer capture: parity/AA check failed: {e}", file=sys.stderr)
            return 2
        summary["presents_parity"] = parities[0] if len(parities) == 1 else parities
        summary["aa"] = aas[0] if len(aas) == 1 else aas
    os.makedirs(plan["folder"], exist_ok=True)
    Path(plan["folder"], "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))
    return 0 if ok else 1


def _add_subcommands(sub) -> None:
    p = sub.add_parser("analyze", help="compute shimmer metrics for a directory of PNG frames")
    p.add_argument("dir", help="directory containing PNG frames (e.g. RX_VK_SHOTS output)")
    p.add_argument("--roi", help="crop region x,y,w,h (recommended without NumPy; full 1280x720x60 pure-Python takes minutes)")
    p.add_argument("--json", action="store_true", help="emit JSON")
    p.set_defaults(func=cmd_analyze)

    p = sub.add_parser("compare", help="compare two capture directories (optional A/A & presents.csv parity gate)")
    p.add_argument("dir_a", help="first capture directory")
    p.add_argument("dir_b", help="second capture directory")
    p.add_argument("--roi", help="crop region x,y,w,h (recommended without NumPy; full 1280x720x60 pure-Python takes minutes)")
    p.add_argument("--presents-a", help="presents.csv for run A (auto-detected if beside shots)")
    p.add_argument("--presents-b", help="presents.csv for run B (auto-detected if beside shots)")
    p.add_argument("--aa", action="store_true", help="enforce <10%% A/A repeatability gate")
    p.add_argument("--max-aa-diff", type=float, default=0.10, help="A/A relative diff limit (default %(default)s)")
    p.add_argument("--max-step-diff", type=float, default=0.10, help="presents.csv step parity limit (default %(default)s)")
    p.add_argument("--json", action="store_true", help="emit JSON")
    p.set_defaults(func=cmd_compare)

    p = sub.add_parser("capture", help="run live RX_VK_SHOT_GO capture(s) with 860M readback-skew guard")
    p.add_argument("--runtime", metavar="DIR", help="runtime directory (default rt-<checkout>, else rt-base)")
    p.add_argument("--save", default="kokiri-start", help="repository save name (default %(default)s)")
    p.add_argument("--out", metavar="DIR", help="output directory (default runs/shimmer/<stamp>-<save>)")
    p.add_argument("--frames", type=int, default=60, help="frames to capture per run (default %(default)s)")
    p.add_argument("--warmup", type=int, default=60, help="frames to wait in play before capture (default %(default)s)")
    p.add_argument("--runs", type=int, default=2, help="number of runs (2 runs A/A gate; default %(default)s)")
    p.add_argument("--timeout", type=int, default=300, help="seconds to reach play (default %(default)s)")
    p.add_argument("--fps-cap", type=int, default=30,
                   help="HOS_FPS_MAX cap (default %(default)s; 0=uncapped for stationary, <=30 required for --moving)")
    p.add_argument("--moving", action="store_true", help="moving-camera capture (enforces --fps-cap <= 30)")
    p.add_argument("--roi", help="crop region x,y,w,h (recommended without NumPy; full 1280x720x60 pure-Python takes minutes)")
    p.add_argument("--env", action="append", default=[], metavar="KEY=VALUE", help="extra env var for the game")
    p.add_argument("--window", action="store_true", help="show a window (default headless)")
    p.add_argument("--max-aa-diff", type=float, default=0.10, help="A/A relative diff limit (default %(default)s)")
    p.add_argument("--max-step-diff", type=float, default=0.10, help="presents.csv step parity limit (default %(default)s)")
    p.add_argument("--dry-run", action="store_true", help="validate guard and print capture plan without launching")
    p.set_defaults(func=cmd_capture)


def add_commands(sub) -> None:
    """`dev.py shimmer`: temporal-shimmer & upscaler visual-regression harness."""
    p = sub.add_parser(
        "shimmer",
        help="temporal-shimmer metrics, presents.csv parity and A/A repeatability harness",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
        allow_abbrev=False,
    )
    _add_subcommands(p.add_subparsers(dest="shimmer_cmd", required=True, metavar="ACTION"))


def main(argv=None) -> int:
    p = argparse.ArgumentParser(
        prog="shimmer.py",
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    _add_subcommands(p.add_subparsers(dest="shimmer_cmd", required=True, metavar="ACTION"))
    args = p.parse_args(argv)
    return args.func(args) or 0


if __name__ == "__main__":
    raise SystemExit(main())
