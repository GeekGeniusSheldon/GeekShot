// longshot_programs.bin's records (vk_progcache.cpp, cut over memory/model_progcache.h): the Reader stays in a record's bytes,
// descriptor counts are bounded, a head comes back whole (fallback or not; the prediction once read 0 programs), and the
// source: one stamp for the cache, the index after its record, the cache's reads outside the translator stamp's files.
#include "gpu/vk/private_memory.h"   // (a cut of the renderer uses it)
#include "gpu/vk/spirv_lengths.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "source_text.h"
#include <regex>
#include "gpu/vk/tests/memory/model_progcache.h"
#include "cut/pc_answers.inc"
#include "cut/pc_idx_put.inc"
#include "cut/pc_reader.inc"
;
#include "cut/pc_io.inc"
}   // namespace mkwvk
using namespace mkwvk;

static std::vector<uint8_t> bytes(std::initializer_list<uint64_t> words, size_t cut) {
    std::vector<uint8_t> v(words.size() * 8);
    std::memcpy(v.data(), words.begin(), v.size());
    return v.resize(cut), v;
}

TEST_CASE("the Reader stays within a record") {
    auto v = bytes({3, 10, 20, 30, 99}, 40);
    Reader r{v.data(), v.data() + v.size()};
    std::vector<uint64_t> l;
    r.list(l);
    CHECK((!r.bad && l.size() == 3 && l[2] == 30 && r.get<uint64_t>() == 99 && !r.bad));
    v = bytes({3, 10, 20}, 24);   // the count says three, the bytes hold two
    Reader s{v.data(), v.data() + v.size()};
    l.clear(), s.list(l);
    CHECK((s.bad && l.empty()));
    v = bytes({~0ull, 1}, 16);   // a count near 2^64: no allocation
    Reader t{v.data(), v.data() + v.size()};
    std::vector<uint32_t> l32;
    t.list(l32);
    CHECK((t.bad && l32.empty() && t.count(1) == 0));
    v = bytes({7}, 5);   // cut in a word
    Reader u{v.data(), v.data() + v.size()};
    CHECK((u.get<uint64_t>() == 0 && u.bad && !u.has(1)));
    v = bytes({1, 2}, 16);   // once bad, bad
    Reader w{v.data(), v.data() + v.size()};
    w.get<uint64_t>(), w.get<uint64_t>(), w.get<uint32_t>();
    CHECK((w.bad && w.get<uint64_t>() == 0));
}

TEST_CASE("descriptor counts are bounded") {   // (two counts of 2^31 wrapped a layout's sum to 0)
    Shader::Info i;
    i.texture_descriptors = {{1}, {kMaxDescriptorCount}};
    CHECK(descriptor_counts_fit(i));
    i.image_descriptors = {{0x80000000u}};
    CHECK_FALSE(descriptor_counts_fit(i));
    i.image_descriptors.clear();
    i.storage_buffers_descriptors = {{kMaxDescriptorCount + 1}};
    CHECK_FALSE(descriptor_counts_fit(i));
}

TEST_CASE("a record's head comes back whole, then the stage count") {
    Program plain, fb;
    plain.answers = {{1, 3, 0x81, false}}, plain.questions = {1, 0, 2}, plain.shared_memory = 256;
    fb.fallback = fb.fallback_task = true, fb.workgroup = {32, 1, 1}, fb.fallback_topology = (VkPrimitiveTopology)1;
    fb.fallback_vertices_per_workgroup = 384, fb.fallback_record_words = 9, fb.fallback_payload_words = 4, fb.fallback_task_threads = 8;
    for (const Program* p : {&plain, &fb}) {
        std::vector<uint8_t> o;
        put_head(o, *p);
        put(o, uint64_t(4));
        Reader r{o.data(), o.data() + o.size()};
        Program q;
        get_head(r, q);
        CHECK(r.get<uint64_t>() == 4);
        CHECK((!r.bad && r.p == r.end));
        CHECK((q.compute == p->compute && q.mesh == p->mesh && q.fallback == p->fallback && q.fallback_task == p->fallback_task));
        CHECK((q.workgroup == p->workgroup && q.shared_memory == p->shared_memory && q.fallback_topology == p->fallback_topology));
        CHECK((q.fallback_vertices_per_workgroup == p->fallback_vertices_per_workgroup && q.fallback_record_words == p->fallback_record_words));
        CHECK((q.fallback_payload_words == p->fallback_payload_words && q.fallback_task_threads == p->fallback_task_threads));
        CHECK((q.questions == p->questions && q.answers.size() == p->answers.size()));
        for (size_t i = 0; i < q.answers.size() && i < p->answers.size(); i++)
            CHECK((q.answers[i].stage == p->answers[i].stage && q.answers[i].desc == p->answers[i].desc && q.answers[i].type == p->answers[i].type));
    }
}

