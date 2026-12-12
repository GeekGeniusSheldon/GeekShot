// One shifted constant-buffer texture handle along the C++ lookup and binding paths: the translator's handle lookups
// (texture_pass.cpp), the variant check (vk_shader.cpp descriptor_handle) and the binding (vk_draw.cpp handle_of) agree
// on plain, shifted and paired handles, cut from the sources over a stand-in IR.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <queue>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "check.h"

using u32 = uint32_t;
namespace IR {
struct U32 {
    bool dynamic{};
    bool IsEmpty() const { return !dynamic; }
};
struct Block { bool then_arm; };
enum class Opcode { ShiftLeftLogical32, ShiftRightLogical32, GetCbufU32, Phi };
struct Inst;
struct Value {
    u32 value;
    bool immediate;
    const Inst* source{};
    bool IsImmediate() const { return immediate; }
    u32 U32() const { return value; }
    const Inst* TryInstRecursive() const { return source; }
    const Inst* InstRecursive() const { return source; }
};
struct Inst {
    Opcode opcode = Opcode::ShiftLeftLogical32;
    const Inst* input{};
    const Inst* alternate{};
    Value Arg(size_t i) const {
        return i ? Value{1, true} : Value{0, false, input};
    }
    size_t NumArgs() const { return 2; }
    Opcode GetOpcode() const { return opcode; }
};
}

#include "cut/sth_handle_structs.inc"

static u32 cbuf_word(u32 bank, u32 offset) {
    if (bank != 3) std::abort();
    switch (offset) {
    case 8: return 0x12;
    case 12: return 0x05;
    case 16: return 0x03;
    default: std::abort();
    }
}
struct Environment {
    std::unordered_map<HandleKey, u32, HandleKeyHash> handle_cache;
    u32 ReadCbufValue(u32 bank, u32 offset) const { return cbuf_word(bank, offset); }
};
static u32 ReadCbufCached(Environment& env, u32 bank, u32 offset) { return env.ReadCbufValue(bank, offset); }
struct NvnState {};
struct Stage {};
static u32 stage_cbuf_word(const NvnState&, const Stage&, u32 bank, u32 offset) { return cbuf_word(bank, offset); }
static u32 stage_handle(const NvnState&, const Stage&, u32 program, u32 index = 0) { return 0x100 + program + index; }
struct HostTranslateInfo { bool support_handle_table_arrays{}, dynamic{}; };
static std::optional<ConstBufferAddr> cbuf_addr(const HostTranslateInfo& info) {
    return ConstBufferAddr{.index = 3, .offset = 8, .dynamic_offset = {.dynamic = info.dynamic}, .count = 1};
}
static std::optional<ConstBufferAddr> TrackCached(const IR::Value& value, Environment&,
                                                 const HostTranslateInfo& info, const IR::Block*) {
    if (value.IsImmediate() || value.InstRecursive()->GetOpcode() != IR::Opcode::GetCbufU32) std::abort();
    return cbuf_addr(info);
}
static IR::Value ResolveTexturePhi(const IR::Value& value, const IR::Block* block) {
    const auto* inst = value.TryInstRecursive();
    if (!inst || inst->GetOpcode() != IR::Opcode::Phi || !block) return value;
    return {0, false, block->then_arm ? inst->input : inst->alternate};
}
static bool IsMemoryLoad(IR::Opcode) { return false; }
static bool IsTextureInstruction(const IR::Inst&) { return false; }
static bool IsFloatValue(const IR::Inst&) { return false; }

namespace Shader {
enum class TextureType { Color2D };
#include "cut/sth_texture_descriptor.inc"
;
#include "cut/sth_texture_buffer_descriptor.inc"
;
}

#include "cut/sth_get_handle_cached.inc"
#include "cut/sth_get_handle.inc"
#include "cut/sth_descriptor_handle.inc"
#include "cut/sth_handle_of.inc"
// (the constant-buffer decoder: its shift case alone, over the stand-in's GetCbufU32)
#include "cut/sth_decoder_declaration.inc"
{
        switch (inst->GetOpcode()) {
#include "cut/sth_decoder_shift.inc"
        case IR::Opcode::GetCbufU32: return cbuf_addr(host_info);
        default: return std::nullopt;
        }}
