// IntelDriverGate (vk_internal.h, cut): one thread at a time in Intel's Windows compiler (#252) except where the row's
// Auto (intel_compiles.h) or the shader preparation's lane lets builds side by side (#1706, #2011); the preparation's
// workers held to the free memory (#1717); and the guards and quick compute builds around the compiler, read in the source.
#include "self_run.h"
#include "source_text.h"
#include "mod_toml.h"
#include "std_all.h"
#include "gpu/vk/intel_compiles.h"
using VkResult = int;
using VkPipeline = void*;
using VkPipelineCache = void*;
using VkPipelineCreateFlags = uint32_t;
#define VK_NULL_HANDLE nullptr
constexpr VkResult VK_SUCCESS = 0, VK_PIPELINE_COMPILE_REQUIRED = 1000297000, VK_ERROR_OUT_OF_HOST_MEMORY = -1;
constexpr VkPipelineCreateFlags VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT = 0x100;
struct VkGraphicsPipelineCreateInfo { VkPipelineCreateFlags flags = 0; };
struct VkComputePipelineCreateInfo { VkPipelineCreateFlags flags = 0; };
static void logf(const char*, ...) {}
static struct {
    struct { uint32_t vendorID = 0x8086, deviceID = 0, driverVersion = 0; } props;
    struct { bool pipelineCreationCacheControl = false; } vk13;   // (cached_compute's ask first, #3826: off here)
    void* device = nullptr;
} dev;
struct ComputeCompiles { bool on() const { return false; } };   // (#3826's compute compile cap: off, as on Intel)
static ComputeCompiles& compute_compiles() { static ComputeCompiles c; return c; }
static void vkDestroyPipeline(void*, VkPipeline, const void*) {}
struct LsSettings { int intel_shader_compiles = 0; } start_settings;
static const LsSettings& settings_start() { return start_settings; }
static VkResult intel_gate_busy() { return VK_PIPELINE_COMPILE_REQUIRED; }
struct ComputeTurn {
    explicit ComputeTurn(const VkComputePipelineCreateInfo&) {}
    bool ok() const { return true; }
};
// (the driver: a build waits up to 150 ms for a second to come in beside it, so side by side shows as 2)
static std::atomic<int> inside{0}, most{0};
static VkResult driver(VkPipeline* pl) {
    const int now = ++inside;
    for (int seen = most.load(); now > seen && !most.compare_exchange_weak(seen, now);) {}
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
    while (inside.load() < 2 && most.load() < 2 && std::chrono::steady_clock::now() < until)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    --inside;
    *pl = (VkPipeline)1;
    return VK_SUCCESS;
}
static VkResult guarded_graphics_held(VkPipelineCache, const VkGraphicsPipelineCreateInfo*, VkPipeline* pl) { return driver(pl); }
static VkResult guarded_compute_held(VkPipelineCache, const VkComputePipelineCreateInfo*, VkPipeline* pl) { return driver(pl); }
template <class CI>
VkResult create_cached(VkResult (*create)(VkPipelineCache, const CI*, VkPipeline*), const CI* ci, VkPipeline* pl) {
    return create(nullptr, ci, pl);
}
bool intel_compiles_side_by_side();
static bool compiles_watched() { return false; }   // (compiler_service, RX_VK_SLOW_COMPILE_S: off here)
template <class F, class C> VkResult create_watched(F, const C*, VkPipeline*) { return VK_SUCCESS; }
#include "cut/intel_gate.inc"
#include "cut/intel_rows.inc"
#include "cut/intel_cached.inc"

constexpr uint32_t D9154 = 101 << 14 | 9154, D9175 = 101 << 14 | 9175, D7088 = 101 << 14 | 7088;
constexpr uint32_t B580 = 0xE20B, B570 = 0xE20C, A730M = 0x5691, A770 = 0x56A0, A380 = 0x56A5, MTL = 0x7D55, ARL = 0x7D51,
                   LNL = 0x64A0, IRIS_XE = 0x9A49, UHD = 0x9A78, UHD770 = 0x4680;
