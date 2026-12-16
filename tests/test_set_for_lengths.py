"""MoltenVK: programs whose SPIR-V reads a storage buffer's length get a descriptor set, not a push (gpu/vk/device_policy.h
set_for_lengths; gpu/vk/vk_draw.cpp layout_pushes).

MoltenVK 1.4.2 fills the buffer sizes OpArrayLength reads only for a set bound with vkCmdBindDescriptorSets, so every pushed
storage buffer read length 0 (reports/2026-11-14-null-range-probe.md). Real back end modules first: tests/set_for_lengths_ir.cpp
emits programs through CollectShaderInfoPass and EmitSPIRV with this Mac's profile: global memory searched in a single storage
buffer (its length read: compute, and a vertex stage), global memory with no storage buffer to search, and direct storage
accesses (no length). Each module's OpArrayLength instructions are counted here, independently of the fixture and of the
renderer. Then vk_draw.cpp's layout code (kPushSize to the end of ensure_layout) is compiled with those modules' descriptors and
each stage's note (Stage::array_length: 1, 0, or -1 for a compute program read from the cache without its code) and the real
device_policy.h, on MoltenVK and ten other drivers, with RX_VK_SET_FOR_LENGTHS unset, 0 and 1:
  - on MoltenVK a program with a length in any stage gets a set, one without is pushed, whatever global memory it uses;
  - a stage not read yet counts as reading one where it uses global memory;
  - every other driver pushes as before, and the switch forces the choice either way;
  - the layout's bindings are the same either way; only its push flag differs.
Last, the renderer's own scan (gpu/vk/spirv_lengths.h, what vk_progcache.cpp notes each stage with) agrees with this one on every
module and refuses words that are not a module, and the programs given a set for their lengths are counted for the log at close.

    python -I -B tests/test_set_for_lengths.py --cxx clang++ --spirv-headers <SPIRV-Headers/include>
        --headers <Vulkan-Headers/include> [--jobs N]
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import subprocess
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--spirv-headers", "{spirv_headers}", "--headers", "{vulkan_headers}"]
RUN_ALL_SKIP = {"windows": "builds the SPIR-V back end with test_seg_shader.py's POSIX compiler flags: checked on Linux and macOS"}

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"

# (each program's stages: module, Vulkan stage)
PROGRAMS = {
    "compute_global": [("compute_global", "COMPUTE")],
    "compute_global_bare": [("compute_global_bare", "COMPUTE")],
    "compute_storage": [("compute_storage", "COMPUTE")],
    "graphics_global": [("vertex_global", "VERTEX"), ("fragment_storage", "FRAGMENT")],
    "graphics_storage": [("vertex_storage", "VERTEX"), ("fragment_storage", "FRAGMENT")],
}
# (what the modules must be for the cases to mean anything: a length, and global memory)
MODULES = {"compute_global": (True, True), "compute_global_bare": (False, True), "compute_storage": (False, False),
           "vertex_global": (True, True), "vertex_storage": (False, False), "fragment_storage": (False, False)}
DRIVERS = [("moltenvk", "MOLTENVK", 0x106B), ("nvidia", "NVIDIA_PROPRIETARY", 0x10DE), ("nvk", "MESA_NVK", 0x10DE),
           ("amd", "AMD_PROPRIETARY", 0x1002), ("amdvlk", "AMD_OPEN_SOURCE", 0x1002), ("radv", "MESA_RADV", 0x1002),
           ("intel_windows", "INTEL_PROPRIETARY_WINDOWS", 0x8086), ("anv", "INTEL_OPEN_SOURCE_MESA", 0x8086),
           ("llvmpipe", "MESA_LLVMPIPE", 0x10005), ("qualcomm", "QUALCOMM_PROPRIETARY", 0x5143), ("turnip", "MESA_TURNIP", 0x5143)]
SWITCHED = ("moltenvk", "nvidia", "radv")   # (the drivers RX_VK_SET_FOR_LENGTHS=0 and =1 are tried on)

LAYOUT_FIXTURE = r"""
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "device_policy.h"
#include "flat_map.h"

namespace Shader {
namespace Backend::SPIRV {
constexpr uint32_t MESH_FALLBACK_PUSH_END = 64;
}
namespace IR {
enum class Attribute { DrawID };
}
struct Desc { uint32_t count = 1; };
struct Loads {   // (Info::loads: no stage here loads an attribute)
    bool operator[](IR::Attribute) const { return false; }
};
struct Info {
    Loads loads;
    std::vector<Desc> constant_buffer_descriptors, storage_buffers_descriptors, texture_buffer_descriptors, image_buffer_descriptors,
        texture_descriptors, image_descriptors;
    bool uses_render_area = false, uses_rescaling_uniform = false, uses_global_memory = false;
};
}   // namespace Shader

