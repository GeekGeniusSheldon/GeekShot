// The load at create lets a loaded program's shader modules go once its noted pipelines are built (vk_progcache.cpp
// program_cache_drop_loaded, remade by program_cache_complete_graphics; cut, over model_progcache.h).
#include "gpu/vk/private_memory.h"   // (a cut of the renderer uses it)
#include "gpu/vk/spirv_lengths.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include <array>
#include <filesystem>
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
#include "cut/pc_loaded_extra.inc"


} // namespace mkwvk

namespace {

void test_drop_loaded(const std::string& dir) {
    using namespace mkwvk;
    const std::string path = dir + "/longshot_programs.bin";
    disk_out = std::fopen(path.c_str(), "wb");
    NEED(disk_out != nullptr);
    const uint64_t header[2] = {0x31505348u, 0x123456789abcdef0ull};
    std::fwrite(header, 8, 2, disk_out);
    std::fflush(disk_out);
    Program gfx;   // (vertex + fragment)
    gfx.key = 0x2001;
    gfx.stages.resize(2);
    gfx.stages[0].nvn_stage = 0, gfx.stages[0].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    gfx.stages[1].nvn_stage = 1, gfx.stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    const std::vector<uint32_t> vs_spv(64, 0x11112222u), fs_spv(96, 0x33334444u), cs_spv(128, 0x55556666u);
    program_cache_save(gfx, {vs_spv, fs_spv});
    Program fb;   // (a mesh fallback program: compute + vertex + fragment)
    fb.key = 0x2002, fb.fallback = true;
    fb.stages.resize(3);
    fb.stages[0].nvn_stage = 0, fb.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    fb.stages[1].nvn_stage = 0, fb.stages[1].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    fb.stages[2].nvn_stage = 1, fb.stages[2].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    program_cache_save(fb, {cs_spv, vs_spv, fs_spv});
    Program comp;
    comp.key = 0x2003, comp.compute = true;
    comp.stages.resize(1);
    comp.stages[0].nvn_stage = 5, comp.stages[0].vk_stage = VK_SHADER_STAGE_COMPUTE_BIT;
    program_cache_save(comp, {cs_spv});
    std::fclose(disk_out);
    disk_out = nullptr;
    disk_path = path;
    disk_in = std::fopen(path.c_str(), "rb");
    NEED(disk_in != nullptr);
    // (read as the load at create reads them: into the job's own list, not `programs` yet)
    std::vector<std::unique_ptr<Program>> made;
    for (uint64_t k : {0x2001ull, 0x2002ull, 0x2003ull}) program_cache_read(disk_in, &disk_mu, k, disk_records[k], made);
    NEED(made.size() == 3 && active_modules == 6);
    Program& g = *made[0];
    Program& f = *made[1];
    Program& c = *made[2];
    NEED(g.key == 0x2001 && f.key == 0x2002 && c.key == 0x2003);
    NEED(program_cache_remade() == 0);
    // (with the store, the stages' code is a place in it: remade from there, not from the file)
    NEED(((g.stages[0].code_at & kInStore) != 0) == store_on && ((g.stages[1].code_at & kInStore) != 0) == store_on);

    // a fallback program and a compute program keep theirs (their compute stages are other pipelines' modules)
    NEED(program_cache_drop_loaded(f) == 0 && program_cache_drop_loaded(c) == 0 && active_modules == 6);
    // a stage that cannot be remade from the file (translated in this run, or compressed: code_words 0) keeps the program's
    {
        const uint64_t w = g.stages[1].code_words;
        g.stages[1].code_words = 0;
        NEED(program_cache_drop_loaded(g) == 0 && active_modules == 6 && !program_modules_dropped(g));
        g.stages[1].code_words = w;
    }
    // the graphics program whose noted pipelines are built: both modules go, and no pipeline is built from it until remade
    NEED(program_cache_drop_loaded(g) == 2);
    NEED(active_modules == 4 && g.stages[0].module == VK_NULL_HANDLE && g.stages[1].module == VK_NULL_HANDLE);
    NEED(program_modules_dropped(g));
    // a second program of the same key and variant (a borrowed one) keeps its own, and is not taken for the one let go
    {
        Program copy;
        copy.key = g.key, copy.variant = g.variant;
        copy.stages = g.stages;
        copy.stages[0].module = make_module(vs_spv, copy.key);
        NEED(!program_modules_dropped(copy));
        NEED(program_cache_drop_loaded(copy) == 0 && copy.stages[0].module != VK_NULL_HANDLE);
        vkDestroyShaderModule(0, copy.stages[0].module, nullptr);
    }
    // a new pipeline state in play: the worker remakes them from the file, the very SPIR-V, and counts it
    last_make_module_program = 0;
    const size_t calls = make_module_calls;
    NEED(program_cache_complete_graphics(g));
    NEED(last_make_module_program == 0x2001 && active_modules == 6 && !program_modules_dropped(g));
    NEED(make_module_calls == calls + 2);   // (its two stages, no more)
    NEED(module_words[g.stages[0].module] == vs_spv && module_words[g.stages[1].module] == fs_spv);
    NEED(program_cache_remade() == 1);
    // and a second call has nothing to make
    NEED(program_cache_complete_graphics(g) && program_cache_remade() == 1 && active_modules == 6);
    NEED(make_module_calls == calls + 2);
    // let go again after its new pipeline: fine, and remade again
    NEED(program_cache_drop_loaded(g) == 2 && active_modules == 4);
    NEED(program_cache_complete_graphics(g) && program_cache_remade() == 2 && active_modules == 6);
    std::fclose(disk_in);
    disk_in = nullptr;
    disk_path.clear();
}

} // namespace