// (row 0 Auto, 1 Side by side, 2 One at a time; a preparation thread; graphics; side by side)
struct GateCase { int row; uint32_t device, driver; bool lane, graphics, side; };
static const GateCase gate_cases[] = {
    {0, A730M, D9175, 1, 1, 1}, {0, MTL, D9175, 1, 1, 1}, {0, A770, D9175 + 30, 1, 1, 1}, {0, B580, D9154, 1, 1, 1},
    {1, UHD, D7088, 1, 1, 1}, {0, A730M, D9175, 1, 0, 0}, {0, A730M, D9175, 0, 1, 0}, {0, MTL, D9175, 0, 0, 0},
    {2, A730M, D9175, 1, 1, 0}, {2, B580, D9154, 1, 1, 0}, {0, UHD, D7088, 1, 1, 0}, {0, IRIS_XE, D9175 - 1, 1, 1, 0},
};
static int run_case(const char* name) {   // (one gate case: the gate's answers are kept in statics)
    const GateCase& c = gate_cases[std::atoi(name)];
    start_settings.intel_shader_compiles = c.row;
    dev.props.deviceID = c.device, dev.props.driverVersion = c.driver;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++)
        threads.emplace_back([&] {
            const IntelPrepareLane on(c.lane);
            for (int k = 0; k < 2; k++) {
                VkPipeline pl = nullptr;
                VkGraphicsPipelineCreateInfo g;
                VkComputePipelineCreateInfo co;
                c.graphics ? cached_graphics(&g, &pl) : cached_compute(&co, &pl);
            }
        });
    for (std::thread& t : threads) t.join();
    return (most.load() >= 2) == c.side ? 0 : 1;
}

TEST_CASE("the preparation's graphics side by side on Auto from 101.9175; its compute and play one at a time") {
    constexpr size_t n = std::size(gate_cases);
    int status[n];
    std::vector<std::thread> ts;   // (all at once: each case a child, its builds mostly waiting)
    for (size_t i = 0; i < n; i++) ts.emplace_back([&, i] { status[i] = run_self(std::to_string(i)).status; });
    for (auto& t : ts) t.join();
    for (size_t i = 0; i < n; i++) CHECK_MESSAGE(status[i] == 0, "case ", i);
}

TEST_CASE("the row's Auto: side by side on the Arc B-series from 101.9154, one at a time on other Intel GPUs") {
    const uint32_t M = D9154;
    struct C { int row; uint32_t device, driver; bool side; };
    std::vector<C> cases = {{0, B580, M, 1}, {0, B570, M, 1}, {0, B580, M + 21, 1}, {0, B580, 102 << 14, 1},
                            {0, B580, M - 1, 0}, {0, B580, 101 << 14 | 6913, 0}, {0, B580, 0, 0}};
    for (uint32_t g : {A770, A380, MTL, ARL, LNL, IRIS_XE, UHD770})
        for (uint32_t v : {M, D9175}) cases.push_back({0, g, v, 0});
    for (uint32_t g : {B580, A770, UHD770})
        for (uint32_t v : {0u, M}) cases.push_back({1, g, v, 1});
    for (uint32_t g : {B580, B570, A770, UHD770})
        for (uint32_t v : {0u, M, M + 21}) cases.push_back({2, g, v, 0});
    for (const C& c : cases) {
        CAPTURE(c.row); CAPTURE(c.device); CAPTURE(c.driver);
        CHECK(intel_side_by_side_chosen(c.row, c.device, c.driver) == c.side);
    }
}

TEST_CASE("the preparation's workers held to the free memory (#1717)") {
    const uint64_t cases[][3] = {{16, 32768, 16}, {16, 15000, 14}, {16, 16384, 16}, {16, 12000, 10}, {16, 9000, 6}, {16, 4096, 1},
                                 {16, 1000, 1}, {16, 0, 1}, {20, 1 << 20, 20}, {1, 32768, 1}, {0, 32768, 1}, {16, UINT64_MAX, 16}};
    for (auto& c : cases) {
        CAPTURE(c[0]); CAPTURE(c[1]);
        CHECK(intel_prepare_workers((unsigned)c[0], c[1]) == c[2]);
    }
}

TEST_CASE("the Intel rows: shader compiles (Auto, restart) and quick compute builds (on), Intel graphics only") {
    const std::string toml = read_repo_file("game/mods/developer/mod.toml");
    const std::string compiles = mod_setting(toml, "intel_shader_compiles"), quick = mod_setting(toml, "intel_quick_compute_builds");
    CHECK(toml_options(compiles) == std::vector<std::string>{"Auto", "Side by side", "One at a time"});
    CHECK((toml_line(compiles, "default") == "" || toml_line(compiles, "default") == "0"));
    CHECK(toml_line(compiles, "restart") == "true");
    CHECK(toml_line(compiles, "needs") == "\"intel\"");
    CHECK((toml_line(quick, "type") == "\"toggle\"" && toml_line(quick, "default") == "true" && toml_line(quick, "needs") == "\"intel\""));
    const std::string intel = read_repo_file("gpu/vk/settings/intel.cpp");
    CHECK(src_has(intel, "bool intel_quick_compute() { return settings_now().intel_quick_compute_builds != 0 && intel_compiler_row(); }"));
    const std::string row = src_block(intel, "bool intel_compiler_row() {");
    CHECK((src_has(row, "#ifdef _WIN32") && src_has(row, "dev.props.vendorID == 0x8086")));
}

