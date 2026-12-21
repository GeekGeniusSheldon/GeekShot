// The program cache's loader (vk_progcache.cpp, cut over memory/model_progcache.h), each case in its own process: a bad
// record's modules are all let go, none twice; a compute program's first dispatch reads its variants without their code, then
// only the taken one's, and takes the same variants either way (RX_VK_LOAD_ALL_VARIANTS=1, the shader store or not).
#include "gpu/vk/private_memory.h"   // (a cut of the renderer uses it)
#include "gpu/vk/spirv_lengths.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include <fcntl.h>
#include "gpu/vk/tests/memory/model_progcache.h"
#include "cut/pc_answers.inc"
#include "cut/pc_idx_put.inc"
#include "cut/pc_reader.inc"
;
size_t bytes_read = 0;
static size_t counted_fread(void* to, size_t size, size_t n, FILE* f) {
    const size_t got = std::fread(to, size, n, f);
    return bytes_read += got * size, got;
}
bool gate_held = false, whole_variants = false;   // (a worker inside Intel's compiler gate; RX_VK_LOAD_ALL_VARIANTS=1)
unsigned attempts = 0, fail_at = 0, created = 0;   // (fail_at: the driver refuses that attempt)
VkShaderModule gated_module(const std::vector<uint32_t>& spirv, uint64_t program, bool* busy) {
    if (busy && gate_held) return *busy = true, VK_NULL_HANDLE;
    if (!spirv.empty() && ++attempts == fail_at) return VK_NULL_HANDLE;
    const VkShaderModule m = make_module(spirv, program);
    return created += m != 0, m;
}
#define fread counted_fread
#define make_module gated_module
#define env_on(name) (whole_variants && !std::strcmp(name, "RX_VK_LOAD_ALL_VARIANTS"))
#include "cut/pc_io_kept.inc"
#include "cut/pc_light_load.inc"
#undef env_on
#undef make_module
#undef fread
}   // namespace mkwvk
using namespace mkwvk;

constexpr size_t kWords = 30000;   // (120 KB of SPIR-V a variant, as the game's compute programs have)
static void save(uint64_t key, uint8_t type, uint32_t mark, size_t answers = 1, bool two_stages = false) {
    Program p;
    p.key = key, p.compute = true, p.workgroup = {8, 8, mark};
    p.stages.emplace_back();
    Stage& s = p.stages[0];
    s.nvn_stage = 5, s.vk_stage = VK_SHADER_STAGE_COMPUTE_BIT, s.info.tag = mark;
    s.info.texture_descriptors = {{1}, {1}}, s.info.image_descriptors = {{1}}, s.info.handle_programs = {{mark, 2, 3}};
    s.c1 = {(uint8_t)mark, (uint8_t)(mark + 1)};
    for (size_t i = 0; i < answers; i++) p.answers.push_back({0, (uint16_t)(i & 1), type, false});
    std::vector<std::vector<uint32_t>> code{std::vector<uint32_t>(kWords, 0x11111111u)};
    code[0][0] = 0x07230203, code[0][1] = mark;
    if (two_stages) {
        p.stages.emplace_back();
        p.stages[1].nvn_stage = 1, p.stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        code.push_back({0x07230203, mark + 100});
    }
    program_cache_save(p, code);
}
static Program* pick(std::vector<std::unique_ptr<Program>>& variants, uint8_t bound) {   // (program_pick's loop)
    for (auto& p : variants) {
        if (!p->ready.load()) return p.get();
        if (p->failed) return nullptr;
        bool fits = true;
        for (const Program::Answer& a : p->answers) fits &= a.type == bound;
        if (fits) return p.get();
    }
    return nullptr;
}
static uint32_t mark_of(VkShaderModule m) { return module_words.at(m)[1]; }

