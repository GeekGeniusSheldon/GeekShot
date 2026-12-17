"""The preparation's compute warm where Metal's compiler service compiles (vk_draw.cpp prepare_run; vk_vendor.h compiler_service:
MoltenVK only).

On the Mac's cold start 14 (reports/2026-11-14-mac-startup-14.md) prepare_run's compute warm kept 13 of its 16 workers on compiles of
122k-209k SPIR-V words for 205-274 s each; the preparation reached 278 of 38,809 programs in 430 s and the precompile, whose hand-off
lets the title start while such compiles go on behind it, never began. Under compiler_service the warm's Metal compiles are left to
the precompile: each compute variant is still translated and kept by the preparation, and every kept one is the precompile's work
on a first start (computes_plan), or compiled at its first dispatch. It runs:
- prepare_run's own lines that decide the warm, and its warm_compute, cut from the source and run with stand-ins: under
  compiler_service no compute pipeline is compiled and no .warming marker is written, and a line says where the compiles went;
  without it (every other driver), in play, with RX_VK_NO_WARM=1, after a start that ended in the warm and with stage libraries,
  everything is as before;
- the source's chain that keeps each of those variants: seed_compute saves a variant before it gives it to the warm,
  program_cache_save lists it as a compute record, precompile_run reads every kept compute record on a first start, and a
  dispatch compiles one it finds without a pipeline.
No GPU or game. python -I -B tests/test_warm_handoff.py --headers <Vulkan-Headers/include> [--cxx clang++] [--arch x86_64]
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{vulkan_headers}"]

ROOT = Path(__file__).resolve().parents[1]
VK = ROOT / "gpu" / "vk"


def block(text, marker, start=0):
    """From marker to the end of the braces it opens"""
    at = text.index(marker, start)
    end = text.index("{", at) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[at:end]


FIXTURE = r"""
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "precompile_handoff.h"

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); fails++; } } while (0)

// (stand-ins for what vk_draw.cpp has around prepare_run)
static bool service = true;
static std::map<std::string, bool> switches;
bool compiler_service_on() { return service; }
bool env_on(const char* name) { const auto it = switches.find(name); return it != switches.end() && it->second; }
static std::string logged;
void logf(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logged += line;
    logged += "\n";
}
struct Stage { VkShaderModule module = VK_NULL_HANDLE; };
struct Program {
    uint64_t key = 0, variant = 0;
    std::vector<Stage> stages;
    uint32_t workgroup[3] = {64, 1, 1};
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
};
static int layouts = 0, compiles = 0, pipelines_destroyed = 0, layouts_destroyed = 0;
void ensure_layout(Program& p) {
    layouts++;
    p.layout = (VkPipelineLayout)(uintptr_t)0x10;
    p.set_layout = (VkDescriptorSetLayout)(uintptr_t)0x20;
}
bool taau_key(uint64_t) { return false; }
void pin_subgroup(VkPipelineShaderStageCreateInfo&, uint32_t = 0) {}
struct { VkDevice device = VK_NULL_HANDLE; } dev;
VkPipelineCache pcache = VK_NULL_HANDLE;
std::atomic<int64_t> pcache_built_since_save{0};
VkResult guarded_compute(VkPipelineCache, const VkComputePipelineCreateInfo*, VkPipeline* pl) {
    compiles++;   // (the Metal compile this test is about)
    *pl = (VkPipeline)(uintptr_t)0x99;
    return VK_SUCCESS;
}
VkResult cached_compute(const VkComputePipelineCreateInfo* ci, VkPipeline* pl) { return guarded_compute(pcache, ci, pl); }
// (main's warm, #252 and #190: under Intel's compiler gate, through guarded_compute_held; with worker caches, create_cached, or
// create_watched where compiles are watched, compiles_watched. Without caches, as here, guarded_compute_held into pcache)
struct IntelDriverGate { IntelDriverGate() {} };
VkResult guarded_compute_held(VkPipelineCache c, const VkComputePipelineCreateInfo* ci, VkPipeline* pl) { return guarded_compute(c, ci, pl); }
bool compiles_watched() { return compiler_service_on(); }
template <class CI>
VkResult create_cached(VkResult (*create)(VkPipelineCache, const CI*, VkPipeline*), const CI* ci, VkPipeline* pl) { return create(pcache, ci, pl); }
template <class CI>
VkResult create_watched(VkResult (*create)(VkPipelineCache, const CI*, VkPipeline*), const CI* ci, VkPipeline* pl) { return create(pcache, ci, pl); }
static void vkDestroyPipeline(VkDevice, VkPipeline, const VkAllocationCallbacks*) { pipelines_destroyed++; }
static void vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) { layouts_destroyed++; }
static void vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {}
struct Tagged { explicit Tagged(const precompile_handoff::Tag&) {} };
precompile_handoff::Tag compute_tag(const Program&) { return {}; }
// (main's warm_compute around the cut: the turn, the pipeline info, the work bar, and the crash marker)
struct ComputeTurn { explicit ComputeTurn(const VkComputePipelineCreateInfo&) {} bool ok() const { return true; } };
VkComputePipelineCreateInfo compute_pipeline_info(Program& p, bool) { (void)p; return VkComputePipelineCreateInfo{}; }
struct PrepareWork { static constexpr uint64_t kGraphics = 1; };
namespace crash_markers { enum { none = 0 }; inline void begin(const std::string& path, int, int) { if (FILE* f = std::fopen(path.c_str(), "wb")) std::fclose(f); } inline void close(const std::string& path) { std::remove(path.c_str()); } }