// Text that must be (or not be) inside one function
struct Rule { const char* file; const char* fn; std::vector<const char*> has, lacks; };
static std::string fn_text(const char* file, const char* fn) { return src_block(read_repo_file(file), fn); }

TEST_CASE("the compiler is entered through the gate, guarded, and a fault leaves the program out") {
    const char* D = "gpu/vk/vk_draw.cpp";
    const Rule rules[] = {
        {"gpu/vk/vk_internal.h", "inline bool intel_gate_on() {", {"#ifdef _WIN32", "!intel_compiles_side_by_side()", "dev.props.vendorID == 0x8086"}, {}},
        {"gpu/vk/vk_internal.h", "struct IntelDriverGate {", {"if (!intel_gate_on()) return;", "std::try_to_lock", "busy = !hold.owns_lock();",
                                                              "std::unique_lock<std::mutex>(mu)"}, {}},
        {D, "__declspec(noinline) VkResult guarded_shader_module(", {"__try", "vkCreateShaderModule", "return (VkResult)-77;"}, {}},
        {D, "VkResult cached_graphics(", {"IntelDriverGate gate(compiles_nothing(ci->flags), true);", "if (gate.busy) return intel_gate_busy();"}, {}},
        {D, "VkResult cached_compute(", {"IntelDriverGate gate(compiles_nothing(ci->flags));", "if (gate.busy) return intel_gate_busy();"}, {}},
        {D, "VkResult graphics_with(", {"return cached_graphics", "if (gate.busy) return intel_gate_busy();", "quick_build || compiles_nothing(ci->flags)"}, {}},
        {D, "VkResult intel_gate_busy()", {"++st_intel_gate_busy", "logf(", "return VK_PIPELINE_COMPILE_REQUIRED;", "gate_busy = true;"}, {}},
        {D, "VkPipeline gpl_link(", {"IntelDriverGate"}, {"vkCreateGraphicsPipelines"}},
        {D, "size_t play_file_write(", {"PcacheFetch"}, {"IntelDriverGate"}},
        {D, "void pcache_init()", {"PcacheFetch"}, {"IntelDriverGate"}},
        {D, "bool pcache_saved_now()", {"PcacheFetch"}, {"IntelDriverGate"}},
        {D, "void pipeline_cache_save(bool force)", {"PcacheFetch"}, {"IntelDriverGate"}},
        {D, "VkResult guarded_graphics_held(", {}, {"IntelDriverGate"}},
        {D, "VkResult guarded_compute_held(", {}, {"IntelDriverGate"}},
        {"gpu/vk/vk_progcache.cpp", "bool program_cache_complete_ask(", {"complete_from(p, disk_in, &disk_mu, busy)"}, {}},
        {"gpu/vk/vk_progcache.cpp", "bool complete_from(", {"make_module(spirv, p.key, busy)", "p.code_at = code_at, p.code_words = words;"}, {}},
        {"gpu/vk/vk_shader.cpp", "VkShaderModule make_module(", {"IntelDriverGate gate(busy != nullptr, true);", "guarded_shader_module",
                                                                  "*busy = true;", "if (r == (VkResult)-77) driver_faulted_module(program);"}, {}},
        {"gpu/vk/vk_temporal.cpp", "bool make_pipeline(", {"guarded_shader_module", "guarded_compute"}, {"vkCreateShaderModule", "vkCreateComputePipelines"}},
        // (#1449: actor motion's pipeline and the motion capture's three are made by one function)
        {"gpu/vk/vk_temporal.cpp", "bool make_motion_redraw(const BuiltinSpv& vert, const BuiltinSpv& frag, VkPipelineLayout layout, VkPipeline* out) {",
         {"IntelDriverGate gate;", "guarded_shader_module", "guarded_graphics"}, {"vkCreateShaderModule", "vkCreateGraphicsPipelines"}},
        {"gpu/vk/vk_temporal.cpp", "bool make_actor_pipeline()", {"make_motion_redraw("}, {"vkCreateShaderModule", "vkCreateGraphicsPipelines"}},
        {"gpu/vk/vk_temporal.cpp", "bool make_capture_pipeline()", {"make_motion_redraw("}, {"vkCreateShaderModule", "vkCreateGraphicsPipelines"}},
        {"gpu/vk/vk_temporal.cpp", "bool make_flow_pipeline()", {"make_motion_redraw("}, {"vkCreateShaderModule", "vkCreateGraphicsPipelines"}},
        {"gpu/vk/vk_temporal.cpp", "bool make_scroll_pipeline()", {"make_motion_redraw("}, {"vkCreateShaderModule", "vkCreateGraphicsPipelines"}},
        {D, "VkPipeline clear_pipeline(", {"IntelDriverGate gate;"}, {}},
        {"gpu/vk/settings/intel.cpp", "bool intel_compiles_side_by_side() {",
         {"intel_side_by_side_chosen(settings_start().intel_shader_compiles, dev.props.deviceID, dev.props.driverVersion)"}, {}},
        {D, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background, bool refresh_states) {",
         {"const IntelPrepareLane lane(!background);"}, {}},
    };
    for (const Rule& r : rules) {
        CAPTURE(r.fn);
        const std::string t = fn_text(r.file, r.fn);
        for (const char* h : r.has) CHECK_MESSAGE(src_has(t, h), "lacks ", h);
        for (const char* l : r.lacks) CHECK_MESSAGE(!src_has(t, l), "has ", l);
    }
    const std::string draw = read_repo_file(D);
    for (const char* fn : {"VkResult cached_graphics(", "VkResult cached_compute("}) {   // (the lock before the compile)
        const std::string b = src_block(draw, fn);
        CHECK(src_at(b, "IntelDriverGate") < src_at(b, "create_cached"));
    }
    const std::string linux_guard = src_block(draw.substr(src_at(draw, "#else", src_at(draw, "__declspec(noinline) VkResult guarded_shader_module("))),
                                              "VkResult guarded_shader_module(");
    CHECK((src_has(linux_guard, "sigsetjmp(fault_jmp, 1)") && src_has(linux_guard, "vkCreateShaderModule")));
    const std::string link = src_block(draw, "VkPipeline gpl_link(");
    CHECK(src_at(link, "IntelDriverGate") < src_at(link, "guarded_graphics"));
    const std::string clear = src_block(draw, "VkPipeline clear_pipeline(");   // (the modules first; the lock not across cached_graphics)
    const size_t gate_at = src_at(clear, "IntelDriverGate gate;");
    const std::string held = src_block(clear.substr(clear.rfind('{', gate_at)), "{");
    CHECK(!src_has(held, "cached_graphics("));
    CHECK(clear.find(held) < src_at(clear, "cached_graphics"));
    const std::string module = src_block(read_repo_file("gpu/vk/vk_shader.cpp"), "VkShaderModule make_module(");
    CHECK(src_at(module, "driver_faulted_program(program)") < src_at(module, "IntelDriverGate"));
    for (const char* name : {"vk_texture", "vk_memory", "vk_reactive", "vk_fsr3", "vk_fsr3_inputs", "vk_fsr3fi", "vk_framegen", "vk_coopmat"}) {
        CAPTURE(name);
        const std::string src = read_repo_file(std::string("gpu/vk/") + name + ".cpp");
        CHECK((!src_has(src, "vkCreateShaderModule(") && !src_has(src, "vkCreateComputePipelines(")));
        CHECK(src_has(src, "IntelDriverGate gate;"));
    }
    const std::string fsr3 = read_repo_file("gpu/vk/vk_fsr3.cpp");
    for (size_t at = fsr3.find("IntelDriverGate gate;"); at != std::string::npos; at = fsr3.find("IntelDriverGate gate;", at + 1))
        CHECK(!src_has(src_block(fsr3.substr(fsr3.rfind('{', at)), "{"), "shared_compute_pipeline("));
    for (const char* fn : {"void precompile_warm(void (*progress)(size_t done, size_t total)) {",
                           "void precompile_run(void (*progress)(size_t done, size_t total)) {",
                           "void predict_run(void (*progress)(size_t done, size_t total)) {"}) {
        const std::string b = src_block(draw, fn);
        CHECK((src_has(b, "const IntelPrepareLane lane;") && src_has(b, "prepare_pipeline_threads(")));
    }
}

