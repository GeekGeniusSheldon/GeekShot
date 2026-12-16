// Whether the pipeline cache's file is read at the start (pcache_load.h's rule; vk_draw.cpp pcache_load_off, cut; issue 388):
// not on a small PC with NVIDIA's own driver, programs loaded at create and its warm shader cache that may grow to 4 GB;
// read elsewhere. pcache_load_off runs once a process, so each folder case is a child run against real (sparse) folders.
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/pcache_load.h"
#include "gpu/vk/nvidia_cache_limit.h"
#include "gpu/vk/pipeline_cache_file.h"
#include "std_all.h"
using mkwvk::PipelineCacheFile;
static std::string case_dir(const char* rel) { return std::string(getenv("CASE_DIR") ? getenv("CASE_DIR") : ".") + "/" + rel; }
#ifndef _WIN32
#include "gpu/vk/compute_gate.h"
#include <unistd.h>
namespace fixture {   // (the kernel's paths redirected; the production membership and ancestor walk)
compute_gate::CgroupMemory cgroup_memory() { return compute_gate::cgroup_memory(case_dir("membership").c_str(), case_dir("cgroups").c_str()); }
}
#define compute_gate fixture
static long fake_sysconf(int name) {
    const char* m = getenv("FAKE_RAM_MB");
    const long mb = m ? atol(m) : 0;
    return name == _SC_PAGE_SIZE ? 4096 : name == _SC_PHYS_PAGES ? mb * 256 : -1;
}
#define sysconf fake_sysconf
#else
#include <windows.h>
static BOOL fake_memory_status(MEMORYSTATUSEX* m) {
    const char* e = getenv("FAKE_RAM_MB");
    if (!e) return FALSE;
    m->ullTotalPhys = (DWORDLONG)atoll(e) << 20;
    return TRUE;
}
#define GlobalMemoryStatusEx fake_memory_status
#endif
enum VkDriverId { VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_MESA_NVK = 24 };
struct { VkDriverId driver_id = VK_DRIVER_ID_NVIDIA_PROPRIETARY; struct { bool pcache_no_load = false; } policy; } dev;
static nvidia_cache_limit::Limit nvidia_limit() {
#ifdef _WIN32
    nvidia_cache_limit::Limit l;
    l.where = "Shader Cache Size in the NVIDIA Control Panel";
    if (const char* m = getenv("FAKE_LIMIT_MB")) l.mb = strtoull(m, nullptr, 10);
    return l;
#else
    return nvidia_cache_limit::linux_limit(getenv("__GL_SHADER_DISK_CACHE_SIZE"));
#endif
}
bool programs_load_at_create() { return !env_value_off(getenv("FAKE_AT_CREATE") ? getenv("FAKE_AT_CREATE") : "1"); }
void logf(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
}
#include "cut/pcache_ram_total_mb.inc"
static std::string cache_path(const char* name) { return case_dir("c/") + name; }
#include "cut/pcache_load_off.inc"
#undef compute_gate

static int run_case(const std::string&) {
    if (const char* d = getenv("FAKE_DRIVER"); d && !std::strcmp(d, "nvk")) dev.driver_id = VK_DRIVER_ID_MESA_NVK;
    if (const char* d = getenv("FAKE_DRIVER"); d && !std::strcmp(d, "amd")) dev.driver_id = VK_DRIVER_ID_AMD_PROPRIETARY;
    const bool off = pcache_load_off();
    return off == pcache_load_off() ? (off ? 10 : 11) : 2;   // (decided once)
}

using namespace pcache_load;
constexpr Cache M = Cache::kMeasured;
static_assert(!choose(-1, false, true, true, 15757, M, 1200).load, "a 16 GB Linux NVIDIA PC with a warm driver cache leaves the file");
static_assert(choose(-1, false, true, true, 32000, M, 1200).load, "a 32 GB PC reads the file");
constexpr uint32_t pc16 = 15757;

