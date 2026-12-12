// FSR 4's unrolled layers (vk_fsr4.cpp build_unrolled) go into a cache file of their own, which a new translator's drop
// (pcache_stamp.h) keeps, and are taken from the caches before a compile's memory is asked for; the upscalers' cut-short
// saves are swept (pipeline_cache_file.h).
#include "check.h"
#include "source_text.h"
#include "gpu/vk/pcache_stamp.h"
#include "gpu/vk/pipeline_cache_file.h"
#include <chrono>
#include <regex>
static std::string own_file(const char* source) {
    std::smatch m;
    const std::string text = read_repo_file(source);
    REQUIRE(std::regex_search(text, m, std::regex("constexpr const char\\* kOwnCacheFile = \"([^\"]+)\";")));
    return m[1];
}

TEST_CASE("a new translator drops its files and keeps FSR 4's; cut-short saves are swept") {
    using namespace pcache_stamp;
    TempDir t;
    const std::string dir = t.path.string() + "/", own = own_file("gpu/vk/vk_fsr4.cpp");
    const auto put = [](const std::string& p) { write_file(p, "data", 4); };
    const auto there = [](const std::string& p) { return std::filesystem::exists(p); };
    write(dir, 0x1111);
    write_base(dir, Base{1, 0x1111, 0, 0});
    put(dir + kMainFile);
    put(dir + std::string(kPlayPrefix) + "3.bin");
    put(dir + own);
    const Dropped d = check(dir, 0x2222);
    REQUIRE(!there(dir + kMainFile));
    REQUIRE(!there(dir + std::string(kPlayPrefix) + "3.bin"));
    REQUIRE(d.files >= 2);
    CHECK(there(dir + own));
    for (const std::string& name : {own, own_file("gpu/vk/vk_xess.cpp")}) {
        put(dir + name + ".tmp-123-4");
        // (an hour old: the sweep takes a file whose time is not after its now, and a file's time, from the file
        // system's coarse clock, can be a second ahead of that now at a second's turn)
        std::filesystem::last_write_time(dir + name + ".tmp-123-4",
                                         std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
        mkwvk::PipelineCacheFile::cleanup_temporaries(dir, 0);
        CHECK(!there(dir + name + ".tmp-123-4"));
    }
}
