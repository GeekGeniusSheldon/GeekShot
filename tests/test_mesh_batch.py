"""MeshBatch: on MoltenVK the mesh fallback's draws of one render pass are drawn in that pass, their dispatches first
(gpu/vk/mesh_batch.h; reports/2026-11-14-mesh-batch.md). No game or GPU required.

Runs tests/mesh_batch_test.cpp: command shapes recorded without and with batching by a model of vk_draw.cpp's order of decisions,
both run on a model of a tile GPU; every read must see the same writer, the final memory and the order of the draws must be the
same, the batched command lists valid; named cases for each hazard (records, payload, ring, commands, query scopes, game barriers,
dispatches, copies, target changes, part splits, memory writes, attachments read or written across a virtual split, feedback loops,
draws left out after their conversion or pass end, count and rotated draws, clears, a full batch, a records set refused), random
streams, and controls the checks must catch. Then the same against mutants of mesh_batch.h (each must fail), and the source checks
that pin vk_draw.cpp's wiring to the model (the order of the decisions in draw(), the guards in mesh_indirect_convert, fallback_record
and fallback_record_count, begin_pass, end_pass, the clears, the segment and its emission, the switch).

    python -I -B tests/test_mesh_batch.py [--cxx c++] [--streams N] [--no-mutants]
"""
import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

