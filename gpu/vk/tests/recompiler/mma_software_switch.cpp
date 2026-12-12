// The software matrix multiplies' switches and wiring: RX_VK_MMA_UNROLL (RADV and AMD RDNA 4 on AMD's proprietary driver by
// default), RX_VK_MMA_DOT2 (where the GPU has the f16 pair dot product), RX_VK_MMA_STAGE_B (RADV by default, compute pinned
// to 32 lanes only); is_rdna4; the self-test's order in choose_software_form and choose_staged_b; the emitter's use of the
// chosen form and tiles; and the program cache's stamp.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/gpu_arch.h"
using mkwvk::is_rdna4;
#include "text_checks.h"

enum VkDriverId { VK_DRIVER_ID_AMD_PROPRIETARY = 1, VK_DRIVER_ID_AMD_OPEN_SOURCE = 2, VK_DRIVER_ID_MESA_RADV = 3,
                  VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6 };   // (the Vulkan headers' numbers)
#include "cut/mma_switches.inc"

TEST_CASE("is_rdna4") {
    CHECK(is_rdna4(0x1002, 0x7551, "AMD Radeon AI PRO R9700"));
    CHECK(is_rdna4(0x1002, 0x7550, "AMD Device 7550"));
    CHECK(is_rdna4(0x1002, 0x7590, "AMD Device 7590"));
    CHECK(is_rdna4(0x1002, 0x0000, "AMD Radeon RX 9060 XT"));
    CHECK(is_rdna4(0x1002, 0x7551, nullptr));
    CHECK(is_rdna4(0x1002, 0x0000, "AMD Radeon RX 9080"));
    CHECK(is_rdna4(0x1002, 0x0000, "AMD Radeon GFX1201"));
    CHECK(!is_rdna4(0x1002, 0x73DF, "AMD Radeon RX 6700 XT"));
    CHECK(!is_rdna4(0x1002, 0x744C, "AMD Radeon RX 7900 XTX"));
    CHECK(!is_rdna4(0x1002, 0x0000, nullptr));
    CHECK(!is_rdna4(0x10DE, 0x7551, "NVIDIA GeForce RTX 4090"));
    CHECK(!is_rdna4(0x10DE, 0x0000, "NVIDIA RX 9000"));
}

TEST_CASE("the switches: their defaults, the setting over them") {
    const auto radv = VK_DRIVER_ID_MESA_RADV, amd = VK_DRIVER_ID_AMD_PROPRIETARY, amd_open = VK_DRIVER_ID_AMD_OPEN_SOURCE,
               nvidia = VK_DRIVER_ID_NVIDIA_PROPRIETARY, intel = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
    struct Unroll { VkDriverId d; bool rdna4; const char* env; bool want; };
    for (const Unroll& c : {Unroll{radv, false, nullptr, true}, Unroll{radv, true, nullptr, true}, Unroll{radv, false, "0", false},
                            Unroll{radv, false, "1", true}, Unroll{amd, false, nullptr, false}, Unroll{amd, false, "1", true},
                            Unroll{amd, true, nullptr, true}, Unroll{amd, true, "0", false}, Unroll{amd, true, "1", true},
                            Unroll{amd_open, true, nullptr, false}, Unroll{amd_open, true, "1", true},
                            Unroll{nvidia, false, nullptr, false}, Unroll{intel, false, nullptr, false},
                            Unroll{intel, false, "true", true}, Unroll{nvidia, false, "off", false}}) {
        CAPTURE(static_cast<int>(c.d)); CAPTURE(c.rdna4); CAPTURE(c.env ? c.env : "(unset)");
        CHECK(software_unroll_wanted(c.d, c.rdna4, c.env) == c.want);
    }
    struct Dot2 { bool mixed; const char* env; bool want; };
    for (const Dot2& c : {Dot2{true, nullptr, true}, Dot2{true, "1", true}, Dot2{true, "0", false}, Dot2{false, nullptr, false},
                          Dot2{false, "1", false}}) {
        CAPTURE(c.mixed); CAPTURE(c.env ? c.env : "(unset)");
        CHECK(software_dot2_wanted(c.mixed, c.env) == c.want);
    }
    struct Stage { VkDriverId d; bool pinned; const char* env; bool want; };
    for (const Stage& c : {Stage{radv, true, nullptr, true}, Stage{radv, false, nullptr, false}, Stage{radv, true, "0", false},
                           Stage{radv, false, "1", false}, Stage{amd, true, nullptr, false}, Stage{amd, true, "1", true},
                           Stage{intel, true, nullptr, false}, Stage{nvidia, true, "true", true}}) {
        CAPTURE(static_cast<int>(c.d)); CAPTURE(c.pinned); CAPTURE(c.env ? c.env : "(unset)");
        CHECK(software_stage_b_wanted(c.d, c.pinned, c.env) == c.want);
    }
}

static void in_order(const std::string& text, std::initializer_list<const char*> needles) {
    size_t last = 0;
    for (const char* n : needles) {
        CAPTURE(n);
        const size_t at = must_at(text, n);
        CHECK(at >= last);
        last = at;
    }
}

