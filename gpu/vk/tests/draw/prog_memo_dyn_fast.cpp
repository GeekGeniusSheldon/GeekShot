// Unit tests for RX_VK_PROG_MEMO (512x4 ProgMemoTable ~160 KiB entries alone + ProgFastMru + ProgMemoCompiled + 64 KiB FastSlotAns + memo_ans_tbl).
#define MKWVK_IN_VK_DRAW 1
#include "check.h"
#include "std_all.h"
#include "gpu/vk/flat_map.h"
#include "gpu/vk/vk_state.h"
#include <vulkan/vulkan.h>

namespace Shader {
enum class TextureType : uint8_t {
    Color1D = 0,
    ColorArray1D = 1,
    Color2D = 2,
    ColorArray2D = 3,
    Color3D = 4,
    ColorCube = 5,
    ColorArrayCube = 6,
    Buffer = 7,
    Color2DRect = 8,
};
enum class ImageFormat : uint8_t {
    Typeless = 0,
    R8_UINT,
    R16_UINT,
    R32_UINT,
    R32G32_UINT,
    R32G32B32A32_UINT,
    R32_FLOAT,
};
struct TextureDescriptor {
    uint32_t handle_program = ~0u;
    uint32_t cbuf_index = 2;
    uint32_t cbuf_offset = 0x168;
    uint32_t size_shift = 0;
    bool has_secondary = false;
    uint32_t secondary_cbuf_index = 2;
    uint32_t secondary_cbuf_offset = 0x568;
    uint32_t shift_left = 0;
    uint32_t secondary_shift_left = 20;
    bool shift_single_word = false;
    bool type_fixed = false;
    bool is_depth = false;
    bool is_integer = false;
    TextureType type = TextureType::Color2D;
};
struct ImageDescriptor {
    uint32_t handle_program = ~0u;
    uint32_t cbuf_index = 2;
    uint32_t cbuf_offset = 0x120;
    bool is_integer = false;
    ImageFormat format = ImageFormat::Typeless;
};
} // namespace Shader