static int fixture_main(int argc, char** argv) {
    NEED(argc == 2 || argc == 3);
    const std::string arg = argv[1];
    if (arg == "--switch") {   // (RX_VK_DROP_LOADED_MODULES as the process has it: 1 on, 0 off)
        std::printf("%d\n", (int)mkwvk::drop_loaded_modules_on());
        return 0;
    }
    if (argc == 3) {   // (a shader store folder: the SPIR-V kept there, the records naming it)
        NEED(mkwvk::store->open(argv[2]));
        mkwvk::store_on = true;
    }
    test_drop_loaded(arg);
    if (mkwvk::store_on) mkwvk::store->close();
    return 0;
}

static int run_case(const char* c) {   // ("--switch", or a folder and maybe a store's)
    std::string a = c, b;
    if (a.find(',') != std::string::npos) b = a.substr(a.find(',') + 1), a = a.substr(0, a.find(','));
    char* argv[] = {nullptr, a.data(), b.data()};
    return fixture_main(b.empty() ? 2 : 3, argv);
}

TEST_CASE("a loaded program's modules let go once its noted pipelines are built, and remade from the file or the store") {
    TempDir tmp;
    CHECK(run_self(tmp.path.string()).status == 0);
    std::filesystem::create_directories(tmp.path / "with-store");
    CHECK(run_self((tmp.path / "with-store").string() + "," + (tmp.path / "store").string()).status == 0);
}

TEST_CASE("RX_VK_DROP_LOADED_MODULES: on unless an off word") {
    for (auto [v, want] : {std::pair<const char*, int>{nullptr, 1}, {"1", 1}, {"0", 0}, {"off", 0}, {"false", 0}, {"no", 0}}) {
        CAPTURE(v);
        ScopedEnv e("RX_VK_DROP_LOADED_MODULES", v);
        const SelfRun r = run_self("--switch");
        CHECK((r.status == 0 && std::atoi(r.out.c_str()) == want));
    }
}

TEST_CASE("load_work lets the modules go once its noted pipelines are built, and counts it") {
    const std::string programs = read_repo_file("gpu/vk/vk_programs.cpp");
    const std::string work = src_block(programs, "void load_work(LoadJob& job) {");
    for (const char* h : {"if (built && !left && drop_loaded_modules_on()) census.load_modules_dropped += (int64_t)program_cache_drop_loaded(*p);",
                          "census.load_pipes += pipeline_keep_ready(n.key, pl), built++;", "else census.load_pipes_cold++, left++;",
                          "census.load_pipes_deferred++, left++;", "if (!pipe_note_at(notes_in, n.at, note.get())) { left++; continue; }",
                          "if (!note_key_holds(*p, *note)) continue;"})
        CHECK_MESSAGE(src_has(work, h), "lacks ", h);
    CHECK(src_has(programs, "shader modules let go once their programs' noted pipelines were built"));
}

LS_SELF_MAIN(run_case)