TEST_CASE("the readers use the payload, head and bounds") {
    const std::string c = read_repo_file("gpu/vk/vk_progcache.cpp"), shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string read = src_block(c, "void program_cache_read("), init = src_block(c, "void disk_init(");
    for (const char* n : {"Reader r{payload, payload + payload_size}", "program_cache_payload(", "r.bad", "get_head(r, *p);",
                          "_fseeki64(in, d.at - (int64_t)head_size, SEEK_SET)", "head[0] != key || head[1] != d.size"})
        CHECK_MESSAGE(src_has(read, n), n);
    CHECK(src_has(src_block(c, "void program_cache_each("), "program_cache_payload("));
    CHECK(src_has(src_block(c, "void program_cache_each("), "get_head(r, p);"));
    CHECK(src_has(src_block(shader, "SeedVariants seed_compute("), "program_cache_payload("));
    CHECK(src_has(src_block(c, "void get_info("), "if (!descriptor_counts_fit(i)) r.bad = true;"));
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "void ensure_layout("), "uint64_t total = 0;"));
    const std::string save = src_block(c, "void program_cache_save(");
    CHECK(src_has(save, "put_head(o, p);"));
    CHECK(src_at(save, "fwrite(o.data(), 1, o.size(), disk_out)") < src_at(save, "fwrite(e.data(), 1, e.size(), disk_idx)"));
    CHECK(src_has(save, "fflush(disk_idx)"));
    // the index is taken only when stamp, sizes and the last head agree; past it the file is read as before
    for (const char* n : {"is == stamp", "kept == stamp", "const uint64_t stamp = program_cache_stamp();",
                          "at + (int64_t)head_size + (int64_t)size > whole", "rec[0] == key && rec[1] == d.size", "order.clear()",
                          "idx_write(idx_path, stamp, order)", "if (rec[1] > (uint64_t)(whole - (size_t)good - head_size)) break;"})
        CHECK_MESSAGE(src_has(init, n), n);
    CHECK(src_at(init, "good = at;") < src_at(init, "while (good + 20 <= whole)"));
    const std::string some = src_block(c, "size_t program_cache_load_some(");
    CHECK(src_has(some, "fopen(disk_path.c_str(), \"rb\")"));   // (a handle per thread)
    CHECK(src_has(some, "program_cache_read(in, nullptr"));
    CHECK(src_at(some, "t.join()") < src_at(some, "std::lock_guard lk(shader_mu)"));
    CHECK(src_at(some, "std::lock_guard lk(shader_mu)") < src_at(some, "programs[work[i].first]"));
}

TEST_CASE("the cache's stamp: the translator's and the format, and the cache's reads outside the translator's files") {
    const std::string c = read_repo_file("gpu/vk/vk_progcache.cpp"), shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string rs = read_repo_file("builder/crates/build-compile/src/generated/shader_stamp.rs");
    CHECK(src_has(read_repo_file("builder/crates/build-compile/src/plan.rs"), "-DLONGSHOT_SHADER_STAMP=0x{}ull"));
    std::smatch m;
    REQUIRE(std::regex_search(rs, m, std::regex(R"(const FILES: \[&str; \d+\] = \[([^\]]*)\];)")));
    const std::string files = m[1];
    CHECK(src_has(files, "\"vk_shader.cpp\""));
    CHECK_FALSE(src_has(files, "vk_progcache"));
    REQUIRE(std::regex_search(rs, m, std::regex(R"(const DIRS: \[&str; \d+\] = \[([^\]]*)\];)")));
    CHECK_FALSE(src_has(m[1].str(), "\"vk_progcache"));
    CHECK(src_has(src_block(shader, "uint64_t translator_stamp() {"), "LONGSHOT_SHADER_STAMP"));
    CHECK(std::regex_search(c, std::regex(R"(constexpr uint32_t kProgramCacheFormat = \d+;)")));
    CHECK(src_has(src_block(c, "uint64_t program_cache_stamp() {"), "program_cache_stamp_of(program_cache_format())"));
    CHECK(src_has(src_block(c, "uint64_t program_cache_stamp_of(uint32_t format) {"), "translator_stamp()"));
    const std::string ok = src_block(c, "bool pipelines_stamp_ok(uint64_t stamp) {");
    CHECK((src_has(ok, "program_cache_stamp_of(format)") && src_has(ok, "format < kProgramCacheFormat")));
    CHECK_FALSE(src_has(shader + c + read_repo_file("gpu/vk/vk_progcache.h") + draw, "disk_stamp"));
    CHECK(src_count(draw, "program_cache_stamp()") >= 4);   // (notes, state list notes, longshot_prepared.bin)
    for (const char* fn : {"void disk_init(", "void program_cache_save(", "void program_cache_read(", "size_t program_cache_load_some(",
                           "void program_cache_borrow(", "void program_cache_each(", "std::vector<uint64_t> program_cache_keys(",
                           "void put_info(", "void get_info(", "unsigned usable_cpus(", "unsigned half_cpus("}) {
        CAPTURE(fn);
        const std::regex def(std::regex_replace(fn, std::regex(R"([()<>])"), R"(\$&)") + std::string(R"([^;]*\)\s*\{)"));
        CHECK_FALSE(std::regex_search(shader, def));
        CHECK(std::regex_search(c, def));
    }
    // what a record writes as it lies in memory is pinned by a static_assert beside kProgramCacheFormat
    const size_t fmt = src_at(c, "constexpr uint32_t kProgramCacheFormat");
    const std::string asserts = c.substr(fmt, src_at(c, "\nuint64_t program_cache_stamp()", fmt) - fmt);
    const std::regex head(R"(put(?:_list)?\(o, p\.(\w+)\))"), stage(R"(put(?:_list)?\(o, st\.(\w+)\))");
    const std::string ph = src_block(c, "void put_head(");
    int n = 0;
    for (std::sregex_iterator i(ph.begin(), ph.end(), head), e; i != e; ++i, ++n) CHECK_MESSAGE(src_has(asserts, "Program::" + (*i)[1].str()), (*i)[1].str());
    const std::string sv = src_block(c, "void program_cache_save(");
    for (std::sregex_iterator i(sv.begin(), sv.end(), stage), e; i != e; ++i, ++n)
        if ((*i)[1] != "info") CHECK_MESSAGE(src_has(asserts, "Stage::" + (*i)[1].str()), (*i)[1].str());
    CHECK(n > 2);
    CHECK((src_has(asserts, "sizeof(Program::Answer) ==") && src_has(asserts, "offsetof(Program::Answer")));
}