static int one_variant() {
    // key 7: twelve variants; two fit type 4 (the first is taken), one has a long head (700 answers), one is cut short
    const uint8_t types[12] = {1, 2, 3, 4, 5, 4, 6, 7, 8, 9, 10, 11};
    for (uint32_t i = 0; i < 12; i++) save(7, types[i], 100 + i, i == 8 ? 700 : 1);
    --disk_records.at(7)[10].size;
    std::vector<std::unique_ptr<Program>> variants;
    program_cache_load(7, variants);
    NEED(variants.size() == 11 && st_cache_hits == 11 && !disk_records.count(7) && disk_taken.at(7).size() == 12);
    const size_t load_bytes = bytes_read, load_modules = created;
    for (size_t i = 0; i < variants.size(); i++) {   // the same programs either way, but for their modules
        const Program& p = *variants[i];
        const uint32_t mark = p.workgroup[2];
        NEED(p.key == 7 && p.compute && p.ready.load() && !p.failed && p.stages.size() == 1);
        NEED(mark == 100 + i + (i >= 10) && p.answers.size() == (mark == 108 ? 700u : 1u) && p.answers[0].type == types[mark - 100]);
        NEED(p.variant == answers_hash(p));
        const Stage& st = p.stages[0];
        NEED(st.nvn_stage == 5 && st.vk_stage == VK_SHADER_STAGE_COMPUTE_BIT && st.info.tag == mark);
        NEED(st.info.texture_descriptors.size() == 2 && st.info.image_descriptors.size() == 1);
        NEED(st.info.handle_programs.size() == 1 && st.info.handle_programs[0] == (std::vector<uint32_t>{mark, 2, 3}));
        NEED(st.c1 == (std::vector<uint8_t>{(uint8_t)mark, (uint8_t)(mark + 1)}));
        NEED(!whole_variants || (st.code_words == kWords && ((st.code_at & kInStore) != 0) == store_on));
    }
    if (whole_variants) {
        NEED(load_modules == 11 && (store_on || load_bytes > 11 * kWords * 4));
    } else {   // no code read: only the long-headed variant whole
        NEED(load_modules == 1 && variants[8]->stages[0].module && load_bytes < 2 * kWords * 4 + 12 * 8192);
        for (size_t i = 0; i < variants.size(); i++) NEED(i == 8 || !variants[i]->stages[0].module);
    }
    size_t busy_bytes = 0;
    for (const int bound : {4, 1, 11, 9, 4, 10, 12, 3, 1}) {
        Program* p = pick(variants, (uint8_t)bound);
        if (!p) {
            std::printf("bound %d: none\n", bound);
            continue;
        }
        gate_held = true;   // the dispatch's ask while a worker holds the gate: nothing made nor failed
        bool busy = false;
        const bool whole = !p->code_words;
        const uint64_t words = p->code_words;
        const size_t made = created, ask_read = bytes_read;
        NEED(program_cache_complete_ask(*p, &busy) == whole && busy == !whole && !p->failed && created == made);
        NEED(p->code_words == words && (whole || !p->stages[0].module));
        busy_bytes += bytes_read - ask_read;
        gate_held = false;
        const size_t before = created, read_before = bytes_read;
        NEED(program_cache_complete(*p) && !p->failed);
        const VkShaderModule m = p->stages[0].module;
        NEED(m && mark_of(m) == p->workgroup[2] && module_words.at(m).size() == kWords);
        NEED(created - before <= 1 && bytes_read - read_before <= kWords * 4);
        NEED(program_cache_complete(*p) && p->stages[0].module == m);   // (once)
        std::printf("bound %d: variant %u hash %016llx\n", bound, p->workgroup[2] - 100, (unsigned long long)p->variant);
    }
    if (!whole_variants) {   // five different variants taken after the load, one module and one code read each
        NEED(created == load_modules + 5);
        NEED(bytes_read - load_bytes - busy_bytes == (store_on ? 0 : 5 * kWords * 4));
    }
    {   // a graphics key, and a compute key borrowed: whole, either way
        Program g;
        g.key = 9;
        g.stages.emplace_back();
        g.stages[0].nvn_stage = 0, g.stages[0].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
        program_cache_save(g, {{0x07230203, 7}});
        save(11, 1, 300), save(11, 2, 301);
        std::vector<std::unique_ptr<Program>> graphics, borrowed;
        const size_t before = created;
        program_cache_load(9, graphics);
        NEED(graphics.size() == 1 && graphics[0]->stages[0].module && created == before + 1);
        program_cache_load(11, borrowed, true);
        NEED(borrowed.size() == 2 && borrowed[0]->stages[0].module && borrowed[1]->stages[0].module && created == before + 3);
        NEED(disk_records.at(11).size() == 2);
        NEED(program_cache_complete(*graphics[0]) && program_cache_complete(*borrowed[1]) && created == before + 3);
    }
    {   // a two-stage compute record: that one whole, the other light
        save(13, 1, 400, 1, true), save(13, 2, 401);
        std::vector<std::unique_ptr<Program>> v;
        const size_t before = created;
        program_cache_load(13, v);
        NEED(v.size() == 2 && v[0]->stages.size() == 2 && v[0]->stages[0].module && v[0]->stages[1].module);
        NEED(created == before + (whole_variants ? 3u : 2u) && (whole_variants || !v[1]->stages[0].module));
        NEED(program_cache_complete(*v[1]) && v[1]->stages[0].module && mark_of(v[1]->stages[0].module) == 401);
    }
    if (!whole_variants) {   // code that no longer reads when taken: failed, no module
        save(15, 1, 500);
        std::vector<std::unique_ptr<Program>> v;
        program_cache_load(15, v);
        NEED(v.size() == 1 && !v[0]->stages[0].module);
        std::FILE *cut = std::tmpfile(), *was = disk_in;
        disk_in = cut;
        const std::string folder = store->folder();
        if (store_on) store->close();
        NEED(!program_cache_complete(*v[0]) && v[0]->failed && !v[0]->stages[0].module);
        NEED(!program_cache_complete(*v[0]));
        if (store_on) NEED(store->open(folder));
        disk_in = was;
        std::fclose(cut);
    }
    {   // a compressed record is not read light; read light by default
        save(21, 1, 600);
        const DiskRecord rec = disk_records.at(21)[0];
        const size_t before = bytes_read;
        disk_zstd = true;
        NEED(!program_cache_read_light(disk_in, &disk_mu, 21, rec) && bytes_read == before);
        disk_zstd = false;
        const std::unique_ptr<Program> light = program_cache_read_light(disk_in, &disk_mu, 21, rec);
        NEED(light && light->workgroup[2] == 600 && light->code_words && !light->stages[0].module && bytes_read > before);
    }
    return 0;
}