namespace mkwvk {

namespace tex_desc_memo {
[[gnu::always_inline]] inline uint32_t c2_read_word(const NvnState& s, int stage, uint32_t offset) {
    if ((unsigned)stage >= (unsigned)kNvnStages || offset + 4 > 0xA00u || (offset & 7u)) return 0;
    if (offset >= 0x568u && offset < 0x568u + 8u * 128u) return (uint32_t)s.samp[stage][(offset - 0x568u) >> 3];
    if (offset >= 0x168u && offset < 0x168u + 8u * 128u) return (uint32_t)s.tex[stage][(offset - 0x168u) >> 3];
    if (offset >= 0x120u && offset < 0x120u + 8u * 9u) return (uint32_t)s.img[stage][(offset - 0x120u) >> 3];
    if (offset >= 0x20u && offset < 0x20u + 8u * 32u) return (uint32_t)s.tex[stage][(offset - 0x20u) >> 3];
    return 0;
}
[[gnu::always_inline]] inline bool c2_can_read(int ns, const Shader::TextureDescriptor& d) {
    return (unsigned)ns < (unsigned)kNvnStages && d.handle_program == ~0U && d.cbuf_index == 2 &&
           d.size_shift < 32u &&
           (!d.has_secondary ||
            (d.secondary_cbuf_index == 2 && d.shift_left < 32u && d.secondary_shift_left < 32u)) &&
           (d.has_secondary || !d.shift_single_word || d.shift_left < 32u);
}
} // namespace tex_desc_memo

enum class ProgramKind : uint8_t { Graphics, Mesh, Compute };
namespace program_hooks {
struct Table { uint64_t curves_hash = 0; };
} // namespace program_hooks

struct StageInfo {
    std::vector<Shader::TextureDescriptor> texture_descriptors;
    std::vector<Shader::ImageDescriptor> image_descriptors;
};
struct Stage {
    int nvn_stage = 0;
    StageInfo info;
};
struct Program {
    static constexpr uint16_t kTexelAnswer = 0x8000;
    struct Answer {
        uint16_t stage = 0;
        uint16_t desc = 0;
        uint8_t type = 0;
        bool image = false;
    };
    uint64_t key = 0;
    uint64_t variant = 0;
    std::atomic<bool> ready{true};
    bool failed = false;
    std::vector<Stage> stages;
    std::vector<Answer> answers;
    Program() = default;
    Program(const Program& o)
        : key(o.key), variant(o.variant), ready(o.ready.load()), failed(o.failed), stages(o.stages), answers(o.answers) {}
};

// Mock environment state
static int fx_memo_mode = 1;
static int prog_memo_mode() { return fx_memo_mode; }
static bool fx_strict = false;
static bool prog_memo_strict() { return fx_strict; }
static uint64_t fx_reg_gen = 1;
uint64_t registrations_generation() { return fx_reg_gen; }
static uint64_t fx_ub_gen = 1;
static uint64_t ub_generation() { return fx_ub_gen; }
static uint64_t fx_cap_view = 1;
static uint64_t memory_capture_view() { return fx_cap_view; }
static program_hooks::Table fx_hooks{0};
static const program_hooks::Table* program_hooks_now() { return &fx_hooks; }
static uint64_t fx_ubo_gens[8]{1, 1, 1, 1, 1, 1, 1, 1};
static bool fx_has_ubo_gens = true;
static const uint64_t* state_ubo_gen(const NvnState&) { return fx_has_ubo_gens ? fx_ubo_gens : nullptr; }
static uint64_t fx_pv_gen = 1;
static uint64_t state_prog_vattr_gen(const NvnState&) noexcept { return fx_pv_gen; }

static int fx_program_for_calls = 0;
static const Program* fx_program_for_ret = nullptr;
static const Program* program_for(const NvnState&, ProgramKind, const uint8_t[8], bool) {
    fx_program_for_calls++;
    return fx_program_for_ret;
}
static void logf(const char*, ...) {}

// Mock texture pool & user-UBO handle_of
struct MockTexSlot {
    bool live = false;
    uint32_t ver = 1;
    int target = NVN_TEXTURE_TARGET_2D;
    int format = NVN_FORMAT_RGBA8;
};
static std::unordered_map<int, MockTexSlot> fx_tex_slots;
static int fx_texture_of_calls = 0;
uint32_t texture_slot_version(int id) {
    auto it = fx_tex_slots.find(id);
    return it != fx_tex_slots.end() ? it->second.ver : 0;
}
bool texture_of(int id, nvn_tex* t, nvn_view* v, bool* has_view) {
    fx_texture_of_calls++;
    auto it = fx_tex_slots.find(id);
    if (it == fx_tex_slots.end() || !it->second.live) return false;
    *t = {};
    t->d.target = it->second.target;
    t->d.format = it->second.format;
    *v = {};
    *has_view = false;
    return true;
}
static Shader::TextureType handle_texture_type(uint32_t handle) {
    nvn_tex t;
    nvn_view v;
    bool hv = false;
    if (!handle || !texture_of((int)(handle & 0xFFFFFu), &t, &v, &hv)) return Shader::TextureType::Color2D;
    switch (t.d.target) {
    case NVN_TEXTURE_TARGET_2D: return Shader::TextureType::Color2D;
    case NVN_TEXTURE_TARGET_2D_ARRAY: return Shader::TextureType::ColorArray2D;
    case NVN_TEXTURE_TARGET_3D: return Shader::TextureType::Color3D;
    case NVN_TEXTURE_TARGET_BUFFER: return Shader::TextureType::Buffer;
    case NVN_TEXTURE_TARGET_RECTANGLE: return Shader::TextureType::Color2DRect;
    default: return Shader::TextureType::Color2D;
    }
}
struct VkFmtRes { VkFormat format; };
static VkFmtRes vk_format(int nvn_fmt) {
    switch (nvn_fmt) {
    case NVN_FORMAT_RGBA8: return {VK_FORMAT_R8G8B8A8_UNORM};
    case NVN_FORMAT_R32UI: return {VK_FORMAT_R32_UINT};
    case NVN_FORMAT_R16F: return {VK_FORMAT_R16_SFLOAT};
    default: return {VK_FORMAT_R8G8B8A8_UNORM};
    }
}

static uint32_t fx_ubo_handle = 0;
static int fx_handle_of_calls = 0;
template <class D>
static uint32_t handle_of(const NvnState&, const Stage&, const D&, uint32_t) {
    fx_handle_of_calls++;
    return fx_ubo_handle;
}

struct MemoAnsKnown;
struct FastSlotAns;
struct ProgMemoCompiled;
struct ProgMemoTable;
struct ProgFastMru;
static std::vector<MemoAnsKnown>& memo_ans_tbl();
static FastSlotAns& fast_slot_ans_tls();
static std::deque<ProgMemoCompiled>& pm_compiled_store_tls();
static FlatMap<uintptr_t, const ProgMemoCompiled*>& pm_compiled_tls();
static ProgMemoTable& prog_memo_tls();
static ProgFastMru& prog_fast_mru_tls();

#include "cut/pm_memo_body.inc"

static std::vector<MemoAnsKnown>& memo_ans_tbl() {
    static thread_local std::vector<MemoAnsKnown> obj;
    return obj;
}
static FastSlotAns& fast_slot_ans_tls() {
    static thread_local FastSlotAns obj;
    return obj;
}
static std::deque<ProgMemoCompiled>& pm_compiled_store_tls() {
    static thread_local std::deque<ProgMemoCompiled> obj;
    return obj;
}
static FlatMap<uintptr_t, const ProgMemoCompiled*>& pm_compiled_tls() {
    static thread_local FlatMap<uintptr_t, const ProgMemoCompiled*> obj;
    return obj;
}
static ProgMemoTable& prog_memo_tls() {
    static thread_local ProgMemoTable obj;
    return obj;
}
static ProgFastMru& prog_fast_mru_tls() {
    static thread_local ProgFastMru obj;
    return obj;
}

static void reset_memo_state() {
    prog_memo_tls().clear();
    prog_memo_tls().curves_seen = 0;
    prog_fast_mru_tls() = ProgFastMru{};
    memo_ans_tbl().clear();
    fast_slot_ans_tls().reg_gen = 0;
    pm_compiled_tls().clear();
    pm_compiled_store_tls().clear();
    fx_tex_slots.clear();
    fx_memo_mode = 1;
    fx_strict = false;
    fx_reg_gen = 1;
    fx_ub_gen = 1;
    fx_cap_view = 1;
    fx_pv_gen = 1;
    fx_hooks.curves_hash = 0;
    fx_has_ubo_gens = true;
    for (int i = 0; i < 8; i++) fx_ubo_gens[i] = 1;
    fx_program_for_calls = 0;
    fx_texture_of_calls = 0;
    fx_handle_of_calls = 0;
    fx_ubo_handle = 0;
}

} // namespace mkwvk

