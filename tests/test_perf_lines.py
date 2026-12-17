"""The PerfInstr measurement lines (gpu/vk/perf_lines.h, vk_perf.cpp): log-only, off unless RX_VK_PERF_LINES=1 (L1-L6) or
RX_VK_GPU_TIMELINE=1|2 (T1) is set, and RX_VK_BENCH_AB's A/B arm for RX_VK_BENCH. No game or GPU required.

Runs tests/perf_lines_test.cpp: perf_lines.h's bookkeeping on the CPU (why passes end and the passes begun again on the same
attachments, the bytes loaded and stored and the leading whole clears, the 8-bit/fan/occlusion counts, the mesh fallback runs, the
discards and what reads them, the readback waits by thread and kind, the GPU timeline's per-frame fields, frame types and top spans,
the bench's verdict and hash) and what each hook costs with its switch off and on. Then checks the renderer's source: every hook is
behind its switch (one flag load off), each pass end names its reason where the replay op does not, the host records discards only
with the switch, the calibrated-timestamp extension is asked for only with RX_VK_GPU_TIMELINE, the bench's B arm reaches only the
switches it names, and the readback line's in-place count.

python -I -B tests/test_perf_lines.py --headers <Vulkan-Headers/include> [--cxx c++]
"""
import argparse
import re
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def function(source, start):
    """A function's body from its first line to its closing brace at the start of a line"""
    at = source.find(start)
    if at < 0:
        raise SystemExit("%s is missing" % start.rstrip(" {("))
    body = source[at:]
    return body[:body.index("\n}\n")]


def before(text, first, then, what):
    a, b = text.find(first), text.find(then)
    if a < 0 or b < 0 or a > b:
        raise SystemExit("%s: %r is not before %r" % (what, first, then))


def said_before_end(body, reason, what):
    """reason's why() is the statement right before an end_pass in body"""
    if not re.search(r"perf_lines::why\(perf_lines::PassEnd::%s\);\n\s*end_pass\(" % reason, body):
        raise SystemExit("%s: its pass end is not said to be %s right before it" % (what, reason))


GUARD = re.compile(r"if \((perf_lines::lines\(\)|perf_timeline_on\(\))( (\|\| (perf_lines::lines\(\)|perf_timeline_on\(\))|&& !dry))?\)")


