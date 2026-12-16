// The global loads through the guest page table (mma_layout.h): the mesh fallback's task and mesh stages on Intel's Mesa
// driver (12.3 ms a frame with the storage buffer search inlined at every load, 5.7 through the table, 739acd67), and
// RX_VK_GP_TABLE for the other stages. The switches, their stamp bits, the stages they reach, and the lookup the renderer's
// page table answers (the same windows and numbering, 0 where a page is not mapped).
#include <cstdint>
#include <cstdio>
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/page_table_census.h"
#include "text_checks.h"

enum VkDriverId { VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS = 5,
                  VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6 };
#include "cut/mesh_pages_wanted.inc"
#include "cut/table_loads_wanted.inc"

enum class Stage { VertexB, Fragment, Compute, Task, Mesh };
static bool inline_load(Stage stage, bool table_alone, bool gm_inline, uint32_t shift, bool i128) {
    const struct { bool inline_global_128_loads; } runtime_info{i128};
#include "cut/define_load_inline.inc"
    ;
    return inline_here;
}

static const std::string kEmit = "gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.cpp";
static void need(const std::string& text, const std::string& what, const char* why) {
    CHECK_MESSAGE(src_has(text, what), why, " (", what, " not found)");
}

TEST_CASE("the switches' rules and stamp bits") {
    CHECK(mesh_pages_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, nullptr));
    for (const char* off : {"0", "off"}) CHECK(!mesh_pages_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, off));
    for (VkDriverId d : {VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, VK_DRIVER_ID_NVIDIA_PROPRIETARY, VK_DRIVER_ID_MESA_RADV})
        CHECK(!mesh_pages_wanted(d, nullptr));
    CHECK(mesh_pages_wanted(VK_DRIVER_ID_MESA_RADV, "1"));
    // (RX_VK_GP_TABLE: on by default, 0, 1 or 2 over it, off where the table cannot hold the pools)
    struct Case { const char* env; bool host, addresses; int want; };
    for (const Case& c : {Case{nullptr, true, true, 1}, {"0", true, true, 0}, {"1", true, true, 1}, {"2", true, true, 2},
                          {"3", true, true, 0}, {"off", true, true, 0}, {nullptr, false, true, 0}, {nullptr, true, false, 0},
                          {"2", false, true, 0}}) {
        CAPTURE(c.env ? c.env : "unset");
        CHECK(table_loads_wanted(c.env, c.host, c.addresses) == c.want);
    }
    const std::string coopmat = read_repo_file("gpu/vk/vk_coopmat.cpp");
    const std::string init = must_block(coopmat, "void coopmat_init(");
    const std::string args = flat(must_between(init, "mesh_fallback_pages = mesh_pages_wanted(", ";"));
    need(args, "dev.driver_id", "mesh_pages_wanted is not given the driver");
    need(args, "setting_choice(settings_start().mesh_fallback_pages).c_str()", "mesh_pages_wanted is not given the setting");
    need(init, "table_loads_wanted(e, dev.external_memory_host, dev.facts.buffer_device_address)", "RX_VK_GP_TABLE's rule unused");
    check_stamp_bit("mesh_fallback_pages");
    // (graphics_table_loads, values 0-2, on two bits of its own)
    const std::string body = must_block(read_repo_file("gpu/vk/vk_shader.cpp"), "uint64_t translator_stamp(");
    const std::string flags = must_between(body, "const uint32_t flags", "add(&flags");
    std::smatch m;
    REQUIRE(std::regex_search(flags, m, std::regex(R"(\(uint32_t\)graphics_table_loads << (\d+))")));
    const int lo = std::stoi(m[1]);
    const uint32_t mine = 3u << lo;
    for (const auto& b : all_matches(flags, std::regex(R"(\? (\d+)u : 0u)"))) CHECK((std::stoul(b[1]) & mine) == 0);
    for (const auto& s : all_matches(flags, std::regex(R"(<< (\d+))")))
        if (std::stoi(s[1]) != lo) CHECK(((3u << std::stoi(s[1])) & mine) == 0);
}