using namespace mkwvk;

TEST_CASE("ProgMemoTable layout stays compact (<= 300 KB) and 512x4-way") {
    static_assert(ProgMemoTable::kSets == 512);
    static_assert(ProgMemoTable::kWays == 4);
    static_assert(sizeof(ProgMemoEntry) == 80);
    static_assert(sizeof(ProgMemoTable) <= 300000);
    CHECK(sizeof(ProgMemoTable) <= 300000);
}

TEST_CASE("pm_get_compiled_cold compiles c2, shifted, secondary, user-UBO, compute, and bypasses texel answers") {
    reset_memo_state();

    // 1. Pure c2 texture + secondary + image across 2 stages -> fast_tex_only = 1
    Program p_c2;
    p_c2.key = 1001;
    p_c2.variant = 1;
    Stage fs;
    fs.nvn_stage = 1;
    Shader::TextureDescriptor td{};
    td.cbuf_index = 2;
    td.cbuf_offset = 0x168;
    td.has_secondary = true;
    td.secondary_cbuf_index = 2;
    td.secondary_cbuf_offset = 0x568;
    td.shift_left = 0;
    td.secondary_shift_left = 20;
    fs.info.texture_descriptors.push_back(td);
    Stage vs;
    vs.nvn_stage = 0;
    Shader::ImageDescriptor id{};
    id.cbuf_index = 2;
    id.cbuf_offset = 0x120;
    vs.info.image_descriptors.push_back(id);
    p_c2.stages = {vs, fs};
    p_c2.answers = {{1, 0, (uint8_t)Shader::TextureType::Color2D, false}, {0, 0, 0, true}};
    const ProgMemoCompiled& c_c2 = pm_get_compiled_cold(p_c2);
    CHECK(!c_c2.bypass);
    CHECK(c_c2.fast_tex_only == 1);
    CHECK(c_c2.tex_st0 == 0);
    CHECK(c_c2.tex_st1 == 1);
    CHECK(c_c2.buf_mask == 0);
    CHECK(c_c2.items.size() == 2);

    // 2. User-UBO (cbuf_index = 3) -> compiled (not bypassed!), buf_mask set, fast_tex_only = 0
    Program p_ubo = p_c2;
    p_ubo.key = 1002;
    p_ubo.stages[1].info.texture_descriptors[0].cbuf_index = 3;
    const ProgMemoCompiled& c_ubo = pm_get_compiled_cold(p_ubo);
    CHECK(!c_ubo.bypass);
    CHECK(c_ubo.fast_tex_only == 0);
    CHECK((c_ubo.buf_mask & (1u << 1)) != 0);
    CHECK(c_ubo.fallback_global == 0);

    // 3. Compute stage 5 -> fallback_global = 1, not bypassed
    Program p_cs = p_c2;
    p_cs.key = 1003;
    p_cs.stages[1].nvn_stage = 5;
    const ProgMemoCompiled& c_cs = pm_get_compiled_cold(p_cs);
    CHECK(!c_cs.bypass);
    CHECK(c_cs.fallback_global == 1);
    CHECK(c_cs.fast_tex_only == 0);

    // 4. Texel answer (kTexelAnswer) -> safely sets bypass = 1
    Program p_texel = p_c2;
    p_texel.key = 1004;
    p_texel.answers[0].desc |= Program::kTexelAnswer;
    const ProgMemoCompiled& c_texel = pm_get_compiled_cold(p_texel);
    CHECK(c_texel.bypass == 1);
}

