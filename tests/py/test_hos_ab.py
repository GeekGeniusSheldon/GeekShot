# The A/B within one run's wiring (host/hos_ab.c, HOS_AB) and scripts/perf.py ab on made-up traces, with broken
# variants of ab.py that must fail. The C side: host/tests/ab.
from tests.py.support import ROOT
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

def fail(what):
    raise AssertionError(what)

def block(text, head):
    at = text.index(head)
    depth, i = 0, text.index("{", at)
    for j in range(i, len(text)):
        depth += {"{": 1, "}": -1}.get(text[j], 0)
        if depth == 0:
            return text[at:j + 1]

WIRED = {
    # (read at each walk of the write marks: every page marked before the walk is found, in the same order, either way, and
    # no mark is lost; the writers set the groups' bytes whatever it is, so a walk with it on after walks without it reads
    # the groups those left set once, for nothing: the marks summary's own check)
    "HOS_COLLECT_SUMMARY": "host/rx_backend.c",
    "HOS_COLLECT_WIDE": "host/rx_backend.c",
    "HOS_GAME_BARRIER_WAIT": "game/crates/game-core/src/fixes/barrier.rs",
    # (read once at the start of each audio frame; each Rust kernel gives its C loop's bits, and the voices', filters'
    # and limiter's state is the same fields either way: host/tests/audio/native_dsp.c flips it every frame)
    "HOS_NATIVE_AUDIO_DSP": "host/nn_audio.c",
    "HOS_NATIVE_OCC_RASTER": "game/crates/occ-raster/src/lib.rs",
    "HOS_OS_YIELD": "host/hos_thread.c",
    "HOS_STEP_SHOWN": "host/nn_vi.c",
    "RX_VK_PRESENT_PACE": "gpu/vk/vk_replay.cpp",
    "RX_VK_DESC_SPAN_FAST": "gpu/vk/vk_draw.cpp",
    # (read once per recording at draw_begin_recording(); each recording runs one way whole: end_pass flushes any
    # deferred full-rect clears before the recording ends)
    "RX_VK_CLEAR_LOAD_OP": "gpu/vk/vk_draw.cpp",
    "RX_VK_CMD_FAST": "gpu/vk/vk_draw.cpp",
    "RX_VK_DRAW_OVERHEAD_LEAN": "gpu/vk/vk_draw.cpp",
    "RX_VK_PUSH_WORDS_BULK": "gpu/vk/vk_draw.cpp",
    "RX_VK_MESH_CONV": "gpu/vk/vk_draw.cpp",
    "RX_VK_FALLBACK_OVERLAP": "gpu/vk/vk_draw.cpp",
    "RX_VK_TEX_BTREE_GET_FAST": "gpu/vk/vk_texture.cpp",
    "RX_VK_DISPATCH_WAIT": "gpu/vk/vk_texture.cpp",
    "RX_VK_PART_ADAPTIVE": "gpu/vk/vk_main.cpp",
    "RX_VK_PIPE_FAST": "gpu/vk/vk_draw.cpp",
    "RX_VK_RECORDER_FAST": "gpu/vk/vk_replay.cpp",
    "RX_VK_TEX_DESC_MEMO": "gpu/vk/vk_draw.cpp",
    "RX_VK_WB_CPU_WORDS_FAST": "gpu/vk/vk_main.cpp",
    "RX_VK_UBO_SSBO_FAST": "gpu/vk/vk_draw.cpp",
    "RX_VK_SPAN_HEAT_PLAIN": "gpu/vk/vk_draw.cpp",
    # (vk_main.cpp enables VK_KHR_fragment_shading_rate when HOS_AB names RX_VK_VRS; vrs_begin_recording() reads ab_value once per recording)
    "RX_VK_VRS": "gpu/vk/vk_draw.cpp",
    "RX_VK_VRS_PRESET": "gpu/vk/vk_draw.cpp",
    "RX_VK_COAT": "gpu/vk/vk_coat.cpp",
}

