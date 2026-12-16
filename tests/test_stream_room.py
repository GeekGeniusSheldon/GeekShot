"""No draw is left out for want of room in the recording's stream, whatever the switches (reports/2026-11-15-stream-room.md). No game
or GPU required.

Run #36 (Integration 40, reports/2026-11-15-mac-startup-36-windowed.md) left out 11,756 draws that depend on the provoking vertex
(ProvokingFirst), "no room for its list in the stream of the recording it was drawn in", 0.6-0.9 a frame; I39's runs with MeshBatch on
122-174 each. The stream was never full (the most a recording held: 292 KB of 2 MB, none grown): those draws were recorded in an open
mesh batch's segment (MeshBatch), a secondary command buffer the recording's executes, and the list's write asked for the recording's
own command buffer. Runs tests/stream_room_test.cpp, cut out of gpu/vk/vk_draw.cpp (the recording's streams, MeshBatch's gate, redirect and
records_into_recording, ProvokingFirst's tally, list, room and write, DrawIdDirect's record, and from draw(): the list's decision, what
follows its admission, the direct quads and the binds) on a model of the replay and of the GPU:

- matrix: run #36's frame 60 times under each of 16 switch sets (MeshBatch on and off, the stream growing or RX_VK_STREAM_GROW_OFF, a
  2 MB or a 4 KB first stream, admission handoffs or none). Every draw the GPU draws once, in the game's order, with NVN's provoking
  vertex wherever the stream can hold the list; none left out;
- full-between: RX_VK_STREAM_GROW_OFF, room at the decision and the draw's own uploads filling the stream before its draw;
- handoff-no-room, no-memory: an admission handoff after the decision, into a recording whose stream cannot hold the list (growth off,
  or the system making no buffer): drawn as it was, logged and counted;
- drawid-segment: a direct draw of a program reading the draw index (DrawIdDirect), in an open batch's segment: drawn from its record
  in the recording's stream.

--source <tree> runs the same cases on another tree's vk_draw.cpp (Integration 40's leaves draws out: the cases fail there).

python -I -B tests/test_stream_room.py --headers <Vulkan-Headers/include> [--cxx c++] [--arch x86_64] [--source <tree>]
"""
import argparse
import os
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
CASES = ["matrix", "full-between", "handoff-no-room", "no-memory", "drawid-segment"]


def block(text, marker, start_at=0):
    """From marker to the brace closing the first one after it"""
    start = text.index(marker, start_at)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def between(text, start, end, start_at=0):
    """From start (included) to end (left out)"""
    a = text.index(start, start_at)
    return text[a:text.index(end, a)]


def after(text, start, end, start_at=0):
    """From after start to end (both left out)"""
    a = text.index(start, start_at) + len(start)
    return text[a:text.index(end, a)]