TEST_CASE("program_for_fast validates c2 texture binds via FastSlotAns without calling program_for, and keeps 2 variants in 2 ways") {
    reset_memo_state();
    fx_reg_gen = 10;
    fx_tex_slots[1] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_RGBA8};
    fx_tex_slots[2] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_R16F};       // same 2D float
    fx_tex_slots[3] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_R32UI};      // 2D int (different variant!)

    Program p_float;
    p_float.key = 0x100;
    p_float.variant = 1;
    Stage fs;
    fs.nvn_stage = 1;
    fs.info.texture_descriptors.push_back(Shader::TextureDescriptor{});
    p_float.stages.push_back(fs);
    p_float.answers.push_back({0, 0, (uint8_t)Shader::TextureType::Color2D, false});

    Program p_int = p_float;
    p_int.variant = 2;
    p_int.answers[0].type = (uint8_t)((uint8_t)Shader::TextureType::Color2D | 0x80u);

    NvnState s{};
    s.has_prog = true;
    s.prog.serial = 42;
    s.prog.nstage = 2;
    s.nvattr = 2;
    s.vattr[0] = 0x111u;
    s.vattr[1] = 0x222u;
    s.tex[1][0] = 1;
    s.tex_gen[1] = 5;
    uint8_t ct[8]{1, 0, 0, 0, 0, 0, 0, 0};

    // Cold miss -> stores p_float
    fx_program_for_ret = &p_float;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_float);
    CHECK(fx_program_for_calls == 1);

    // Same tex_gen -> ultra-fast hit (no validation, no program_for)
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_float);
    CHECK(fx_program_for_calls == 1);

    // Bind a DIFFERENT 2D float texture (handle 2, tex_gen bumped) -> FastSlotAns validates -> STILL hits without program_for!
    s.tex[1][0] = 2;
    s.tex_gen[1] = 6;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_float);
    CHECK(fx_program_for_calls == 1);

    // Bump reg_gen (unrelated registration): FastSlotAns wipes, but memo_ans_tbl refills slot 2 WITHOUT calling texture_of!
    const int tex_of_before = fx_texture_of_calls;
    fx_reg_gen = 11;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_float);
    CHECK(fx_program_for_calls == 1);
    CHECK(fx_texture_of_calls == tex_of_before);

    // Now bind 2D INT texture (handle 3, tex_gen bumped) -> validation rejects p_float -> calls program_for -> stores p_int in way 1!
    s.tex[1][0] = 3;
    s.tex_gen[1] = 7;
    fx_program_for_ret = &p_int;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_int);
    CHECK(fx_program_for_calls == 2);

    // Switch back to handle 1 (2D float) -> way 1 rejects p_int, way 0 validates p_float -> ZERO program_for calls!
    s.tex[1][0] = 1;
    s.tex_gen[1] = 8;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_float);
    CHECK(fx_program_for_calls == 2);

    // Switch back to handle 3 (2D int) -> hits p_int in way 1 -> ZERO program_for calls!
    s.tex[1][0] = 3;
    s.tex_gen[1] = 9;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_int);
    CHECK(fx_program_for_calls == 2);

    // Exact vattr mismatch (with side-state pv_gen bump as vk_replay produces) -> MUST miss!
    s.vattr[1] = 0x333u;
    fx_pv_gen++;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_int);
    CHECK(fx_program_for_calls == 3);

    // color_types mismatch -> MUST miss!
    ct[0] = 2;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_int);
    CHECK(fx_program_for_calls == 4);

    // curves_hash change clears table -> MUST miss!
    fx_hooks.curves_hash = 0x5555ull;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_int);
    CHECK(fx_program_for_calls == 5);
}

