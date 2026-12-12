// The side file of shader module identifiers (gpu/vk/module_ids.h): what is learned is found again in a later run, a file
// of another program cache or driver is not used, one cut short keeps what read; and the load asks by identifier first.
#include "check.h"
#include "gpu/vk/module_ids.h"
#include "source_text.h"

TEST_CASE("module identifiers kept, refused and recovered") {
    TempDir dir;
    const std::string path = dir / "ids.bin";
    const uint8_t driver[16] = {1, 2, 3}, other[16] = {9};
    uint8_t a[32], b[20];
    for (int i = 0; i < 32; i++) a[i] = (uint8_t)(i + 1);
    for (int i = 0; i < 20; i++) b[i] = (uint8_t)(200 - i);
    module_ids::Id got;
    {
        module_ids::Store s;
        s.open(path, 77, driver);   // (no file yet)
        CHECK((s.size() == 0 && !s.pending() && s.flush()));
        CHECK((s.add(10, 1, a, 32) && s.add(10, 2, b, 20) && s.pending()));
        CHECK(!s.add(10, 1, b, 20));                            // (known: the first stays)
        CHECK((!s.add(11, 1, a, 0) && !s.add(11, 1, a, 33)));   // (not an identifier)
        CHECK((s.find(10, 1, &got) && got.n == 32 && !std::memcmp(got.bytes, a, 32)));
        CHECK((!s.find(10, 3, &got) && s.has(10, 2) && !s.has(11, 1)));
        CHECK((s.flush() && !s.pending()));
        CHECK((s.add(12, 0, b, 20) && s.flush()));   // (appended to the file it began)
    }
    {
        module_ids::Store s;
        s.open(path, 77, driver);
        CHECK((s.size() == 3 && !s.pending()));
        CHECK((s.find(10, 2, &got) && got.n == 20 && !std::memcmp(got.bytes, b, 20)));
        CHECK((s.find(12, 0, &got) && got.n == 20));
    }
    {   // another program cache, another driver: none of it used, the next flush begins the file again
        module_ids::Store s;
        s.open(path, 78, driver);
        CHECK(s.size() == 0);
        s.open(path, 77, other);
        CHECK(s.size() == 0);
        CHECK((s.add(20, 5, a, 32) && s.flush()));
        module_ids::Store t;
        t.open(path, 77, other);
        CHECK((t.size() == 1 && t.has(20, 5)));
        t.open(path, 77, driver);
        CHECK(t.size() == 0);
    }
    {   // cut short in an entry, and an entry that is none: what read before it is kept
        module_ids::Store s;
        s.open(path, 77, other);
        CHECK((s.add(21, 1, b, 20) && s.add(22, 1, b, 20) && s.flush()));
        std::string all = read_file(path);
        REQUIRE(all.size() >= 32 + 3 * 52);
        all.resize(32 + 3 * 52);
        write_file(path, all.data(), all.size() - 10);
        module_ids::Store t;
        t.open(path, 77, other);
        CHECK((t.size() == 2 && t.has(20, 5) && t.has(21, 1) && !t.has(22, 1)));
        const uint32_t big = 99;
        std::memcpy(&all[32 + 52 + 16], &big, 4);   // (the second entry's size)
        write_file(path, all.data(), all.size());
        t.open(path, 77, other);
        CHECK((t.size() == 1 && t.has(20, 5)));
    }
    {   // a stamp `also` takes (the same translator, an earlier program cache format): read, and appended to as it is
        std::remove(path.c_str());
        module_ids::Store old;
        old.open(path, 77, other);
        CHECK((old.add(30, 1, a, 32) && old.flush()));
        module_ids::Store s;
        s.open(path, 79, other, [](uint64_t kept) { return kept == 77; });
        CHECK((s.size() == 1 && s.has(30, 1)));
        CHECK((s.add(31, 0, b, 20) && s.flush()));
        module_ids::Store t;
        t.open(path, 77, other);
        CHECK((t.size() == 2 && t.has(30, 1) && t.has(31, 0)));
        t.open(path, 79, other, [](uint64_t kept) { return kept == 78; });
        CHECK(t.size() == 0);
    }
}

TEST_CASE("a load asks for a compute pipeline by its module identifier before reading the code") {
    const std::string by_id = src_block(read_repo_file("gpu/vk/vk_draw.cpp"), "VkPipeline compute_pipeline_by_module_id(");
    for (const char* n : {"VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT", "ci.stage.module = VK_NULL_HANDLE",
                          "VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_MODULE_IDENTIFIER_CREATE_INFO_EXT", "cached_compute("})
        CHECK_MESSAGE(src_has(by_id, n), n);
    const std::string work = src_block(read_repo_file("gpu/vk/vk_programs.cpp"), "void load_work(LoadJob& job) {");
    const size_t ask = src_at(work, "compute_pipeline_by_module_id(");
    CHECK(ask < work.find("program_cache_complete_unshared(", ask));
    CHECK(src_has(src_block(read_repo_file("gpu/vk/vk_progcache.cpp"), "bool complete_from("), "module_id_learned("));
}
