"""RenHDrum's Bluetooth speaker over the game's own host code: two game-free regression checks.

  - combined gain: the real host/pad_speaker.c bt_write() (host/tests/pads/speaker.c, its `bt_dump` mode) into the real
    third_party/renhdrum DualSenseHapticsDsp, whose output must keep the mixer's level (1x at 100%, 0.5x at 50%) and so
    catches drift in either bt_write()'s 2x compensation or RenHDrum's SPEAKER_FULL_SCALE;
  - overflow saturation: extreme frequencies into hd_encode_side() and HdAmFmEncoding::preset_code() (and their C ABI
    wrappers) saturate with -C overflow-checks=on instead of panicking.

The static checks of the vendored crate are tests/repo/tests/renhdrum.rs.
"""
import os
import shutil
import subprocess
import unittest
from pathlib import Path

from tests.py.support import ROOT, tmpdir

RUSTC_TIMEOUT = 600   # (a cold rustc of the whole crate on a busy runner can pass the 120 s it had)

RUST_HARNESS = r"""
use std::env;
use std::ffi::{c_int, c_void};
use std::fs;
use renhdrum::{
    DualSenseHapticsDsp, HdAmFmEncoding, SoundClass, hd_encode_side,
    renhdrum_amfm_preset_code, renhdrum_encode_standard_side,
};

// DualSenseBt36Packer references libopus symbols in the same crate, though this harness exercises
// DualSenseHapticsDsp::fill_interleaved_f32 and the encoding functions without invoking Opus.
#[no_mangle] pub extern "C" fn opus_encoder_get_size(_: c_int) -> c_int { unreachable!() }
#[no_mangle] pub extern "C" fn opus_encoder_init(_: *mut c_void, _: i32, _: c_int, _: c_int) -> c_int { unreachable!() }
#[no_mangle] pub extern "C" fn opus_encode_float(_: *mut c_void, _: *const f32, _: c_int, _: *mut u8, _: i32) -> i32 { unreachable!() }
#[no_mangle] pub extern "C" fn opus_encoder_ctl(_: *mut c_void, _: c_int) -> c_int { unreachable!() }

fn read_f32_le(path: &str) -> Vec<f32> {
    let bytes = fs::read(path).expect("read host bt_dump samples");
    assert_eq!(bytes.len() % 4, 0, "sample byte length not a multiple of 4");
    bytes
        .chunks_exact(4)
        .map(|b| f32::from_le_bytes([b[0], b[1], b[2], b[3]]))
        .collect()
}

fn run_bt_pipeline(host_samples: &[f32]) -> f64 {
    assert_eq!(host_samples.len(), 4800);
    let mut dsp = DualSenseHapticsDsp::new(100, true);
    // Match host/rumble_renhdrum.c rh_bt_speaker_write(): voice 1, RENHDRUM_SND_DEVICE, mono 48 kHz.
    dsp.push_game_audio(1, SoundClass::Device, host_samples, 1, 48_000);
    let mut out = vec![0.0f32; host_samples.len() * 4];
    dsp.fill_interleaved_f32(&mut out);

    // DualSenseHapticsDsp places game speaker audio on channel 1; channels 0, 2, 3 must stay silent.
    for (frame, ch) in out.chunks_exact(4).enumerate() {
        assert_eq!(ch[0], 0.0, "ch0 non-zero at frame {frame}");
        assert_eq!(ch[2], 0.0, "voice coil L non-zero at frame {frame}");
        assert_eq!(ch[3], 0.0, "voice coil R non-zero at frame {frame}");
        assert!(ch[1].is_finite(), "non-finite speaker output at frame {frame}");
    }

    // Measure steady-state RMS over the second half (2400..4800), after the 250 Hz Butterworth HPF settles.
    let steady: Vec<f64> = out[2400 * 4..]
        .chunks_exact(4)
        .map(|ch| ch[1] as f64)
        .collect();
    let mean_sq = steady.iter().map(|x| x * x).sum::<f64>() / steady.len() as f64;
    mean_sq.sqrt()
}

fn check_combined_bt_speaker_gain(path_50: &str, path_100: &str) {
    let samples_50 = read_f32_le(path_50);
    let samples_100 = read_f32_le(path_100);

    let rms_50 = run_bt_pipeline(&samples_50);
    let rms_100 = run_bt_pipeline(&samples_100);

    // Input from speaker.c bt_dump is a 2000 Hz sine at amplitude 0.25.
    // Pre-0.7.2 base behavior (and current USB behavior): 100% volume = 1.0x input, 50% = 0.5x input.
    let expected_100 = 0.25f64 / 2.0f64.sqrt();
    let expected_50 = 0.125f64 / 2.0f64.sqrt();

    let rel_100 = (rms_100 / expected_100 - 1.0).abs();
    let rel_50 = (rms_50 / expected_50 - 1.0).abs();
    let ratio = rms_100 / rms_50;

    assert!(
        rel_100 < 0.02,
        "combined BT gain at 100% drifted from 1x base level: rms={rms_100:.6}, expected={expected_100:.6} (ratio={:.3}x)",
        rms_100 / expected_100
    );
    assert!(
        rel_50 < 0.02,
        "combined BT gain at 50% drifted from 0.5x base level: rms={rms_50:.6}, expected={expected_50:.6} (ratio={:.3}x)",
        rms_50 / expected_50
    );
    assert!(
        (ratio - 2.0).abs() < 0.01,
        "100%/50% volume ratio drifted: {ratio:.4}"
    );
}

fn check_encoding_overflow_regressions() {
    // 1. hd_encode_side: freq_high = +inf produces hf_round = i32::MAX, which overflowed
    //    `(hf_round - 0x60) * 4` before v0.7.2 and now saturates cleanly to max HF code 0x1FC.
    let mut dst = [0u8; 4];
    hd_encode_side(&mut dst, 0.5, 160.0, 0.5, f32::INFINITY);
    let hf = (dst[0] as i32) | (((dst[1] & 1) as i32) << 8);
    assert_eq!(hf, 0x1FC, "expected saturated max HF code 0x1FC, got {hf:#x}");

    // Low band at +inf saturates cleanly to max LF code 0x7F.
    let mut dst_lo = [0u8; 4];
    hd_encode_side(&mut dst_lo, 0.5, f32::INFINITY, 0.5, 320.0);
    let lf = (dst_lo[2] & 0x7F) as i32;
    assert_eq!(lf, 0x7F, "expected saturated max LF code 0x7F, got {lf:#x}");

    // Both bands at +inf, plus C ABI wrapper parity.
    let mut dst_both = [0u8; 4];
    hd_encode_side(&mut dst_both, 0.5, f32::INFINITY, 0.5, f32::INFINITY);
    assert_eq!((dst_both[0] as i32) | (((dst_both[1] & 1) as i32) << 8), 0x1FC);
    assert_eq!((dst_both[2] & 0x7F) as i32, 0x7F);
    let mut ffi_both = [0u8; 4];
    let rc = unsafe {
        renhdrum_encode_standard_side(f32::INFINITY, 0.5, f32::INFINITY, 0.5, ffi_both.as_mut_ptr())
    };
    assert_eq!(rc, 0);
    assert_eq!(ffi_both, dst_both);

    // Extreme finite positive frequencies (f32::MAX and smallest positive subnormal) clamp cleanly.
    let mut dst_max = [0u8; 4];
    hd_encode_side(&mut dst_max, 0.5, f32::MAX, 0.5, f32::MAX);
    assert_eq!((dst_max[0] as i32) | (((dst_max[1] & 1) as i32) << 8), 0x1FC);
    assert_eq!((dst_max[2] & 0x7F) as i32, 0x7F);

    let mut dst_min = [0u8; 4];
    hd_encode_side(&mut dst_min, 0.5, f32::from_bits(1), 0.5, f32::from_bits(1));
    assert_eq!((dst_min[0] as i32) | (((dst_min[1] & 1) as i32) << 8), 0x00);
    assert_eq!((dst_min[2] & 0x7F) as i32, 0x01);

    // Non-positive and NaN frequencies fall back to default (160 Hz, 320 Hz).
    let mut dst_default = [0u8; 4];
    hd_encode_side(&mut dst_default, 0.5, 160.0, 0.5, 320.0);
    for (fl, fh) in [(f32::NAN, f32::NEG_INFINITY), (0.0, -100.0)] {
        let mut out = [0u8; 4];
        hd_encode_side(&mut out, 0.5, fl, 0.5, fh);
        assert_eq!(out, dst_default);
    }

    // 2. HdAmFmEncoding::preset_code: freq7 < i32::MIN + DEFAULT_FREQ7 (64) overflowed
    //    `freq7 - Self::DEFAULT_FREQ7` before v0.7.2 and now saturates cleanly to -1.
    for freq7 in [i32::MIN, i32::MIN + 1, i32::MIN + 63, i32::MIN + 64, i32::MAX - 1, i32::MAX] {
        for high in [false, true] {
            assert_eq!(
                HdAmFmEncoding::preset_code(high, freq7),
                -1,
                "preset_code({high}, {freq7}) should return -1"
            );
            assert_eq!(
                renhdrum_amfm_preset_code(i32::from(high), freq7),
                -1,
                "FFI preset_code({high}, {freq7}) should return -1"
            );
        }
    }

    // Valid preset sanity checks.
    assert_eq!(HdAmFmEncoding::preset_code(false, 64), 14);
    assert_eq!(HdAmFmEncoding::preset_code(true, 64), 14);
    assert_eq!(HdAmFmEncoding::preset_code(false, 58), 13);
    assert_eq!(HdAmFmEncoding::preset_code(true, 58), -1);
}

fn main() {
    let args: Vec<String> = env::args().collect();
    assert_eq!(args.len(), 3, "usage: harness <bt_50.f32> <bt_100.f32>");
    check_combined_bt_speaker_gain(&args[1], &args[2]);
    check_encoding_overflow_regressions();
}
"""