def wiring_checks():
    hos = (ROOT / "host/hos.h").read_text(encoding="utf-8")
    if "static inline int hos_ab_side(void) { return __atomic_load_n(&hos_ab_side_now, __ATOMIC_RELAXED); }" not in hos:
        fail("host/hos.h: hos_ab_side is not one relaxed load, inline")
    main = (ROOT / "host/hos_main.c").read_text(encoding="utf-8")
    if not 0 <= main.index("hos_ab_start();") < main.index("hos_display_start();") < main.index('call_guest(c, im->entry_init_libc0'):
        fail("host/hos_main.c: hos_ab_start is not called before the display and the game's threads start")
    backend = (ROOT / "host/rx_backend.c").read_text(encoding="utf-8")
    present = block(backend, "static void nvn_present_with_generation(")
    count = present.index("hos_ab_present();")
    for dispatch in ("vk->nvn_present(t, crop)", "vk->nvn_present_trial(t, crop, generation)", "wgr_nvn_present(t, crop)"):
        if count >= present.index(dispatch):
            fail("host/rx_backend.c: the A/B frame count must precede " + dispatch)
    for entry, generation in (("rx_nvn_present", "0"), ("rx_nvn_present_trial", "generation")):
        if f"nvn_present_with_generation(t, crop, {generation});" not in block(backend, f"void {entry}("):
            fail("host/rx_backend.c: " + entry + " does not use the shared present dispatch")
    if ".ab_frame = hos_ab_frame," not in backend or ".ab_value = host_ab_value," not in backend:
        fail("host/rx_backend.c: vk_host does not set ab_frame to hos_ab_frame and ab_value to host_ab_value")
    if "static int host_ab_value(const char *name, int normal) { return hos_ab_value(name, normal); }" not in backend:
        fail("host/rx_backend.c: host_ab_value is not hos_ab_value")
    api = (ROOT / "gpu/vk/vk_api.h").read_text(encoding="utf-8")
    if "int (*ab_frame)(int64_t from_ns, int64_t to_ns);\n" not in api or \
            ("int (*ab_value)(const char *name, int normal);\n"
             "    /* Version 41: request a live output preview. */\n"
             "    int (*output_preview_request)(uint32_t width, uint32_t height);\n") not in api:
        fail("gpu/vk/vk_api.h: MkwVkHost does not have ab_frame at version 34 and "
             "ab_value (version 36) before the output preview callback")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    if "host->ab_frame ? host->ab_frame(l_at, at) : -1" not in replay:
        fail("gpu/vk/vk_replay.cpp: the frame trace does not ask the host for ab_side")
    finish = block((ROOT / "host/hos_close.c").read_text(encoding="utf-8"), "void hos_close_finish(void) {")
    if not 0 <= finish.index("hos_ab_end();") < finish.index("hos_log_flush();"):
        fail("host/hos_close.c: hos_close_finish does not log the A/B's sums before the log's flush")
    found = {}
    for path in [p for p in sorted((ROOT / "host").rglob("*.c")) + sorted((ROOT / "game").rglob("*.c")) if "/tests/" not in p.as_posix()]:
        for m in re.finditer(r'hos_ab_value\("([A-Z0-9_]+)"', path.read_text(encoding="utf-8")):
            found.setdefault(m.group(1), []).append(path.relative_to(ROOT).as_posix())
    for top in ("game/crates", "game/mods"):   # (the game side's readers: host-sys's paths::ab_value, hos_ab_value_at)
        for path in sorted((ROOT / top).rglob("*.rs")):
            if path.relative_to(ROOT).as_posix().startswith("game/crates/host-sys/"):
                continue
            for m in re.finditer(r'\bab_value\(c"([A-Z0-9_]+)"', path.read_text(encoding="utf-8")):
                found.setdefault(m.group(1), []).append(path.relative_to(ROOT).as_posix())
    for path in sorted((ROOT / "gpu/vk").glob("*.cpp")):   # ((longshot) the renderer's readers: through the host's table)
        text = path.read_text(encoding="utf-8")
        for m in re.finditer(r'\bab_value\("([A-Z0-9_]+)"', text):
            found.setdefault(m.group(1), []).append(path.relative_to(ROOT).as_posix())
            if "host && host->ab_value" not in text:
                fail("%s: ab_value is asked of no host" % path.relative_to(ROOT).as_posix())
    if {k: v for k, v in found.items()} != {k: [v] for k, v in WIRED.items()}:
        fail("the switches wired to hos_ab_value are %r, not %r (a switch whose value sets something up once may not be)"
             % (found, WIRED))

BROKEN_PY = [
    ("transitions kept", '        if v in TRANSITION:\n            p["transitions"] += 1\n        else:\n            p["ms"].append(ms)\n',
     '        p["ms"].append(ms)\n'),
    ("sides swapped", "        side = v & 1\n", "        side = (v & 1) ^ 1\n"),
    ("the warm-up counted", "        if v not in STEADY and v not in TRANSITION:   # (outside the A/B: its warm-up)\n",
     "        if False:\n"),
    ("the cut-short period kept", '        if periods[-1]["total"] < 0.8 * median:\n', "        if False:\n"),
    ("no parity trim", '    if len(periods) > 1 and periods[0]["side"] != periods[-1]["side"]:\n', "    if False:\n"),
]

def trace(path, rows):
    t = 0
    with open(path, "w", newline="\n", encoding="utf-8") as f:
        f.write("frame,ms,game_ms,at_ns,ab_side\n")
        for i, (ms, side) in enumerate(rows):
            t += int(ms * 1e6)
            f.write("%d,%.3f,1.00,%d,%d\n" % (i + 1, ms, t, side))
        f.write("%d,16.0" % (len(rows) + 1))   # (a line cut short by the run's end)