# (each must make the fixture fail: a rule of mesh_batch.h taken away)
MUTANTS = [
    ("join: a member sampling a written attachment", "        if (sampled & (written | seg_written)) return Refuse::Sampled;\n", ""),
    ("join: the current segment's writes not asked", "if (sampled & (written | seg_written))", "if (sampled & written)"),
    ("join: a program that may write memory", "        if (writes) return Refuse::Writes;\n", ""),
    ("join: a sealed batch", "        if (sealed) return Refuse::Sealed;\n", ""),
    ("holds: a sealed batch", "bool holds() const { return open && !sealed; }", "bool holds() const { return open; }"),
    ("draw: a memory write not a real split", "(memory || (sampled & written_real)", "((sampled & written_real)"),
    ("draw: a read across a split not a real split", "(memory || (sampled & written_real) || ", "(memory || "),
    ("draw: a write across a split not a real split", " || (writes & sampled_real))) {", ")) {"),
    ("draw: writes not kept for the segment", "seg_written |= writes, seg_sampled |= sampled;", "seg_sampled |= sampled;"),
    ("draw: a memory write does not seal", "        if (memory) sealed = true;\n", ""),
    ("split: the segment's samples not kept", "written_real |= seg_written, sampled_real |= seg_sampled;", "written_real |= seg_written;"),
    ("split: the segment's writes not kept for real splits", "written |= seg_written, written_real |= seg_written,", "written |= seg_written,"),
    ("runs: the real splits merged", "if (i == real.size() || real[i]) f(first, i), first = i;", "if (i == real.size()) f(first, i), first = i;"),
]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def require(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def in_order(text, parts, what):
    at = 0
    for p in parts:
        i = text.find(p, at)
        require(i >= 0, "%s: %r missing or out of order" % (what, p))
        at = i + len(p)


def source_checks():
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    switch = (VK / "vk_draw_mesh_batch.cpp").read_text(encoding="utf-8")   # (the batch's switch, moved out of vk_draw.cpp)
    require('#include "mesh_batch.h"' in draw, "vk_draw.cpp: mesh_batch.h not included")
    on = block(switch, "bool mesh_batch_on() {")
    in_order(on, ["if (!dev.policy.mesh_batch) return false;", "if (tools || dump_on() || rec::on()) return false;",
                  'return mesh_batch_members() || perf_lines::bench_b("mesh_batch");'],
             "mesh_batch_on (MoltenVK only, the switch or the bench's B arm, no dump, recorder thread or parallel replay)")
    members = block(switch, "int mesh_batch_members() {")
    require('static const int n = [] {' in members and 'getenv("RX_VK_MESH_BATCH")' in members and "mesh_batch::parse_members" in members,
            "mesh_batch_members: RX_VK_MESH_BATCH not read once through parse_members")
    # draw(): the order of the decisions the model makes
    d = block(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    in_order(d, ["MeshBatchOwed mesh_owed;", "mesh_indirect_convert(cmd, d);", "writes = draw_hazards(cmd, p, s, at, samples);",
                 "const bool joined = !batched && p.fallback && d.mesh && mesh_bp_open() && mesh_batch_join(cmd, p, at, writes_memory(p));",
                 "const bool recorded = !(p.fallback && d.mesh) || batched || fallback_record(cmd, p, d);", "mesh_batch_slot = nullptr;",
                 "if (joined) mesh_batch_member(cmd);",
                 "mesh_batch_opens = p.fallback && d.mesh && !joined && !batched && mesh_batch_on() && !writes_memory(p);", "begin_pass(cmd, at);",
                 "mesh_batch_opens = false;", "cmd = mesh_batch_cmd(cmd);",
                 "const uint16_t stencil = at.depth && s.ds.st && has_stencil(at.depth_format) ? 1u << 8 : 0u;",
                 "b.st.draw(attachments_sampled(at), (uint16_t)(writes | stencil), writes_memory(p));", "ps.written |= writes;"],
             "draw()")
    tail = d[d.index("cmd = mesh_batch_cmd(cmd);"):]
    for w in ("end_pass(", "full_barrier(", "vkCmdPipelineBarrier", "vkCmdCopy", "vkCmdFill", "vkCmdDispatch", "cmd_update_buffer(",
              "gpu_write(", "replay_admit("):
        require(w not in tail, "draw(): %s after the segment redirect (a segment holds draws only)" % w)
    require(d.count("SKIP_HERE()") > 10 and "mesh_batch_slot = nullptr;\n    if (!recorded) {" in d,
            "draw(): the joining member's set not cleared before a left-out draw returns")
    conv = block(draw, "bool mesh_indirect_convert(VkCommandBuffer cmd, const DrawArgs& d) {")
    in_order(conv, ["if (!mesh_batch_holds(cmd)) {", "perf_lines::why(perf_lines::PassEnd::MeshArgs);", "end_pass(cmd);", "} else {",
                    "mesh_batch_owed = true;", "vkCmdFillBuffer(cmd, mesh_ring"], "mesh_indirect_convert")
    rec = block(draw, "bool fallback_record(VkCommandBuffer cmd, Program& p, const DrawArgs& d) {")
    in_order(rec, ["FallbackBuffers* f = mesh_batch_slot;", "if (!f && !fallback_buffers_of(p, f))", "provoking_fallback(p, d, f->area_words)",
                   "fallback_record_count(cmd, p, d, *f, rot)", "if (!mesh_batch_slot) {", "end_pass(cmd);", "mesh_batch_owed = true;",
                   "full_barrier(cmd);"], "fallback_record")
    count = block(draw, "bool fallback_record_count(VkCommandBuffer cmd, Program& p, const DrawArgs& d, FallbackBuffers& f,")
    in_order(count, ["if (!mesh_batch_slot) {", "end_pass(cmd);", "mesh_batch_owed = true;", "full_barrier(cmd);"], "fallback_record_count")
    join = block(draw, "bool mesh_batch_join(VkCommandBuffer cmd, const Program& p, const Targets& at, bool writes) {")
    in_order(join, ["cmd != b.primary ? Refuse::Recording : b.st.join(same, writes, attachments_sampled(at), mesh_batch_most())",
                    "desc_carry(VK_NULL_HANDLE, false)", "fallback_buffers_of(p, f)", "batch_records_of(b.st.members, f->records_bytes, r)",
                    "mesh_batch_set = *f;", "mesh_batch_set.records = r.buffer", "mesh_batch_slot = &mesh_batch_set;"], "mesh_batch_join")
    member = block(draw, "void mesh_batch_member(VkCommandBuffer cmd) {")
    in_order(member, ["if (!mesh_batch_segment_begin()) {", "end_pass(cmd);", "mesh_bp().st.split();", "mesh_batch_owed = false;",
                      "ps.draws = 0;", "ps.sampled.clear(), ps.sampled_targets = 0, ps.written = 0;"], "mesh_batch_member")
    records = block(draw, "bool batch_records_of(int j, uint64_t bytes, BatchRecords& out) {")
    require("mesh_area::affordable(bytes, used, allowed)" in records and "VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT" in records,
            "batch_records_of: not within the allowance, or not an indirect buffer as the records are")
    # (MeshBatch: begin_pass's segment is the batch's; where it is not, the rendering is begun in cmd right there)
    bp = block(draw, "void begin_pass(VkCommandBuffer cmd")
    in_order(bp, ["pass_start_barrier(cmd);", "const VkCommandBuffer rec = mesh_batch_open(cmd, at, ri) ? mesh_bp().segs.back() : cmd;",
                  "perf_pass_begins(rec, at, ca, at.depth ? depth_clear_aspect : 0);", "gprof_begin(rec);", "ps.sampled.clear(), ps.sampled_targets = 0, ps.written = 0;",
                  "if (rec == cmd) vkCmdBeginRendering(cmd, &ri);", "ps.open = true;"], "begin_pass")
    op = block(draw, "bool mesh_batch_open(VkCommandBuffer cmd, const Targets& at, const VkRenderingInfo& ri) {")
    in_order(op, ["!mesh_batch_opens || cmd != rec_cmd || !cur || at.has_block_images", "!mesh_batch_on()", "!desc_carry(VK_NULL_HANDLE, false)",
                  "b.ri.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;", "b.inh.rasterizationSamples = at.samples;",
                  "b.primary = cmd;", "if (!mesh_batch_segment_begin()) return false;", "b.st.begin();"], "mesh_batch_open")
    seg = block(draw, "bool mesh_batch_segment_begin() {")
    in_order(seg, ["VK_COMMAND_BUFFER_LEVEL_SECONDARY", "ii.pNext = &mesh_bp().inh;",
                   "VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT",
                   "if (!segs.empty()) vkEndCommandBuffer(segs.back());", "segs.push_back(cb);", "draw_binds_carry(cb);"],
             "mesh_batch_segment_begin")
    emit = block(draw, "VkCommandBuffer mesh_batch_emit() {")
    in_order(emit, ["vkEndCommandBuffer(b.segs.back());", "gprof_begin(cmd);", "b.st.runs(", "vkCmdEndRendering(cmd);",
                    'full_barrier(cmd, "barrier (pass start)");', "vkCmdBeginRendering(cmd, &b.ri);",
                    "vkCmdExecuteCommands(cmd, (uint32_t)(to - from), b.segs.data() + from);", "b.st.close(), b.segs.clear();"],
             "mesh_batch_emit")
    ep = block(draw, "void end_pass(VkCommandBuffer cmd) {")
    in_order(ep, ["if (!ps.open) return;", "mesh_batch_owed = false;", "const bool batch = mesh_bp_open();", "if (batch) cmd = mesh_batch_emit();",
                  "vkCmdEndRendering(cmd);", "if (batch) draw_binds_carry(cmd);", "ps.open = false;"], "end_pass")
    cc = block(draw, "void clear_color_target(VkCommandBuffer cmd, NvnState& s, int index, const float rgba[4], uint32_t mask) {")
    in_order(cc, ["clear_after_draws(cmd);", "begin_pass(cmd, at);\n    cmd = mesh_batch_cmd(cmd);",
                  "mesh_bp().st.draw(0, (uint16_t)(1u << index), false);", "vkCmdClearAttachments(cmd"], "clear_color_target")
    # (a whole depth clear that opens the pass is its attachments' load ops (begin_pass); otherwise it clears in the batch's segment,
    # which is MeshBatch's: written before it, as clear_color_target's is)
    cd = block(draw, "void clear_depth_stencil(VkCommandBuffer cmd, NvnState& s, float depth, bool depth_mask, uint32_t stencil,")
    in_order(cd, ["clear_after_draws(cmd);", "begin_pass(cmd, at, aspect, val);", "begin_pass(cmd, at);", "\n        cmd = mesh_batch_cmd(cmd);",
                  "mesh_bp().st.draw(0, 1u << 8, false);", "vkCmdClearAttachments(cmd"], "clear_depth_stencil")
    owed = block(draw, "struct MeshBatchOwed {")
    in_order(owed, ["if (!kMacPaths || !mesh_batch_owed) return;", "mesh_batch_owed = false;", "if (!mesh_bp().st.open) return;", "end_pass(mesh_bp().primary);"],
             "MeshBatchOwed")
    carry = block(draw, "void draw_binds_carry(VkCommandBuffer to) {")
    in_order(carry, ["CmdBound& cb = bound();", "cb.dyn_valid = false, cb.vb_valid = false, cb.pipeline = VK_NULL_HANDLE;",
                     "cb.vertex_set.on = false, cb.ib.on = false;",
                     "pushed()[1].cmd = VK_NULL_HANDLE;", "if (!desc_carry(to, true))"], "draw_binds_carry")
    dc = block(draw, "bool desc_carry(VkCommandBuffer to, bool record) {")
    in_order(dc, ["CmdBound& cb = bound();", "if (!cb.desc.valid || !cb.desc.prog) return true;", "vkCmdBindDescriptorSets(to, VK_PIPELINE_BIND_POINT_GRAPHICS",
                  "VK_IMAGE_LAYOUT_GENERAL", "vkCmdPushDescriptorSetKHR(to, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout", "g.cmd = to;"], "desc_carry")
    require("if (bp == VK_PIPELINE_BIND_POINT_GRAPHICS) last_desc_set = set;" in block(draw, "bool bind_descriptors(VkCommandBuffer cmd, VkPipelineBindPoint bp, const Program& p) {"),
            "bind_descriptors: the graphics set bound not kept for desc_carry")
    begin = block(draw, "void draw_begin_recording(int slot, VkCommandBuffer cmd, uint64_t value) {")
    in_order(begin, ["r.c1_at.reset();", "mesh_batch_recording_begun(r);", "cur = &r;"], "draw_begin_recording")
    begun = block(draw, "void mesh_batch_recording_begun(RecordingRes& r) {")
    in_order(begun, ["if (r.batch_pool) vkResetCommandPool(dev.device, r.batch_pool, 0);", "r.batch_used = 0;", "mesh_batch_owed = false;"],
             "mesh_batch_recording_begun")
    require("X(vkCmdExecuteCommands)" in (VK / "vk_loader.h").read_text(encoding="utf-8"), "vk_loader.h: vkCmdExecuteCommands not loaded")
    # (RX_VK_RECORDER: the call is carried in order with the rest, though a batch is not made while the recorder is on)
    require("A(vkCmdExecuteCommands)" in (VK / "vk_recorder.h").read_text(encoding="utf-8")
            and "#define vkCmdExecuteCommands(...) (::mkwvk::note_work(), ::mkwvk::rec::rx_vkCmdExecuteCommands(__VA_ARGS__))"
            in (VK / "vk_work.h").read_text(encoding="utf-8"), "vk_recorder.h / vk_work.h: vkCmdExecuteCommands not carried")
    require("draw_mesh_batch_report(when, 120.0);" in (VK / "vk_replay.cpp").read_text(encoding="utf-8"),
            "vk_replay.cpp: the vk: mesh batch line not with the frame statistics")
    docs = (ROOT / "docs" / "dev" / "reference" / "switches.md").read_text(encoding="utf-8")
    require("| `RX_VK_MESH_BATCH=0` or `<n>` |" in docs, "docs/dev/reference/switches.md: RX_VK_MESH_BATCH not documented")
    require("TransformFeedback" not in draw and "TransformFeedback" not in (VK / "vk_replay.cpp").read_text(encoding="utf-8"),
            "transform feedback is recorded now: the batch's run rules must take it into account")


def build(cxx, include, out, extra=()):
    subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", *extra, "-I", str(include),
                    str(ROOT / "tests" / "mesh_batch_test.cpp"), "-o", str(out)], check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cxx", default="c++")
    ap.add_argument("--streams", type=int, default=20000)
    ap.add_argument("--no-mutants", action="store_true")
    args = ap.parse_args()
    source_checks()
    print("source checks: ok")
    header = (VK / "mesh_batch.h").read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="mesh-batch-") as tmp:
        tmp = Path(tmp)
        exe = tmp / "mesh-batch"
        build(args.cxx, VK, exe)
        r = subprocess.run([str(exe), str(args.streams)], capture_output=True, text=True, timeout=600)
        print(r.stdout, end="")
        require(r.returncode == 0 and "ALL PASS" in r.stdout, "tests/mesh_batch_test.cpp failed:\n" + r.stdout + r.stderr)
        if not args.no_mutants:
            survived = []
            for i, (name, old, new) in enumerate(MUTANTS):
                require(header.count(old) == 1, "mutant %r: its text is not in mesh_batch.h once" % name)
                inc = tmp / ("m%d" % i)
                inc.mkdir()
                (inc / "mesh_batch.h").write_text(header.replace(old, new), encoding="utf-8")
                m = tmp / ("m%d.exe" % i)
                # (a mutant that only drops a parameter's last use is killed by its behaviour, not by -Wunused-parameter)
                build(args.cxx, inc, m, ("-Wno-unused-parameter",))
                mr = subprocess.run([str(m), str(max(2000, args.streams // 4))], capture_output=True, text=True, timeout=600)
                killed = mr.returncode != 0
                first = next((ln for ln in mr.stdout.splitlines() if ln.startswith("FAIL")), "")
                print("mutant %-55s %s %s" % (name, "killed" if killed else "SURVIVED", first[:160]))
                if not killed:
                    survived.append(name)
                shutil.rmtree(inc)
            require(not survived, "mutants survived: %s" % ", ".join(survived))
            print("%d mutants of mesh_batch.h, all killed" % len(MUTANTS))
    print("the mesh fallback's batches: the same reads, the same memory, the same order: ok")


if __name__ == "__main__":
    main()
