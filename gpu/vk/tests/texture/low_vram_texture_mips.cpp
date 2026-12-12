// The sampled ASTC mip policy (vk_texture.cpp's trim of huge textures' top levels and its low-VRAM rule; cut) with real
// NVN and Vulkan types: which presets, budgets, GPU kinds, RAM and switches leave out the top levels, and how many.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <sstream>
#include "settings_stand_in.h"
#include <vulkan/vulkan.h>
#define _Static_assert static_assert
#include "gpu/render/rx_nvn.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/mirror_budget.h"
namespace mirror_rule = mkwvk::mirror_rule;
uint64_t device_vram_bytes() {   // (the card's own memory: 0 where a case names none)
    const char* v = std::getenv("FIXTURE_VRAM_MB");
    return v ? std::strtoull(v, nullptr, 10) << 20 : 0;
}
#define NEED(x) do { if (!(x)) { std::fprintf(stderr,"FAIL:%d %s\n",__LINE__,#x); std::exit(1); } } while(0)
struct Texture {
    uint32_t width, height, depth = 1, levels, layers = 1, skip = 0;
    bool sparse = false;
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageType type = VK_IMAGE_TYPE_2D;
};
struct { bool sparse_images = false; VkPhysicalDevice physical{}; VkPhysicalDeviceProperties props{}; } dev;
struct { int preset = 1; } opts;
// (the preset as the menu holds it, opts.preset, and as the game's snapshot has it, quality_preset and memory_budget: the
// tier memory_tier_now reads)
static void choose(int preset, int budget) {
    opts.preset = preset;
    mkwvk::test_settings().quality_preset = preset, mkwvk::test_settings().memory_budget = budget;
    // (the low_vram_mips setting as the game sets it from RX_VK_LOW_VRAM_MIPS: its switch value "0" is Off, 1; else Auto)
    const char* e = std::getenv("RX_VK_LOW_VRAM_MIPS");
    mkwvk::test_settings().low_vram_mips = e && !std::strcmp(e, "0") ? 1 : 0;
}
constexpr int kAutoPreset = 6;   // (gpu/vk/settings/options.h: the Quality preset Auto (this PC), its tier's budgets in budget)
struct { int tier = 0; } auto_choice;   // (vk_auto.cpp: Auto (this PC)'s choice for this PC, made at the start)
#include "cut/tex_memory_tier.inc"
uint64_t allowed, ram;
bool query_ok;
uint64_t system_ram_bytes() { return ram; }
bool vram_usage(uint64_t* used, uint64_t* budget, uint64_t* = nullptr) {
    *used = 2000ull << 20; *budget = allowed; return query_ok;
}
void logf(const char*, ...) {}
#include "cut/tex_mip_helpers.inc"
extern "C" VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceSparseImageFormatProperties(
        VkPhysicalDevice, VkFormat, VkImageType, VkSampleCountFlagBits, VkImageUsageFlags, VkImageTiling,
        uint32_t* n, VkSparseImageFormatProperties*) { *n = 0; }
#include "cut/tex_mip_policy.inc"
void trim(Texture& x, const nvn_tex* t, bool astc = true, bool depth = false,
          int bpb = 4, int bw = 1, int bh = 1) {
    const nvn_texdesc& d = t->d;
    const bool as_target = false;   // (texture_get's: sampled, not a render target or a copy's destination)

#include "cut/tex_mip_trim.inc"

}
void check_image(const Texture& x, int skip, int width, int levels) {
    NEED(x.skip == (uint32_t)skip);
    NEED(x.width == (uint32_t)width && x.height == (uint32_t)width);
    NEED(x.levels == (uint32_t)levels);
}
static int fixture_main(int argc, char** argv) {
    NEED(argc == 16);
    auto_choice.tier = std::atoi(argv[15]);
    choose(std::atoi(argv[1]), std::atoi(argv[12]));
    dev.props.deviceType = std::atoi(argv[13]) ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    ram = std::strtoull(argv[14], nullptr, 10) << 20;
    allowed = std::strtoull(argv[2], nullptr, 10) << 20;
    query_ok = std::atoi(argv[3]) != 0;
    nvn_tex t{}; t.d.samples = 1;
    Texture single{3072,3072,1,12}; trim(single,&t);
    check_image(single,std::atoi(argv[4]),std::atoi(argv[5]),std::atoi(argv[6]));
    Texture array{1365,1365,1,11,90}; trim(array,&t);
    check_image(array,std::atoi(argv[7]),std::atoi(argv[8]),std::atoi(argv[9]));
    NEED(array.layers == 90);
    Texture ui{512,512,1,10}; trim(ui,&t); check_image(ui,0,512,10);
    Texture last_mip{3072,3072,1,1}; trim(last_mip,&t); check_image(last_mip,0,3072,1);
    Texture target{4096,4096,1,13}; trim(target,&t,false); check_image(target,0,4096,13);
    Texture depth{12288,12288,1,1}; trim(depth,&t,false,true,2); check_image(depth,0,12288,1);
    if (std::atoi(argv[10])) {
        // The budget is cached, but choosing Minimum in the menu must still
        // change defaults for textures made afterwards, and switching back too.
        choose(1, 1);
        Texture minimum{3072,3072,1,12}; trim(minimum,&t); check_image(minimum,2,768,10);
        choose(2, 2);
        Texture low{3072,3072,1,12}; trim(low,&t); check_image(low,0,3072,12);
    }
    return 0;
}