def made_up(path):
    rows = [(50.0, -1)] * 400
    for k in range(12):
        side = k & 1
        pair, n = ((15.0, 17.0), 168) if side == 0 else ((17.0, 19.0), 150)
        rows += [(100.0, side + 2)] * 3
        rows += [(pair[i & 1], side) for i in range(n)]
    rows += [(100.0, 2)] * 3 + [(30.0, 0)] * 40
    trace(path, rows)

def drifting(path):
    rows, t = [], 0.0
    for k in range(20):
        side, end = k & 1, (k + 1) * 3.0
        first = True
        while t < end - 1e-9:
            ms = 16.0 + 0.1 * t
            t += ms / 1000
            rows.append((ms, side + (2 if first else 0)))
            first = False
    trace(path, rows)

def summary_checks(tmp):
    script = (ROOT / "scripts/profiling/ab.py").read_text(encoding="utf-8")
    a, b = Path(tmp) / "frames.csv", Path(tmp) / "drift.csv"
    made_up(a)
    drifting(b)
    copy = Path(tmp) / "scripts"
    shutil.copytree(ROOT / "scripts/profiling", copy / "profiling", ignore=shutil.ignore_patterns("__pycache__"))
    shutil.copyfile(ROOT / "scripts/perf.py", copy / "perf.py")

    def run(text, *args):
        (copy / "profiling" / "ab.py").write_text(text, encoding="utf-8")
        r = subprocess.run([sys.executable, "-I", "-B", str(copy / "perf.py"), "ab", "--json", *map(str, args)],
                           capture_output=True, text=True, timeout=120)
        if r.returncode:
            return None, r.stderr
        return json.loads(r.stdout), ""

    def check(text):
        bad = []
        res, err = run(text, a, a)
        if res is None:
            return ["did not run: " + err]
        one, both = res[0], res[-1]
        s0, s1 = one["sides"]["0"], one["sides"]["1"]
        if one["periods"] != 11 or one["periods_left_out"] != 2 or s0["periods"] != 6 or s1["periods"] != 5:
            bad.append("periods %d (%d and %d), %d left out: 11 (6 and 5), 2 left out expected"
                       % (one["periods"], s0["periods"], s1["periods"], one["periods_left_out"]))
        if one["transition_frames"] != 39 or one["outside_frames"] != 400:
            bad.append("%d transition frames and %d outside: 39 and 400 expected" % (one["transition_frames"], one["outside_frames"]))
        for st, frames, mean, median, slow in ((s0, 6 * 168, 16.0, 16.0, 0.5), (s1, 5 * 150, 18.0, 18.0, 1.0)):
            if st.get("frames") != frames or abs(st.get("mean_ms", 0) - mean) > 1e-9 or abs(st.get("median_ms", 0) - median) > 1e-9 \
                    or abs(st.get("slow_share", -1) - slow) > 1e-9:
                bad.append("a side: %r, expected %d frames, mean %.1f, median %.1f, share >= 16.7 ms %.1f" % (st, frames, mean, median, slow))
        d = one.get("diff", {})
        if abs(d.get("mean_ms", 0) - 2.0) > 1e-9 or abs(d.get("mean_pct", 0) - 12.5) > 1e-9 or not d.get("ci_ms") or d["ci_ms"][0] <= 0:
            bad.append("the difference %r: +2 ms, +12.5 %%, an interval above 0 expected" % d)
        if both["name"] != "all 2 files" or both["periods"] != 22 or abs(both["sides"]["1"].get("mean_ms", 0) - 18.0) > 1e-9:
            bad.append("two files together: %r" % both)
        res, err = run(text, b)
        if res is None:
            return bad + ["the drift did not run: " + err]
        dd = res[0].get("diff", {}).get("mean_ms", 9)
        if res[0]["periods"] != 19 or abs(dd) > 0.1:
            bad.append("a steady drift: %d periods, side 1 %+.3f ms: 19 periods and no difference expected" % (res[0]["periods"], dd))
        return bad
    bad = check(script)
    if bad:
        fail("scripts/profiling/ab.py:\n  " + "\n  ".join(bad))
    r = subprocess.run([sys.executable, "-I", "-B", str(ROOT / "scripts/perf.py"), "ab", str(a)], capture_output=True,
                       text=True, timeout=120)
    if r.returncode or "side 1 is slower" not in r.stdout:
        fail("scripts/perf.py ab's text:\n" + r.stdout + r.stderr)
    print(r.stdout.rstrip())
    for what, old, new in BROKEN_PY:
        if script.count(old) != 1:
            fail("scripts/profiling/ab.py no longer has the text the broken variant '%s' changes: %r" % (what, old))
        found = check(script.replace(old, new))
        if not found:
            fail("broken variant of scripts/profiling/ab.py '%s' passed" % what)

class HosAbTests(unittest.TestCase):
    def test_wiring(self):
        wiring_checks()

    def test_summary(self):
        with tempfile.TemporaryDirectory(prefix="hos-ab-") as tmp:
            summary_checks(tmp)