TEST_CASE("only the fallback's task and mesh stages take the table for mesh_fallback_pages; its lookup is the page table's") {
    const std::string fn = must_block(read_repo_file(kEmit), "void EmitContext::DefineGlobalMemoryFunctions(");
    const std::string c = flat(must_between(fn, "const bool fallback_pages{", "};"));
    for (const char* n : {"mesh_fallback_pages", "mesh_fallback", "stage == Stage::Task || stage == Stage::Mesh", "wants_guest_pages",
                          "rescaling_push_constants.value != 0", "profile.supported_spirv >= 0x00010400"})
        need(c, n, "fallback_pages is not limited");
    const std::string page = must_block(fn, "const auto page_load = [&](Id type, Id addr)");
    const std::string guest = must_block(fn, "const auto guest_lookup = [&](Id addr, u32 size, auto&& hit)");
    const std::string window = must_block(fn, "const auto table_window = [&](Id addr)");
    for (const char* n : {"OpISub(U64, addr, Constant(U64, u64{kGuestPagesBase}))", "OpISub(U64, addr, Constant(U64, u64{kGuestPagesBase2}))",
                          "OpISub(U64, addr, Constant(U64, u64{kGuestPagesBase3}))",
                          "OpULessThan(U1, offset_a, Constant(U64, u64{kGuestPagesBytes}))",
                          "OpULessThan(U1, offset_b, Constant(U64, u64{kGuestPagesBytes2}))",
                          "OpULessThan(U1, offset_c, Constant(U64, u64{kGuestPagesBytes3}))",
                          "OpIAdd(U64, OpShiftRightLogical(U64, offset_b, Const(12U)), Constant(U64, u64{kGuestPagesBytes >> 12}))",
                          "Constant(U64, u64{(kGuestPagesBytes + kGuestPagesBytes2) >> 12})", "OpLogicalOr(U1, in_a, OpLogicalOr(U1, in_b, in_c))"})
        need(window, n, "table_window does not number the pages as the page table is written");
    for (const char* n : {"Const(guest_pages_member_index)", "table_window(addr)", "OpShiftLeftLogical(U64, page_index, Const(3U))",
                          "OpBitwiseAnd(U64, addr, Constant(U64, u64{0xfff}))"}) {
        need(page, n, "page_load does not look the address up as the page table is written");
        need(guest, n, "guest_lookup changed: check page_load against it");
    }
    for (const char* n : {"psb_load(U64, slot, 8U)", "OpINotEqual(U1, page, u64_zero)",
                          "OpSelect(type, mapped, word_load(type, target), ConstantNull(type))"})   // (longshot: word_load, psb_load split on Apple)
        need(page, n, "page_load: the page's word, an unmapped page told apart, 0 where nothing is mapped");
    const std::string load = must_block(fn, "const auto define_load{");
    const size_t at = must_at(load, "if (fallback_pages");
    CHECK(must_at(load, "OpReturnValue(page_load(type, addr));", at) < must_at(load, "define_body(ssbo_member", at));
    const std::string write = must_block(fn, "const auto define_write{");
    CHECK_MESSAGE((!src_has(write, "page_load") && !src_has(write, "fallback_pages")), "the stores keep the search");
    // (the windows the shader reads are the ones vk_memory.cpp writes: page_table_census.h kPageWindows)
    const std::string emit = read_repo_file(kEmit);
    const char* suffix[] = {"", "2", "3"};
    for (int i = 0; i < 3; i++) {
        char base[96], bytes[96];
        std::snprintf(base, sizeof base, "kGuestPagesBase%s = 0x%llxull;", suffix[i], (unsigned long long)mkwvk::kPageWindows[i].base);
        std::snprintf(bytes, sizeof bytes, "kGuestPagesBytes%s = %lluull << 30;", suffix[i], (unsigned long long)(mkwvk::kPageWindows[i].bytes >> 30));
        need(emit, base, "the shader's page table windows are not the ones vk_memory.cpp writes");
        need(emit, bytes, "the shader's page table windows are not the ones vk_memory.cpp writes");
    }
    need(must_block(read_repo_file("gpu/vk/vk_memory.cpp"), "void guest_pages_set("), "page_table_runs(lo, hi, address,",
         "guest_pages_set no longer writes kPageWindows");
}