TEST_CASE("the rule's table") {
    Choice c = choose(-1, false, true, true, pc16, M, 1200);
    CHECK((!c.load && c.why == Why::kSmallPc));
    CHECK(!choose(-1, false, true, true, 16384, M, kWarmMb).load);
    CHECK(needs_cache(-1, false, true, true, pc16));
    CHECK(choose(-1, false, true, true, 24576, M, 1200).why == Why::kRam);
    CHECK(choose(-1, false, true, true, 16384, M, 1200, false, 0, 300).why == Why::kRam);
    CHECK(choose(-1, false, true, true, 0, M, 1200).why == Why::kRam);
    CHECK(choose(-1, false, true, false, pc16, M, 1200).why == Why::kNotLinuxNvidia);
    CHECK(choose(-1, false, false, true, pc16, M, 1200).why == Why::kStart);
    CHECK(choose(-1, true, true, true, pc16, M, 1200).why == Why::kPreparing);
    CHECK(choose(-1, false, true, true, pc16, M, kWarmMb - 1).why == Why::kColdDriverCache);
    CHECK(choose(-1, false, true, true, pc16, Cache::kOff, 1200).why == Why::kDriverCacheOff);
    CHECK(choose(-1, false, true, true, pc16, Cache::kUnknown, 1200).why == Why::kDriverCacheUnknown);
    for (bool prep : {false, true})
        for (bool create : {false, true})
            for (bool nv : {false, true})
                for (uint32_t ram : {0u, pc16, 32000u}) CHECK(needs_cache(-1, prep, create, nv, ram) == (!prep && create && nv && ram == pc16));
    CHECK(choose(1, false, true, true, pc16, M, 1200).load);
    CHECK(!choose(0, false, false, false, 64000, Cache::kOff, 0).load);
    CHECK(!choose(0, true, true, true, pc16, M, 1200).load);
    CHECK((!needs_cache(0, false, true, true, pc16) && !needs_cache(1, false, true, true, pc16)));
    c = choose(-1, false, true, false, pc16, M, 1200, true);   // (Windows with NVIDIA's own driver)
    CHECK((!c.load && c.why == Why::kWindowsNvidia));
    CHECK(!choose(-1, false, true, false, 16384, M, kWarmMb, true).load);
    CHECK(choose(-1, false, true, false, 32000, M, 1200, true).why == Why::kRam);
    CHECK(choose(-1, false, true, false, 0, M, 1200, true).why == Why::kRam);
    CHECK((needs_cache(-1, false, true, false, pc16, true) && !needs_cache(-1, false, true, false, 32000, true) &&
           !needs_cache(-1, false, true, false, 0, true)));
    CHECK(choose(-1, false, true, false, pc16, M, kWarmMb - 1, true).why == Why::kColdDriverCache);
    CHECK(choose(-1, false, true, false, pc16, Cache::kUnknown, 0, true).why == Why::kDriverCacheUnknown);
    CHECK(choose(-1, false, false, false, pc16, M, 1200, true).why == Why::kStart);
    CHECK(choose(-1, true, true, false, pc16, M, 1200, true).why == Why::kPreparing);
    CHECK(choose(1, false, true, false, pc16, M, 1200, true).load);
    CHECK((!needs_cache(1, false, true, false, pc16, true) && !needs_cache(-1, false, false, false, pc16, true) &&
           !needs_cache(-1, true, true, false, pc16, true)));
    CHECK(choose(-1, false, true, false, pc16, M, 1200, false).why == Why::kNotLinuxNvidia);
    c = choose(-1, false, true, false, pc16, M, 1025, true, 1024);   // (a cache kept small: 1 GB, players' 1025 MB "warm")
    CHECK((c.load && c.why == Why::kDriverCacheSmall));
    CHECK(choose(-1, false, true, true, pc16, M, 1025, false, 1024).why == Why::kDriverCacheSmall);
    CHECK(choose(-1, false, true, false, pc16, M, 1200, true, kDriverRoomMb - 1).why == Why::kDriverCacheSmall);
    for (uint64_t limit : std::initializer_list<uint64_t>{kDriverRoomMb, 10240, 0xFFFFFFFF, 0}) CHECK(!choose(-1, false, true, false, pc16, M, 1200, true, limit).load);
    CHECK(!choose(0, false, true, false, pc16, M, 1200, true, 1024).load);
    for (Why w : {Why::kSwitch, Why::kPreparing, Why::kStart, Why::kNotLinuxNvidia, Why::kRam, Why::kDriverCacheOff, Why::kDriverCacheUnknown,
                  Why::kColdDriverCache, Why::kSmallPc, Why::kWindowsNvidia, Why::kDriverCacheSmall})
        CHECK(why_text(w)[0] != 0);
}