namespace mkwvk {
struct Stage {
    VkShaderStageFlagBits vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    Shader::Info info;
    mutable int8_t array_length = -1;
};
struct Program {
    std::vector<Stage> stages;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::vector<VkDescriptorType> binding_types;
    bool push = false;
    VkShaderStageFlags push_stages = 0;
    bool uses_render_area = false, uses_push = true, fallback = false, draw_base = false, compute = false;
    bool rt_gi = false, rt_refl = false, failed = false;   // (vk_rt.h: no ray tracing sets here)
    uint16_t presence_words = 0;   // (NullShader's presence words: 0 here; SegBind's ensure_layout grows the push range by them)
};
struct Device {
    VkDevice device = VK_NULL_HANDLE;
    bool push_descriptor = true;
    uint32_t max_push_descriptors = 287;
    DevicePolicy policy{};
} dev;
static void VKAPI_CALL push_stub(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t, const VkWriteDescriptorSet*) {}
PFN_vkCmdPushDescriptorSetKHR vkCmdPushDescriptorSetKHR = push_stub;
// (the descriptor update templates ensure_layout makes where the driver has them: none here)
PFN_vkCreateDescriptorUpdateTemplate vkCreateDescriptorUpdateTemplate = nullptr;
PFN_vkDestroyDescriptorUpdateTemplate vkDestroyDescriptorUpdateTemplate = nullptr;
PFN_vkUpdateDescriptorSetWithTemplate vkUpdateDescriptorSetWithTemplate = nullptr;
PFN_vkCmdPushDescriptorSetWithTemplateKHR vkCmdPushDescriptorSetWithTemplateKHR = nullptr;
#define TLS_OBJECT(name, ...) inline __VA_ARGS__& name() { thread_local __VA_ARGS__ object; return object; }
static void logf(const char*, ...) {}
namespace rt {
inline VkDescriptorSetLayout gi_set_layout() { return VK_NULL_HANDLE; }
inline VkDescriptorSetLayout refl_set_layout() { return VK_NULL_HANDLE; }
}
struct Made {
    VkDescriptorSetLayoutCreateFlags flags = 0;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
};
std::vector<Made> made;
VkResult vkCreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* ci, const VkAllocationCallbacks*,
                                     VkDescriptorSetLayout* out) {
    made.push_back({ci->flags, std::vector<VkDescriptorSetLayoutBinding>(ci->pBindings, ci->pBindings + ci->bindingCount)});
    *out = reinterpret_cast<VkDescriptorSetLayout>(uintptr_t(made.size()));
    return VK_SUCCESS;
}
VkResult vkCreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo*, const VkAllocationCallbacks*, VkPipelineLayout* out) {
    *out = reinterpret_cast<VkPipelineLayout>(uintptr_t(0x1000 + made.size()));
    return VK_SUCCESS;
}

// (SegBind: vk_draw.cpp's seg_layout_count, above kPushSize: a segmented variant's piece arrays. The modules here are plain
// variants, so every descriptor keeps its own count)
uint32_t seg_layout_count(const Program&, const void*, uint32_t count) { return count; }

@@EXCERPT@@

}   // namespace mkwvk

