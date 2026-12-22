// RX_VK_MEMORY_PRIORITY (off by default): memory_priority.h's tiers and the image rule, and the renderer asking for
// VK_EXT_memory_priority only with it, with every pool and allocation through VMA given a priority (vk_vma.cpp read).
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include "gpu/vk/memory_priority.h"
#include <filesystem>
#include <regex>
#include <initializer_list>
#define NEED(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    using memory_priority::image;
    using memory_priority::parse;
    // (off: unset, empty or one of the switches' words for off. Nothing is asked of the driver, and the numbers are its own)
    for (const char* off : {(const char*)nullptr, "", "0", " 0 ", "false", "OFF", "no"}) {
        const auto t = parse(off);
        NEED(!t.on && t.targets == 0.5f && t.textures == 0.5f && t.rest == 0.5f);
    }
    // (on: the render targets at the top, the textures under the rest, the rest where it was)
    for (const char* on : {"1", "on", "yes", "true"}) {
        const auto t = parse(on);
        NEED(t.on && t.targets == 1.0f && t.textures == 0.25f && t.rest == 0.5f);
        NEED(t.textures < t.rest && t.rest < t.targets);
    }
    // (<targets>,<textures>: a test's own two, each from 0 to 1; the rest is never moved)
    NEED(parse("1,0.5").on && parse("1,0.5").targets == 1.0f && parse("1,0.5").textures == 0.5f);
    NEED(parse("0.75,0.125").targets == 0.75f && parse("0.75,0.125").textures == 0.125f);
    NEED(parse("0.5,0").on && parse("0.5,0").targets == 0.5f && parse("0.5,0").textures == 0.0f);
    NEED(parse("0,0").on && parse("0,0").targets == 0.0f && parse("0,0").textures == 0.0f);
    NEED(parse(" 1 , 0.5 ").targets == 1.0f && parse(" 1 , 0.5 ").textures == 0.5f);
    for (const char* v : {"1,0.5", "0.75,0.125", "0.5,0", "0,0", " 1 , 0.5 "}) NEED(!parse(v).unread && parse(v).rest == 0.5f);
    // (anything else with a comma is not guessed at: the usual two, and `unread` for the log. 0,5 is a half written with
    // a decimal comma, which read as two numbers would put the render targets at the bottom and the textures at the top;
    // nan would reach the driver as a priority, and the extension wants 0 to 1)
    for (const char* bad : {"0,5", "2,-1", "nan,0.25", "0.5,nan", "inf,0", "1,", ",0.25", ",", "1,0.5,0.2", "a,b", "1;0.25,", "0.5x,0.25",
                            "1e400,0"}) {
        const auto t = parse(bad);
        NEED(t.on && t.unread && t.targets == 1.0f && t.textures == 0.25f && t.rest == 0.5f);
    }
    for (const char* word : {"1", "on", "abc", "0.0", "1;0.25"}) NEED(!parse(word).unread);
    // (an image's: a render target's first, then a texture of the textures' pool, then the rest)
    const auto t = parse("1");
    NEED(image(t, true, false) == 1.0f && image(t, false, true) == 0.25f && image(t, false, false) == 0.5f);
    NEED(image(t, true, true) == 1.0f);
    const auto off = parse(nullptr);
    NEED(image(off, true, false) == 0.5f && image(off, false, true) == 0.5f && image(off, false, false) == 0.5f);
    puts("memory priority: off by default; on, the render targets 1, the textures 0.25, the rest 0.5");
    return 0;
}