struct Case {
    const char* name;
    std::vector<std::pair<const char*, const char*>> env;
    std::vector<std::pair<const char*, uint64_t>> files;
    std::vector<const char*> dirs;
    int want;
    std::vector<const char*> has, lacks;
};
constexpr uint64_t MB600 = 600ull << 20;
static const char* const kSmall = "15757";
#ifndef _WIN32
static const char* const kNv = "h/.cache/nvidia/GLCache/0123abcd/entry";
static const std::vector<Case> kCases = {
    {"warm", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}}, {{kNv, MB600}}, {}, 10, {"not read", "600 MB in", "RX_VK_PCACHE_LOAD=1 reads it"}, {}},
    {"warm-10g", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE_SIZE", "10737418240"}}, {{kNv, MB600}}, {}, 10,
     {"not read", "up to 10240 MB (__GL_SHADER_DISK_CACHE_SIZE)"}, {}},
    {"warm-1g", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE_SIZE", "1073741824"}}, {{kNv, MB600}}, {}, 11,
     {"read", "under 4 GB", "up to 1024 MB"}, {"not read"}},
    {"mesa-only", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE_PATH", "p"}, {"MESA_SHADER_CACHE_DIR", "m"}},
     {{"h/.cache/mesa_shader_cache_db/part0/mesa_cache.db", MB600}, {"m/part0/mesa_cache.db", MB600}}, {"p/GLCache"}, 11,
     {"read", "nearly empty", "0 MB in"}, {}},
    {"path-wins", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE_PATH", "p"}}, {{kNv, MB600}}, {"p/GLCache"}, 11, {"nearly empty"}, {}},
    {"path-warm", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE_PATH", "p"}}, {{"p/GLCache/0123abcd/entry", MB600}}, {}, 10,
     {"not read"}, {}},
    {"path-glcache-only", {{"FAKE_RAM_MB", kSmall}, {"__GL_SHADER_DISK_CACHE_PATH", "p"}}, {{"p/elsewhere/entry", MB600}}, {"p/GLCache"}, 11,
     {"nearly empty"}, {}},
    {"xdg", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"XDG_CACHE_HOME", "x"}}, {{"x/nvidia/GLCache/0123abcd/entry", MB600}}, {}, 10, {"not read"}, {}},
    {"xdg-not-home", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"XDG_CACHE_HOME", "x"}}, {{kNv, MB600}}, {}, 11, {"nearly empty"}, {}},
    {"earlier-driver", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}}, {{"h/.nv/GLCache/0123abcd/entry", MB600}}, {"h/.cache/nvidia/GLCache"}, 10,
     {"not read", ".nv"}, {}},
    {"earlier-driver-empty", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}}, {{kNv, MB600}}, {"h/.nv/GLCache"}, 11, {"nearly empty"}, {}},
    {"missing", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}}, {}, {"h"}, 11, {"nearly empty", "0 MB in"}, {}},
    {"not-a-folder", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}}, {{"h/.cache/nvidia/GLCache", 10}}, {}, 11, {"could not be measured"}, {}},
    {"switched-off", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"__GL_SHADER_DISK_CACHE", "0"}}, {{kNv, MB600}}, {}, 11, {"is off"}, {"MB in"}},
    {"no-folder", {{"FAKE_RAM_MB", kSmall}}, {}, {}, 11, {"is off"}, {}},
    {"nvk", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"FAKE_DRIVER", "nvk"}}, {{kNv, MB600}}, {}, 11, {"NVIDIA's own driver"}, {"MB in"}},
    {"ram", {{"HOME", "h"}, {"FAKE_RAM_MB", "32000"}}, {{kNv, MB600}}, {}, 11, {"32000 MB of RAM"}, {"MB in"}},
    {"limited-parent", {{"HOME", "h"}, {"FAKE_RAM_MB", "32000"}, {"FAKE_CGROUP_MB", "9216"}}, {{kNv, MB600}}, {}, 10,
     {"not read", "9216 MB", "600 MB in"}, {}},
    {"limited-cold", {{"HOME", "h"}, {"FAKE_RAM_MB", "32000"}, {"FAKE_CGROUP_MB", "9216"}}, {}, {}, 11, {"nearly empty", "9216 MB"}, {}},
    {"larger-parent", {{"HOME", "h"}, {"FAKE_RAM_MB", kSmall}, {"FAKE_CGROUP_MB", "32768"}}, {{kNv, MB600}}, {}, 10, {"not read", "15757 MB"}, {}},
    {"plenty-of-capacity", {{"HOME", "h"}, {"FAKE_RAM_MB", "32000"}, {"FAKE_CGROUP_MB", "30000"}}, {{kNv, MB600}}, {}, 11,
     {"30000 MB", "has room for it"}, {"MB in"}},
    {"limited-forced", {{"HOME", "h"}, {"FAKE_RAM_MB", "32000"}, {"FAKE_CGROUP_MB", "9216"}, {"RX_VK_PCACHE_LOAD", "1"}}, {{kNv, MB600}}, {}, 11,
     {"RX_VK_PCACHE_LOAD=1"}, {"MB in"}},
    {"file-fits", {{"HOME", "h"}, {"FAKE_RAM_MB", "18000"}}, {{kNv, MB600}, {"c/longshot_vk_pipelines.bin", MB600}}, {}, 11,
     {"read", "has room for it", "the file 600 MB"}, {"not read", "MB in"}},
    {"file-big", {{"HOME", "h"}, {"FAKE_RAM_MB", "18000"}}, {{kNv, MB600}, {"c/longshot_vk_pipelines.bin", 1000ull << 20}}, {}, 10,
     {"not read", "the file 1000 MB"}, {}},
    {"no-file", {{"HOME", "h"}, {"FAKE_RAM_MB", "18000"}}, {{kNv, MB600}}, {}, 10, {"not read", "no file"}, {}},
    {"start", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"FAKE_AT_CREATE", "0"}}, {{kNv, MB600}}, {}, 11, {"before the title"}, {"MB in"}},
    {"prepare", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"LONGSHOT_PREPARE_ONLY", "1"}}, {{kNv, MB600}}, {}, 11, {"--prepare-shaders"}, {"MB in"}},
    {"switch-on", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"RX_VK_PCACHE_LOAD", "1"}}, {{kNv, MB600}}, {}, 11, {"RX_VK_PCACHE_LOAD=1"},
     {"MB in", "MB of RAM"}},
    {"switch-off-prepare", {{"FAKE_RAM_MB", kSmall}, {"HOME", "h"}, {"RX_VK_PCACHE_LOAD", "0"}, {"LONGSHOT_PREPARE_ONLY", "1"}}, {}, {"h"}, 10,
     {"not read", "RX_VK_PCACHE_LOAD=0"}, {"MB in", "reads it"}},
};
#else
static const char* const kGl = "l/NVIDIA/GLCache/dae675479948b9c5/4738267965884b64/b4217564bad97491.bin";
static const std::vector<Case> kCases = {
    {"win-warm", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}}, {{kGl, MB600}}, {}, 10,
     {"not read", "Windows with NVIDIA's own driver", "15757 MB of RAM", "600 MB in", "RX_VK_PCACHE_LOAD=1 reads it"}, {}},
    {"win-1gb", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"FAKE_LIMIT_MB", "1024"}}, {{kGl, MB600}}, {}, 11,
     {"read", "under 4 GB", "up to 1024 MB (Shader Cache Size in the NVIDIA Control Panel)"}, {"not read"}},
    {"win-10gb", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"FAKE_LIMIT_MB", "10240"}}, {{kGl, MB600}}, {}, 10, {"not read", "up to 10240 MB"}, {}},
    {"win-32gb", {{"LOCALAPPDATA", "l"}, {"FAKE_RAM_MB", "32000"}}, {{kGl, MB600}}, {}, 11, {"read", "has room for it", "32000 MB of RAM"}, {"MB in"}},
    {"win-ram-unknown", {{"LOCALAPPDATA", "l"}}, {{kGl, MB600}}, {}, 11, {"read", "RAM not known"}, {"MB in"}},
    {"win-cold", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}}, {{kGl, 64ull << 20}}, {}, 11, {"read", "nearly empty", "64 MB in"}, {}},
    {"win-none", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}}, {}, {"l"}, 11, {"nearly empty", "0 MB in"}, {}},
    {"win-dx-only", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}}, {{"l/NVIDIA/DXCache/x.bin", MB600}}, {}, 11, {"nearly empty"}, {}},
    {"win-no-localappdata", {{"FAKE_RAM_MB", kSmall}}, {}, {}, 11, {"could not be measured"}, {}},
    {"win-override-warm", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"__GL_SHADER_DISK_CACHE_PATH", "nv"}}, {{"nv/GLCache/x.bin", MB600}},
     {"l"}, 10, {"not read", "600 MB in"}, {}},
    {"win-override-cold", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"__GL_SHADER_DISK_CACHE_PATH", "nv"}}, {{kGl, MB600}}, {"nv"}, 11,
     {"read", "nearly empty", "0 MB in"}, {"not read"}},
    {"win-amd", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"FAKE_DRIVER", "amd"}}, {{kGl, MB600}}, {}, 11, {"not NVIDIA's own driver"}, {"MB in"}},
    {"win-start", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"FAKE_AT_CREATE", "0"}}, {{kGl, MB600}}, {}, 11, {"before the title"}, {"MB in"}},
    {"win-prepare", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"LONGSHOT_PREPARE_ONLY", "1"}}, {{kGl, MB600}}, {}, 11,
     {"--prepare-shaders"}, {"MB in"}},
    {"win-switch-on", {{"FAKE_RAM_MB", kSmall}, {"LOCALAPPDATA", "l"}, {"RX_VK_PCACHE_LOAD", "1"}}, {{kGl, MB600}}, {}, 11,
     {"RX_VK_PCACHE_LOAD=1"}, {"MB in"}},
    {"win-switch-off", {{"LOCALAPPDATA", "l"}, {"FAKE_RAM_MB", "32000"}, {"RX_VK_PCACHE_LOAD", "0"}}, {}, {"l"}, 10,
     {"not read", "RX_VK_PCACHE_LOAD=0"}, {"MB in", "reads it"}},
    {"win-file-fits", {{"LOCALAPPDATA", "l"}, {"FAKE_RAM_MB", "18000"}}, {{kGl, MB600}, {"c/longshot_vk_pipelines.bin", MB600}}, {}, 11,
     {"read", "has room for it", "the file 600 MB"}, {"not read", "MB in"}},
    {"win-file-big", {{"LOCALAPPDATA", "l"}, {"FAKE_RAM_MB", "18000"}}, {{kGl, MB600}, {"c/longshot_vk_pipelines.bin", 1000ull << 20}}, {}, 10,
     {"not read", "the file 1000 MB"}, {}},
    {"win-no-file", {{"LOCALAPPDATA", "l"}, {"FAKE_RAM_MB", "18000"}}, {{kGl, MB600}}, {}, 10, {"not read", "no file"}, {}},
};
#endif