// (the program saved, as a translation leaves it: in this run's memory, not ready yet)
static std::unique_ptr<Program> save_graphics(uint64_t key, bool empty_second = false, int bad_answer = 0, uint8_t answer = 1,
                                              uint32_t word = 0x07230203, uint32_t second = 0) {
    auto made = std::make_unique<Program>();
    Program& p = *made;
    p.key = key;
    p.stages.resize(2);
    p.stages[0].nvn_stage = 0, p.stages[0].vk_stage = VK_SHADER_STAGE_VERTEX_BIT;
    p.stages[0].c1.assign(300, 0x5a);   // (past 256 bytes: the zstd path compresses the record)
    p.stages[1].nvn_stage = 1, p.stages[1].vk_stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    p.stages[1].info.handle_programs = {{1, 2}}, p.stages[1].info.texture_descriptors = {{1}};
    p.answers.push_back({1, 0, answer, false});
    if (bad_answer == 1) p.answers.push_back({7, 0, 1, false});   // (a stage the program lacks)
    if (bad_answer == 2) p.answers.push_back({1, 3, 1, false});   // (a slot it lacks)
    std::vector<std::vector<uint32_t>> code{{word}, {second ? second : word}};
    if (empty_second) code[1].clear();
    program_cache_save(p, code);
    NEED(disk_records.at(key).size() > 0);
    return made;
}
static void release(std::vector<std::unique_ptr<Program>>& programs) {
    for (auto& p : programs)
        for (auto& st : p->stages) vkDestroyShaderModule(dev.device, st.module, nullptr);
    programs.clear();
}
// A program kept once, and made once from a cache that has it more often: every shader preparation translated a few hundred
// state list records into variants the cache had already, and kept them again; a start that loads every listed program
// made each copy (one PC's cache: 40,614 of 97,518 records, up to 408 of one program, past 28 GB before the first pipeline)
static int repeated() {
    save_graphics(7);
    save_graphics(7);   // (the same program again in one run: not kept twice)
    NEED(disk_records.at(7).size() == 1);
    for (int run = 0; run < 3; run++) kept_ids.clear(), save_graphics(7);   // (a later run knows none of it: the files of before)
    kept_ids.clear();
    save_graphics(7, false, 0, 2);   // (another variant: other answers)
    save_graphics(9);                // (another program)
    NEED(disk_records.at(7).size() == 5 && disk_records.at(9).size() == 1);
    kept_ids.clear();
    std::vector<std::unique_ptr<Program>> made;
    program_cache_load(7, made, true);   // (borrowed: the records stay listed)
    NEED(made.size() == 2 && created == 4 && st_cache_hits == 2 && st_cache_repeats == 3);
    NEED(made[0]->answers[0].type == 1 && made[1]->answers[0].type == 2);   // (the first of each, in the file's order)
    save_graphics(7);   // (read in this run: not kept again, as a preparation after the read)
    NEED(disk_records.at(7).size() == 5);
    program_cache_load(7, made);   // (into a list that has both already: nothing is made)
    NEED(made.size() == 2 && created == 4 && st_cache_repeats == 8);
    program_cache_load(9, made);   // (another key's program of the same answers and code is its own)
    NEED(made.size() == 3 && created == 6);
    release(made);
    // (the same answers with other code, in the record or in the store: both kept, both made)
    save_graphics(11), save_graphics(11, false, 0, 1, 0x07230204);
    kept_ids.clear();
    program_cache_load(11, made);
    NEED(disk_taken.at(11).size() == 2 && made.size() == 2);
    release(made);
    // (the same key, answers and first stage, another fragment stage (translated against other bound buffers): both kept,
    // both made; only the second stage tells them apart)
    save_graphics(13), save_graphics(13, false, 0, 1, 0x07230203, 0x07230206);
    kept_ids.clear();
    program_cache_load(13, made);
    NEED(disk_taken.at(13).size() == 2 && made.size() == 2);
    release(made);
    // (a variant translated in this run, its record read later in the same run: passed over, not made a second time. The save
    // keeps each stage's code hash on the program for that)
    made.push_back(save_graphics(15));
    made.back()->variant = answers_hash(*made.back());
    made.back()->ready.store(true);
    const unsigned before_made = created;
    const int64_t before_repeats = st_cache_repeats;
    program_cache_load(15, made);
    NEED(made.size() == 1 && created == before_made && st_cache_repeats == before_repeats + 1);
    made.clear();   // (its stages have no modules: it was never made into any here)
    NEED(active_modules == 0);
    return 0;
}
static int cleanup(const std::string& c) {   // a record failing part way lets go of every module it made, once
    save_graphics(7, c == "empty", c == "answer_stage" ? 1 : c == "answer_desc" ? 2 : 0);
    fail_at = c == "first" || c == "faulted" ? 1 : c == "second" || c == "mixed" ? 2 : 0;
    faulted_program = c == "faulted";   // (the driver faulted on it before: make_module does not ask it again)
    if (c == "truncated") --disk_records.at(7).back().size;
    if (c == "mixed") save_graphics(7, false, 0, 2), save_graphics(9);   // (a good variant after the bad one, and another key;
                                                                          // another answer: the same program is kept once)
    std::vector<std::unique_ptr<Program>> programs;
    program_cache_load(7, programs);
    const unsigned accepted = c == "valid" || c == "mixed" || c == "compressed";
    NEED(programs.size() == accepted && st_cache_hits == accepted);
    // (a module the driver did not make, short of memory, is told to the preparation's warm: no marker; a faulted program's is not)
    NEED(program_cache_module_missed == (c == "first" || c == "second" || c == "mixed"));
    const unsigned want = c == "first" || c == "faulted" || c == "truncated" ? 0 : c == "second" || c == "empty" ? 1 : c == "mixed" ? 3 : 2;
    NEED(created == want && active_modules == accepted * 2);
    if (c == "mixed") {
        program_cache_load(9, programs);
        NEED(programs.size() == 2 && st_cache_hits == 2 && created == 5 && active_modules == 4);
        program_cache_load(7, programs);   // (taken records are not read twice)
        NEED(programs.size() == 2 && created == 5);
    }
    for (auto& p : programs) {
        NEED(p->ready.load() && p->stages.size() == 2);
        for (auto& st : p->stages) vkDestroyShaderModule(dev.device, st.module, nullptr);   // (the model refuses a second destroy)
    }
    NEED(active_modules == 0);
    if (store_on) NEED(store->blob_count() == 1);   // (every stage's code is the same word: one blob)
    return 0;
}