using namespace mkwvk;
static std::map<std::string, std::string> env;
static const char* get(const char* name) {
    auto it = env.find(name);
    return it == env.end() ? nullptr : it->second.c_str();
}
static std::vector<Shader::Desc> counts(std::initializer_list<uint32_t> c) {
    std::vector<Shader::Desc> v;
    for (uint32_t n : c) v.push_back({n});
    return v;
}
@@STAGES@@
static int failures = 0, cases = 0;
static Made run(const char* what, VkDriverId driver, uint32_t vendor, Program p, bool want_push) {
    DeviceFacts f;
    f.vendor_id = vendor, f.driver_id = driver, f.device_type = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU, f.driver_info = "";
    dev.policy = device_policy(f);
    device_policy_fixes_env(dev.policy, get);
    const size_t before = made.size();
    ensure_layout(p);
    const bool one = made.size() == before + 1;
    const bool flag = one && (made.back().flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0;
    const bool ok = one && p.layout && p.push == want_push && flag == want_push;
    std::printf("CASE %s want=%s got=%s flag=%d %s\n", what, want_push ? "push" : "set", p.push ? "push" : "set", (int)flag,
                ok ? "ok" : "FAIL");
    cases++;
    failures += !ok;
    return one ? made.back() : Made{};
}
static bool same_bindings(const Made& a, const Made& b) {
    if (a.bindings.size() != b.bindings.size() || a.bindings.empty()) return false;
    for (size_t i = 0; i < a.bindings.size(); i++) {
        const auto &x = a.bindings[i], &y = b.bindings[i];
        if (x.binding != y.binding || x.descriptorType != y.descriptorType || x.descriptorCount != y.descriptorCount ||
            x.stageFlags != y.stageFlags || x.pImmutableSamplers != y.pImmutableSamplers)
            return false;
    }
    return true;
}
int main() {
@@CASES@@
    std::printf("SUMMARY cases=%d failures=%d\n", cases, failures);
    return failures ? 1 : 0;
}
"""

# (the renderer's own scan, and the count the close logs: compiled only where the code has them, each a failure where it has not)
API_FIXTURE = r"""
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "spirv_lengths.h"
static int8_t spirv_array_length(const uint32_t* w, size_t n) { return spirv_lengths::array_length(w, n); }
static std::vector<uint32_t> words(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> w(bytes.size() / 4);
    for (size_t i = 0; i < w.size(); i++) w[i] = (uint8_t)bytes[4 * i] | (uint8_t)bytes[4 * i + 1] << 8 | (uint8_t)bytes[4 * i + 2] << 16 | (uint32_t)(uint8_t)bytes[4 * i + 3] << 24;
    return w;
}
int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        const std::vector<uint32_t> w = words(argv[i]);
        std::printf("SCAN %s %d\n", argv[i], (int)spirv_array_length(w.data(), w.size()));
    }
    const uint32_t header[5] = {0x07230203u, 0x00010600u, 0, 8, 0};
    const uint32_t length_op[9] = {0x07230203u, 0x00010600u, 0, 8, 0, (5u << 16) | 68u, 1, 2, 3};
    const uint32_t cut_short[7] = {0x07230203u, 0x00010600u, 0, 8, 0, (5u << 16) | 68u, 1};
    const uint32_t zero_length[6] = {0x07230203u, 0x00010600u, 0, 8, 0, 0};
    const uint32_t not_spirv[5] = {0x12345678u, 0, 0, 0, 0};
    std::printf("EDGE header_only %d\n", (int)spirv_array_length(header, 5));
    std::printf("EDGE one_length %d\n", (int)spirv_array_length(length_op, 9));
    std::printf("EDGE cut_short %d\n", (int)spirv_array_length(cut_short, 7));
    std::printf("EDGE zero_length %d\n", (int)spirv_array_length(zero_length, 6));
    std::printf("EDGE not_spirv %d\n", (int)spirv_array_length(not_spirv, 5));
    std::printf("EDGE empty %d\n", (int)spirv_array_length(header, 0));
    return 0;
}
"""
API_EDGES = {"header_only": 0, "one_length": 1, "cut_short": 1, "zero_length": 1, "not_spirv": 1, "empty": 1}

# (the counters ensure_layout keeps for the close's log line, read after the cases: the layout fixture's own lines)
COUNTERS = r"""
    std::printf("COUNTED all=%lld unread=%lld\n", (long long)st_sets_for_lengths.load(), (long long)st_sets_for_lengths_unread.load());