def check_source():
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    replay = (VK / "vk_replay.cpp").read_text(encoding="utf-8")
    texture = (VK / "vk_texture.cpp").read_text(encoding="utf-8")
    main = (VK / "vk_main.cpp").read_text(encoding="utf-8")
    perf = (VK / "vk_perf.cpp").read_text(encoding="utf-8")
    fps = (VK / "vk_fps.cpp").read_text(encoding="utf-8")
    quirks = (VK / "vk_draw_quirks.cpp").read_text(encoding="utf-8")   # (count_rewrite_records, perf_drawn)
    nvn = (ROOT / "host" / "nvn_native.c").read_text(encoding="utf-8")
    thread = (ROOT / "host" / "hos_thread.c").read_text(encoding="utf-8")
    backend = (ROOT / "host" / "rx_backend.c").read_text(encoding="utf-8")
    rx = (ROOT / "gpu" / "render" / "rx_nvn.h").read_text(encoding="utf-8")

    # (every hook in the replay and the draw path is behind its switch: off, one flag load)
    for name, src in (("vk_draw.cpp", draw), ("vk_replay.cpp", replay)):
        lines = src.splitlines()
        for i, line in enumerate(lines):
            for call in re.findall(r"\b(perf_(?:pass_begins|cleared|drawn|dispatched|dispatch_span|span_end|readback)|draw_perf_op|"
                                   r"perf_lines::pass_end)\(", line):
                if line.lstrip().startswith(("void ", "static void ", "///", "//")):
                    continue
                # (on its line, or a guard opening the statement or block it is in, at most 3 lines above)
                if not any(GUARD.search(g) for g in [line] + lines[max(0, i - 3):i]):
                    raise SystemExit("%s: %s is called without its switch: %s" % (name, call, line.strip()))
    # (main's replay has no dry pass to leave out: the hook is its one call, behind its switch)
    if replay.count("draw_perf_op(") != 1 or "if (perf_lines::lines()) [[unlikely]] draw_perf_op(s, h.op, a, avail);" not in replay:
        raise SystemExit("vk_replay.cpp: the op hook is not the replay's one, behind the switch")
    rep = function(replay, "void replay(VkCommandBuffer& cmd, NvnState& s, const uint8_t* p, const TurfActorSnapshot& turf_actor,")
    before(rep, "perf_lines::OpScope perf_op_scope;", "for (;;) {", "replay: the op is not cleared when the replay returns")
    before(rep, "draw_perf_op(s, h.op, a, avail);", "switch (h.op) {", "replay: the op is not known before it is recorded")
    if "case NOP_DISCARD" in rep:
        raise SystemExit("replay: NOP_DISCARD does something besides being counted")

    end = function(draw, "void end_pass(VkCommandBuffer cmd) {")
    before(end, "perf_lines::pass_end(ps.open);", "if (!ps.open) return;", "end_pass: a pass end's reason is not taken first")
    # (a deferred clear's pass, begun in end_pass, is counted as it ends there, with the end's own reason)
    before(end, "begin_pass(cmd, pend.at,", "perf_lines::pass_end(ps.open);", "end_pass: the deferred clears' pass is not counted")
    before(end, "perf_lines::tls.said = said;", "perf_lines::pass_end(ps.open);", "end_pass: the end's reason lost to the clears' pass")
    before(end, "vkCmdEndRendering(cmd);", "perf_span_end(cmd);", "end_pass: the span ends before the pass")
    begin = function(draw, "void begin_pass(VkCommandBuffer cmd, const Targets& at, VkImageAspectFlags depth_clear_aspect = 0,")
    said_before_end(begin, "TargetChange", "begin_pass")
    # (MeshBatch: rec, the command buffer the pass is recorded into: cmd, or a batch's first segment, whose rendering cmd begins later)
    before(begin, "perf_pass_begins(rec, at, ca, at.depth ? depth_clear_aspect : 0);", "vkCmdBeginRendering(cmd, &ri);", "begin_pass: the pass is counted after it begins")
    # (MeshCountDraws: a count draw's rewrite, and its end_pass, live in count_rewrite_records, which count_rewrite and the mesh
    # fallback's count draws (fallback_record_count, its own pass end said MeshFallback first) both call)
    for src, start, reason in ((draw, "uint16_t draw_hazards(", "Hazard"), (draw, "bool fallback_record(", "MeshFallback"),
                               (draw, "bool fallback_record_count(", "MeshFallback"),
                               (quirks, "bool count_rewrite_records(VkCommandBuffer cmd,", "CountDraw"),
                               (draw, "void reactive_scene_draw(", "ReactiveCopy"), (draw, "bool mesh_indirect_convert(", "MeshArgs")):
        said_before_end(function(src, start), reason, start.rstrip("("))
    d = function(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    said_before_end(d, "Gathers", "draw's segment gathers")
    said_before_end(d, "MeshArgs", "draw's mesh arguments")
    # (each place draw() counts a recorded draw counts it here too: the mesh fallback's, the native mesh draws', the indirect quads'
    # (IndirectQuads), the direct quads', the rest; the count line carries ProvokingFirst's provoking_note; at the three non-mesh ones
    # FanKey's census line comes between, which test_fan_key requires right after the count, and at the common end (the rest)
    # FanIndirect's census line after it, which test_fan_indirect requires right after FanKey's: exactly one place)
    sites = re.findall(r"st_draws\+\+, ps\.draws\+\+, census_draw\(s, p\.key\), provoking_note\(s, p, d, game_topo\);\n"
                       r"(?:[ \t]*census_fan_draw\(\*pe, pl, topo, d\.prim\);[^\n]*\n"
                       r"([ \t]*fan_indirect_note\(fan_way, p, d, \(bool\)count_records\);[^\n]*\n)?)?(\s*)(.*)\n", d + "\n")
    if len(sites) != 6 or sum(1 for note, _, _ in sites if note) != 1 or any(
            rest != "if (perf_lines::lines() || perf_timeline_on()) [[unlikely]] perf_drawn(cmd, p, d, topo, ps.draws);"
            for _, _, rest in sites):
        raise SystemExit("draw: not every recorded draw is counted right after it is (%d places)" % len(sites))
    # (main's #443: a part's pass ends in split_part, which maybe_split calls or a plain draw asks for: said there where it is)
    split = "void split_part(VkCommandBuffer& cmd) {" if "void split_part(VkCommandBuffer& cmd) {" in replay else \
        "void maybe_split(VkCommandBuffer& cmd) {"
    # (main removed the parallel replay and its record_segment: the parts' ends left are these)
    for start, reason in ((split, "PartSplit"), ("VkCommandBuffer admission_handoff(", "Handoff"),
                          ("void bench_replay(", "RecordingEnd"), ("void finish_recording(uint64_t value) {", "RecordingEnd")):
        said_before_end(function(replay, start), reason, start.split("(")[0])

    # (the ops whose pass ends are not said: their own reason, in of_op)
    for start in ("void clear_after_draws(VkCommandBuffer cmd) {", "void dispatch(VkCommandBuffer cmd, NvnState& s,"):
        if "perf_lines::why(" in function(draw, start):
            raise SystemExit("%s: said, though its op names it" % start)

    # (T1)
    collect = function(replay, "void gpu_time_collect(Recording& r) {")
    before(collect, "perf_part_done(r.slot, read ? t[0] : 0, read ? t[1] : 0);", "if (!read) return", "gpu_time_collect")   # (main returns fo_collect there)
    rec = function(replay, "Recording& begin_recording(uint64_t value) {")
    before(rec, "gpu_time_collect(r);", "perf_part_begin(r.slot, r.cmd);", "begin_recording: the slot's last part read first")
    before(rec, "gpu_time_begin(r);", "perf_part_begin(r.slot, r.cmd);", "begin_recording")
    sub = function(replay, "void submit_recording(Recording& r, bool signal_value = true, uint64_t signal_at = 0) {")
    before(sub, "perf_part_held(r.slot);", "pend.cbs.push_back(cb[i]);", "submit_recording: a held recording's submit is its batch's")
    before(sub, "perf_part_submit(r.slot);", "submit_or_retry(si, r.fence);", "submit_recording: stamped at the queue call")
    if "perf_batch_sent();" not in function(replay, "void queue_flush_locked() {"):
        raise SystemExit("queue_flush_locked: the batch's submit is not stamped on its recordings")
    if "perf_present_called();" not in function(replay, "void present_tagged(const nvn_tex* t, const int crop[4], uint64_t generation) {"):
        raise SystemExit("present: the game's present call is not noted")
    dp = function(replay, "void do_present(const nvn_tex* t, const int crop[4], uint64_t native_generation = 0) {")
    before(dp, "Recording& r = begin_recording(value);", "perf_frame_end(st_barriers, std::exchange(present_perf_host, 0));", "do_present: the present's part is not its frame's")
    before(dp, "presents++;", "perf_frame_end(st_barriers, std::exchange(present_perf_host, 0));", "do_present")
    if "if (const char* calibrated = perf_timeline_extension(exts)) want.push_back(calibrated);" not in main:
        raise SystemExit("vk_main.cpp: the calibrated-timestamp extension is not asked for through perf_timeline_extension")
    before(main, "load_device(dev.device);", "perf_device_made();", "vk_main.cpp: T1 set up before the device's functions")
    ext = function(perf, "const char* perf_timeline_extension(const std::vector<VkExtensionProperties>& exts) {")
    before(ext, "if (!perf_lines::g_timeline) return nullptr;", "cal_ext =", "perf_timeline_extension: asked for without the switch")
    if "perf_wants_sleep_timing();" not in fps:
        raise SystemExit("vk_fps.cpp: the host's sleep timing is not kept on for the PerfInstr lines")

    # (L5) the readback waits' kinds, from what invalidate() decided
    inv = function(replay, "void invalidate(uint64_t gpu, uint64_t size) {")
    for part in ("waited_value = true, waited_part = parted, waited_held = in_place_after;",
                 "perf_readback(perf_lines::wait_kind(waited_value, waited_part, part, waited_held), d, w0_asleep);"):
        if part not in inv:
            raise SystemExit("invalidate: %s is gone" % part)
    if "out[0] = hos_poll_asleep_ns();" not in backend or "int64_t hos_poll_asleep_ns(void) {" not in thread:
        raise SystemExit("host: the present poll's time asleep does not include the sleep it is in")

    # (L4) the host records discards only with the switch; the op is the last before the count
    if not re.search(r"NOP_CLEAR_BUF,[^\n]*\n\s*NOP_DISCARD,[^\n]*\n\s*NOP_COUNT_", rx):
        raise SystemExit("rx_nvn.h: NOP_DISCARD is not the last op")
    for name in ("nvnCommandBufferDiscardColor", "nvnCommandBufferDiscardDepthStencil"):
        body = function(nvn, "NV(%s) {" % name)
        before(body, "if (!discards_recorded()) return;", "REC(CB(P(0)), NOP_DISCARD, nvn_p_discard)", name)
    if 'r = env_on("RX_VK_PERF_LINES")' not in function(nvn, "static int discards_recorded(void) {"):
        raise SystemExit("nvn_native.c: discards are recorded under another switch")

    # (L1) a recorded discard changes nothing the replay does: the mesh conversion's scan and the fallback's batch go on past it
    if "NOP_DISCARD" not in function(replay, "void mesh_conv_at_barrier(").split("};")[0]:
        raise SystemExit("vk_replay.cpp: NOP_DISCARD stops mesh_conv_at_barrier's scan (not in pass_ops)")
    if "NOP_DISCARD" not in function(replay, "bool fallback_batch_goes_on(").split("};")[0]:
        raise SystemExit("vk_replay.cpp: NOP_DISCARD flushes the fallback batch (not in fallback_batch_goes_on's kState)")

    # (B1) the B arm reaches only the switches it names
    for part in ('!perf_lines::bench_b("dedupe_off")', 'perf_lines::bench_b("pass_barrier")'):
        if texture.count(part) != 1:
            raise SystemExit("vk_texture.cpp: %s is not the barrier switch's one B arm" % part)
    if replay.count('perf_lines::bench_b("chunk")') != 1:
        raise SystemExit("vk_replay.cpp: the part size's B arm")
    bench = function(replay, "void bench_frame(int64_t presents, const nvn_tex* shown) {")
    for part in ("perf_bench(true, ab && i >= block && i < 2 * block);", "gpu_time_collect_all();", "hashes.push_back(perf_bench_read());",
                 "perf_bench(false, false);", "perf_lines::bench_verdict("):
        if part not in bench:
            raise SystemExit("bench_frame: %s is gone" % part)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    parser.add_argument("--headers", required=True)
    args = parser.parse_args()
    check_source()
    with tempfile.TemporaryDirectory(prefix="perf-lines-") as tmp:
        exe = Path(tmp) / "perf-lines"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread", "-I", args.headers, "-I", str(VK),
                        str(ROOT / "tests" / "perf_lines_test.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("source checks: ok")


if __name__ == "__main__":
    main()