static const char* const kVars[] = {"HOME", "XDG_CACHE_HOME", "__GL_SHADER_DISK_CACHE_PATH", "__GL_SHADER_DISK_CACHE_SIZE",
    "__GL_SHADER_DISK_CACHE", "MESA_SHADER_CACHE_DIR", "LOCALAPPDATA", "FAKE_RAM_MB", "FAKE_DRIVER", "FAKE_AT_CREATE", "FAKE_LIMIT_MB",
    "RX_VK_PCACHE_LOAD", "LONGSHOT_PREPARE_ONLY", "RX_VK_TEST_RAM_MB", "CASE_DIR"};
static const char* const kPathVars[] = {"HOME", "XDG_CACHE_HOME", "__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR", "LOCALAPPDATA"};

static void sparse(const std::filesystem::path& p, uint64_t size) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).close();
    std::filesystem::resize_file(p, size);
}

static SelfRun run_in(const TempDir& base, const std::vector<std::pair<const char*, const char*>>& env) {
    std::vector<std::unique_ptr<ScopedEnv>> set;
    for (const char* v : kVars) set.push_back(std::make_unique<ScopedEnv>(v, nullptr));
    set.push_back(std::make_unique<ScopedEnv>("CASE_DIR", base.path.string().c_str()));
    for (const auto& [k, v] : env) {
        const bool path = std::any_of(std::begin(kPathVars), std::end(kPathVars), [&](const char* p) { return !std::strcmp(p, k); });
        set.push_back(std::make_unique<ScopedEnv>(k, path ? (base / v).c_str() : v));
    }
    return run_self("load");
}