GNULLVM_TARGET = "x86_64-pc-windows-gnullvm"


def need(test, ok, why):
    if not ok:
        if os.environ.get("LS_STRICT"):
            test.fail("missing: " + why)
        test.skipTest("needs " + why)


def find_mingw(env):
    if os.name != "nt":
        return None, None
    for candidate in (env.get("LONGSHOT_MINGW", "").strip(), ROOT / "tools" / "llvm-mingw"):
        if not candidate:
            continue
        root = Path(candidate)
        driver = shutil.which("x86_64-w64-mingw32-clang", path=str(root / "bin"))
        if driver:
            return root, driver
    return None, None


def tool_env():
    env = dict(os.environ)
    mingw, driver = find_mingw(env)
    if mingw is not None:
        bins = [str(d) for d in (mingw / "bin", mingw / "x86_64-w64-mingw32" / "bin") if d.is_dir()]
        if bins:
            env["PATH"] = os.pathsep.join(bins) + os.pathsep + env.get("PATH", "")
    return env, driver


def find_cc(env, mingw_cc=None):
    path = env.get("PATH")
    cc_env = env.get("CC", "").strip()
    if cc_env:
        return cc_env if Path(cc_env).is_file() else shutil.which(cc_env, path=path)
    if mingw_cc:
        return mingw_cc
    names = ("x86_64-w64-mingw32-clang", "clang", "gcc", "cc") if os.name == "nt" else ("clang", "gcc", "cc")
    return next((p for n in names if (p := shutil.which(n, path=path))), None)