TEST_CASE("a dispatch's module on Intel: not waited for, counted, and its quick build optimized later") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    std::string d = draw.substr(src_at(draw, "bool on_worker = false;"));
    d = d.substr(0, src_at(d, "if (serial) jobs_push_serial(std::move(build)"));
    for (const char* h : {"(program_cache_complete_ask(plain, &on_worker) || on_worker ||", "if (!program_cache_complete(q))",
                          "if (on_worker) intel_gate_busy();", "if (use.on && !on_worker) use.pipeline_made(cached ? 2 : 3);",
                          "made_how->store(use_counters.made_how ? use_counters.made_how : 2"})
        CHECK_MESSAGE(src_has(d, h), "lacks ", h);
    CHECK(!src_has(d, "code_words"));
    CHECK(src_has(draw, "use.pipeline_made(made_how->load("));
    const std::string dispatch = src_block(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,");
    std::string build = dispatch.substr(src_at(dispatch, "auto build = [job, on_worker, made_how, board_on] {"));
    build = build.substr(0, src_at(build, "if (serial) jobs_push_serial(std::move(build)"));
    CHECK(src_has(build, "const bool quick = serial && intel_quick_compute() && !(ci.flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT);"));
    CHECK(src_has(build, "if (quick) ci.flags |= VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;"));
    const std::string made = build.substr(src_at(build, "std::atomic_ref<VkPipeline>(q.compute_pipeline).store(made, std::memory_order_release);"));
    CHECK(src_at(made, "if (quick) jobs_push_serial([job] { compute_optimize(const_cast<Program&>(*job)); });") < src_at(made, "const int64_t ms"));
    CHECK(!src_has(build, "jobs_push_serial([job] { compute_optimize(const_cast<Program&>(*job)); }, "));   // (not the front lane)
    CHECK(src_has(dispatch, "const VkPipeline optimized = p.compute_optimized.load(std::memory_order_acquire);"));
    CHECK(src_has(dispatch, "vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, optimized ? optimized : pipe);"));
    const std::string first = dispatch.substr(src_at(dispatch, "if (p.optimize_owed.load(std::memory_order_relaxed)"));
    CHECK(src_at(first, "p.optimize_owed.exchange(false, std::memory_order_acq_rel)") < src_at(first, "jobs_push_serial([q] { compute_optimize(*q); });"));
    CHECK(src_at(first, "jobs_push_serial([q] { compute_optimize(*q); });") < src_at(first, "const VkPipeline optimized ="));
    const std::string opt = src_block(draw, "void compute_optimize(Program& q) {");
    CHECK((src_has(opt, "compute_pipeline_info(q, true)") && src_has(opt, "q.compute_optimized.store(made, std::memory_order_release);")));
    CHECK((!src_has(opt, "DISABLE_OPTIMIZATION") && !src_has(opt, "vkDestroyPipeline") && !src_has(opt, "compute_pipeline =")));
    const std::string quick = src_block(draw, "bool precompile_compute_quick(VkComputePipelineCreateInfo& ci) {");
    CHECK(src_has(quick, "if (!serial_builds_on() || !intel_quick_compute() || (ci.flags & VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT)) return false;"));
    CHECK(src_has(quick, "ci.flags |= VK_PIPELINE_CREATE_DISABLE_OPTIMIZATION_BIT;"));
    const std::string warm = src_block(draw, "void precompile_warm(void (*progress)(size_t done, size_t total)) {");
    const std::string wc = warm.substr(src_at(warm, "program_cache_borrow(computes[i]"));
    CHECK(src_at(wc, "compute_pipeline_info(p, true)") < src_at(wc, "precompile_compute_quick(ci);"));
    CHECK(src_at(wc, "precompile_compute_quick(ci);") < src_at(wc, "cached_compute(&ci, &made)"));
    const std::string run = src_block(draw, "void precompile_run(void (*progress)(size_t done, size_t total)) {");
    std::string rc = run.substr(src_at(run, "Program& p = *computes[i];"));
    rc = rc.substr(0, src_at(rc, "} else if (i < computes.size() + fallbacks.size()) {"));
    CHECK(src_at(rc, "VkPipeline made = compute_pipeline_cached(p, false);") < src_at(rc, "quick = precompile_compute_quick(ci);"));
    CHECK(src_at(rc, "quick = precompile_compute_quick(ci);") < src_at(rc, "cached_compute(&ci, &made)"));
    const std::string owed = rc.substr(src_at(rc, "if (!pre->abandoned) {"));
    CHECK(src_at(owed, "if (made && quick) p.optimize_owed.store(true, std::memory_order_release);") < src_at(owed, "} else if (made) vkDestroyPipeline"));
    CHECK(!src_has(rc, "jobs_push"));
    const std::string shader = read_repo_file("gpu/vk/vk_shader.h");
    CHECK((src_has(shader, "std::atomic<VkPipeline> compute_optimized{VK_NULL_HANDLE};") && src_has(shader, "std::atomic<bool> optimize_owed{false};")));
}

LS_SELF_MAIN(run_case)