TEST_CASE("pcache_load_off against real folders") {
    for (const Case& c : kCases) {
        CAPTURE(c.name);
        TempDir base;
        for (const auto& [rel, size] : c.files) sparse(base.path / rel, size);
        for (const char* rel : c.dirs) std::filesystem::create_directories(base.path / rel);
        for (const auto& [k, v] : c.env)
            if (!std::strcmp(k, "FAKE_CGROUP_MB")) {   // (the compile gate sees 1 MiB left; the file's choice the hard capacity)
                const auto group = base.path / "cgroups/group";
                std::filesystem::create_directories(group / "game");
                std::ofstream(base / "membership") << "0::/group/game\n";
                std::ofstream(group / "game/memory.max") << "max\n";
                std::ofstream(group / "memory.max") << (std::stoull(v) << 20);
                std::ofstream(group / "memory.current") << ((std::stoull(v) - 1) << 20);
            }
        const SelfRun r = run_in(base, c.env);
        std::string line = r.out;
        while (!line.empty() && line.back() == '\n') line.pop_back();
        CHECK_MESSAGE(r.status == c.want, line);
        CHECK(line.find('\n') == std::string::npos);
        for (const char* w : c.has) CHECK_MESSAGE(src_has(line, w), w, " not in: ", line);
        for (const char* w : c.lacks) CHECK_MESSAGE(!src_has(line, w), w, " in: ", line);
    }
}

