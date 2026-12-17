"""Restart-off 8-bit draws given NVN's 0xFF (vertex 255) on MoltenVK: their indices widened zero-extended by LS at the draw (device_policy.h
index8_raw; gpu/vk/widen8.h, gpu/vk/shaders/widen8.comp; Widen8). No game or GPU required.

MoltenVK widens every 8-bit indexed draw's indices to 16 bits itself, in a compute encoder that ends the Metal render pass and begins
it again with loads (MVKCmdDraw.mm convertUint8IndexBuffer), and on its public build makes 0xFF 0xFFFF whatever the draw's restart
state, where Metal restarts. On MoltenVK a restart-off 8-bit draw no range of its pass serves has its indices widened zero-extended by
LS at the draw, its pass ended and begun again for it, and binds those. tests/widen8_test.cpp runs widen8.h and the shader's own code
(shaders/widen8_pair.glsl) on the CPU against NVN's indices and MoltenVK's widening: every value, restart on and off, base vertex and
first index, direct and indirect draws, the table's rules, buffers updated after the widening, the census. Then the shader: its push
block is widen8::Push, its census binding, its SPIR-V header made from it as it is now (when glslangValidator is here). Then the
renderer's source: the fix on MoltenVK's driver only with its switch, Widen8's look ahead gone (the owner's decision, 2026-11-15: under
the E-series' noise), the widening at the draw before begin_pass (the arena taken before the pass ends, the pass end's reason) and its
record between begin_pass's barrier and the pass with its two barriers, the bind paths, the draws that may write memory, the report and
the docs.

python -I -B tests/test_widen8.py [--cxx c++]
"""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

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


def need(text, parts, what):
    for part in parts:
        if part not in text:
            raise SystemExit("%s: %s is gone" % (what, part))


def gate_checks():
    """MoltenVK's driver only, with RX_VK_INDEX8_RAW; push descriptors; Widen8's look ahead, its switch and bench arm gone"""
    vendor = (VK / "device_policy.h").read_text(encoding="utf-8")
    fixes = function(vendor, "inline DevicePolicy device_policy(const DeviceFacts& f) {")
    if "p.index8_raw = f.driver_id == VK_DRIVER_ID_MOLTENVK;" not in fixes or fixes.count("index8_raw") != 1:
        raise SystemExit("device_policy.h: index8_raw is not on for MoltenVK's driver alone")
    if 'over(Sw::index8_raw, "RX_VK_INDEX8_RAW", p.index8_raw);' not in vendor:
        raise SystemExit("device_policy.h: RX_VK_INDEX8_RAW does not turn its fix off and on")
    main = (VK / "vk_main.cpp").read_text(encoding="utf-8")
    if main.count("dev.index8_raw =") != 1 or "dev.index8_raw = dev.policy.index8_raw && dev.push_descriptor;" not in main:
        raise SystemExit("vk_main.cpp: dev.index8_raw is not the fix with push descriptors")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    # (the owner's decision, 2026-11-15: Widen8's look ahead, measured under the E-series' noise, is gone with its switch, its bench
    # arm, its scan and the replay's cursor; index8_raw's widening at the draw stays)
    if (VK / "widen8_scan.h").exists():
        raise SystemExit("gpu/vk/widen8_scan.h is back: Widen8's look ahead was dropped")
    for name in ("device_policy.h", "vk_main.cpp", "vk_draw.cpp", "vk_internal.h", "vk_replay.cpp", "widen8.h"):
        text = (VK / name).read_text(encoding="utf-8")
        for gone in ("RX_VK_WIDEN8", "widen8_on", "dev.widen8", "p.widen8", "fixes.widen8", "replay_cursor", "widen8_scan.h", 'bench_b("widen8")'):
            if gone in text:
                raise SystemExit("%s: %s is back: Widen8's look ahead was dropped" % (name, gone))
    bd = function(draw, "void widen8_before_draw(VkCommandBuffer cmd, const NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo, ")
    if "if (!dev.index8_raw) return;" not in bd:
        raise SystemExit("widen8_before_draw: not index8_raw's")
    need(function(draw, "W8Bind widen8_range(VkCommandBuffer cmd, const DrawArgs& d, const BufferRef& ib, bool restart) {"),
         ["if (!dev.index8_raw || restart) return {};"], "widen8_range")
    raw_reads = len(re.findall(r"dev\.index8_raw\b", draw))
    inside = sum(len(re.findall(r"dev\.index8_raw\b", function(draw, fn))) for fn in (
        "void widen8_before_draw(VkCommandBuffer cmd, const NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo, const SegArenaRef& seg_ib,",
        "W8Bind widen8_range(VkCommandBuffer cmd, const DrawArgs& d, const BufferRef& ib, bool restart) {",
        "void widen8_report(const char* when) {"))
    if raw_reads != inside:
        raise SystemExit("vk_draw.cpp: dev.index8_raw read outside widen8_before_draw, widen8_range and widen8_report")