static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("memory_priority.h: off by default, the tiers and the image rule") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("the switch guards the extension; every pool and allocation through VMA sets a priority") {
    const std::string main = read_repo_file("gpu/vk/vk_main.cpp"), vma = read_repo_file("gpu/vk/vk_vma.cpp");
    for (const char* h : {"if (memory_priority::parse(getenv(\"RX_VK_MEMORY_PRIORITY\")).on) optional(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME, dev.memory_priority);",
                          "if (dev.memory_priority) *tail = &mem_priority, tail = &mem_priority.pNext;",
                          "dev.memory_priority = dev.memory_priority && mem_priority.memoryPriority;"})
        CHECK(src_has(main, h));
    CHECK(src_count(main, "VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME") == 1);
    CHECK(src_has(read_repo_file("gpu/vk/vk_internal.h"), "memory_priority = false,"));
    CHECK(src_count(vma, "VMA_ALLOCATOR_CREATE_EXT_MEMORY_PRIORITY_BIT") == 1);
    const std::vector<std::pair<const char*, std::vector<const char*>>> rules = {
        {"static const memory_priority::Tiers& memory_tiers() {", {"static const memory_priority::Tiers t = memory_priority::parse(getenv(\"RX_VK_MEMORY_PRIORITY\"));"}},
        {"bool vma_init(PFN_vkGetInstanceProcAddr gipa) {", {"if (dev.memory_priority) ci.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_PRIORITY_BIT;",
                                                              "logf(\"vk: memory priority (RX_VK_MEMORY_PRIORITY", "if (memory_tiers().unread)"}},
        {"VmaPool target_images_pool() {", {"pi.priority = memory_tiers().targets;"}},
        {"static void make_images_pool() {", {"pi.priority = memory_tiers().rest;"}},
        {"VmaPool textures_pool() {", {"pi.priority = memory_tiers().textures;"}},
        {"bool create_image(const VkImageCreateInfo& ci", {"ai.priority = memory_priority::image(memory_tiers(), target, textures);", "sai.priority = ai.priority;"}},
        {"bool create_buffer(", {"ai.priority = memory_tiers().rest;"}}, {"bool create_buffer_cached(", {"ai.priority = memory_tiers().rest;"}},
        {"bool create_device_buffer(", {"ai.priority = memory_tiers().rest;"}}, {"bool alloc_sparse_block(", {"ai.priority = memory_tiers().rest;"}},
    };
    for (const auto& [fn, has] : rules) {
        CAPTURE(fn);
        const std::string b = src_block(vma, fn);
        for (const char* h : has) CHECK(src_has(b, h));
    }
    const std::string image = src_block(vma, "bool create_image(const VkImageCreateInfo& ci");
    static const std::regex copy_re(R"(VmaAllocationCreateInfo \w+ = ai;)");
    for (std::sregex_iterator m(image.begin(), image.end(), copy_re), e; m != e; ++m)
        CHECK((size_t)m->position() > src_at(image, "ai.priority = memory_priority::image("));   // (copied after the priority is set)
    static const std::regex decl(R"(\b(?:VmaAllocationCreateInfo|VmaPoolCreateInfo) (\w+)\{\};)");
    for (std::sregex_iterator m(vma.begin(), vma.end(), decl), e; m != e; ++m) {   // (VMA would give one with none 0, the lowest)
        const std::string name = (*m)[1], rest = vma.substr(m->position(), vma.find("\n}\n", m->position()) - m->position());
        const auto n = [&](const std::string& re) { const std::regex r(re); return std::distance(std::sregex_iterator(rest.begin(), rest.end(), r), std::sregex_iterator()); };
        const auto uses = n("&" + name + "\\b"), finds = n("vmaFindMemoryTypeIndexForImageInfo\\([^;]*&" + name + "\\b");
        CAPTURE(name);
        CHECK(((uses && uses == finds) || src_has(rest, name + ".priority = ")));
    }
    for (const auto& f : std::filesystem::recursive_directory_iterator(repo_path("gpu/vk"))) {   // (VMA through vk_vma.cpp alone)
        const auto ext = f.path().extension();
        if ((ext != ".cpp" && ext != ".h") || f.path().filename() == "vk_vma.cpp") continue;
        if (f.path().generic_string().find("/tests/") != std::string::npos) continue;   // (the checks' own models)
        CAPTURE(f.path().string());
        CHECK(!std::regex_search(read_file(f.path().string()), std::regex(R"(\b(vmaCreatePool|vmaCreateImage|vmaCreateBuffer\w*|vmaAllocateMemory\w*)\()")));
    }
}

LS_SELF_MAIN(run_case)
