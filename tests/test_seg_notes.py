"""A segmented variant is never noted (gpu/vk/vk_draw.cpp pipeline_note, dispatch()'s compute notes; reports/2026-11-14-seg-consumer-plan.md
4.3 item 3): no game, no GPU.

pipeline_note and dispatch()'s note lines (between its "before" SSBO dump and the compute pipeline's bind) are cut out of the source
and compiled with stand-ins for the notes file, the pipeline state list and the compute notes. A variant with seg.hash != 0
(program_segmented's: its descriptors bound as pieces) makes no state_record, no PipeNote write and no compute_variant_note,
compute_note or state_record_compute, and leaves Program::dispatched alone; a plain variant (seg.hash 0) is noted as before, which
--base compares with B2's cut line by line.

    python -I -B tests/test_seg_notes.py [--cxx g++] [--arch x86_64] [--source <tree>] [--base <B2 tree>]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
typedef int VkPrimitiveTopology;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
struct SegSig { uint64_t hash = 0; };
struct Program {
    uint64_t key = 0, variant = 0;
    SegSig seg;
    mutable std::atomic<bool> dispatched{false};
};
struct NvnState { uint32_t words[8]{}; };
struct Texture {};
struct Targets { int n = 1, samples = 1, depth_format = 0; const Texture* depth = nullptr; int color_format[8]{}; };
struct PipeNote {
    uint64_t key = 0, prog = 0, variant = 0;
    uint32_t topo = 0, n = 0, samples = 0, depth_format = 0, color_format[8]{};
    bool has_depth = false;
    NvnState s;
};
bool env_on(const char* name) { const char* v = getenv(name); return v && *v && strcmp(v, "0") != 0; }
int state_records = 0, compute_variant_notes = 0, compute_notes = 0, state_record_computes = 0;
void state_record(const Program&, const NvnState&, const Targets&, VkPrimitiveTopology, const uint8_t*) { state_records++; }
void compute_variant_note(uint64_t, uint64_t) { compute_variant_notes++; }
void compute_note(uint64_t) { compute_notes++; }
void state_record_compute(uint64_t) { state_record_computes++; }
std::mutex note_mu;
FILE* note_file = nullptr;
std::unordered_set<uint64_t> noted;
void notes_open_locked(const char*) { note_file = tmpfile(); }
long note_bytes() { return note_file ? (fflush(note_file), ftell(note_file)) : 0; }
void dump_ssbos(VkCommandBuffer, const Program&, const char*) {}
bool note_file_packed = true, notes_write_failed = false;
bool note_new_locked(uint64_t key) { return noted.insert(key).second; }
std::string pipe_notes_path() { return "notes"; }
void logf(const char*, ...) {}
namespace note_pack {
inline bool append(FILE* f, const std::string&, const uint8_t* rec, size_t n, bool) { return fwrite(rec, 1, n, f) == n; }
}

@NOTE@

void dispatch_notes(VkCommandBuffer cmd, const Program& p) {
@DISPATCH_NOTES@
}

int main() {
    NvnState s;
    Targets at;
    const uint8_t types[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    Program plain, seg;
    plain.key = 0x1111, plain.variant = 3;
    seg.key = 0x1111, seg.variant = 3, seg.seg.hash = 0x5e6000000000002aull;
    const bool p1 = pipeline_note(0xA1, plain, s, at, 4, types);
    const bool p2 = pipeline_note(0xA1, plain, s, at, 4, types);
    const bool p3 = pipeline_note(0xA2, plain, s, at, 4, nullptr);
    std::printf("PLAIN note new=%d again=%d other=%d state_records=%d bytes=%ld noted=%zu\n", p1, p2, p3, state_records, note_bytes(),
                noted.size());
    dispatch_notes(nullptr, plain);
    dispatch_notes(nullptr, plain);
    std::printf("PLAIN dispatch variant_notes=%d compute_notes=%d state_record_computes=%d dispatched=%d\n", compute_variant_notes,
                compute_notes, state_record_computes, (int)plain.dispatched.load());
    const int records = state_records, variants = compute_variant_notes, computes = compute_notes, rcomputes = state_record_computes;
    const long bytes = note_bytes();
    const size_t keys = noted.size();
    const bool s1 = pipeline_note(0xB1, seg, s, at, 4, types);
    const bool s2 = pipeline_note(0xA1 ^ 0xFF, seg, s, at, 4, nullptr);
    dispatch_notes(nullptr, seg);
    dispatch_notes(nullptr, seg);
    std::printf("SEG note=%d,%d state_records=%d bytes=%ld noted=%zu variant_notes=%d compute_notes=%d state_record_computes=%d "
                "dispatched=%d\n", s1, s2, state_records - records, note_bytes() - bytes, noted.size() - keys,
                compute_variant_notes - variants, compute_notes - computes, state_record_computes - rcomputes, (int)seg.dispatched.load());
    return 0;
}
"""


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def outcome(tree, out, a):
    draw = (tree / "gpu/vk/vk_draw.cpp").read_text(encoding="utf-8")
    note = block(draw, "bool pipeline_note(uint64_t key, const Program& p")
    # (the compute notes end at the bind, or where main's #252 queues the owed optimized build before it)
    start = '    dump_ssbos(cmd, p, "before");\n'
    at = draw.index(start) + len(start)
    ends = [draw.find(e, at) for e in ("    if (p.optimize_owed.load(std::memory_order_relaxed)",
                                       "    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.compute_pipeline);")]
    notes = draw[at:min(e for e in ends if e >= 0)]
    cpp = out.with_suffix(".cpp")
    cpp.write_text(FIXTURE.replace("@NOTE@", note).replace("@DISPATCH_NOTES@", notes), encoding="utf-8")
    cmd = [a.cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", str(cpp), "-o", str(out)]
    if a.arch:
        cmd[1:1] = ["-arch", a.arch]
    subprocess.run(cmd, check=True, timeout=300)
    env = {k: v for k, v in os.environ.items() if k != "RX_VK_NO_PROGRAM_CACHE"}
    run = subprocess.run((["arch", "-" + a.arch] if a.arch else []) + [str(out)], capture_output=True, text=True, env=env, timeout=60,
                         check=True)
    return run.stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cxx", default="g++")
    ap.add_argument("--arch", default=None)
    ap.add_argument("--source", type=Path, default=ROOT)
    ap.add_argument("--base", type=Path, default=None)
    a = ap.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix="seg-notes-") as tmp:
        got = outcome(a.source.resolve(), Path(tmp) / "notes", a)
        print(got, end="")
        plain = [line for line in got.splitlines() if line.startswith("PLAIN")]
        if "PLAIN note new=1 again=0 other=1 state_records=2" not in got or "PLAIN dispatch variant_notes=1 compute_notes=1 "\
                "state_record_computes=1 dispatched=1" not in got:
            failures.append("a plain variant is not noted as it was")
        if "SEG note=0,0 state_records=0 bytes=0 noted=0 variant_notes=0 compute_notes=0 state_record_computes=0 dispatched=0" not in got:
            failures.append("a segmented variant was noted (pipeline notes, the state list or the compute notes)")
        if a.base:
            base = [line for line in outcome(a.base.resolve(), Path(tmp) / "base", a).splitlines() if line.startswith("PLAIN")]
            if plain != base or not base:
                failures.append("a plain variant's notes differ from B2's cut")
            print("plain variant: %s B2's cut" % ("==" if plain == base and base else "!="))
    if failures:
        print("\n".join("FAIL: " + f for f in failures))
        sys.exit(1)
    print("PASS: segmented variants are never noted; plain variants as before")


if __name__ == "__main__":
    main()