def widening_checks(draw):
    """Between begin_pass's pass-start barrier and the pass; a full barrier before, the index barrier after; the range of the draw that
    asked for it, from its own binding"""
    bp = function(draw, "void begin_pass(VkCommandBuffer cmd, const Targets& at, VkImageAspectFlags depth_clear_aspect = 0,")
    call = "widen8_before_pass(cmd, ++w8_serial);"
    if bp.count(call) != 1:
        raise SystemExit("begin_pass: the widening is not made once a new pass")
    before(bp, "pass_start_barrier(cmd);", call, "begin_pass: the widening after the pass-start barrier")
    before(bp, 'full_barrier(cmd, "barrier (after BC slice loads)");', call, "begin_pass: the widening after the BC slice loads")
    before(bp, call, "vkCmdBeginRendering(cmd, &ri);", "begin_pass: the widening before the pass")
    keep = "same = pass_keeps(ps, at) && !depth_clear_aspect && !color_clear_mask;"
    before(bp, keep, "if (same) return;", "begin_pass: a kept pass returns before anything is recorded")
    before(bp, keep, call, "begin_pass: no widening for a pass already open")
    before(bp, keep, "end_pass(cmd);", "begin_pass: pass_keeps decides whether the pass is kept")
    keeps = function(draw, "bool pass_keeps(const Pass& ps, const Targets& at) {")
    need(keeps, ["ps.open && ps.depth == at.depth_view && (!at.depth || ps.depth_layout == at.depth_layout) &&",
                 "ps.n == at.n && ps.width == at.width && ps.height == at.height;",
                 "same = ps.color[i] == at.color_view[i];"], "pass_keeps")
    wb = function(draw, "void widen8_before_pass(VkCommandBuffer cmd, uint64_t serial) {")
    order = ["t.begin(serial, c);", "std::exchange(w8_at_draw, W8AtDraw{});",
             "if (ask.serial != serial || ask.cmd != c || !ask.dst || cmd != rec_cmd || !cur) return;", "if (!wp.pipe) return;",
             "t.ranges.push_back({ask.want.ibuf, ask.n, ask.want.indirect,", "w8_tally.at_draw_ranges.fetch_add(1",
             'full_barrier(cmd, "barrier (before a draw\'s 8-bit indices are widened)");',
             "vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, wp.pipe);", "vkCmdPushDescriptorSetKHR(", "vkCmdDispatch(",
             "descriptors_disturbed();", "vkCmdPipelineBarrier2(cmd, &dep);"]
    for a, b in zip(order, order[1:]):
        before(wb, a, b, "widen8_before_pass")
    need(wb, ["b.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;", "b.dstStageMask = VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;",
              "b.dstAccessMask = VK_ACCESS_2_INDEX_READ_BIT;",
              "const widen8::Push pc{(uint32_t)(ask.src.offset - sw.offset), (uint32_t)ask.n};",
              "sw.range = (sw.range + 3) & ~3ull;", "dev.props.limits.minStorageBufferOffsetAlignment",
              "(uint64_t)(uintptr_t)ask.dst.buffer, ask.dst.offset});", "{ask.dst.buffer, ask.dst.offset, widen8::dst_bytes(ask.n)}",
              "{wp.census, 0, 4 * widen8::kCensusWords}", "vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, wp.layout, 0, 3, wr);"],
         "widen8_before_pass")
    if re.search(r"\bgpu_buffer_bind(_imported)?\(", wb):
        raise SystemExit("widen8_before_pass: a binding of its own (the draw's own binding is widen8_before_draw's)")
    pipe = function(draw, "const W8Pipe& w8_pipe() {")
    need(pipe, ["create_buffer_cached(census_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, c.census, c.census_alloc, &mapped, false)",
                "std::memset(mapped, 0, census_bytes);", "flush_mapped(c.census_alloc, census_bytes);", "li.bindingCount = 3"], "w8_pipe")
    need(function(draw, "uint32_t w8_census(const W8Pipe& wp) {"),
         ["invalidate_mapped(wp.census_alloc, 4 * widen8::kCensusWords);", "return wp.census_words[0];"], "w8_census")
    mem = (VK / "vk_memory.cpp").read_text(encoding="utf-8")
    bi = function(mem, "BufferRef gpu_buffer_bind_imported(uint64_t gpu, uint64_t size, uint64_t* to_end) {")
    for bad in ("pool_of(", "pool_lookup(", "import_for(", "mirror_sync(", "mirror_make("):
        if bad in bi:
            raise SystemExit("gpu_buffer_bind_imported: %s may import, make or sync" % bad)
    need(bi, ["imported.upper_bound(gpu)", "size > p.hi - gpu", "mirror_on() && mirror_upload && p.mstate != Pool::MIRROR_REFUSED",
              "alias_dirty = true;", "p.last_value = mem_rec_value", "*to_end = p.hi - gpu;", "return {p.buffer, gpu - p.lo, size, 0};",
              "gpu >= (1ull << 40)"], "gpu_buffer_bind_imported")
    if "BufferRef gpu_buffer_bind_imported(uint64_t gpu, uint64_t size, uint64_t* to_end);" not in \
            (VK / "vk_internal.h").read_text(encoding="utf-8"):
        raise SystemExit("vk_internal.h: gpu_buffer_bind_imported is not declared")