static int run_case(const char* line) {   // (the fixture's 15 arguments, comma-separated)
    std::vector<std::string> a{"x"};
    std::stringstream in(line);
    for (std::string w; std::getline(in, w, ',');) a.push_back(w);
    std::vector<char*> argv;
    for (auto& w : a) argv.push_back(w.data());
    return fixture_main((int)argv.size(), argv.data());
}

TEST_CASE("the sampled ASTC mip policy, per preset, budget, GPU kind, RAM and switch") {
    const char* vars[] = {"RX_VK_LOW_VRAM_MIPS", "RX_VK_TEX_MAX_DIM", "RX_VK_TEX_MAX_MB", "RX_VK_TEX_SKIP_MB", "FIXTURE_VRAM_MB"};
    std::vector<std::unique_ptr<ScopedEnv>> clear;
    for (const char* v : vars) clear.push_back(std::make_unique<ScopedEnv>(v, nullptr));
    // (preset budget_mb query  skip width levels  array_skip width levels  menu_change name  memory_budget integrated ram_mb tier)
    const std::vector<std::pair<const char*, std::vector<std::pair<const char*, const char*>>>> cases = {
        {"1,3674,1,2,768,10,1,682,10,0,minimum-small-budget,1,0,32500,0", {}},
        {"1,4608,1,2,768,10,1,682,10,0,budget-at-4.5-GiB,1,0,32500,0", {}},
        {"1,4609,1,0,3072,12,0,1365,11,0,budget-above-4.5-GiB,1,0,32500,0", {}},
        {"1,7500,1,0,3072,12,0,1365,11,0,large-budget,1,0,32500,0", {}},
        {"1,0,1,0,3072,12,0,1365,11,0,zero-budget,1,0,32500,0", {}},
        {"1,3674,0,0,3072,12,0,1365,11,0,failed-budget-query,1,0,32500,0", {}},
        {"0,3674,1,0,3072,12,0,1365,11,0,custom-preset,0,0,32500,0", {}},
        {"0,3674,1,2,768,10,1,682,10,0,custom-with-minimums-budgets,1,0,32500,0", {}},
        {"0,3674,1,0,3072,12,0,1365,11,0,custom-with-lows-budgets,2,0,32500,0", {}},
        {"6,3674,1,2,768,10,1,682,10,0,auto-at-minimum-tier,1,0,32500,0", {}},
        {"6,7500,1,0,3072,12,0,1365,11,0,auto-at-minimum-tier-large-budget,1,0,32500,0", {}},
        {"6,3674,1,0,3072,12,0,1365,11,0,auto-at-balanced-tier,3,0,32500,0", {}},
        {"6,3674,1,0,3072,12,0,1365,11,0,auto-with-the-players-vram-budget,0,0,32500,0", {}},
        {"2,3674,1,0,3072,12,0,1365,11,1,low-preset-and-menu-changes,2,0,32500,0", {}},
        {"1,3674,1,1,1536,11,0,1365,11,0,dimension-override,1,0,32500,0", {{"RX_VK_TEX_MAX_DIM", "2048"}}},
        {"1,3674,1,0,3072,12,1,682,10,0,threshold-override,1,0,32500,0", {{"RX_VK_TEX_SKIP_MB", "64"}}},
        {"1,3674,1,3,384,9,2,341,9,0,aggressive-overrides,1,0,32500,0", {{"RX_VK_TEX_MAX_DIM", "512"}, {"RX_VK_TEX_SKIP_MB", "2"}}},
        {"1,7500,1,3,384,9,2,341,9,0,overrides-on-large-budget,1,0,32500,0", {{"RX_VK_TEX_MAX_DIM", "512"}, {"RX_VK_TEX_SKIP_MB", "2"}}},
        {"2,3674,1,1,1536,11,0,1365,11,0,threshold-without-dimension-override,2,0,32500,0", {{"RX_VK_TEX_SKIP_MB", "2"}}},
        {"1,5400,1,2,768,10,1,682,10,0,six-gb-minimum,1,0,32500,0", {{"FIXTURE_VRAM_MB", "6144"}}},
        {"2,5400,1,2,768,10,1,682,10,0,six-gb-low,2,0,32500,0", {{"FIXTURE_VRAM_MB", "6144"}}},
        {"6,5400,1,2,768,10,1,682,10,0,six-gb-auto-at-low-tier,2,0,32500,0", {{"FIXTURE_VRAM_MB", "6144"}}},
        {"3,5400,1,0,3072,12,0,1365,11,0,six-gb-balanced,3,0,32500,0", {{"FIXTURE_VRAM_MB", "6144"}}},
        {"2,5400,1,0,3072,12,0,1365,11,0,six-gb-switch-off,2,0,32500,0", {{"FIXTURE_VRAM_MB", "6144"}, {"RX_VK_LOW_VRAM_MIPS", "0"}}},
        {"2,7400,1,0,3072,12,0,1365,11,0,eight-gb-low,2,0,32500,0", {{"FIXTURE_VRAM_MB", "8192"}}},
        {"1,3674,1,0,3072,12,0,1365,11,0,disabled-'0',1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", "0"}}},
        {"1,3674,1,2,768,10,1,682,10,0,enabled-1,1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", "1"}}},
        {"1,3674,1,2,768,10,1,682,10,0,enabled-true,1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", "true"}}},
        {"1,3674,1,2,768,10,1,682,10,0,enabled-on,1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", "on"}}},
        {"1,3674,1,2,768,10,1,682,10,0,enabled-off,1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", "off"}}},
        {"1,3674,1,2,768,10,1,682,10,0,enabled-,1,0,32500,0", {{"RX_VK_LOW_VRAM_MIPS", ""}}},
        {"1,7402,1,2,768,10,1,682,10,0,integrated-16gb-large-budget,1,1,16122,0", {}},
        {"1,0,0,2,768,10,1,682,10,0,integrated-16gb-failed-budget-query,1,1,16122,0", {}},
        {"6,7402,1,2,768,10,1,682,10,0,integrated-16gb-auto-at-minimum-tier,1,1,16122,0", {}},
        {"1,4900,1,2,768,10,1,682,10,0,integrated-8gb-large-budget,1,1,7900,0", {}},
        {"2,7402,1,0,3072,12,0,1365,11,0,integrated-16gb-low-preset,2,1,16122,0", {}},
        {"0,7402,1,2,768,10,1,682,10,0,integrated-16gb-custom-from-minimum,1,1,16122,0", {}},
        {"0,7402,1,0,3072,12,0,1365,11,0,integrated-16gb-custom-no-budget,0,1,16122,0", {}},
        {"1,7402,1,0,3072,12,0,1365,11,0,integrated-16gb-disabled,1,1,16122,0", {{"RX_VK_LOW_VRAM_MIPS", "0"}}},
        {"1,15000,1,0,3072,12,0,1365,11,0,integrated-32gb-large-budget,1,1,32500,0", {}},
        {"1,7402,1,0,3072,12,0,1365,11,0,integrated-unknown-ram,1,1,0,0", {}},
        {"1,7402,1,0,3072,12,0,1365,11,0,discrete-16gb-large-budget,1,0,16122,0", {}},
        {"0,5872,1,2,768,10,1,682,10,0,deck-custom-no-budget,0,1,14798,1", {}},
        {"0,5872,1,2,768,10,1,682,10,0,deck-custom-after-minimum,1,1,14798,1", {}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-after-low,2,1,14798,1", {}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-after-balanced,3,1,14798,1", {}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-after-high,4,1,14798,1", {}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-after-ultra,5,1,14798,1", {}},
        {"1,5872,1,2,768,10,1,682,10,0,deck-minimum,1,1,14798,1", {}},
        {"2,5872,1,0,3072,12,0,1365,11,0,deck-low,2,1,14798,1", {}},
        {"3,5872,1,0,3072,12,0,1365,11,0,deck-balanced,3,1,14798,1", {}},
        {"4,5872,1,0,3072,12,0,1365,11,0,deck-high,4,1,14798,1", {}},
        {"5,5872,1,0,3072,12,0,1365,11,0,deck-ultra,5,1,14798,1", {}},
        {"6,5872,1,2,768,10,1,682,10,0,deck-auto,1,1,14798,1", {}},
        {"3,5872,1,0,3072,12,0,1365,11,0,deck-balanced-file-with-budget-0,0,1,14798,1", {}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-no-budget-switch-off,0,1,14798,1", {{"RX_VK_LOW_VRAM_MIPS", "0"}}},
        {"0,5872,1,0,3072,12,0,1365,11,0,deck-custom-no-budget-auto-not-known,0,1,14798,0", {}},
        {"0,15000,1,0,3072,12,0,1365,11,0,integrated-32gb-custom-no-budget,0,1,32500,1", {}},
        {"0,7500,1,0,3072,12,0,1365,11,0,discrete-8gb-custom-no-budget,0,0,32500,3", {}},
        {"0,7500,1,0,3072,12,0,1365,11,0,discrete-8gb-16gb-ram-custom-no-budget,0,0,16122,3", {}},
        {"0,3674,1,2,768,10,1,682,10,0,discrete-4gb-custom-no-budget,0,0,16122,1", {}},
        {"0,3674,1,0,3072,12,0,1365,11,0,discrete-4gb-custom-after-low,2,0,16122,1", {}},
    };
    for (const auto& [args, env] : cases) {
        CAPTURE(args);
        std::vector<std::unique_ptr<ScopedEnv>> set;
        for (auto& [k, v] : env) set.push_back(std::make_unique<ScopedEnv>(k, v));
        const SelfRun r = run_self(args);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