struct Out {
    bool warm = false, warm_cs = false, marker = false;
    int compiles = 0, layouts = 0;
};
/// prepare_run's decision and its warm_compute, as they are in the source, for one compute variant the seed has just translated
static Out run(const std::string& warming, bool background, bool libraries) {
    std::atomic<size_t> libs{0};
    std::unique_ptr<int> caches;   // (no worker caches: guarded_compute_held, as on a driver without them)
    // (what main's prepare_run has around the warm: the graphics pass apart, the program filter, and the bar's accounting)
    bool apart = false, warming_apart = false;
    std::unique_ptr<std::set<uint64_t>> only;
    bool warm_seen = false;
    uint64_t work = 0, warm_credited = 0;
    struct { uint64_t warm_each = 0; } work_of;
@@DECIDE@@
@@WARM@@;
    Out o;
    const int compiles0 = compiles, layouts0 = layouts;
    Program p;
    p.key = 0x6c022b3f97757822ull;
    p.stages.resize(1);
    p.stages[0].module = (VkShaderModule)(uintptr_t)7;
    warm_compute(p);
    o.warm = warm, o.warm_cs = warm_cs, o.compiles = compiles - compiles0, o.layouts = layouts - layouts0;
    if (FILE* f = std::fopen(warming.c_str(), "rb")) o.marker = true, std::fclose(f);
    std::remove(warming.c_str());
    return o;
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string warming = std::string(argv[1]) + "/longshot_prepared.bin.warming";
    const std::string line = "their pipelines are compiled by the precompile";
    // (MoltenVK: compiler_service on. The variant is translated and kept by seed_compute; no Metal compile here)
    Out o = run(warming, false, false);
    CHECK(!o.warm_cs && o.compiles == 0 && o.layouts == 0, "compiler_service: the warm compiled %d pipelines (%d layouts)", o.compiles,
          o.layouts);
    CHECK(!o.marker, "compiler_service: the .warming marker was written with no compile to guard");
    CHECK(logged.find(line) != std::string::npos && logged.find("RX_VK_COMPILER_SERVICE") != std::string::npos,
          "compiler_service: no line says where the compute compiles went: %s", logged.c_str());
    // (every other driver: as before)
    service = false, logged.clear();
    o = run(warming, false, false);
    CHECK(o.warm_cs && o.compiles == 1 && o.layouts == 1, "another driver: %d compiles, %d layouts, expected 1 and 1", o.compiles,
          o.layouts);
    CHECK(o.marker, "another driver: no .warming marker while it compiles");
    CHECK(logged.find(line) == std::string::npos, "another driver: the compiler service's line: %s", logged.c_str());
    // (in play, behind the game: no warm on any driver, no line)
    for (bool s : {true, false}) {
        service = s, logged.clear();
        o = run(warming, true, false);
        CHECK(!o.warm_cs && o.compiles == 0 && !o.marker && logged.empty(), "in play (compiler_service %d): %d compiles, line: %s",
              (int)s, o.compiles, logged.c_str());
    }
    // (RX_VK_NO_WARM=1 on another driver: none, as before)
    service = false, logged.clear(), switches["RX_VK_NO_WARM"] = true;
    o = run(warming, false, false);
    CHECK(!o.warm_cs && o.compiles == 0 && !o.marker, "RX_VK_NO_WARM: %d compiles", o.compiles);
    switches.clear();
    // (the last start ended in the driver's part: left out, said so, as before; with compiler_service too)
    for (bool s : {true, false}) {
        service = s, logged.clear();
        if (FILE* f = std::fopen(warming.c_str(), "wb")) std::fclose(f);
        o = run(warming, false, false);
        CHECK(!o.warm_cs && o.compiles == 0 && logged.find("did not finish the driver's part") != std::string::npos,
              "after a start that ended in the warm (compiler_service %d): %d compiles, line: %s", (int)s, o.compiles, logged.c_str());
    }
    // (the stage libraries, RX_VK_GPL: not the compute warm, left as they are, with their marker)
    service = true, logged.clear();
    o = run(warming, false, true);
    CHECK(o.warm && !o.warm_cs && o.compiles == 0 && o.marker, "compiler_service with stage libraries: warm %d, %d compiles, marker %d",
          (int)o.warm, o.compiles, (int)o.marker);
    if (fails) return std::printf("warm handoff: %d failures\n", fails), 1;
    std::printf("warm handoff: all checks passed\n");
    return 0;
}
"""


def check_source(fails):
    def part(text, marker, what):   # (a piece the source lacks is a failure said, not a stop: a tree from before shows each)
        try:
            return block(text, marker)
        except ValueError:
            fails.append(what + " has no " + marker)
            return ""
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    run = part(draw, "bool prepare_run(", "vk_draw.cpp")
    # (what stays before the title: each compute variant translated and kept, the state list, the record)
    for needle in ("const SeedVariants v = seed_compute(k, 64, warm_compute);",
                   "if (!background) state_list_prepare(nullptr);",
                   "prepared_for.warmed = warmed;\n    prepared_write(path, prepared_for);"):
        if needle not in run:
            fails.append("prepare_run lacks: " + needle)
    skip = run.find("if (warm_cs && compiler_service_on()) {")
    if skip < 0 or skip > run.find("} else if (warm || warm_cs) {"):
        fails.append("prepare_run: the compute warm is not left out under compiler_service before its .warming marker")
    shader = (VK / "vk_shader.cpp").read_text(encoding="utf-8")
    seed = part(shader, "SeedVariants seed_compute(", "vk_shader.cpp")
    # (the save, then the warm given the variant on the next line; what else the save's line calls before it, and a comment after
    # it, as RX_VK_SPV_PROFILE's spv_profile_lines, do not matter)
    code = [line.split("//")[0].rstrip() for line in seed.splitlines()]
    if not any(a.endswith("program_cache_save(*t.p, t.spirv), r.variants++;") and b.strip() == "if (made) made(*t.p);"
               for a, b in zip(code, code[1:])):
        fails.append("seed_compute: a variant is not kept (program_cache_save) before the warm is given it")
    if "disk_listing = true;" not in part(shader, "size_t seed_open() {", "vk_shader.cpp"):
        fails.append("seed_open: the program cache does not list what the preparation saves")
    prog = (VK / "vk_progcache.cpp").read_text(encoding="utf-8")
    if "if (disk_listing) disk_records[p.key].push_back(" not in part(prog, "void program_cache_save(", "vk_progcache.cpp"):
        fails.append("program_cache_save: a saved variant is not listed for the precompile")
    if "put(o, (uint32_t)((p.compute ? 1 : 0)" not in part(prog, "void put_head(", "vk_progcache.cpp"):
        fails.append("put_head: a compute record is not marked as one")
    if "(computes && (it->second[0].kind & 1))" not in part(prog, "size_t program_cache_load_some(", "vk_progcache.cpp"):
        fails.append("program_cache_load_some: the kept compute records are not all read when asked")
    plan = part(draw, "ComputePlan computes_plan(", "vk_draw.cpp")
    if ": listed ? plan.keys.empty() : !plan.learned;" not in plan:
        fails.append("computes_plan: a first start (nothing dispatched in play here) does not take every kept compute program")
    pre = part(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {", "vk_draw.cpp")
    if "}, plan.all, true);" not in pre or "computes.push_back(&p);" not in pre:
        fails.append("precompile_run: the plan's kept compute programs are not its work")
    # (one the precompile does not take, or does not make: its first dispatch starts its compile on a worker)
    if "const bool fresh = plain.compute_state.compare_exchange_strong(none, 1) &&" not in draw or \
            "else jobs_push(std::move(build), true, nullptr, failed);" not in draw:
        fails.append("the dispatch does not compile a compute pipeline it finds unmade")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--headers", type=Path, required=True)
    p.add_argument("--cxx", default="clang++")
    p.add_argument("--arch", help="build for this architecture and run under arch(1): x86_64 runs under Rosetta")
    a = p.parse_args()
    fails = []
    check_source(fails)
    draw = (VK / "vk_draw.cpp").read_text(encoding="utf-8")
    decide = warm = ""
    try:
        run = block(draw, "bool prepare_run(")
        start = run.index("    bool warm = libraries && !background;")
        decide = run[start:run.index("    pcache_init();   // (once, here", start)]
        warm = block(run, "const auto warm_compute = [&](Program& p) {")
    except ValueError as e:
        fails.append("vk_draw.cpp: prepare_run's warm not found (%s)" % e)
    arch = ["-arch", a.arch] if a.arch else []
    run_as = ["/usr/bin/arch", "-" + a.arch] if a.arch else []
    if decide and warm:
        with tempfile.TemporaryDirectory(prefix="warm-handoff-") as tmp:
            tmp = Path(tmp)
            (tmp / "warm.cpp").write_text(FIXTURE.replace("@@DECIDE@@", decide).replace("@@WARM@@", warm), encoding="utf-8")
            exe = tmp / "warm"
            built = subprocess.run([a.cxx, *arch, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                                    "-Wno-unused-parameter", "-Wno-missing-field-initializers", "-I" + str(VK), "-I" + str(a.headers),
                                    str(tmp / "warm.cpp"), "-o", str(exe)], capture_output=True, text=True)
            if built.returncode:
                fails.append("the warm fixture did not build:\n" + (built.stdout + built.stderr)[-3000:])
            else:
                ran = subprocess.run([*run_as, str(exe), str(tmp)], capture_output=True, text=True, timeout=60)
                print(ran.stdout.strip())
                if ran.returncode:
                    fails.append("the warm fixture failed:\n" + (ran.stdout + ran.stderr)[-3000:])
    if fails:
        raise SystemExit("FAIL:\n" + "\n".join(fails))
    print("PASS: under compiler_service the preparation translates and keeps the compute programs and leaves their Metal compiles "
          "to the precompile, which takes every kept one on a first start; every other driver's warm as before")


if __name__ == "__main__":
    main()