def find_rustc(env):
    return shutil.which("rustc", path=env.get("PATH"))


def rustc_target(rustc, env, mingw_cc=None):
    if os.name != "nt":
        return [], []
    driver = mingw_cc or shutil.which("x86_64-w64-mingw32-clang", path=env.get("PATH"))
    if not driver:
        return [], []
    r = subprocess.run(
        [rustc, "--print", "target-libdir", "--target", GNULLVM_TARGET],
        env=env, capture_output=True, text=True,
    )
    libdir = r.stdout.strip()
    if r.returncode == 0 and libdir and Path(libdir).is_dir():
        return ["--target", GNULLVM_TARGET], ["-C", f"linker={driver}"]
    return None, None


class BluetoothSpeaker(unittest.TestCase):
    def test_bt_speaker_combined_gain_and_overflow_saturation(self):
        # Compile real host/pad_speaker.c (host/tests/pads/speaker.c) and unmodified
        # third_party/renhdrum/src/lib.rs with overflow checks enabled, then verify:
        #   1) host bt_write() + real RenHDrum DualSenseHapticsDsp/GameAudioMixer net gain == 1x base (L1)
        #   2) hd_encode_side() and HdAmFmEncoding::preset_code() saturate extreme inputs cleanly (L3)
        env, mingw_cc = tool_env()
        cc = find_cc(env, mingw_cc)
        rustc = find_rustc(env)
        need(self, cc, "a C compiler (CC, llvm-mingw, clang, or gcc)")
        need(self, rustc, "rustc")
        target, linker = rustc_target(rustc, env, mingw_cc)
        need(self, target is not None, f"the Rust target {GNULLVM_TARGET}")
        switches = {k for k in env if k.startswith("HOS_PAD_SPEAKER")}
        clean_env = {k: v for k, v in env.items() if k not in switches}
        ext = ".exe" if os.name == "nt" else ""

        tmp_dir = tmpdir(self)
        pad_exe = tmp_dir / ("pad_speaker_fixture" + ext)
        cc_cmd = [
            cc, "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
            "-I", str(ROOT / "host"), str(ROOT / "host/tests/pads/speaker.c"), "-o", str(pad_exe),
        ]
        if os.name != "nt":
            cc_cmd += ["-I", str(ROOT / "host/posix"), "-lm", "-pthread"]
        subprocess.run(cc_cmd, check=True, timeout=120, env=env)

        bt_50 = tmp_dir / "bt_50.f32"
        bt_100 = tmp_dir / "bt_100.f32"
        # Pass ASCII basenames from tmp_dir so non-code-page temp paths never cross narrow argv/fopen on Windows.
        subprocess.run(
            [str(pad_exe), "bt_dump", bt_50.name, bt_100.name],
            cwd=tmp_dir, check=True, timeout=60, env=clean_env,
        )

        rlib = tmp_dir / "librenhdrum.rlib"
        subprocess.run(
            [
                rustc, *target, "--crate-name", "renhdrum", "--crate-type", "lib",
                "--edition", "2021", "-C", "overflow-checks=on", "-A", "warnings",
                str(ROOT / "third_party/renhdrum/src/lib.rs"), "-o", str(rlib),
            ],
            check=True, timeout=RUSTC_TIMEOUT, env=env,
        )

        harness_rs = tmp_dir / "harness.rs"
        harness_rs.write_text(RUST_HARNESS, encoding="utf-8", newline="\n")
        harness_exe = tmp_dir / ("renhdrum_harness" + ext)
        subprocess.run(
            [
                rustc, *target, *linker, "--edition", "2021", "-C", "overflow-checks=on",
                "--extern", f"renhdrum={rlib}", str(harness_rs), "-o", str(harness_exe),
            ],
            check=True, timeout=RUSTC_TIMEOUT, env=env,
        )
        subprocess.run([str(harness_exe), str(bt_50), str(bt_100)], check=True, timeout=60, env=env)


if __name__ == "__main__":
    unittest.main()