TEST_CASE("program_for_fast caches and re-validates user-UBO (non-c2) programs and ignores vattr for Mesh/Compute") {
    reset_memo_state();
    fx_reg_gen = 20;
    fx_tex_slots[10] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_RGBA8};
    fx_tex_slots[11] = {true, 1, NVN_TEXTURE_TARGET_2D_ARRAY, NVN_FORMAT_RGBA8};

    Program p_ubo;
    p_ubo.key = 0x200;
    p_ubo.variant = 1;
    Stage fs;
    fs.nvn_stage = 1;
    Shader::TextureDescriptor td{};
    td.cbuf_index = 3; // user UBO!
    td.cbuf_offset = 0x40;
    fs.info.texture_descriptors.push_back(td);
    p_ubo.stages.push_back(fs);
    p_ubo.answers.push_back({0, 0, (uint8_t)Shader::TextureType::Color2D, false});

    Program p_arr = p_ubo;
    p_arr.variant = 2;
    p_arr.answers[0].type = (uint8_t)Shader::TextureType::ColorArray2D;

    NvnState s{};
    s.has_prog = true;
    s.prog.serial = 99;
    s.prog.nstage = 2;
    s.nvattr = 3;
    s.vattr[0] = 1;
    uint8_t ct[8]{};
    fx_ubo_handle = 10;
    fx_program_for_ret = &p_ubo;

    // Cold miss -> stores p_ubo (non-c2!)
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, false) == &p_ubo);
    CHECK(fx_program_for_calls == 1);

    // Repeat with unchanged ubo_gen/ub_gen/cap_view -> hits via gen-pair WITHOUT calling handle_of or program_for!
    // Also mutating s.vattr does NOT invalidate Mesh!
    s.vattr[0] = 0xDEADu;
    const int ho_before = fx_handle_of_calls;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, false) == &p_ubo);
    CHECK(fx_program_for_calls == 1);
    CHECK(fx_handle_of_calls == ho_before);

    // UBO generation bumps, still holding 2D handle 10 -> handle_of re-validates -> hits WITHOUT program_for!
    fx_ubo_gens[1] = 2;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, false) == &p_ubo);
    CHECK(fx_program_for_calls == 1);
    CHECK(fx_handle_of_calls == ho_before + 1);

    // ub_generation bumps and UBO now holds 2D_ARRAY handle 11 -> validation rejects -> calls program_for -> picks p_arr!
    fx_ub_gen = 2;
    fx_ubo_handle = 11;
    fx_program_for_ret = &p_arr;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, false) == &p_arr);
    CHECK(fx_program_for_calls == 2);

    // RX_VK_PROG_MEMO=0 bypasses memo completely
    fx_memo_mode = 0;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, false) == &p_arr);
    CHECK(fx_program_for_calls == 3);
}