static int run_case(const char* name) {   // "<case>" or "<case>+store"
    std::string c = name;
    const bool with_store = src_has(c, "+store");
    c = c.substr(0, c.find('+'));
    whole_variants = c == "whole";
    disk_zstd = c == "compressed";
    TempDir dir;
    if (with_store) {
        NEED(store->open(dir / "store"));
        store_on = !disk_zstd;
    }
    disk_in = disk_out = std::tmpfile();
    NEED(disk_in);
    return c == "whole" || c == "light" ? one_variant() : c == "repeated" ? repeated() : cleanup(c);
}

TEST_CASE("a record that fails part way lets go of its modules") {
    for (const char* c : {"second", "first", "faulted", "truncated", "empty", "valid", "compressed", "mixed", "answer_stage", "answer_desc"})
        for (const char* store : {"", "+store"}) {
            CAPTURE(c);
            CAPTURE(store);
            CHECK(run_self(std::string(c) + store).status == 0);
        }
}

TEST_CASE("a program is kept once and made once") {
    for (const char* store : {"", "+store"}) {
        CAPTURE(store);
        CHECK(run_self(std::string("repeated") + store).status == 0);
    }
}

TEST_CASE("each way takes the same variants") {
    std::string first;
    for (const char* mode : {"whole", "light", "whole+store", "light+store"}) {
        CAPTURE(mode);
        const SelfRun r = run_self(mode);
        CHECK(r.status == 0);
        CHECK(src_count(r.out, "bound ") == 9);
        if (first.empty()) first = r.out;
        CHECK(r.out == first);
    }
    size_t at = 0;
    for (const char* want : {"bound 4: variant 3 ", "bound 1: variant 0 ", "bound 11: variant 11 ", "bound 9: variant 9 ",
                             "bound 4: variant 3 ", "bound 10: none", "bound 12: none", "bound 3: variant 2 ", "bound 1: variant 0 "})
        CHECK((at = first.find(want, at)) != std::string::npos);
}

