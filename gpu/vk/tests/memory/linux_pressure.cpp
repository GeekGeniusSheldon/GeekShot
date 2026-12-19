// linux_pressure.h (Linux memory pressure: the reserve, the hold, what to give back) and the shader modules let go after a
// precompile and remade (vk_progcache.cpp, cut, over model_progcache.h); and where the renderer reads the pressure.
#include "gpu/vk/private_memory.h"   // (a cut of the renderer uses it)
#include "gpu/vk/spirv_lengths.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "gpu/vk/linux_pressure.h"
#include "model_progcache.h"
#include "cut/pc_answers.inc"
#include "cut/pc_idx_put.inc"
#include "cut/pc_reader.inc"
;
#include "cut/pc_io.inc"
namespace {
std::mutex light_mu;
}
#include "cut/pc_remake.inc"
#include "cut/pc_linux_extra.inc"


} // namespace mkwvk

namespace {

constexpr uint64_t kMB = 1ull << 20;

void test_meminfo_and_shortfall(const std::string& dir) {
    using namespace linux_pressure;

    // 1. Default reserves and switch overrides
    NEED(avail_reserve(nullptr) == 1536 * kMB);
    NEED(avail_reserve("") == 1536 * kMB);
    NEED(avail_reserve("0") == 0);
    NEED(avail_reserve("2048") == 2048 * kMB);
    NEED(commit_reserve(nullptr) == 2560 * kMB);
    NEED(commit_reserve("0") == 0);
    NEED(commit_reserve("3072") == 3072 * kMB);

    // 2. Parsing /proc/meminfo snapshots
    const char* deck_kokiri =
        "MemTotal:       15120384 kB\n"
        "MemFree:          210432 kB\n"
        "MemAvailable:     409600 kB\n"
        "Buffers:           12340 kB\n"
        "Cached:          1820416 kB\n"
        "SwapTotal:       8388604 kB\n"
        "SwapFree:        2048000 kB\n";
    uint64_t avail = 0, swap_free = 0;
    NEED(parse_meminfo(deck_kokiri, &avail, &swap_free));
    NEED(avail == 400 * kMB);
    NEED(swap_free == 2000 * kMB);

    // On the Deck in Kokiri (400 MB MemAvailable, 2000 MB SwapFree):
    // - avail shortfall against 1536 MB is 1136 MB
    // - commit shortfall against 2560 MB is 2560 - 2400 = 160 MB
    // shortfall takes the larger (1136 MB), well before earlyoom's ~5% line
    NEED(shortfall(avail, swap_free) == 1136 * kMB);

    // Swap nearly full (400 MB MemAvailable, 200 MB SwapFree -> 600 MB total free):
    // - avail shortfall is 1136 MB
    // - commit shortfall is 2560 - 600 = 1960 MB
    NEED(shortfall(400 * kMB, 200 * kMB) == 1960 * kMB);

    // Healthy 32 GB Linux PC (18 GB MemAvailable, 8 GB SwapFree): 0 shortfall
    NEED(shortfall(18432 * kMB, 8192 * kMB) == 0);

    // Reserves disabled via 0
    NEED(shortfall(400 * kMB, 200 * kMB, 0, 2560 * kMB) == 1960 * kMB);
    NEED(shortfall(400 * kMB, 200 * kMB, 1536 * kMB, 0) == 1136 * kMB);
    NEED(shortfall(400 * kMB, 200 * kMB, 0, 0) == 0);

    // import_want subtracts dead_import_bytes already queued
    NEED(import_want(1136 * kMB, 256 * kMB) == 880 * kMB);
    NEED(import_want(256 * kMB, 512 * kMB) == 0);

    // episode_want: over one pressure episode, no more in all than its deepest shortfall
    NEED(episode_want(880 * kMB, 1136 * kMB, 0) == 880 * kMB);
    NEED(episode_want(880 * kMB, 1136 * kMB, 900 * kMB) == 236 * kMB);
    NEED(episode_want(880 * kMB, 1136 * kMB, 1136 * kMB) == 0);
    NEED(episode_want(880 * kMB, 1136 * kMB, 2000 * kMB) == 0);

    // Missing MemAvailable is rejected; missing SwapFree defaults to 0
    NEED(!parse_meminfo("MemTotal: 16000000 kB\nSwapFree: 1024 kB\n", &avail, &swap_free));
    NEED(parse_meminfo("MemAvailable: 1024000 kB\n", &avail, &swap_free));
    NEED(avail == 1000 * kMB && swap_free == 0);

    // Swapless system (SwapTotal: 0 kB): has_swap is false, so commit_reserve (2560 MB) does not trigger at 2000 MB MemAvailable
    bool has_swap = true;
    NEED(parse_meminfo("MemTotal: 16000000 kB\nMemAvailable: 2048000 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n",
                        &avail, &swap_free, nullptr, &has_swap));
    NEED(!has_swap && avail == 2000 * kMB && swap_free == 0);
    NEED(shortfall(avail, swap_free, kDefaultAvailReserve, kDefaultCommitReserve, has_swap) == 0);
    NEED(shortfall(1000 * kMB, 0, kDefaultAvailReserve, kDefaultCommitReserve, has_swap) == 536 * kMB);

    // File read round-trip (including MemTotal)
    const std::string path = dir + "/meminfo.txt";
    FILE* f = std::fopen(path.c_str(), "wb");
    NEED(f != nullptr);
    std::fwrite(deck_kokiri, 1, std::strlen(deck_kokiri), f);
    std::fclose(f);
    uint64_t total_ram = 0;
    NEED(read_meminfo(&avail, &swap_free, path.c_str(), &total_ram, &has_swap));
    NEED(has_swap && avail == 400 * kMB && swap_free == 2000 * kMB && total_ram == (15120384ull << 10));

    // 3. should_drop_modules: on by default where the RAM has no room for the modules (ram_budget.h) or under active pressure,
    // off from 20-24 GB up; start takes its room first
    NEED(should_drop_modules(15120 * kMB, 0, nullptr, nullptr));
    NEED(should_drop_modules(16384 * kMB, 0, nullptr, nullptr));
    NEED(!should_drop_modules(20480 * kMB, 0, nullptr, nullptr));
    NEED(should_drop_modules(20480 * kMB, 0, nullptr, nullptr, true));   // (start takes 20 GB's room, and 24 GB's)
    NEED(should_drop_modules(24576 * kMB, 0, nullptr, nullptr, true));
    NEED(!should_drop_modules(32768 * kMB, 0, nullptr, nullptr, true));
    NEED(!should_drop_modules(0, 0, nullptr, nullptr, true));   // (the RAM not known: kept, as before)
    NEED(!should_drop_modules(32768 * kMB, 0, nullptr, nullptr));
    NEED(!should_drop_modules(65536 * kMB, 0, nullptr, nullptr));
    NEED(should_drop_modules(32768 * kMB, 128 * kMB, nullptr, nullptr));   // active pressure at start
    NEED(should_drop_modules(32768 * kMB, 0, nullptr, "1"));               // RX_VK_DROP_MODULES=1 forces drop
    NEED(!should_drop_modules(15120 * kMB, 512 * kMB, "1", nullptr));      // RX_VK_KEEP_MODULES=1 keeps all
    NEED(!should_drop_modules(15120 * kMB, 512 * kMB, nullptr, "0"));      // RX_VK_DROP_MODULES=0 keeps all

    // 4. PressureHold: hysteresis (256 MB clear margin), baseline hold (no per-frame ratchet), 512 MB floor, and stepped recovery
    PressureHold hold;
    // Healthy (1600 MB avail >= 1536 MB reserve, 4000 MB swap): inactive
    NEED(hold.step(2600 * kMB, 1600 * kMB, 4000 * kMB) == UINT64_MAX && !hold.active);
    // Dip to 850 MB avail (686 MB short of 1536 MB): enters pressure, cuts 2600 - 686 = 1914 MB
    NEED(hold.step(2600 * kMB, 850 * kMB, 6000 * kMB) == 1914 * kMB && hold.active);
    // Next frame: textures shrank to 2200 MB, MemAvailable is still 850 MB while VMA compaction works:
    // held budget stays at 1914 MB (does NOT ratchet down to 2200 - 686 = 1514 MB!)
    NEED(hold.step(2200 * kMB, 850 * kMB, 6000 * kMB) == 1914 * kMB && hold.active);
    // Deeper dip to 600 MB avail (936 MB short): steps down from the entry baseline (2600 - 936 = 1664 MB)
    NEED(hold.step(2000 * kMB, 600 * kMB, 6000 * kMB) == 1664 * kMB && hold.active);
    // Extreme shortfall (1500 MB avail short + swap empty -> 2400 MB short): clamped at the 512 MB floor
    NEED(hold.step(2000 * kMB, 100 * kMB, 60 * kMB) == 512 * kMB && hold.active);
    // Recovery to 1600 MB avail (past 1536 MB reserve, but below 1536 + 256 = 1792 MB clear line): stays at 512 MB
    NEED(hold.step(1800 * kMB, 1600 * kMB, 6000 * kMB) == 512 * kMB && hold.active);
    // Recovery to 1800 MB avail and 3000 MB swap (>= 1792 MB avail and >= 2816 MB commit): steps up by 256 MB per sample
    // until reaching baseline_total (2600 MB), then leaves pressure
    for (uint64_t expected = 768 * kMB; expected < 2600 * kMB; expected += 256 * kMB)
        NEED(hold.step(1800 * kMB, 1800 * kMB, 3000 * kMB) == expected && hold.active);
    NEED(hold.step(1800 * kMB, 1800 * kMB, 3000 * kMB) == UINT64_MAX && !hold.active);

    // Entering pressure when total_bytes < 512 MB still honors the 512 MB floor
    PressureHold low_entry;
    NEED(low_entry.step(300 * kMB, 850 * kMB, 6000 * kMB) == 512 * kMB && low_entry.active);

    // 5. is_critical: separates moderate Linux RAM pressure (capped target pool) from OOM-imminent critical pressure (flush to 0)
    // Healthy: not critical
    NEED(!is_critical(2000 * kMB, 2000 * kMB));
    // Moderate pressure on 16 GB Steam Deck (shortfall > 0, but safely above earlyoom): NOT critical
    NEED(shortfall(900 * kMB, 800 * kMB) > 0 && !is_critical(900 * kMB, 800 * kMB));
    NEED(shortfall(768 * kMB, 256 * kMB) > 0 && !is_critical(768 * kMB, 256 * kMB));
    // Hysteresis recovery (over == 0 while hold.active is still stepping back up): NOT critical
    NEED(!is_critical(1600 * kMB, 1000 * kMB));
    // Critical MemAvailable (< 768 MB): critical even if swap has room
    NEED(is_critical(767 * kMB, 4000 * kMB));
    NEED(is_critical(400 * kMB, 2000 * kMB));
    // Critical MemAvailable + SwapFree (< 1024 MB with swap enabled): critical even if avail >= 768 MB
    NEED(is_critical(900 * kMB, 123 * kMB));
    NEED(!is_critical(900 * kMB, 124 * kMB));
    // Swapless system (has_swap == false): ignores commit reserve, only checks MemAvailable < 768 MB
    NEED(!is_critical(900 * kMB, 0, kDefaultAvailReserve, kDefaultCommitReserve, false));
    NEED(is_critical(767 * kMB, 0, kDefaultAvailReserve, kDefaultCommitReserve, false));
    // User-lowered or disabled reserves are respected
    NEED(!is_critical(400 * kMB, 0, 0, 0));
    NEED(!is_critical(600 * kMB, 2000 * kMB, 512 * kMB, kDefaultCommitReserve));
    NEED(is_critical(500 * kMB, 2000 * kMB, 512 * kMB, kDefaultCommitReserve));
}

void test_module_drop_and_reload(const std::string& dir) {
    using namespace mkwvk;
    const std::string path = dir + "/longshot_programs.bin";
    disk_out = std::fopen(path.c_str(), "wb");
    NEED(disk_out != nullptr);
    const uint64_t header[2] = {0x31505348u, 0x123456789abcdef0ull};
    std::fwrite(header, 8, 2, disk_out);
    std::fflush(disk_out);

    // Save 1: an ordinary graphics program (2 stages: vertex + fragment)
    Program gfx;
    gfx.key = 0x1001;
    gfx.stages.resize(2);
    gfx.stages[0].nvn_stage = 0;
    gfx.stages[0].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    gfx.stages[1].nvn_stage = 1;
    gfx.stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    const std::vector<uint32_t> vs_spv(64, 0x11112222u), fs_spv(96, 0x33334444u);
    program_cache_save(gfx, {vs_spv, fs_spv});

    // Save 2: a mesh-fallback program (compute stage + vertex + fragment)
    Program fb;
    fb.key = 0x1002;
    fb.fallback = true;
    fb.stages.resize(3);
    fb.stages[0].nvn_stage = 0;
    fb.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    fb.stages[1].nvn_stage = 0;
    fb.stages[1].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    fb.stages[2].nvn_stage = 1;
    fb.stages[2].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    const std::vector<uint32_t> cs_spv(128, 0x55556666u);
    program_cache_save(fb, {cs_spv, vs_spv, fs_spv});

    // Save 3: a compute program
    Program comp;
    comp.key = 0x1003;
    comp.compute = true;
    comp.stages.resize(1);
    comp.stages[0].nvn_stage = 5;
    comp.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    program_cache_save(comp, {cs_spv});

    std::fclose(disk_out);
    disk_out = nullptr;
    disk_path = path;
    disk_in = std::fopen(path.c_str(), "rb");
    NEED(disk_in != nullptr);

    // Read all three into `programs`
    for (uint64_t k : {0x1001ull, 0x1002ull, 0x1003ull}) {
        program_cache_read(disk_in, &disk_mu, k, disk_records[k], programs[k]);
        NEED(programs[k].size() == 1);
    }
    // 2 (gfx) + 3 (fb) + 1 (comp) = 6 active shader modules
    NEED(active_modules == 6);
    NEED(programs[0x1001][0]->stages[0].code_words == 64);
    NEED(programs[0x1001][0]->stages[1].code_words == 96);
    NEED(programs[0x1001][0]->stages[0].record_size != 0 &&
          programs[0x1001][0]->stages[0].record_at == programs[0x1001][0]->stages[1].record_at);
    // Nothing let go yet: no pipeline is refused, and nothing needs making again
    NEED(!program_modules_dropped(*programs[0x1001][0]));
    NEED(program_cache_complete_graphics(*programs[0x1001][0]));

    // With no program_cache_note_built (an un-noted variant, or when graphics pipelines are left to first draw) and before
    // compute pipelines are built: nothing is dropped (0 modules), so in-play first draws keep their modules in memory.
    NEED(program_cache_drop_modules() == 0);
    NEED(active_modules == 6);

    // When precompile_run builds fb's fallback compute pipeline and comp's compute pipeline, its graphics pipelines not noted:
    // only fb's compute stage (1) and comp's compute stage (1) drop (2 total), while fb's vertex + fragment modules and
    // gfx's vertex + fragment modules stay ready for their first draw in play!
    programs[0x1002][0]->compute_state.store(2, std::memory_order_release);
    programs[0x1003][0]->compute_pipeline = 0x999;
    NEED(program_cache_drop_modules() == 2);
    NEED(active_modules == 4);
    NEED(programs[0x1002][0]->stages[0].module == VK_NULL_HANDLE);
    NEED(programs[0x1002][0]->stages[1].module != VK_NULL_HANDLE);
    NEED(programs[0x1002][0]->stages[2].module != VK_NULL_HANDLE);
    NEED(programs[0x1003][0]->stages[0].module == VK_NULL_HANDLE);

    NEED(!program_modules_dropped(*programs[0x1001][0]) && !program_modules_dropped(*programs[0x1002][0]));

    // When precompile_run built the noted graphics pipelines (program_cache_note_built on those variants):
    // gfx's 2 modules and fb's 2 graphics modules drop too (4 total):
    program_cache_note_built(*programs[0x1001][0]);
    program_cache_note_built(*programs[0x1002][0]);
    NEED(program_cache_drop_modules() == 4);
    NEED(active_modules == 0);
    NEED(program_modules_dropped(*programs[0x1001][0]) && program_modules_dropped(*programs[0x1002][0]));

    // Another program of the same key and variant (one borrowed for the prepare) has its own modules: not dropped for it
    {
        Program copy;
        copy.key = programs[0x1001][0]->key;
        copy.variant = programs[0x1001][0]->variant;
        NEED(!program_modules_dropped(copy));
        NEED(program_cache_complete_graphics(copy));
        NEED(active_modules == 0);
    }

    // When play needs to build a new graphics pipeline state for gfx or fb, program_cache_complete_graphics
    // reloads only the graphics stages (2 for gfx, 2 for fb — not fb's compute stage!):
    last_make_module_program = 0;
    NEED(program_cache_complete_graphics(*programs[0x1001][0]));
    NEED(last_make_module_program == 0x1001);
    NEED(active_modules == 2);
    NEED(module_words[programs[0x1001][0]->stages[0].module] == vs_spv);
    NEED(module_words[programs[0x1001][0]->stages[1].module] == fs_spv);
    NEED(!program_modules_dropped(*programs[0x1001][0]));

    last_make_module_program = 0;
    NEED(program_cache_complete_graphics(*programs[0x1002][0]));
    NEED(last_make_module_program == 0x1002);
    NEED(active_modules == 4);
    NEED(programs[0x1002][0]->stages[0].module == VK_NULL_HANDLE);
    NEED(module_words[programs[0x1002][0]->stages[1].module] == vs_spv);
    NEED(module_words[programs[0x1002][0]->stages[2].module] == fs_spv);

    // And dropping again releases those 4 remade modules cleanly:
    NEED(program_cache_drop_modules() == 4);
    NEED(active_modules == 0);
    NEED(program_modules_dropped(*programs[0x1001][0]));
    NEED(program_modules_dropped(*programs[0x1002][0]));

    // Failure case 1: make_module fails (e.g. out of memory). program_cache_complete_graphics returns false, marks
    // the remake failed in its own table (leaving p.failed == false so already-built pipelines keep drawing!), and a second call
    // returns false immediately without trying make_module again.
    fail_make_module = true;
    const size_t calls_before = make_module_calls;
    NEED(!program_cache_complete_graphics(*programs[0x1001][0]));
    NEED(program_modules_dropped(*programs[0x1001][0]) && !programs[0x1001][0]->failed);
    NEED(make_module_calls == calls_before + 1);
    NEED(!program_cache_complete_graphics(*programs[0x1001][0]));
    NEED(make_module_calls == calls_before + 1);
    fail_make_module = false;

    // Failure case 2: a stale record head at record_at (its size does not match). Refused before make_module is called, and
    // marked failed to make again: a second call reads nothing
    for (Stage& st : programs[0x1002][0]->stages) st.record_size += 8;
    const size_t calls_before_stale = make_module_calls;
    NEED(!program_cache_complete_graphics(*programs[0x1002][0]));
    NEED(program_modules_dropped(*programs[0x1002][0]) && !programs[0x1002][0]->failed);
    NEED(make_module_calls == calls_before_stale);
    NEED(!program_cache_complete_graphics(*programs[0x1002][0]));
    NEED(make_module_calls == calls_before_stale);

    std::fclose(disk_in);
    disk_in = nullptr;
    disk_path.clear();
}

} // namespace