TEST_CASE("RX_VK_GP_TABLE: the stages it reaches, its check buffer, define_load's answer and inlining") {
    const std::string emit = read_repo_file(kEmit);
    const std::string fn = must_block(emit, "void EmitContext::DefineGlobalMemoryFunctions(");
    const std::string stages = flat(must_between(fn, "const bool table_stage{", "};"));
    for (const char* n : {"graphics_stage", "stage == Stage::Compute", "stage == Stage::Task", "stage == Stage::Mesh"})
        need(stages, n, "table_stage leaves a stage out");
    // (a native task or mesh stage asks for the table's member in the constructor, before RX_VK_MESH_FIRST's block is made)
    const std::string ctor = must_between(emit, "EmitContext::EmitContext(", "EmitContext::~EmitContext()");
    const size_t native = must_at(ctor, "if ((stage == Stage::Task || stage == Stage::Mesh) && !runtime_info.mesh_fallback && graphics_table_loads != 0 &&");
    const std::string cond = ctor.substr(native, must_at(ctor, "{", native) - native);
    for (const char* n : {"program.info.uses_global_memory", "profile.support_int64", "profile.unified_descriptor_binding",
                          "profile.supported_spirv >= 0x00010400"})
        need(cond, n, "the native stages' page table member is asked for without it");
    CHECK(must_at(ctor, "wants_guest_pages = true;", native) < must_at(ctor, "env_on(\"RX_VK_MESH_FIRST\")"));
    need(fn, "follow_pointers || native_mesh_table", "a native task or mesh stage that reads the table gets no push block");
    const std::string table = flat(must_between(fn, "const bool graphics_table{", "};"));
    for (const char* n : {"wants_guest_pages", "rescaling_push_constants.value != 0", "profile.supported_spirv >= 0x00010400"})
        need(table, n, "graphics_table does not need it");
    need(flat(must_between(fn, "const bool table_check{", "};")), "!(mesh_fallback && (stage == Stage::Task || stage == Stage::Mesh))",
         "RX_VK_GP_TABLE=2 reaches the fallback's stages, which have no miss buffer");
    const std::string checked = flat(must_between(read_repo_file("gpu/vk/eden/shader_recompiler/frontend/maxwell/translate_program.cpp"),
                                                  "const bool graphics{", "};"));
    for (const char* n : {"Stage::VertexB", "Stage::Fragment", "Stage::Compute", "Stage::Task", "Stage::Mesh"})
        need(checked, n, "RX_VK_GP_TABLE=2 gives it no check buffer");
    const std::string load = must_block(fn, "const auto define_load{");
    need(load, "if (fallback_pages || table_alone)", "define_load does not return the table's answer alone for RX_VK_GP_TABLE=1");
    CHECK_MESSAGE(must_at(load, "const Id differs{") < must_at(load, "OpSelectionMerge(end_label"),
                  "the check's condition is made after its OpSelectionMerge (RADV crashed on such modules)");
    need(load, "OpFunction(type, inline_here ? spv::FunctionControlMask::Inline : spv::FunctionControlMask::DontInline",
         "define_load does not apply inline_here");
    struct Inl { Stage stage; bool table_alone, gm; uint32_t shift; bool i128, want; const char* what; };
    for (const Inl& c : {Inl{Stage::Compute, true, true, 2, false, true, "compute u32 with table_alone"},
                         {Stage::Compute, true, true, 3, false, true, "compute u32x2 with table_alone"},
                         {Stage::Compute, true, true, 4, false, true, "compute u32x4 with table_alone"},
                         {Stage::Compute, false, true, 2, false, false, "compute's buffer search stays DontInline"},
                         {Stage::Compute, false, true, 3, false, false, "compute u32x2's buffer search stays DontInline"},
                         {Stage::Compute, true, false, 2, false, false, "compute under EDEN_NX2_GM_INLINE=0"},
                         {Stage::VertexB, true, true, 2, false, false, "vertex with table_alone stays DontInline"},
                         {Stage::Fragment, true, true, 2, false, false, "fragment with table_alone stays DontInline"},
                         {Stage::Fragment, true, true, 4, false, false, "fragment u32x4 with table_alone stays DontInline"},
                         {Stage::Task, false, true, 2, false, true, "task stays Inline (#994)"},
                         {Stage::Mesh, false, true, 2, false, true, "mesh stays Inline (#994)"},
                         {Stage::Task, false, false, 2, false, false, "task under EDEN_NX2_GM_INLINE=0"},
                         {Stage::Fragment, false, true, 4, true, true, "a 128-bit load with inline_global_128_loads"}}) {
        CAPTURE(c.what);
        CHECK(inline_load(c.stage, c.table_alone, c.gm, c.shift, c.i128) == c.want);
    }
}
