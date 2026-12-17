"""RX_VK_LMEM_LOG: what each SPIR-V module asks of memory a thread, and the first binds of its pipelines (gpu/vk/private_memory.h;
reports/2026-11-14-metal-scratch.md). Log-only.

In run 22 the game's IOAccelerator memory grew from 17 to 53 GB in steps as programs ran for the first time. A program's local
memory (Maxwell LDL/STL) is a Private array of the size it declares (spirv_emit_context.cpp DefineLocalMemory), which SPIRV-Cross
makes a thread array; a GPU backs such an array for every thread it can keep resident. The switch names the modules that ask for it.

  1. Real back end modules (tests/private_memory_ir.cpp: local memory of 0, 64, 4096, 65536 and 1024 bytes with computed and
     constant word offsets, shared memory, compute, vertex and fragment stages, through EmitSPIRV with this Mac's profile) are read
     here, independently of the renderer: every OpVariable's storage class and type size, the access chains on each Private or
     Function variable and whether their first index is a constant, the local size. The Private bytes are the declared local memory
     rounded up to words, the workgroup bytes the declared shared memory, the computed accesses exactly where the offsets are.
  2. The renderer's scan (private_memory::scan) gives the same numbers on every module, and on hand-made modules with structs,
     vectors, matrices, a 64-bit array length, LocalSizeId and Function variables; words that are not a module give nothing.
  3. The census and the first binds: a module once, named only from the minimum, the cap, the count by size; a pipeline counted once,
     a line at most once a second; the switch read from RX_VK_LMEM_LOG only, off unless set to something other than 0.
  4. Where the renderer calls them: vk_progcache.cpp notes every module where it notes its phis (the three places), vk_draw.cpp each
     game pipeline's bind (compute, graphics, mesh fallback), the header included before vk_work.h, and nothing in the translator.

    python -I -B tests/test_private_memory.py --cxx clang++ --spirv-headers <SPIRV-Headers/include> [--jobs N]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--spirv-headers", "{spirv_headers}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags: checked on Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

PRIVATE, FUNCTION, WORKGROUP = 6, 7, 4


def words_of(path):
    data = Path(path).read_bytes()
    return list(struct.unpack("<%dI" % (len(data) // 4), data))


def read_module(w):
    """The sizes as declared, read here: (private, function, workgroup, private_vars, function_vars, workgroup_vars, largest,
    largest_chains, largest_computed, local size), or None for words that do not walk as a module"""
    if len(w) < 5 or w[0] != 0x07230203:
        return None
    size, const, ptr, var, order = {}, {}, {}, {}, []
    totals = {PRIVATE: [0, 0], FUNCTION: [0, 0], WORKGROUP: [0, 0]}
    local, local_ids = [0, 0, 0], None
    at = 5
    while at < len(w):
        op, n = w[at] & 0xFFFF, w[at] >> 16
        if n == 0 or n > len(w) - at:
            return None
        a = w[at:at + n]
        if op == 20:
            size[a[1]] = 1
        elif op in (21, 22):
            size[a[1]] = a[2] // 8
        elif op in (23, 24):
            size[a[1]] = size.get(a[2], 0) * a[3]
        elif op == 28:
            size[a[1]] = size.get(a[2], 0) * const.get(a[3], 0)
        elif op == 30:
            size[a[1]] = sum(size.get(m, 0) for m in a[2:])
        elif op == 32:
            size[a[1]], ptr[a[1]] = 8, (a[2], a[3])
        elif op in (43, 50):
            const[a[2]] = a[3] | (a[4] << 32 if n >= 5 else 0)
        elif op == 16 and n >= 6 and a[2] == 17:
            local = list(a[3:6])
        elif op == 331 and n >= 6 and a[2] == 38:
            local_ids = a[3:6]
        elif op == 59 and a[1] in ptr:
            nbytes = size.get(ptr[a[1]][1], 0)
            if a[3] in totals:
                totals[a[3]][0] += nbytes
                totals[a[3]][1] += 1
            if a[3] in (PRIVATE, FUNCTION):
                var[a[2]] = [nbytes, 0, 0]
                order.append(a[2])
        elif op in (65, 66, 67) and n >= 5 and a[3] in var:
            var[a[3]][1] += 1
            var[a[3]][2] += a[4] not in const
        at += n
    if local_ids:
        local = [const.get(i, 0) if i else 0 for i in local_ids]
    largest = [0, 0, 0]
    for vid in sorted(order):
        v = var[vid]
        if v[0] > largest[0] or (v[0] == largest[0] and v[2] > largest[2]):
            largest = list(v)
    return (totals[PRIVATE][0], totals[FUNCTION][0], totals[WORKGROUP][0], totals[PRIVATE][1], totals[FUNCTION][1],
            totals[WORKGROUP][1], largest[0], largest[1], largest[2], tuple(local))


def instruction(op, *operands):
    return [((len(operands) + 1) << 16) | op, *operands]


def hand_modules():
    """Modules made here, with what read_module must find in them (and so must the renderer's scan)"""
    head = [0x07230203, 0x00010600, 0, 100, 0]
    body = []
    body += instruction(17, 1)                                   # OpCapability Shader
    body += instruction(331, 2, 38, 30, 31, 32)                  # OpExecutionModeId %2 LocalSizeId %30 %31 %32
    body += instruction(21, 3, 32, 0)                            # %3 u32
    body += instruction(22, 4, 32)                               # %4 f32
    body += instruction(23, 5, 4, 3)                             # %5 vec3 f32: 12
    body += instruction(24, 6, 5, 4)                             # %6 mat4x3: 48
    body += instruction(43, 3, 30, 8) + instruction(43, 3, 31, 4) + instruction(43, 3, 32, 2)
    body += instruction(21, 7, 64, 0)                            # %7 u64
    body += instruction(43, 7, 8, 3, 0)                          # %8 u64 3 (two value words)
    body += instruction(30, 9, 3, 6, 5)                          # %9 struct {u32, mat, vec3}: 4 + 48 + 12 = 64
    body += instruction(28, 10, 9, 8)                            # %10 struct[3]: 192
    body += instruction(43, 3, 11, 1000)
    body += instruction(28, 12, 3, 11)                           # %12 u32[1000]: 4000
    body += instruction(20, 13)                                  # %13 bool: 1
    body += instruction(32, 14, PRIVATE, 10) + instruction(32, 15, PRIVATE, 12) + instruction(32, 16, FUNCTION, 12)
    body += instruction(32, 17, WORKGROUP, 12) + instruction(32, 18, FUNCTION, 13) + instruction(32, 19, PRIVATE, 3)
    body += instruction(32, 20, 12, 12)                          # %20 StorageBuffer: not counted
    body += instruction(59, 14, 40, PRIVATE)                     # %40 Private struct[3]: 192
    body += instruction(59, 15, 41, PRIVATE)                     # %41 Private u32[1000]: 4000
    body += instruction(59, 19, 42, PRIVATE)                     # %42 Private u32: 4
    body += instruction(59, 17, 43, WORKGROUP)                   # %43 Workgroup u32[1000]: 4000
    body += instruction(59, 20, 44, 12)                          # %44 StorageBuffer
    body += instruction(59, 16, 45, FUNCTION)                    # %45 Function u32[1000]: 4000 (ties %41, fewer computed)
    body += instruction(59, 18, 46, FUNCTION)                    # %46 Function bool: 1
    body += instruction(32, 21, PRIVATE, 3)
    body += instruction(65, 21, 50, 41, 47)                      # computed index %47 on %41
    body += instruction(66, 21, 51, 41, 11)                      # constant index on %41
    body += instruction(67, 21, 52, 41, 48, 11)                  # OpPtrAccessChain: element %48 computed
    body += instruction(65, 21, 53, 45, 11)                      # constant on %45
    full = head + body
    return {
        "hand_full": (full, (4196, 4001, 4000, 3, 2, 1, 4000, 3, 2, (8, 4, 2))),
        "hand_header_only": (head, (0, 0, 0, 0, 0, 0, 0, 0, 0, (0, 0, 0))),
        "hand_cut_short": (head + body[:-2], None),
        "hand_zero_length": (head + [0], None),
        "hand_not_spirv": ([0x12345678, 0, 0, 0, 0], None),
    }


SCAN_FIXTURE = r"""
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "private_memory.h"
static std::vector<uint32_t> words(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> w(bytes.size() / 4);
    for (size_t i = 0; i < w.size(); i++)
        w[i] = (uint8_t)bytes[4 * i] | (uint8_t)bytes[4 * i + 1] << 8 | (uint8_t)bytes[4 * i + 2] << 16 | (uint32_t)(uint8_t)bytes[4 * i + 3] << 24;
    return w;
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        const std::vector<uint32_t> w = words(argv[i]);
        const private_memory::Sizes s = private_memory::scan(w.data(), w.size());
        std::printf("SCAN %s ok=%d %llu %llu %llu %u %u %u %llu %u %u %u %u %u\n", argv[i], (int)s.ok, (unsigned long long)s.private_bytes,
                    (unsigned long long)s.function_bytes, (unsigned long long)s.workgroup_bytes, s.private_vars, s.function_vars,
                    s.workgroup_vars, (unsigned long long)s.largest, s.largest_chains, s.largest_computed, s.local_size[0],
                    s.local_size[1], s.local_size[2]);
    }
    std::printf("NULL ok=%d\n", (int)private_memory::scan(nullptr, 0).ok);
    return 0;
}
"""

BEHAVIOUR_FIXTURE = r"""
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "private_memory.h"
static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("CASE %s %s\n", what, ok ? "ok" : "FAIL");
    failures += !ok;
}
int main(int argc, char**) {
    if (argc == 2) {   // (the switch, as this process's environment has it)
        std::printf("ON %d MIN %llu\n", (int)private_memory::on(), (unsigned long long)private_memory::min_bytes());
        return 0;
    }
    using namespace private_memory;
    Census c;
    Sizes big; big.ok = true; big.private_bytes = 65536; big.private_vars = 1; big.largest = 65536; big.largest_chains = 2;
    big.largest_computed = 2; big.workgroup_bytes = 4096; big.local_size[0] = 64; big.local_size[1] = big.local_size[2] = 1;
    Sizes small; small.ok = true; small.private_bytes = 512; small.private_vars = 1; small.largest = 512;
    Sizes none; none.ok = true;
    std::vector<std::string> l = c.note("compute", 0x1234, 0, 0, "compute", big, 100, 1024);
    expect(l.size() == 1 && l[0] == "vk: private memory: compute 0000000000001234 variant 0000000000000000, compute stage: 65536 B a thread "
           "in 1 Private variables, 0 B in 0 Function variables (the largest 65536 B, 2 of its 2 access chains at computed indexes), "
           "4096 B of workgroup memory, local size 64x1x1; 100 SPIR-V words (RX_VK_LMEM_LOG)", "module line");
    expect(c.note("compute", 0x1234, 0, 0, "compute", big, 100, 1024).empty(), "the same module once");
    expect(c.note("graphics", 0x99, 0, 1, "fragment", small, 50, 1024).empty(), "under the minimum: counted, not named");
    expect(c.note("graphics", 0x99, 0, 1, "fragment", small, 50, 256).size() == 0, "the same module, another minimum: still once");
    expect(c.note("graphics", 0x98, 0, 1, "fragment", small, 50, 256).size() == 1, "from the minimum: named");
    expect(c.note("graphics", 0x97, 0, 0, "vertex", none, 50, 0).empty(), "nothing asked: never named, whatever the minimum");
    expect(c.noted == 4 && c.buckets[0] == 1 && c.buckets[1] == 2 && c.buckets[5] == 1 && c.largest == 65536, "counted by size");
    Census cap;
    int named = 0, cap_lines = 0, summaries = 0;
    for (uint32_t i = 0; i < kSummaryEvery; i++)
        for (const std::string& line : cap.note("compute", i, 0, 0, "compute", big, 10, 1024)) {
            named += line.find("compute stage") != std::string::npos;
            cap_lines += line.find("the cap") != std::string::npos;
            summaries += line.find("modules noted, by bytes a thread") != std::string::npos;
        }
    expect(named == (int)kModuleLines && cap_lines == 1 && summaries == 1, "the cap and the count by size");
    char want[512];
    std::snprintf(want, sizeof want, "vk: private memory: %u modules noted, by bytes a thread (Private and Function): 0: 0, 1-1023: 0, "
                  "1024-4095: 0, 4096-16383: 0, 16384-65535: 0, 65536 and more: %u; the largest 65536 B, compute 0000000000000000 compute "
                  "(RX_VK_LMEM_LOG)", kSummaryEvery, kSummaryEvery);
    expect(cap.summary_locked() == want, "the count's line");
    FirstBinds f;
    f.bound(0xA, true, "compute", 0x1234, 65536, "compute", 1024);
    f.bound(0xA, true, "compute", 0x1234, 65536, "compute", 1024);
    f.bound(0xB, false, "graphics", 0x99, 512, "fragment", 1024);
    std::string line;
    double seconds = 0;
    expect(!f.due(&line, &seconds, 1024), "not before a second");
    f.last -= std::chrono::seconds(2);
    expect(f.due(&line, &seconds, 1024) && seconds >= 2.0 && line.rfind("vk: private memory: first binds in 2.0 s: 2 pipelines (1 compute, "
           "1 graphics; 1 and 1 in all), 1 of them with programs of at least 1024 B a thread: compute 0000000000001234 compute 65536 B", 0) == 0,
           "first binds, once each");
    f.last -= std::chrono::seconds(2);
    expect(!f.due(&line, &seconds, 1024), "no line without a first bind since the last");
    f.bound(0xA, true, "compute", 0x1234, 65536, "compute", 1024);
    f.last -= std::chrono::seconds(2);
    expect(!f.due(&line, &seconds, 1024), "a pipeline bound again is not a first bind");
    for (uint64_t h = 0x100; h < 0x100 + kNamedFirstBinds + 2; h++) f.bound(h, true, "compute", h, 4096, "compute", 1024);
    f.last -= std::chrono::seconds(2);
    expect(f.due(&line, &seconds, 1024) && line.find(", and more") != std::string::npos &&
           line.find("10 pipelines (10 compute, 0 graphics; 11 and 1 in all), 10 of them") != std::string::npos, "named at most kNamedFirstBinds");
    expect(std::string(stage_name(0x20)) == "compute" && std::string(stage_name(0x1)) == "vertex" && std::string(stage_name(0x10)) == "fragment" &&
           std::string(stage_name(0x40)) == "task" && std::string(stage_name(0x80)) == "mesh", "stage names");
    expect(std::string(kind_name(true, false, 0x20)) == "compute" && std::string(kind_name(false, true, 0x20)) == "mesh fallback" &&
           std::string(kind_name(false, true, 0x10)) == "mesh fallback graphics" && std::string(kind_name(false, false, 0x1)) == "graphics",
           "kind names");
    std::printf("SUMMARY failures=%d\n", failures);
    return failures ? 1 : 0;
}
"""


def emit_modules(args, folder):
    sources = sorted({p for directory in ("eden/shader_recompiler/backend/spirv", "eden/shader_recompiler/frontend/ir",
                                          "eden/shader_recompiler/ir_opt", "sirit/src") for p in (VK / directory).rglob("*.cpp")})
    flags = ["-std=c++20", "-include", str(VK / "compat" / "longshot_env.h"), "-O1", "-w", "-D_CRT_SECURE_NO_WARNINGS",
             "-DVK_NO_PROTOTYPES", "-DMKWVK_INCLUDES=2"]
    for header in ("algorithm", "cstdio", "cstdlib", "cstring", "functional", "string", "vector"):
        flags += ["-include", header]
    flags += ["-I" + str(p) for p in (VK / "compat", ROOT / "gpu/compat", VK / "eden", ROOT / "gpu/third_party/suyu",
                                      VK / "sirit/include", VK / "sirit/src", args.spirv_headers)]
    (folder / "obj").mkdir()
    jobs = [ROOT / "tests" / "private_memory_ir.cpp", *sources]
    objs = [folder / "obj" / ("%03d.o" % i) for i in range(len(jobs))]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        list(pool.map(lambda job: subprocess.run([args.cxx, *flags, "-c", str(job[0]), "-o", str(job[1])], check=True),
                      zip(jobs, objs)))
    exe = folder / "emit"
    subprocess.run([args.cxx, *flags, *map(str, objs), "-o", str(exe)], check=True)
    modules = folder / "modules"
    clean = {k: v for k, v in os.environ.items() if not k.startswith(("RX_", "EDEN_"))}   # (the translator's switches)
    r = subprocess.run([str(exe), str(modules)], capture_output=True, text=True, env=clean)
    print(r.stdout + r.stderr, end="", flush=True)
    if r.returncode:
        raise SystemExit("FAIL: the module fixture exited %d" % r.returncode)
    info = {}
    for line in r.stdout.splitlines():
        if line.startswith("MODULE "):
            fields = dict(re.findall(r"(\w+)=(\S+)", line))
            info[fields["name"]] = fields
    return modules, info


def build(cxx, source, exe):
    cpp = exe.with_suffix(".cpp")
    cpp.write_text(source, encoding="utf-8")
    r = subprocess.run([cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + str(VK), str(cpp), "-o", str(exe)],
                       capture_output=True, text=True, timeout=300)
    if r.returncode:
        print(r.stdout + r.stderr)
    return r.returncode == 0


def source_checks():
    failures = []
    progcache = (VK / "vk_progcache.cpp").read_text(encoding="utf-8")
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    # (every place a stage's words are noted notes its private memory on the next line)
    words = [m.start() for m in re.finditer(r"\.words = \(uint32_t\)std::min<size_t>\(spirv(?:\[k\])?\.size\(\), UINT32_MAX\);", progcache)]
    notes = re.findall(r"\n\s*note_private_memory\(", progcache)
    if len(words) != 3 or len(notes) != 3:
        failures.append("vk_progcache.cpp: %d places note a stage's words, %d note its private memory (3 each expected)" % (len(words), len(notes)))
    for at in words:
        following = progcache[at:].split("\n", 2)[1]
        if "note_private_memory(" not in following:
            failures.append("vk_progcache.cpp: the stage's words at offset %d are not followed by note_private_memory" % at)
    if "if (!private_memory::on() || k >= p.stages.size()) return;" not in progcache:
        failures.append("vk_progcache.cpp: note_private_memory does not return at once with the switch unset")
    for bind, call in (("vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, optimized ? optimized : pipe);",
                        "private_memory_bound(optimized ? optimized : pipe, p, true);"),
                       ("vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pl), cb.pipeline = pl;", "private_memory_bound(pl, p, false);"),
                       ("vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p.fallback_compute[stage]);",
                        "private_memory_bound(p.fallback_compute[stage], p, true, (int)stage);")):
        at = draw.find(bind)
        if at < 0 or call not in draw[at:].split("\n", 2)[1]:
            failures.append("vk_draw.cpp: %s is not followed by %s" % (bind, call))
    if "if (!private_memory::on() || pl == VK_NULL_HANDLE) return;" not in draw:
        failures.append("vk_draw.cpp: private_memory_bound does not return at once with the switch unset")
    includes = re.findall(r'^#include "([^"]+)"', draw, re.MULTILINE)
    if "private_memory.h" not in includes or includes[-1] != "vk_work.h":
        failures.append("vk_draw.cpp: private_memory.h is not included before vk_work.h, the last include")
    # (the switch read in one place; the translator and its stamp untouched)
    readers = [p for p in VK.rglob("*") if p.is_file() and p.suffix in (".cpp", ".h") and "RX_VK_LMEM_LOG" in p.read_text(encoding="utf-8", errors="replace")
               and 'getenv("RX_VK_LMEM_LOG' in p.read_text(encoding="utf-8", errors="replace")]
    if [p.name for p in readers] != ["private_memory.h"]:
        failures.append("RX_VK_LMEM_LOG is read in %s, not in private_memory.h alone" % [str(p.relative_to(ROOT)) for p in readers])
    # (macOS only: off every other platform whatever the variable says, so the PR changes no Windows or Linux log)
    header = (VK / "private_memory.h").read_text(encoding="utf-8")
    body = header[header.index("inline bool on() {"):]
    body = body[:body.index("\n}\n") + 3]
    if "#if defined(__APPLE__)" not in body or "#else\n    return false;\n#endif" not in body or \
            body.index("#if defined(__APPLE__)") > body.index('getenv("RX_VK_LMEM_LOG")'):
        failures.append("private_memory.h: on() reads RX_VK_LMEM_LOG off macOS too (it must be off there)")
    for p in list((VK / "eden").rglob("*")) + [VK / "vk_shader.cpp"]:
        if p.is_file() and "private_memory" in p.read_text(encoding="utf-8", errors="replace"):
            failures.append("%s: the translator (the program cache's stamp) names private_memory" % p.relative_to(ROOT))
    return failures


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--spirv-headers", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    args = parser.parse_args()
    failures = source_checks()
    with tempfile.TemporaryDirectory(prefix="private-memory-") as tmp:
        tmp = Path(tmp).resolve()
        modules, info = emit_modules(args, tmp)
        # 1. the back end's modules, read here, against what each program declares
        read = {}
        for name, fields in info.items():
            got = read_module(words_of(modules / (name + ".spv")))
            if got is None:
                failures.append("%s: does not walk as a module" % name)
                continue
            read[name] = got
            local, shared, computed = int(fields["local_memory"]), int(fields["shared_memory"]), fields["computed"] == "1"
            want_private = (local + 3) // 4 * 4
            private, function, workgroup, pv, fv, wv, largest, chains, dynamic, size = got
            if private != want_private or (local and largest != want_private):
                failures.append("%s: Private %d B (largest %d), expected %d for %d B of local memory" % (name, private, largest, want_private, local))
            if workgroup != (shared + 3) // 4 * 4:
                failures.append("%s: Workgroup %d B for %d B of shared memory" % (name, workgroup, shared))
            if local and (chains < 2 or (dynamic > 0) != computed or (computed and dynamic != chains)):
                failures.append("%s: %d of %d chains computed on the local array (computed offsets: %s)" % (name, dynamic, chains, computed))
            if (fields["uses_local_memory"] == "1") != bool(local):
                failures.append("%s: uses_local_memory %s for %d B" % (name, fields["uses_local_memory"], local))
            if size != ((64, 1, 1) if fields["stage"] == "compute" else (0, 0, 0)):
                failures.append("%s: local size %s" % (name, size))
            print("module %s: Private %d B in %d, Function %d B in %d, Workgroup %d B in %d; the largest %d B, %d of %d chains computed; "
                  "local size %s" % (name, private, pv, function, fv, workgroup, wv, largest, dynamic, chains, "x".join(map(str, size))),
                  flush=True)
        if len(read) != 8:
            failures.append("%d modules read, 8 expected" % len(read))
        # 2. the renderer's scan, on the same modules and on hand-made ones
        hand = hand_modules()
        for name, (w, want) in hand.items():
            (tmp / (name + ".spv")).write_bytes(struct.pack("<%dI" % len(w), *w))
            if read_module(w) != want:
                failures.append("%s: read here as %s, made as %s" % (name, read_module(w), want))
        if not build(args.cxx, SCAN_FIXTURE, tmp / "scan"):
            failures.append("the scan fixture did not build")
        else:
            paths = [modules / (name + ".spv") for name in sorted(read)] + [tmp / (name + ".spv") for name in hand]
            out = subprocess.run([str(tmp / "scan"), *map(str, paths)], capture_output=True, text=True, timeout=60, check=True).stdout.splitlines()
            for path, line in zip(paths, out):
                fields = line.split()
                ok, numbers = fields[2] == "ok=1", tuple(int(x) for x in fields[3:])
                want = read.get(path.stem) if path.parent == modules else hand[path.stem][1]
                got = (numbers[:9] + (tuple(numbers[9:12]),)) if ok else None
                if (want is None) != (not ok) or (want is not None and got != tuple(want)):
                    failures.append("scan(%s) = %s, read here as %s" % (path.stem, got, want))
                if not ok and any(numbers):
                    failures.append("scan(%s): not a module, yet counts %s" % (path.stem, numbers))
            if out[len(paths):] != ["NULL ok=0"] or len(out) != len(paths) + 1:
                failures.append("the scan fixture printed %s after the modules" % out[len(paths):])
            print("scan: %d modules and %d hand-made words as read here" % (len(read), len(hand)), flush=True)
        # 3. the census, the first binds and the switch
        if not build(args.cxx, BEHAVIOUR_FIXTURE, tmp / "behaviour"):
            failures.append("the behaviour fixture did not build")
        else:
            r = subprocess.run([str(tmp / "behaviour")], capture_output=True, text=True, timeout=60)
            print(r.stdout, end="", flush=True)
            if r.returncode or "SUMMARY failures=0" not in r.stdout:
                failures.append("the behaviour fixture: " + "; ".join(x for x in r.stdout.splitlines() if x.endswith("FAIL")))
            base = {k: v for k, v in os.environ.items() if not k.startswith("RX_VK_LMEM_LOG")}
            for value, minimum, want in ((None, None, "ON 0 MIN 1024"), ("0", None, "ON 0 MIN 1024"), ("", None, "ON 0 MIN 1024"),
                                         ("1", None, "ON 1 MIN 1024"), ("1", "4096", "ON 1 MIN 4096")):
                env = dict(base)
                if value is not None:
                    env["RX_VK_LMEM_LOG"] = value
                if minimum is not None:
                    env["RX_VK_LMEM_LOG_MIN"] = minimum
                got = subprocess.run([str(tmp / "behaviour"), "switch"], capture_output=True, text=True, env=env, timeout=60).stdout.strip()
                if got != want:
                    failures.append("RX_VK_LMEM_LOG=%r RX_VK_LMEM_LOG_MIN=%r: %s, expected %s" % (value, minimum, got, want))
    if failures:
        raise SystemExit("FAIL:\n  " + "\n  ".join(failures))
    print("ok: 8 back end modules (local memory 0 to 64 KB, computed and constant offsets, shared memory, three stages) read as "
          "declared; the renderer's scan agrees on them and on hand-made words; one line per module from the minimum, the cap, the "
          "count by size; each pipeline's first bind once, a line at most once a second; the switch; the hooks where the stages and "
          "the binds are, none in the translator")


if __name__ == "__main__":
    main()