def at_draw_checks(draw):
    """(index8_raw) Before begin_pass, outside the pass and after the segment gathers: a restart-off 8-bit draw no range of the open pass
    serves is widened at the draw from its own binding; the arena taken before its pass ends; the pass end said; restart as
    dynamic_state sets it"""
    fn = function(draw, "void widen8_before_draw(VkCommandBuffer cmd, const NvnState& s, const DrawArgs& d, VkPrimitiveTopology topo, "
                        "const SegArenaRef& seg_ib,")
    order = ["if (!dev.index8_raw) return;", "const bool restart = draw_restart(s, topo, false);", "if (restart) return;",
             "seg_ib ? BufferRef{seg_ib.buffer, seg_ib.offset, seg_ib.size, seg_ib.address}",
             "gpu_buffer_bind(d.ibuf, indirect ? 4 : index_bytes(d), false);", "if (!ib) return;",
             "const bool keeps = pass_keeps(pass(), at);", "const bool served = keeps && !t.last_writes &&",
             "t.find(w8_serial, c, d.ibuf, indirect ? 0 : (uint64_t)d.count, indirect, (uint64_t)(uintptr_t)ib.buffer,\n"
             "                               ib.offset);",
             "if (!widen8::at_draw(dev.index8_raw, restart, served)) return;",
             "uint64_t n = (uint64_t)d.count;", "if (indirect && seg_ib) {", "n = seg_ib.size;",
             "const BufferRef held = gpu_buffer_bind_imported(d.ibuf, 1, &to_end);",
             "n = held.buffer == ib.buffer && held.offset == ib.offset ? to_end : 0;",
             "if (!n || cmd != rec_cmd || !cur || n > (indirect ? widen8::kMostIndirect : widen8::kMostDirect) || !w8_pipe().pipe ||",
             "!(dst = seg_arena_take(widen8::dst_bytes(n), align))) {", "w8_tally.at_draw_unbound.fetch_add(1",
             "if (keeps) {", "perf_lines::why(perf_lines::PassEnd::Index8Raw);\n        end_pass(cmd);",
             "w8_at_draw = {w8_serial + 1, c, {d.ibuf, indirect ? 0 : (uint64_t)d.count, indirect}, ib, dst, n};"]
    for a, b in zip(order, order[1:]):
        before(fn, a, b, "widen8_before_draw")
    if fn.count("end_pass(") != 1 or fn.count("seg_arena_take(") != 1:
        raise SystemExit("widen8_before_draw: one arena take, one pass end")
    if not fn.rstrip().endswith("        end_pass(cmd);\n    }\n"
                                "    w8_at_draw = {w8_serial + 1, c, {d.ibuf, indirect ? 0 : (uint64_t)d.count, indirect}, ib, dst, n};"):
        raise SystemExit("widen8_before_draw: the request is not its last statement, made whenever the arena was taken")
    d = function(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    for site in ("gpu_buffer_bind(d.ibuf, 4, false);", "gpu_buffer_bind(d.ibuf, index_bytes(d), false);"):
        if site not in d:
            raise SystemExit("draw: its 8-bit bind is not the binding widen8_before_draw widens (%s)" % site)
    call = ("    if (d.indexed && d.itype == 0 && !d.mesh && !room && d.prim != NVN_DRAW_PRIMITIVE_QUADS)\n"
            "        widen8_before_draw(cmd, s, d, topo, seg_ib, at);")
    if d.count("widen8_before_draw(") != 1 or call not in d:
        raise SystemExit("draw: the widening at the draw is not asked for once, for the 8-bit indexed draws that bind 8-bit indices")
    before(d, "if (kMacPaths && !seg_build().pending.empty()) {", call, "draw: the widening at the draw after the segment gathers it may read")
    before(d, "const bool recorded = !(p.fallback && d.mesh) || batched || fallback_record(cmd, p, d);", call,
           "draw: after the mesh fallback's dispatches")
    # (Integration 39, MeshBatch: the widening at the draw, which may end the pass (a batch's too: end_pass emits it first), is asked
    # before the draw goes into an open batch's segment: a batch's restart-off 8-bit draws end the batch for the widening at the draw)
    before(d, call, "cmd = mesh_batch_cmd(cmd);   // (MeshBatch: the open batch's draws go into its segment)",
           "draw: the widening at the draw before a batch's segment")
    before(d, call, "begin_pass(cmd, at);", "draw: the widening at the draw before its pass begins again")
    rule = function(draw, "bool draw_restart(const NvnState& s, VkPrimitiveTopology topo, bool mesh) {")
    dyn = function(draw, "void dynamic_state(VkCommandBuffer cmd, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, bool mesh, const Program& p) {")
    mine = " ".join(rule[rule.index("return ") + 7:rule.index(";", rule.index("return "))].split())
    theirs = " ".join(dyn[dyn.index("d.restart = ") + 12:dyn.index(";", dyn.index("d.restart = "))].split())
    if mine != theirs:
        raise SystemExit("draw_restart is not dynamic_state's primitive restart rule: %r, %r" % (mine, theirs))
    perf = (VK / "perf_lines.h").read_text(encoding="utf-8")
    if "Index8Raw," not in perf or '"a draw\'s other work",\n                                         "restart-off 8-bit indices"};' not in perf:
        raise SystemExit("perf_lines.h: PerfInstr L1 does not name the pass ends of the widening at the draw")


def bind_checks(draw):
    """The two 8-bit binds: the range where Table::find gives one, else the 8-bit bind as before; the draws that may write memory"""
    d = function(draw, "void draw(VkCommandBuffer cmd, NvnState& s, const DrawArgs& d) {")
    use = "const W8Bind w8 = d.itype == 0 && !widen_u8 ? widen8_range(cmd, d, ib, cb.dyn.restart) : W8Bind{};"
    bind16 = "if (w8) bind_index(cmd, w8.buffer, w8.offset, VK_INDEX_TYPE_UINT16);"
    if d.count(use) != 2 or d.count(bind16) != 2:
        raise SystemExit("draw: the direct and indirect 8-bit binds do not both ask widen8_range")
    if "else bind_index(cmd, ib.buffer, ib.offset, itype);" not in d or \
            "bind_index(cmd, ib.buffer, ib.offset, itype, index8_bind_size(dev.index8_size, d));" not in d:
        raise SystemExit("draw: a draw without a range no longer binds its 8-bit indices as before")
    ind = d[d.index("if (d.indirect) {\n        // (longshot) the records the draw reads"):d.index("} else if (room) {")]
    before(ind, "gpu_buffer_bind(d.ibuf, 4, false);", use, "draw: the indirect range asked for with the draw's own binding")
    direct = d[d.index("} else if (d.indexed) {\n        const uint32_t unit"):]
    before(direct, "gpu_buffer_bind(d.ibuf, index_bytes(d), false);", use, "draw: the direct range asked for with the draw's own binding")
    before(d, "dynamic_state(cmd, s, at, topo, d.mesh && !p.fallback, p);", use, "draw: restart's state set before the range is asked for")
    before(d, "begin_pass(cmd, at);", "widen8_drawn(cmd, p);", "draw: a draw's memory writes noted after its pass begins")
    before(d, "widen8_drawn(cmd, p);", "if (d.mesh) {", "draw: every draw's memory writes noted, mesh and quad draws too")
    before(d, "widen8_drawn(cmd, p);", "if (d.prim == NVN_DRAW_PRIMITIVE_QUADS) {   // (quads", "draw: quad draws' writes noted")
    dr = function(draw, "void widen8_drawn(VkCommandBuffer cmd, const Program& p) {")
    need(dr, ["w8_drawn16 = false;", "t.live(w8_serial, (uint64_t)(uintptr_t)cmd)", "t.drawn(writes_memory(p));"], "widen8_drawn")
    rg = function(draw, "W8Bind widen8_range(VkCommandBuffer cmd, const DrawArgs& d, const BufferRef& ib, bool restart) {")
    need(rg, ["if (!dev.index8_raw || restart) return {};",
              "pass().open ? t.find(w8_serial, c, d.ibuf, indirect ? 0 : (uint64_t)d.count, indirect,",
              "(uint64_t)(uintptr_t)ib.buffer, ib.offset)", "(r ? w8_tally.off_at_draw : w8_tally.off_8bit).fetch_add(1",
              "w8_drawn16 = true;", "return {(VkBuffer)(uintptr_t)r->dst_buffer, r->dst_offset};"], "widen8_range")
    # (perf_drawn lives in vk_draw_quirks.cpp; it reads w8_drawn16 through draw_glue::drawn_16bit)
    quirks = (VK / "vk_draw_quirks.cpp").read_text(encoding="utf-8")
    perf = function(quirks, "void perf_drawn(VkCommandBuffer cmd, const Program& p, const DrawArgs& d, VkPrimitiveTopology topo,")
    if "f.index8 = d.indexed && d.itype == 0 && d.prim != NVN_DRAW_PRIMITIVE_QUADS && !draw_glue::drawn_16bit();" not in perf:
        raise SystemExit("perf_drawn: PerfInstr's L3 counts a draw bound with widened indices as one MoltenVK splits for")
    if "bool drawn_16bit() { return w8_drawn16; }" not in draw:
        raise SystemExit("draw_glue::drawn_16bit: not Widen8's w8_drawn16")
    rep = function(draw, "void draw_index8_report(const char* when) {")
    if "widen8_report(when);" not in rep:
        raise SystemExit("draw_index8_report: the widening is not reported with the frame statistics")
    wr = function(draw, "void widen8_report(const char* when) {")
    need(wr, ["if (!dev.index8_raw && !made) return;", "w8_census(w8_pipe())", "t.off_at_draw.load()", "t.off_8bit.load()",
              "t.at_draw_ranges.load()", "t.at_draw_splits.load()", "t.at_draw_unbound.load()"], "widen8_report")


def shader_checks():
    shader = (VK / "shaders" / "widen8.comp").read_text(encoding="utf-8")
    header = (VK / "widen8.h").read_text(encoding="utf-8")
    block = shader[shader.index("uniform P {"):shader.index("} pc;")]
    fields = [f.strip() for f in block[block.index("{") + 1:].replace("uint", "", 1).strip().rstrip(";").split(",")]
    push = header[header.index("struct Push {"):header.index("};", header.index("struct Push {"))]
    members = re.findall(r"^\s*uint32_t (\w+);", push, re.M)
    if fields != members:
        raise SystemExit("widen8.comp's push constants %s are not widen8::Push's %s" % (fields, members))
    if '#include "widen8_pair.glsl"' not in shader or "layout(local_size_x = 64) in;" not in shader or \
            "constexpr uint32_t kGroup = 64;" not in header or "widen8_pair(gl_GlobalInvocationID.x);" not in shader:
        raise SystemExit("widen8.comp does not run widen8_pair.glsl, the code the CPU test runs, in groups of kGroup")
    if "layout(std430, binding = 2) buffer Census { uint census_words[]; };" not in shader:
        raise SystemExit("widen8.comp: no census at binding 2, the third buffer widen8_before_pass pushes")
    pair = (VK / "shaders" / "widen8_pair.glsl").read_text(encoding="utf-8")
    if "if (ff != 0u) atomicAdd(census_words[0u], ff);" not in pair or "dst_words[t] = lo | (hi << 16u);" not in pair:
        raise SystemExit("widen8_pair.glsl: not zero-extended, or the 0xFF met not counted in census word 0")


def docs_checks():
    docs = (ROOT / "docs" / "dev" / "reference" / "switches.md").read_text(encoding="utf-8")
    if "| `RX_VK_INDEX8_RAW=0` or `1` |" not in docs:
        raise SystemExit("docs/dev/reference/switches.md: RX_VK_INDEX8_RAW is not described")
    if "RX_VK_WIDEN8" in docs or "`widen8` as" in docs:
        raise SystemExit("docs/dev/reference/switches.md: Widen8's look ahead or its bench arm is still described")


def spirv_words(text):
    return re.findall(r"0x[0-9a-fA-F]{8}", text[text.index("{"):])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="c++")
    args = parser.parse_args()
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    gate_checks()
    widening_checks(draw)
    at_draw_checks(draw)
    bind_checks(draw)
    shader_checks()
    docs_checks()
    with tempfile.TemporaryDirectory(prefix="widen8-") as tmp:
        glslang = shutil.which("glslangValidator")
        if glslang:
            out = Path(tmp) / "widen8_comp_spv.h"
            subprocess.run([glslang, "-V", "--target-env", "vulkan1.3", "--vn", "WIDEN8_COMP_SPV", "-o", str(out),
                            str(VK / "shaders" / "widen8.comp")], check=True, capture_output=True)
            if spirv_words(out.read_text()) != spirv_words((VK / "shaders" / out.name).read_text()):
                raise SystemExit("shaders/widen8_comp_spv.h is not made from widen8.comp as it is now (glslangValidator -V "
                                 "--target-env vulkan1.3 --vn WIDEN8_COMP_SPV -o widen8_comp_spv.h widen8.comp)")
        else:
            print("glslangValidator not found: the SPIR-V header not checked")
        exe = Path(tmp) / "widen8"
        subprocess.run([args.cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "tests" / "widen8_test.cpp"),
                        "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
    print("widen8: source checks passed")


if __name__ == "__main__":
    main()