TEST_CASE("ProgFastMru serves generation-guarded hits directly and invalidates on program, vattr, queue, and texture changes") {
    reset_memo_state();
    fx_reg_gen = 30;
    fx_pv_gen = 100;
    fx_tex_slots[1] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_RGBA8};
    fx_tex_slots[2] = {true, 1, NVN_TEXTURE_TARGET_2D, NVN_FORMAT_R32UI};

    Program p_a;
    p_a.key = 0xA00;
    p_a.variant = 1;
    Stage fs;
    fs.nvn_stage = 1;
    fs.info.texture_descriptors.push_back(Shader::TextureDescriptor{});
    p_a.stages.push_back(fs);
    p_a.answers.push_back({0, 0, (uint8_t)Shader::TextureType::Color2D, false});

    Program p_b = p_a;
    p_b.key = 0xB00;
    p_b.variant = 2;
    p_b.answers[0].type = (uint8_t)((uint8_t)Shader::TextureType::Color2D | 0x80u);

    NvnState s{};
    s.has_prog = true;
    s.prog.serial = 77;
    s.prog.nstage = 2;
    s.nvattr = 1;
    s.vattr[0] = 0x444u;
    s.tex[1][0] = 1;
    s.tex_gen[1] = 10;
    uint8_t ct[8]{1, 0, 0, 0, 0, 0, 0, 0};

    // Cold miss populates both 512x4 ProgMemoTable and 1-slot ProgFastMru.
    fx_program_for_ret = &p_a;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_a);
    CHECK(fx_program_for_calls == 1);
    CHECK((prog_fast_mru_tls().flags & 1u) != 0);
    CHECK(prog_fast_mru_tls().p == &p_a);

    // Clear the backing 512x4 table to prove the next lookup is served strictly by ProgFastMru.
    prog_memo_tls().clear();
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_a);
    CHECK(fx_program_for_calls == 1);

    // Program/vattr generation bump invalidates ProgFastMru (misses to program_for since table was cleared).
    s.vattr[0] = 0x555u;
    fx_pv_gen = 101;
    fx_program_for_ret = &p_b;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_b);
    CHECK(fx_program_for_calls == 2);
    CHECK(prog_fast_mru_tls().p == &p_b);

    // Texture generation bump invalidates ProgFastMru and re-validates via table / program_for.
    s.tex[1][0] = 1;
    s.tex_gen[1] = 11;
    fx_program_for_ret = &p_a;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_a);
    CHECK(fx_program_for_calls == 3);

    // Registration generation bump invalidates ProgFastMru; table re-validates p_a without calling program_for.
    fx_reg_gen = 31;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_a);
    CHECK(fx_program_for_calls == 3);
    CHECK(prog_fast_mru_tls().reg == 31);

    // Color-target type change invalidates ProgFastMru.
    ct[0] = 2;
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, false) == &p_a);
    CHECK(fx_program_for_calls == 4);

    // actor_turf flag change invalidates ProgFastMru.
    CHECK(program_for_fast(s, ProgramKind::Graphics, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 5);

    // ProgramKind change invalidates ProgFastMru.
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 6);

    // curves_hash change clears ProgFastMru.flags as well as ProgMemoTable.
    fx_hooks.curves_hash = 0xCAFEull;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 7);

    // Queue-state absent (pv_gen == 0) bypasses ProgFastMru safely.
    prog_memo_tls().clear();
    fx_pv_gen = 0;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 8);

    // RX_VK_PROG_MEMO=check (2) bypasses ProgFastMru so every lookup is checked against program_for().
    // First, pv_gen=102 hits the 512x4 table (populated by the pv_gen=0 miss above) and repopulates ProgFastMru.
    fx_pv_gen = 102;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 8);
    CHECK((prog_fast_mru_tls().flags & 1u) != 0);
    CHECK(prog_fast_mru_tls().pv_gen == 102);
    fx_memo_mode = 2;
    CHECK(program_for_fast(s, ProgramKind::Mesh, ct, true) == &p_a);
    CHECK(fx_program_for_calls == 9);
}