TEST_CASE("the device's choice runs the self-test before it uses a form") {
    // (code only: comments dropped)
    std::string auto_profile = must_block(read_repo_file("gpu/vk/vk_main.cpp"), "void auto_profile(");
    auto_profile = std::regex_replace(std::regex_replace(auto_profile, std::regex(R"(/\*[\s\S]*?\*/)"), ""), std::regex("//[^\n]*"), "");
    CHECK_MESSAGE(std::regex_search(auto_profile, std::regex(R"((^|\n)\s*hw\.rdna4 = is_rdna4\(p\.vendorID, p\.deviceID, p\.deviceName\);)")),
                  "auto_profile does not set hw.rdna4 from is_rdna4");
    const std::string coopmat = read_repo_file("gpu/vk/vk_coopmat.cpp");
    const std::string choose = must_block(coopmat, "void choose_software_form(");
    CHECK(src_has(choose, "software_unroll_wanted(dev.driver_id, is_rdna4(dev.props.vendorID, dev.props.deviceID, dev.props.deviceName), env)"));
    CHECK(src_has(choose, "setting_choice(settings_start().mma_unroll)"));
    in_order(choose, {"software_form_words(SoftwareMmaForm::Loop", "software_words_compare(words, loop)",
                      "if (r.ran() && (r.differ == 0 || within_rounding))", "mma_software_form = (uint32_t)form",
                      "choose_staged_b(form, quad, words)"});
    CHECK(src_count(choose, "mma_software_form = (uint32_t)form") == 1);
    CHECK_MESSAGE(src_has(choose, "const bool within_rounding = form == SoftwareMmaForm::Dot2 && r.off == 0;"),
                  "the Dot2 form is let through other than where every word is within 2 f16 ulps");
    in_order(must_block(coopmat, "void choose_staged_b("),
             {"software_stage_b_wanted(", "if (!dev.vk13.computeFullSubgroups)", "software_form_words(form, quad, true", "if (r.differ)",
              "mma_software_staged_b = dev.props.limits.maxComputeSharedMemorySize", "mma_software_full_subgroups = true"});
    CHECK_MESSAGE(src_has(coopmat, "software_multiplies(\"subgroup shuffles, RX_VK_MMA_SOFTWARE\")"),
                  "RX_VK_MMA_SOFTWARE=1 does not go through software_multiplies");
}

TEST_CASE("the emitter takes the chosen form and the tiles' indices; the stamp holds them") {
    const std::string spirv = "gpu/vk/eden/shader_recompiler/backend/spirv/";
    const std::string header = read_repo_file(spirv + "mma_software.h");
    const size_t l0 = must_at(header, "const auto load_b_from_tile = [&]");
    const std::string load = header.substr(l0, must_at(header, "return runs;", l0) - l0);
    for (const char* n : {"software_tile_base(o, ", "software_tile_own(o, tile, lane)", "software_tile_half(o, lane)",
                          "software_tile_columns(o, tile, lane)"})
        CHECK_MESSAGE(src_has(load, n), "load_b_from_tile does not take its indices from ", n);
    CHECK(src_has(header, "b_runs[software_tile_run(from)], software_tile_component(from, upper)"));
    const std::string define = must_block(read_repo_file(spirv + "emit_spirv_warp.cpp"), "void DefineSoftwareMatrixFunction(");
    CHECK(src_has(define, "DefineSoftwareMma(ctx, "));
    CHECK(src_has(define, "mma_software_form"));
    CHECK(src_has(define, "GroupNonUniformQuad"));
    const size_t s0 = must_at(define, "const bool full_subgroups");
    const std::string stage = define.substr(s0, must_at(define, "if (stage_b)", s0) - s0);
    for (const char* n : {"mma_software_staged_b", "ctx.stage == Stage::Compute", "ctx.profile.max_subgroup_size == 32",
                          "!ctx.profile.warp_size_potentially_larger_than_guest", "invocations && wg[0] % 32 == 0",
                          "own + tiles * kSoftwareMmaTileBytes <= mma_software_staged_b", "mma_software_full_subgroups",
                          "!explicit_layout", "full_subgroups &&"})
        CHECK_MESSAGE(src_has(stage, n), "the emitter stages B without checking ", n);
    CHECK(src_count(define, "ctx.interfaces.push_back(") == 2);
    CHECK(src_has(define, "BuiltIn::SubgroupId"));
    const std::string caps = must_block(read_repo_file(spirv + "emit_spirv.cpp"), "void SetupCapabilities(");
    CHECK(src_has(caps, "kDotProductFloat16AccFloat32VALVE"));
    CHECK(src_has(caps, "kMixedFloatDotProductExtension"));
    const std::string stamp = must_block(read_repo_file("gpu/vk/vk_shader.cpp"), "uint64_t translator_stamp()");
    for (const char* n : {"mma_software_form << 8", "mma_software_quad", "mma_software_staged_b", "mma_software_full_subgroups"})
        CHECK_MESSAGE(src_has(stamp, n), "the program cache's stamp does not hold ", n);
}