static int fixture_main(int argc, char** argv) {
    NEED(argc == 2);
    const std::string dir = argv[1];
    test_meminfo_and_shortfall(dir);
    test_module_drop_and_reload(dir);
    return 0;
}

static int run_case(const char* dir) {
    std::string d = dir;
    char* argv[] = {nullptr, d.data()};
    return fixture_main(2, argv);
}

TEST_CASE("linux_pressure.h and the modules let go after a precompile, remade") {
    TempDir tmp;
    const SelfRun r = run_self(tmp.path.string());
    CHECK_MESSAGE(r.status == 0, r.out);
}

// Text a function of the renderer must have, for the Linux memory pressure's places
TEST_CASE("the pressure read each frame, its shortfall given back by the imports, the modules dropped in play") {
    const std::string tex = read_repo_file("gpu/vk/vk_texture.cpp"), mem = read_repo_file("gpu/vk/vk_memory.cpp"),
                      draw = read_repo_file("gpu/vk/vk_draw.cpp"), cache = read_repo_file("gpu/vk/vk_progcache.cpp");
    struct Rule { const std::string* text; const char* fn; std::vector<const char*> has; };
    const Rule rules[] = {
        {&tex, "void texture_frame(uint64_t completed)",
         {"static linux_pressure::PressureHold hold;", "const bool sampled_now = !have_meminfo || frame_no % 30 == 0;",
          "have_meminfo = linux_pressure::read_meminfo(&cached_avail, &cached_swap, nullptr, nullptr, &cached_has_swap);",
          "linux_shortfall_bytes.store(over, std::memory_order_relaxed);", "linux_shortfall_seq.fetch_add(1, std::memory_order_release);",
          "if (over) memory_capture_arena_pressure();", "held_cached = hold.step(total_bytes, cached_avail, cached_swap, avail_res, commit_res,",
          "const bool igpu = dev.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;", "budget = std::min(budget, held);",
          "rule_budget = std::min(rule_budget, held);", "pool_pressure = 2;", "compact.pressed = true;",
          "const int64_t wait_s = linux_pressed && idle_s > 5 ? 5 : idle_s;", "|| linux_entered_pressure)) {",
          "const bool log_malloc = frame_no % 1800 == 0;", "const bool check_malloc = log_malloc || (linux_pressed && frame_no % 600 == 0);",
          "textures' budget is not cut on a discrete GPU", "vk: memory pressure on Linux:"}},
        {&mem, "void memory_capture_arena_pressure()", {"cap_note_arena_given_back(cap_arena_give_back());"}},
        {&mem, "void imports_give_back()",
         {"if (const uint64_t over = linux_pressure_shortfall(&over_seq)) {", "if (over_seq != last_over_seq) {", "cap_free_trim(32ull << 20);",
          "episode_deepest = std::max(episode_deepest, over);",
          "linux_want = linux_pressure::episode_want(linux_pressure::import_want(over, dead_import_bytes + evicted_import_bytes),",
          "episode_deepest = episode_given = 0;", "const uint64_t want_bytes = std::max(want, linux_want);",
          "if (for_linux) episode_given += freed - std::min(freed, want);", "vk: memory pressure on Linux: %d idle imports given back",
          "evicted_import_bytes -= std::min(evicted_import_bytes, p.hi - p.lo);", "import_evict(it, grace);", "if (freed >= want_bytes) break;"}},
        {&mem, "void import_evict(std::map<uint64_t, Pool>::iterator it, bool wait) {",
         {"evicted_import_bytes += p.hi - p.lo;", "evicted_pools.push_back(imported_take(it));"}},
        {&draw, "void pipeline_cache_play()",
         {"#ifdef __linux__", "const uint64_t total_bytes = (uint64_t)ram_total_mb() << 20;",
          "linux_pressure::should_drop_modules(total_bytes, over, setting_choice(s.keep_shader_modules).c_str(),\n"
          "                                                setting_choice(s.drop_shader_modules).c_str(), !programs_load_at_create())",
          "program_cache_drop_modules()", "if (dropped_modules) malloc_trim(0);"}},
        {&draw, "void precompile_run(",
         {"wanted_variants.insert(mix(n->prog, n->variant))", "if (!p.compute && wanted_variants.count(mix(p.key, p.variant))) program_cache_note_built(p);"}},
        {&draw, "void precompile_at_create(",
         {"if (const VkPipeline pl = pipeline_from_caches(p, *note, &cold)) pass->kept_pipes += pipeline_keep_ready(r.key, pl), built++;",
          "if (!pipe_note_at(in, r.at, note.get())) {\n                        left++;"}},
        {&draw, "PipeEntry* graphics_pipeline(",
         {"if (program_cache_complete_graphics(p)) e->pipeline = build_graphics(p, s, at, topo);",
          "if (!program_cache_complete_graphics(p)) {\n            e->ready.store(true, std::memory_order_release);\n            return remember(e);\n        }",
          "if (!program_cache_complete_graphics(*job->p)) {\n            job->e->ready.store(true, std::memory_order_release);\n            return;\n        }"}},
        {&draw, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, VkPrimitiveTopology topo, int part, bool* cold) {",
         {"program_modules_dropped(p)"}},
        {&draw, "bool quick_pipeline(PipeEntry& e,", {"program_modules_dropped(p)"}},
    };
    for (const Rule& r : rules) {
        CAPTURE(r.fn);
        const std::string b = src_block(*r.text, r.fn);
        for (const char* h : r.has) CHECK_MESSAGE(src_has(b, h), "lacks ", h);
    }
    for (const char* h : {"#include \"linux_pressure.h\"", "linux_pressure::avail_reserve(setting_number(settings_start().avail_reserve_mb, 1).c_str())",
                          "linux_pressure::is_critical(", "RX_VK_UMA_PRESSURE_POOL"})
        CHECK(src_has(tex, h));
    for (const char* h : {"#include \"linux_pressure.h\"", "uint64_t cap_free_trim(uint64_t keep_bytes)", "uint64_t evicted_import_bytes = 0;"})
        CHECK(src_has(mem, h));
    const std::string frame = src_block(tex, "void texture_frame(uint64_t completed)");
    CHECK(src_at(frame, "linux_pressure::read_meminfo") < src_at(frame, "vram_compact::rule_target(total_bytes, size_budget, rule_budget)"));
    CHECK(!src_has(src_block(mem, "void imports_give_back()"), "read_meminfo"));   // (not under pools_mu)
    CHECK(!src_has(src_block(draw, "void pipeline_cache_play()"), "vkDestroyPipelineCache"));
    const std::string create = src_block(draw, "void precompile_at_create(");
    CHECK(src_at(create, "else pass->kept_cold++, left++;") < src_at(create, "if (built && !left) program_cache_note_built(p);"));
    const std::string table = read_repo_file("gpu/vk/switches.def");
    for (const char* h : {"SETTING(RX_VK_AVAIL_RESERVE_MB, \"system/memory-settings:avail_reserve_mb\")",
                          "SETTING(RX_VK_DROP_MODULES, \"system/memory-settings:drop_shader_modules\")",
                          "SETTING(RX_VK_KEEP_MODULES, \"system/memory-settings:keep_shader_modules\")"})
        CHECK(src_has(table, h));
    const std::string gfx = src_block(cache, "bool program_cache_complete_graphics(const Program& prog)");
    const std::string tail = gfx.substr(src_at(gfx, "std::lock_guard lk(light_mu);"));
    CHECK(src_at(tail, "it->second.program != &prog") < src_at(tail, "it->second.failed = true;"));
}

LS_SELF_MAIN(run_case)