"""


def block_end(text, start):
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return end


def excerpt():
    """vk_draw.cpp from kPushSize to the end of ensure_layout: the layout code with whatever it calls there"""
    source = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    start = source.index("constexpr uint32_t kPushSize = ")
    at = source.index("void ensure_layout(Program& p) {", start)
    return source[start:block_end(source, at)]


def array_length_ops(path):
    """OpArrayLength (opcode 68) instructions in a module, walked here"""
    data = path.read_bytes()
    words = [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data) - len(data) % 4, 4)]
    if len(words) < 5 or words[0] != 0x07230203:
        raise SystemExit("FAIL: %s is not a SPIR-V module" % path.name)
    n, at = 0, 5
    while at < len(words):
        count, op = words[at] >> 16, words[at] & 0xFFFF
        if count == 0 or at + count > len(words):
            raise SystemExit("FAIL: %s does not walk" % path.name)
        n += op == 68
        at += count
    return n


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
    jobs = [ROOT / "tests" / "set_for_lengths_ir.cpp", *sources]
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


def stage_function(name, fields, bit):
    def counts(key):
        value = fields[key]
        return "" if value == "-" else value
    return ("static Stage %s(VkShaderStageFlagBits s, int8_t note) {   // (array_length_ops=%s here: note %d when read)\n"
            "    Stage st;\n    st.vk_stage = s;\n    st.array_length = note;\n"
            "    st.info.uses_global_memory = %s;\n"
            "    st.info.constant_buffer_descriptors = counts({%s});\n    st.info.storage_buffers_descriptors = counts({%s});\n"
            "    st.info.texture_buffer_descriptors = counts({%s});\n    st.info.image_buffer_descriptors = counts({%s});\n"
            "    st.info.texture_descriptors = counts({%s});\n    st.info.image_descriptors = counts({%s});\n"
            "    return st;\n}\n") % (name, fields["array_length_ops"], bit, "true" if fields["uses_global_memory"] == "1" else "false",
                                     counts("cbufs"), counts("ssbos"), counts("texture_buffers"), counts("image_buffers"),
                                     counts("textures"), counts("images"))


def cases_source(bits, info):
    """Each case: its C++ call, and the push (True) or set it must get"""
    lines, expected = [], []
    for driver, driver_id, vendor in DRIVERS:
        for switch in ([""] + (["0", "1"] if driver in SWITCHED else [])):
            lengths_on = switch == "1" or (switch == "" and driver == "moltenvk")
            lines.append('    env.clear();' + ('' if not switch else ' env["RX_VK_SET_FOR_LENGTHS"] = "%s";' % switch))
            for program, stages in PROGRAMS.items():
                for unread in (False, True):
                    if unread and stages[0][1] != "COMPUTE":
                        continue   # (only compute programs are read from the cache without their code)
                    has = any(info[m]["uses_global_memory"] == "1" if unread else bits[m] for m, _ in stages)
                    push = not (lengths_on and has)
                    name = "%s%s.%s%s" % (driver, ".switch" + switch if switch else "", program, ".unread" if unread else "")
                    body = ", ".join("%s(VK_SHADER_STAGE_%s_BIT, %d)" % (m, s, -1 if unread else int(bits[m])) for m, s in stages)
                    lines.append('    { Program p; p.stages = {%s}; run("%s", VK_DRIVER_ID_%s, 0x%X, p, %s); }'
                                 % (body, name, driver_id, vendor, "true" if push else "false"))
                    expected.append((name, push))
    lines.append("    env.clear();")
    # (the same program's bindings, pushed on NVIDIA and in a set on MoltenVK: only the flag differs)
    lines.append("    { Program a; a.stages = {compute_global(VK_SHADER_STAGE_COMPUTE_BIT, %d)}; Program b = a;\n"
                 "      const Made pushed = run(\"bindings.nvidia\", VK_DRIVER_ID_NVIDIA_PROPRIETARY, 0x10DE, a, true);\n"
                 "      const Made set = run(\"bindings.moltenvk\", VK_DRIVER_ID_MOLTENVK, 0x106B, b, false);\n"
                 "      const bool same = same_bindings(pushed, set);\n"
                 "      std::printf(\"BINDINGS same_pushed_or_not=%%d %%s\\n\", (int)same, same ? \"ok\" : \"FAIL\"); failures += !same; }"
                 % int(bits["compute_global"]))
    expected += [("bindings.nvidia", True), ("bindings.moltenvk", False)]
    return "\n".join(lines), expected


def build(cxx, headers, source, exe):
    cpp = exe.with_suffix(".cpp")
    cpp.write_text(source, encoding="utf-8")
    r = subprocess.run([cxx, "-std=c++20", "-O1", "-Wall", "-Werror", "-I" + str(VK), "-I" + str(headers), str(cpp), "-o", str(exe)],
                       capture_output=True, text=True, timeout=300)
    if r.returncode:
        print(r.stdout + r.stderr)
    return r.returncode == 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--spirv-headers", type=Path, required=True)
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2)
    args = parser.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix="set-for-lengths-") as tmp:
        tmp = Path(tmp).resolve()
        modules, info = emit_modules(args, tmp)
        bits = {}
        for name, (length, global_memory) in MODULES.items():
            if name not in info:
                raise SystemExit("FAIL: the module fixture made no %s" % name)
            n = array_length_ops(modules / (name + ".spv"))
            if n != int(info[name]["array_length_ops"]):
                failures.append("%s: %d OpArrayLength here, %s by the fixture" % (name, n, info[name]["array_length_ops"]))
            if (n > 0) != length or (info[name]["uses_global_memory"] == "1") != global_memory:
                raise SystemExit("FAIL: %s is not the module the cases need (OpArrayLength %d, global memory %s)"
                                 % (name, n, info[name]["uses_global_memory"]))
            bits[name] = n > 0
        print("modules: " + ", ".join("%s %s" % (k, "length" if v else "no length") for k, v in bits.items()), flush=True)

        # 1. the layout decision, on the real modules' descriptors and notes (compiles on any tree with ensure_layout)
        code = excerpt()
        counted = "st_sets_for_lengths" in code and "st_sets_for_lengths_unread" in code
        if not counted:
            failures.append("vk_draw.cpp: ensure_layout's code keeps no count of the programs set_for_lengths gives a set")
        stages = "".join(stage_function(name, info[name], int(bits[name])) for name in MODULES)
        calls, expected = cases_source(bits, info)
        source = LAYOUT_FIXTURE.replace("@@EXCERPT@@", code).replace("@@STAGES@@", stages)
        source = source.replace("@@CASES@@", calls + (COUNTERS if counted else ""))
        if not build(args.cxx, args.headers, source, tmp / "layouts"):
            raise SystemExit("FAIL: the layout fixture did not build")
        run = subprocess.run([str(tmp / "layouts")], capture_output=True, text=True, timeout=60)
        lines = run.stdout.splitlines()
        got = {m.group(1): m.group(2) for m in (re.match(r"CASE (\S+) want=\S+ got=(\S+) ", line) for line in lines) if m}
        wrong = [(name, push) for name, push in expected if got.get(name) != ("push" if push else "set")]
        for name, push in wrong:
            failures.append("%s: %s, expected %s" % (name, got.get(name, "no line"), "push" if push else "set"))
        if not any(line.startswith("BINDINGS") and line.endswith(" ok") for line in lines):
            failures.append("the bindings differ between the pushed and the set layout")
        if counted:
            # (every set here is one set_for_lengths gave: no table, nothing over the limit; of them, the programs decided before
            # their code was read)
            moved = [name for name, push in expected if not push]
            want_all, want_unread = len(moved), sum(1 for name in moved if name.endswith(".unread"))
            counted_lines = [line for line in lines if line.startswith("COUNTED ")]
            if counted_lines != ["COUNTED all=%d unread=%d" % (want_all, want_unread)]:
                failures.append("counted %s, expected all=%d unread=%d" % (counted_lines, want_all, want_unread))
        print("layouts: %d cases, %d not as expected" % (len(expected), len(wrong)), flush=True)

        # 2. the renderer's scan on the same modules, and on words that are not a module
        scan = VK / "spirv_lengths.h"
        if not scan.exists() or "inline int8_t array_length(const uint32_t* words, size_t count)" not in scan.read_text(encoding="utf-8"):
            failures.append("gpu/vk/spirv_lengths.h: no array_length, the scan each stage's note is made with")
        elif not build(args.cxx, args.headers, API_FIXTURE, tmp / "scan"):
            failures.append("the scan fixture did not build")
        else:
            paths = [str(modules / (name + ".spv")) for name in MODULES]
            out = subprocess.run([str(tmp / "scan"), *paths], capture_output=True, text=True, timeout=60, check=True).stdout.splitlines()
            for name, line in zip(MODULES, out):
                if line.split()[-1] != str(int(bits[name])):
                    failures.append("spirv_array_length(%s) = %s, expected %d" % (name, line.split()[-1], int(bits[name])))
            for line in out[len(MODULES):]:
                _, edge, value = line.split()
                if int(value) != API_EDGES[edge]:
                    failures.append("spirv_array_length(%s) = %s, expected %d" % (edge, value, API_EDGES[edge]))
            if len(out) != len(MODULES) + len(API_EDGES):
                failures.append("the scan fixture printed %d lines" % len(out))
    if failures:
        raise SystemExit("FAIL:\n  " + "\n  ".join(failures))
    print("ok: %d real modules; %d layouts: on MoltenVK a program whose SPIR-V reads a storage buffer's length in any stage gets a "
          "set (and one not read yet by its global memory use), every other program and every other driver pushes as before, "
          "RX_VK_SET_FOR_LENGTHS forces it both ways, the bindings are the same; the renderer's scan agrees; the moves are counted"
          % (len(MODULES), len(expected)))


if __name__ == "__main__":
    main()
