// The seed's prepare counts a program read in already as kept (vk_shader.cpp loaded_variants, cut): with
// RX_VK_PREPARE_BACKGROUND=1 the prepare behind the game translated and kept again every program the start had read in.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
struct Program {
    std::atomic<bool> ready{false};
    bool failed = false;
    uint64_t variant = 0;
};
std::mutex shader_mu;
std::unordered_map<uint64_t, std::vector<std::unique_ptr<Program>>> programs;
#include "cut/seed_loaded_variants.inc"
TEST_CASE("loaded_variants counts a key's ready programs that did not fail, and makes no entry for another key") {
    auto add = [](uint64_t key, uint64_t variant, bool ready, bool failed) {
        auto p = std::make_unique<Program>();
        p->variant = variant, p->ready = ready, p->failed = failed;
        programs[key].push_back(std::move(p));
    };
    add(7, 0x11, true, false), add(7, 0x22, true, false), add(7, 0x33, false, false), add(7, 0x44, true, true);
    std::unordered_set<uint64_t> v;
    CHECK(loaded_variants(7, &v) == 2);
    CHECK(v == std::unordered_set<uint64_t>{0x11, 0x22});
    CHECK(loaded_variants(8, nullptr) == 0);
    CHECK(!programs.count(8));
}

TEST_CASE("seed_translate and seed_compute ask loaded_variants, and seed_keys is filled only for RX_VK_SEED_CHECK") {
    const std::string src = read_repo_file("gpu/vk/vk_shader.cpp");
    src_has_all(src_block(src, "                                        uint64_t* key_out) {"), {"loaded_variants(key, nullptr)"});
    src_in_order(src_block(src, "SeedVariants seed_compute("), {"loaded_variants(cs->key, &variants)", "const size_t had"});
    // (a seed opened in play filled seed_keys under miss_note's reads, a rehash under a reader: only RX_VK_SEED_CHECK's now)
    const std::string open = src_block(src, "size_t seed_open()");
    int inserts = 0;
    for (size_t at = open.find("seed_keys.insert"); at != std::string::npos; at = open.find("seed_keys.insert", at + 1), inserts++) {
        const size_t line = open.rfind('\n', at) + 1;
        const std::string head = open.substr(line, at - line);
        CHECK_MESSAGE(head.find("if (seed_check)") != std::string::npos, head);
    }
    CHECK(inserts > 0);
    src_has_all(open, {"static const bool seed_check = env_on(\"RX_VK_SEED_CHECK\")"});
}