def fixture(tree):
    vk = tree / "gpu" / "vk"
    draw = (vk / "vk_draw.cpp").read_text(encoding="utf-8")
    quirks_path = vk / "vk_draw_quirks.cpp"   # (the provoking-first, draw-id and quad glue, moved out of vk_draw.cpp)
    quirks = quirks_path.read_text(encoding="utf-8") if quirks_path.exists() else draw
    internal = (vk / "vk_internal.h").read_text(encoding="utf-8")
    draw_h = (vk / "vk_draw.h").read_text(encoding="utf-8")
    fn = draw.index("void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    body = block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    if body.count("    cmd = mesh_batch_cmd(cmd);   // (MeshBatch: the open batch's draws go into its segment)") != 1:
        raise SystemExit("draw(): the open batch's redirect is not there once (the fixture's draw_model makes it in its place)")
    parts = {
        "@DRAWARGS@": block(draw_h, "struct DrawArgs {"),
        "@BUFFERREF@": block(internal, "struct BufferRef {"),
        "@SEGARENAREF@": block(internal, "struct SegArenaRef {"),
        "@RECORDING_RES@": block(draw, "struct RecordingRes {"),
        "@STREAM@": "\n".join(block(draw, m) for m in ["bool stream_insert(", "bool stream_next(", "bool stream_reserve(", "uint64_t stream_alloc("]),
        # (the batch's compile-time gate, mac_paths.h; a tree from before it has no caller of it)
        "@MESH_BP_OPEN@": block(draw, "bool mesh_bp_open() {") if "bool mesh_bp_open() {" in draw else "",
        "@MESH_BATCH_CMD@": block(draw, "VkCommandBuffer mesh_batch_cmd(VkCommandBuffer cmd) {"),
        "@RECORDS@": block(draw, "bool records_into_recording(VkCommandBuffer cmd) {") if "bool records_into_recording(" in draw else "",
        # (provoking_list's gate where the tree has it, the topic's #703: a device without provokingVertexLast, on macOS)
        "@PROVOKING_FIRST@": block(quirks, "bool provoking_first() {") if "bool provoking_first() {" in quirks else "",
        "@QUIRKS_TYPES@": between((vk / "vk_draw_quirks.h").read_text(encoding="utf-8"), "std::vector<uint8_t>& provoking_spare();",
                                  "/// (Widen8") if quirks is not draw else "",
        "@TALLY@": block(quirks, "struct ProvokingTally {"),
        "@PROVOKING@": between(quirks, "std::vector<uint8_t>& provoking_spare() {", "/// (the fix for the mesh fallback) The static index list"),
        "@PROVOKING_ROOM@": block(draw, "ProvokingRoom provoking_room(VkCommandBuffer cmd, const DrawArgs& d) {")
                            if "ProvokingRoom provoking_room(" in draw else "",
        "@DRAWID@": between(quirks, "struct DrawIdTally {", "static_assert(sizeof(VkDrawIndirectCommand) == 16"),
        "@SIZES@": between(draw, "uint64_t indirect_bytes(const DrawArgs& d) {", "uint64_t mesh_args_bytes("),
        "@DECIDE@": between(draw, "    const VkPrimitiveTopology game_topo = topo;", "    PipeEntry* pe;", fn),
        # (after the draw's admission, the last place its recording can change, to the segmented variant: Integration 40 has nothing)
        "@ROOM@": after(draw, "        cmd = replay_admit(cmd, dl.data(), dl.size());\n    }\n", "    // (longshot, SegBind: after the seam", fn),
        "@QUADS@": between(draw, "        if (d.count < 4) SKIP_HERE();", "        quad_drawn(p, false);\n", fn) + "        quad_drawn(p, false);\n",
        "@BINDS@": between(draw, "    if (d.indirect) {\n        // (longshot) the records the draw reads", "    st_draws++, ps.draws++", fn),
    }
    text = (ROOT / "tests" / "stream_room_test.cpp").read_text(encoding="utf-8")
    for key, value in parts.items():
        if text.count(key) != 1:
            raise SystemExit("stream_room_test.cpp: %s is not there once" % key)
        text = text.replace(key, value)
    return text


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--headers", type=Path, required=True)
    ap.add_argument("--arch", default=None, help="x86_64: built with -arch x86_64 and run under Rosetta")
    ap.add_argument("--source", type=Path, default=ROOT, help="the tree whose gpu/vk is cut (default: this one)")
    ap.add_argument("cases", nargs="*", default=CASES)
    a = ap.parse_args()
    for c in a.cases:
        if c not in CASES:
            raise SystemExit("unknown case %s (%s)" % (c, ", ".join(CASES)))
    tree = a.source.resolve()
    failed = []
    with tempfile.TemporaryDirectory(prefix="stream-room-") as tmp:
        cpp, exe = Path(tmp) / "stream_room_test.cpp", Path(tmp) / "stream_room_test"
        cpp.write_text(fixture(tree), encoding="utf-8")
        cmd = [a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-variable",
               "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-Wno-unused-but-set-variable", "-I", str(a.headers),
               "-I", str(tree / "gpu" / "vk"), str(cpp), "-o", str(exe)]
        if a.arch:
            cmd[1:1] = ["-arch", a.arch]
        if (tree / "gpu" / "vk" / "flat_map.h").exists():   # (main's #231: RecordingRes' c1_at is a FlatMap)
            cmd[1:1] = ["-include", str(tree / "gpu" / "vk" / "flat_map.h")]
        if subprocess.run(cmd).returncode != 0:
            raise SystemExit("stream_room_test.cpp did not build against %s" % tree)
        env = {k: v for k, v in os.environ.items() if not k.startswith("RX_VK_")}
        for c in a.cases:
            run = (["arch", "-" + a.arch] if a.arch else []) + [str(exe), c]
            r = subprocess.run(run, capture_output=True, text=True, env=env, timeout=300)
            print(r.stdout, end="")
            if r.returncode != 0 or not r.stdout.rstrip().endswith("PASS"):
                failed.append(c)
    if failed:
        raise SystemExit("FAIL: %s (%s)" % (", ".join(failed), tree))
    print("ALL PASS: no draw left out for want of stream room (%d cases)" % len(a.cases))


if __name__ == "__main__":
    main()