#ifndef _WIN32
TEST_CASE("a folder of NVIDIA's cache that cannot be read is not measured: read") {
    if (geteuid() == 0) return;   // (root reads it all the same)
    TempDir base;
    sparse(base.path / kNv, MB600);
    const auto locked = base.path / "h/.cache/nvidia/GLCache/0123abcd";
    std::filesystem::permissions(locked, std::filesystem::perms::none);
    const SelfRun r = run_in(base, {{"HOME", "h"}, {"FAKE_RAM_MB", kSmall}});
    std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
    CHECK(r.status == 11);
    CHECK((src_has(r.out, "could not be measured") && src_has(r.out, "could not be walked through")));
}
#endif

TEST_CASE("pcache_load_off decides by the rule, once, and pcache_init takes its answer") {
    const std::string src = read_repo_file("gpu/vk/vk_draw.cpp"), fn = src_block(src, "bool pcache_load_off() {");
    for (const char* want : {"dev.driver_id == VK_DRIVER_ID_NVIDIA_PROPRIETARY",
                             "pcache_load::choose(sw, preparing, at_create, linux_nvidia, ram_mb, cache.cache,\n"
                             "                                                               cache.bytes >> 20, windows_nvidia, limit_mb, file_mb)",
                             "pcache_load::needs_cache(sw, preparing, at_create, linux_nvidia, ram_mb, windows_nvidia, file_mb)",
                             "pcache_file_mb()", "looked ? nvidia_limit()", "pcache_load::nvidia_cache_windows(getenv(\"LOCALAPPDATA\")",
                             "return !choice.load;", "static const bool off"})
        CHECK_MESSAGE(src_has(fn, want), want);
    CHECK(!src_has(fn, "driver_cache_bytes"));   // (NVIDIA's folder alone counts, PR 416's review)
    const std::string init = src_block(src, "void pcache_init() {");
    CHECK((src_has(init, "const bool off = pcache_load_off();") && src_has(init, "pcache_no_save = off;")));
}

LS_SELF_MAIN(run_case)