TEST_CASE("the dispatch makes a compute program whole before its module is used") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    std::string d = draw.substr(src_at(draw, "void dispatch(VkCommandBuffer cmd, NvnState& s, uint32_t x, uint32_t y, uint32_t z, uint64_t indirect,"));
    d = d.substr(0, d.find("\n}\n"));
    CHECK_FALSE(src_has(d, "p.code_words"));   // (read only once the CAS is won)
    CHECK(src_has(d, "const VkPipeline cached = on_worker ? VK_NULL_HANDLE : compute_pipeline_cached(plain, true);"));
    CHECK(src_has(d, "const bool fresh = plain.compute_state.compare_exchange_strong(none, 1) &&\n"
                     "                           (program_cache_complete_ask(plain, &on_worker) || on_worker ||\n"
                     "                            (plain.compute_state.store(2, std::memory_order_release), false));"));
    const std::string worker = d.substr(src_at(d, "if (on_worker) {"));
    CHECK(src_at(worker, "program_cache_complete(q)") < src_at(worker, "compute_pipeline_cached(q, true)"));
    CHECK(src_at(worker, "compute_pipeline_cached(q, true)") < src_at(worker, "compute_pipeline_info(q, true)"));
    const std::string info = src_block(draw, "VkComputePipelineCreateInfo compute_pipeline_info(const Program& q, bool noopt) {");
    CHECK(src_has(info, "ci.stage.module = q.stages[0].module;"));
    CHECK_FALSE(src_has(d, "stages[0].module"));
    // complete, use, complete, use: in that order, twice each
    std::vector<std::pair<size_t, char>> at;
    for (const char* m : {"compute_pipeline_cached(plain, true)", "compute_pipeline_info(plain, true)"})
        for (size_t i = d.find(m); i != std::string::npos; i = d.find(m, i + 1)) at.push_back({i, 'u'});
    for (const char* m : {"program_cache_complete_ask(plain, &on_worker)", "program_cache_complete(plain)"})
        for (size_t i = d.find(m); i != std::string::npos; i = d.find(m, i + 1)) at.push_back({i, 'c'});
    std::sort(at.begin(), at.end());
    std::string order;
    for (auto& a : at) order += a.second;
    CHECK(order == "cucu");
}

LS_SELF_MAIN(run_case)