#include "cut/sth_track.inc"
static auto texture_descriptor(const ConstBufferAddr& cbuf) {
    const u32 count = cbuf.count, size_shift = 2;
    const struct { Shader::TextureType type; bool is_depth; } flags{Shader::TextureType::Color2D, false};
    const bool is_multisample = false, is_integer = false, type_asked = false;
    const struct { bool pointer_word; } texture_inst{false};
    return Shader::
#include "cut/sth_texture_descriptor_add.inc"
    ;
}
static auto buffer_descriptor(const ConstBufferAddr& cbuf) {
    const u32 count = cbuf.count, size_shift = 2;
    return Shader::
#include "cut/sth_buffer_descriptor_add.inc"
    ;
}

TEST_CASE("the C++ lookup, the variant check and the binding agree on plain, shifted and paired handles") {
    Environment env;
    const IR::Inst load{IR::Opcode::GetCbufU32};
    const IR::Inst shift{IR::Opcode::ShiftLeftLogical32, &load};
    const IR::Inst outer{IR::Opcode::ShiftRightLogical32, &shift};
    const IR::Inst phi{IR::Opcode::Phi, &shift, &load};
    const IR::Block then_arm{true}, else_arm{false};
    const auto shifted = Track({0, false, &shift}, env, {}, nullptr);
    const auto descendant = Track({0, false, &outer}, env, {}, nullptr);
    const auto dynamic = Track({0, false, &shift}, env, {.dynamic = true}, nullptr);
    const auto guessed = TryGetConstBuffer(&shift, env, {}, nullptr);
    const auto then_addr = Track({0, false, &phi}, env, {}, &then_arm);
    const auto else_addr = Track({0, false, &phi}, env, {}, &else_arm);
    REQUIRE(shifted);
    REQUIRE(!shifted->has_secondary);
    REQUIRE(shifted->shift_left == 1);
    REQUIRE((descendant && dynamic && guessed && then_addr && else_addr));
    const auto check = [&](const char* path, u32 got, u32 want) {
        CAPTURE(path);
        CHECK(got == want);
    };
    const auto check_all = [&](const ConstBufferAddr& cbuf, u32 want, u32 next) {
        const auto d = texture_descriptor(cbuf);
        check("translator cached lookup", GetTextureHandleCached(env, cbuf), want);
        check("translator repeated cached lookup", GetTextureHandleCached(env, cbuf), want);
        check("translator direct lookup", GetTextureHandle(env, cbuf), want);
        check("variant lookup", descriptor_handle({}, {}, d), want);
        check("binding element 0", handle_of({}, {}, d, 0), want);
        check("binding element 1", handle_of({}, {}, d, 1), next);
        check("texel buffer binding", handle_of({}, {}, buffer_descriptor(cbuf), 0), want);
    };
    check_all(ConstBufferAddr{.index = 3, .offset = 8, .count = 1}, 0x12, 0x05);
    check_all(*shifted, 0x24, 0x0a);
    const ConstBufferAddr pair{.index = 3, .offset = 8, .shift_left = 1,
        .secondary_index = 3, .secondary_offset = 12, .secondary_shift_left = 4, .count = 1, .has_secondary = true};
    check_all(pair, 0x74, 0x3a);
    const ConstBufferAddr legacy{.index = 3, .offset = 8, .shift_left = 1, .count = 1};
    check("legacy shift metadata lookup", GetTextureHandleCached(env, legacy), 0x36);
    check("legacy shift metadata variant", descriptor_handle({}, {}, texture_descriptor(legacy)), 0x12);
    check("legacy shift metadata binding", handle_of({}, {}, texture_descriptor(legacy), 0), 0x12);
    check("descendant shift binding", handle_of({}, {}, texture_descriptor(*descendant), 0), 0x12);
    check("dynamic single-slot fallback binding", handle_of({}, {}, texture_descriptor(*dynamic), 0), 0x12);
    check("legacy guessed shift binding", handle_of({}, {}, texture_descriptor(*guessed), 0), 0x12);
    check("guard-resolved phi legacy binding", handle_of({}, {}, texture_descriptor(*then_addr), 0), 0x12);
    check("opposite phi arm binding", handle_of({}, {}, texture_descriptor(*else_addr), 0), 0x12);
}
