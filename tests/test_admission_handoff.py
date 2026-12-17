"""Execute vk_replay.cpp's admission handoff and seam (admission_handoff, replay_admit) with recorded calls.

The growth handoff must, in this order: end the recording's pass, write its uniform updates and write-backs, make its writes the
host's (ALL_COMMANDS/MEMORY_WRITE -> HOST/HOST_READ|HOST_WRITE), submit it and wait for it, and only then begin the next recording,
make the planned imports (memory_admit_after_handoff) and order its work after the host's (HOST/HOST_WRITE -> ALL_COMMANDS). The
seam hands off only with admission on, and returns the new recording's command buffer.
No Vulkan library, device or game: the calls are a recorder.
"""
import argparse
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]
ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r'''
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "perf_lines.h"   // (PerfInstr: the handoff says why its pass ends, perf_lines::why; a no-op with RX_VK_PERF_LINES off)
namespace mkwvk {
static std::vector<std::string> calls;
static void check(bool ok, const char* what) { if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); } }
enum class DemandClass : uint8_t { Gather, Uniform, Texel, Storage };
struct BufferDemand { uint64_t gpu = 0, size = 0; DemandClass cls = DemandClass::Gather; bool written = false; };
enum class Admit : uint8_t { Ready, Handoff, Split };
struct AdmissionStats { int64_t ops = 0, planned = 0, handoffs = 0, splits = 0, reused = 0, guarded = 0, debts_settled = 0, wait_ns = 0; };
struct Recording { VkCommandBuffer cmd{}; uint64_t part = 0; };
static Recording slots[2] = {{(VkCommandBuffer)1, 1}, {(VkCommandBuffer)2, 2}};
static Recording* rec_cur = &slots[0];
static uint64_t rec_cur_value = 9;
static int64_t part_work = 5;
static int rec_parts = 0;
static size_t ub_first_of_recording = 0;
static std::vector<int> ub_updates(3);
static thread_local VkCommandBuffer handoff_cmd = VK_NULL_HANDLE;
static bool admission = true;
static Admit next = Admit::Handoff;
static std::string name(VkCommandBuffer c) { return std::to_string((uintptr_t)c); }
static void end_pass(VkCommandBuffer c) { calls.push_back("end_pass " + name(c)); }
static void flush_ub_updates(VkCommandBuffer c, size_t end = SIZE_MAX) { calls.push_back("flush_ub " + name(c) + " " + std::to_string(end == SIZE_MAX ? 0 : end)); }
static void memory_end_submission(VkCommandBuffer c, uint64_t) { calls.push_back("memory_end " + name(c)); }
static void full_barrier(VkCommandBuffer c, const char* = nullptr) { calls.push_back("full_barrier " + name(c)); }
static void vkCmdPipelineBarrier2(VkCommandBuffer c, const VkDependencyInfo* d) {
    const VkMemoryBarrier2& m = d->pMemoryBarriers[0];
    const bool to_host = m.dstStageMask == VK_PIPELINE_STAGE_2_HOST_BIT && m.srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT &&
                         m.srcAccessMask == VK_ACCESS_2_MEMORY_WRITE_BIT &&
                         m.dstAccessMask == (VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_HOST_WRITE_BIT);
    const bool from_host = m.srcStageMask == VK_PIPELINE_STAGE_2_HOST_BIT && m.srcAccessMask == VK_ACCESS_2_HOST_WRITE_BIT &&
                           m.dstStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT &&
                           m.dstAccessMask == (VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    check(d->memoryBarrierCount == 1 && (to_host || from_host), "a handoff barrier is not the host handoff's");
    calls.push_back(std::string(to_host ? "to_host " : "from_host ") + name(c));
}
static void submit_recording(Recording& r, bool signal = true, uint64_t = 0) { calls.push_back("submit " + name(r.cmd) + (signal ? " signal" : "")); }
static void recording_wait(Recording& r) { calls.push_back("wait " + name(r.cmd)); }
static Recording& begin_recording(uint64_t value) { check(value == 9, "the next part of the same submission"); calls.push_back("begin"); return slots[1]; }
static void memory_begin_submission() { calls.push_back("memory_begin"); }
static void memory_admit_after_handoff() { calls.push_back("imports"); }
static bool memory_admission_on() { return admission; }
static Admit memory_admit(const BufferDemand*, size_t n, bool = false) { calls.push_back("admit " + std::to_string(n)); return next; }
static void memory_admission_stats(AdmissionStats* a) { *a = {}; }
static void logf(const char*, ...) {}
/* ACTUAL */
} // namespace mkwvk
int main() {
    using namespace mkwvk;
    const BufferDemand d{0x1000000000ull, 4096, DemandClass::Storage, true};
    VkCommandBuffer got = replay_admit(slots[0].cmd, &d, 1);
    const std::vector<std::string> want = {"admit 1", "end_pass 1", "flush_ub 1 3", "memory_end 1", "full_barrier 1", "to_host 1",
                                           "submit 1", "wait 1", "begin", "memory_begin", "imports", "from_host 2", "full_barrier 2"};
    for (size_t i = 0; i < calls.size(); i++) std::printf("%s\n", calls[i].c_str());
    check(calls == want, "the handoff's order");
    check(got == slots[1].cmd && handoff_cmd == got && rec_cur == &slots[1] && part_work == 0 && rec_parts == 1 && ub_first_of_recording == 3,
          "the seam does not go on in the new recording");
    calls.clear(); handoff_cmd = VK_NULL_HANDLE; next = Admit::Ready;
    check(replay_admit(slots[1].cmd, &d, 1) == slots[1].cmd && calls.size() == 1 && !handoff_cmd, "a ready admission handed off");
    calls.clear(); next = Admit::Handoff; admission = false;
    check(replay_admit(slots[1].cmd, &d, 1) == slots[1].cmd && calls.empty(), "off alias isolation the seam did anything");
    std::puts("PASS: the admission handoff's order and its seam");
    return 0;
}
'''


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source", type=Path, default=ROOT)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", action="append", choices=("arm64", "x86_64"))
    a = p.parse_args()
    spec = importlib.util.spec_from_file_location("darwin_admission_helpers", ROOT / "tests/test_vk_darwin_admission.py")
    if spec is None or spec.loader is None:
        raise ImportError("the source excerpt helpers are unavailable")
    helpers = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helpers)
    replay = (a.source / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    actual = "\n".join(helpers.block(replay, m) for m in (
        "void host_handoff_barrier(", "VkCommandBuffer admission_handoff(", "VkCommandBuffer replay_admit("))
    with tempfile.TemporaryDirectory(prefix="admission-handoff-") as temp:
        cpp = Path(temp) / "fixture.cpp"
        # (the handoff's counters, as the source declares them)
        counters = replay[replay.index("std::atomic<int64_t> st_handoff_ns{0};"):replay.index("\n", replay.index("int64_t st_handoffs = 0"))]
        cpp.write_text(FIXTURE.replace("/* ACTUAL */", counters + "\n" + actual),
                       encoding="utf-8")
        for arch in a.arch or [None]:
            exe = Path(temp) / ("fixture-" + (arch or "native"))
            command = [a.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
                       "-I" + str(a.headers), "-I" + str(a.source / "gpu/vk"), str(cpp), "-o", str(exe)]
            if sys.platform == "darwin":
                command += ["-mmacosx-version-min=14.4"] + (["-arch", arch] if arch else [])
            print("COMPILE:", " ".join(command), flush=True)
            subprocess.run(command, check=True)
            run = (["arch", "-" + arch] if arch else []) + [str(exe)]
            print("RUN:", " ".join(run), flush=True)
            subprocess.run(run, check=True, timeout=30)


if __name__ == "__main__":
    main()
