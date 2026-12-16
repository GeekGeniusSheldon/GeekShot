// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) Deep single-use chains through the real back end (reports/2026-11-14-msl-depth.md), without game files or a GPU, for
// tests/test_msl_depth.py: each program is emitted with Profile::bound_forwarded_depth off and on, both modules are run on the CPU
// (tests/spirv_run.h) over the same inputs and compared with each other and with the chain computed here, and the module the flag
// makes is checked to be the plain one with BoundForwardedDepth applied (nothing else reads the flag). Against a tree without the
// bound (backend/spirv/msl_depth.h absent) the "on" modules are the plain ones, which test_msl_depth.py's depth check refuses.
//   msl_depth_ir <output folder>   writes <program>-off.spv, <program>-on.spv, the texel table and each program's expected words
// The programs, 64 lanes in one workgroup, x0 = LocalInvocationId.x * 0x9e3779b9, out[lane] = the chain's last value:
//   depth-plain: CHAIN_TEXEL levels of x = ((bits(texbuf[x & 255].x) + a_k) ^ b_k), the texture buffer bound whole
//   depth-seg:   the same with the texture buffer bound as 3 pieces (RuntimeInfo::segmented): each fetch a call to a helper
//   depth-arith: CHAIN_ARITH levels of x = ((x ^ a_k) * 0x01000193) + b_k
//   depth-call:  (written with Sirit, not the back end) CHAIN_CALL calls x = f(x), f(v) = (v * 0x01000193) ^ 0x9e3779b9
//   depth-combine, depth-dead: (written word by word) CHAIN_CALL calls of a pure function returning a uvec2 whose two scalar
//                extracts SPIRV-Cross reads once (reports/2026-11-14-msl-depth2.md, build_pair_chain): the first model counted two
//                reads (a temporary) and missed both chains
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include <spirv/unified1/spirv.hpp>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"
#if __has_include("shader_recompiler/backend/spirv/msl_depth.h")
#include "shader_recompiler/backend/spirv/msl_depth.h"
#define MSL_DEPTH 1   // (this tree: Profile::bound_forwarded_depth)
#endif
#include "spirv_run.h"

using namespace Shader;
namespace {

constexpr u32 kLanes{64};
constexpr u32 kTexels{256};
constexpr std::array<u32, 3> kPieces{96, 96, 64};   // (the texture buffer's pieces, texels: 16-byte aligned offsets)
constexpr u32 CHAIN_TEXEL{96};
constexpr u32 CHAIN_ARITH{200};
constexpr u32 CHAIN_CALL{300};

std::filesystem::path out_dir;
int failures = 0;

void fail(const std::string& name, const std::string& what) {
    std::printf("FAIL %s: %s\n", name.c_str(), what.c_str());
    ++failures;
}

struct TestEnvironment final : Environment {
    TestEnvironment(Stage s, std::array<u32, 3> size) : workgroup{size} { stage = s; }
    u64 ReadInstruction(u32) override { return 0; }
    u32 ReadCbufValue(u32, u32) override { return 0; }
    TextureType ReadTextureType(u32) override { return TextureType::Buffer; }
    TexturePixelFormat ReadTexturePixelFormat(u32) override { return TexturePixelFormat::R8_UNORM; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 0; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return 0; }
    u32 SharedMemorySize() const override { return 0; }
    std::array<u32, 3> WorkgroupSize() const override { return workgroup; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return std::nullopt; }
    void Dump(u64, u64) override {}
    std::array<u32, 3> workgroup;
};

struct Fixture {
    ObjectPool<IR::Inst> insts{1024};
    std::deque<IR::Block> blocks;
    IR::Program program;
};

IR::Value append(IR::Block& b, IR::Opcode op, std::initializer_list<IR::Value> args, u32 flags = 0) {
    return IR::Value{&*b.PrependNewInst(b.end(), op, args, flags)};
}

/// What vk_shader.cpp make_profile tells the translator on this Mac (MoltenVK on an M4 Max), as tests/seg_shader_ir.cpp has it
Profile renderer_profile(bool bound) {
    Profile p{};
    p.supported_spirv = 0x00010600;
    p.unified_descriptor_binding = true;
    p.support_descriptor_aliasing = true;
    p.support_int8 = p.support_int16 = p.support_int64 = true;
    p.support_uniform_and_storage_buffer_8bit = p.support_storage_buffer_8bit = true;
    p.support_uniform_and_storage_buffer_16bit = p.support_storage_buffer_16bit = true;
    p.support_float_controls = true;
    p.support_separate_denorm_behavior = p.support_separate_rounding_mode = true;
    p.support_fp32_denorm_preserve = p.support_fp32_denorm_flush = true;
    p.support_fp16_signed_zero_nan_preserve = p.support_fp32_signed_zero_nan_preserve = true;
    p.support_vote = true;
    p.supported_subgroup_stages = 0x7fffffff;
    p.support_viewport_index_layer_non_geometry = true;
    p.support_typeless_image_loads = true;
    p.support_demote_to_helper_invocation = true;
    p.support_int64_atomics = true;
    p.support_derivative_control = true;
    p.support_multi_viewport = true;
    p.support_sampled_image_array_nonuniform_indexing = true;
    p.max_subgroup_size = 32;
    p.min_ssbo_alignment = 16;
#ifdef MSL_DEPTH
    p.bound_forwarded_depth = bound;
#else
    (void)bound;
#endif
    return p;
}

u32 key_a(u32 k) { return 0x7f4a7c15u * (k + 1); }
u32 key_b(u32 k) { return 0x2545f491u ^ (k * 0x01000193u); }

/// The chain programs through the back end: texel (texture buffer fetches, CHAIN_TEXEL levels) or arithmetic (CHAIN_ARITH)
void build_chain(Fixture& f, bool texel) {
    IR::Block& b{f.blocks.emplace_back(f.insts)};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {kLanes, 1, 1};
    f.program.blocks = {&b};
    f.program.post_order_blocks = {&b};
    IR::AbstractSyntaxNode node{};
    node.type = IR::AbstractSyntaxNode::Type::Block;
    node.data.block = &b;
    f.program.syntax_list.push_back(node);
    IR::IREmitter ir{b};
    const IR::U32 lane{ir.LocalInvocationIdX()};
    IR::U32 x{ir.IMul(lane, ir.Imm32(0x9e3779b9u))};
    IR::TextureInstInfo texbuf{};
    texbuf.type.Assign(TextureType::Buffer);
    const IR::Value zero{ir.Imm32(0u)};
    for (u32 k = 0; k < (texel ? CHAIN_TEXEL : CHAIN_ARITH); ++k) {
        if (texel) {
            const IR::U32 at{ir.BitwiseAnd(x, ir.Imm32(kTexels - 1))};
            const IR::Value fetched{append(b, IR::Opcode::ImageFetch, {zero, at, IR::Value{}, zero, IR::Value{}}, texbuf.raw)};
            const IR::U32 bits{ir.BitCast<IR::U32>(IR::F32{ir.CompositeExtract(fetched, 0)})};
            x = ir.BitwiseXor(ir.IAdd(bits, ir.Imm32(key_a(k))), ir.Imm32(key_b(k)));
        } else {
            x = ir.IAdd(ir.IMul(ir.BitwiseXor(x, ir.Imm32(key_a(k))), ir.Imm32(0x01000193u)), ir.Imm32(key_b(k)));
        }
    }
    append(b, IR::Opcode::WriteStorage32, {zero, ir.ShiftLeftLogical(lane, ir.Imm32(2u)), x});
    ir.Epilogue();
    IR::AbstractSyntaxNode ret{};
    ret.type = IR::AbstractSyntaxNode::Type::Return;
    f.program.syntax_list.push_back(ret);
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    if (texel)
        f.program.info.texture_buffer_descriptors.push_back({.has_secondary = false, .cbuf_index = 0, .cbuf_offset = 0x80,
                                                             .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
                                                             .secondary_shift_left = 0, .count = 1, .size_shift = 0});
}

/// The words of a string literal, nul-terminated and padded
std::vector<u32> literal(const std::string& s) {
    std::vector<u32> w((s.size() + 4) / 4, 0);
    std::memcpy(w.data(), s.data(), s.size());
    return w;
}

/// The pure-call chain, written word by word as a SPIR-V 1.3 compute module (binding 0: out, uint words): a DontInline function
/// f(v) = (v * 0x01000193) ^ 0x9e3779b9 and CHAIN_CALL calls of it, each call's result the next one's argument
std::vector<u32> build_call_chain() {
    std::vector<u32> m{spv::MagicNumber, 0x00010300u, 0, 0, 0};
    const auto op{[&m](spv::Op op, std::initializer_list<u32> words, const std::vector<u32>& tail = {}) {
        m.push_back(static_cast<u32>((1 + words.size() + tail.size()) << 16) | static_cast<u32>(op));
        m.insert(m.end(), words.begin(), words.end());
        m.insert(m.end(), tail.begin(), tail.end());
    }};
    enum : u32 { Void = 1, U32, UVec3, Runtime, Block, BlockPtr, WordPtr, InputPtr, Out, LocalId, Zero, Prime, Golden, FType,
                 MainType, F, V, FLabel, Mul, Xor, Main, MainLabel, Loaded, Lane, First };
    op(spv::OpCapability, {spv::CapabilityShader});
    op(spv::OpMemoryModel, {spv::AddressingModelLogical, spv::MemoryModelGLSL450});
    op(spv::OpEntryPoint, {spv::ExecutionModelGLCompute, Main}, [] {
        std::vector<u32> w{literal("main")};
        w.push_back(LocalId);
        return w;
    }());
    op(spv::OpExecutionMode, {Main, spv::ExecutionModeLocalSize, kLanes, 1, 1});
    op(spv::OpName, {F}, literal("chain_step"));
    op(spv::OpDecorate, {Runtime, spv::DecorationArrayStride, 4});
    op(spv::OpDecorate, {Block, spv::DecorationBlock});
    op(spv::OpMemberDecorate, {Block, 0, spv::DecorationOffset, 0});
    op(spv::OpDecorate, {Out, spv::DecorationDescriptorSet, 0});
    op(spv::OpDecorate, {Out, spv::DecorationBinding, 0});
    op(spv::OpDecorate, {LocalId, spv::DecorationBuiltIn, spv::BuiltInLocalInvocationId});
    op(spv::OpTypeVoid, {Void});
    op(spv::OpTypeInt, {U32, 32, 0});
    op(spv::OpTypeVector, {UVec3, U32, 3});
    op(spv::OpTypeRuntimeArray, {Runtime, U32});
    op(spv::OpTypeStruct, {Block, Runtime});
    op(spv::OpTypePointer, {BlockPtr, spv::StorageClassStorageBuffer, Block});
    op(spv::OpTypePointer, {WordPtr, spv::StorageClassStorageBuffer, U32});
    op(spv::OpTypePointer, {InputPtr, spv::StorageClassInput, UVec3});
    op(spv::OpTypeFunction, {FType, U32, U32});
    op(spv::OpTypeFunction, {MainType, Void});
    op(spv::OpConstant, {U32, Zero, 0});
    op(spv::OpConstant, {U32, Prime, 0x01000193u});
    op(spv::OpConstant, {U32, Golden, 0x9e3779b9u});
    op(spv::OpVariable, {BlockPtr, Out, spv::StorageClassStorageBuffer});
    op(spv::OpVariable, {InputPtr, LocalId, spv::StorageClassInput});
    op(spv::OpFunction, {U32, F, spv::FunctionControlDontInlineMask, FType});
    op(spv::OpFunctionParameter, {U32, V});
    op(spv::OpLabel, {FLabel});
    op(spv::OpIMul, {U32, Mul, V, Prime});
    op(spv::OpBitwiseXor, {U32, Xor, Mul, Golden});
    op(spv::OpReturnValue, {Xor});
    op(spv::OpFunctionEnd, {});
    op(spv::OpFunction, {Void, Main, spv::FunctionControlMaskNone, MainType});
    op(spv::OpLabel, {MainLabel});
    op(spv::OpLoad, {UVec3, Loaded, LocalId});
    op(spv::OpCompositeExtract, {U32, Lane, Loaded, 0});
    u32 id{First};
    op(spv::OpIMul, {U32, id, Lane, Golden});
    for (u32 k = 0; k < CHAIN_CALL; ++k, ++id) op(spv::OpFunctionCall, {U32, id + 1, F, id});
    const u32 pointer{++id};
    op(spv::OpAccessChain, {WordPtr, pointer, Out, Zero, Lane});
    op(spv::OpStore, {pointer, pointer - 1});
    op(spv::OpReturn, {});
    op(spv::OpFunctionEnd, {});
    m[3] = pointer + 1;
    return m;
}

/// The vector chains, written word by word like build_call_chain (binding 0: out, uint words), each level a call of a pure
/// DontInline function returning a uvec2 and both of its scalar extracts, which a first model of SPIRV-Cross counted as two reads
/// (a temporary). SPIRV-Cross reads the call once: in depth-combine the extracts rebuild the uvec2 in an OpCompositeConstruct,
/// printed as one swizzle of the call (build_composite_combiner, spirv_glsl.cpp 12342-12425), uint2(chain_pair(uint2(...)));
/// in depth-dead the .y extract is never used, so never printed, chain_split(chain_split(...).x).x
///   depth-combine: c = g(c), g(v) = uvec2((v.x * 0x01000193) ^ 0x9e3779b9, v.y ^ v.x), c0 = (x0, lane); out = c.x ^ c.y
///   depth-dead:    x = h(x).x, h(v) = uvec2((v * 0x01000193) ^ 0x9e3779b9, v + 1); out = x
std::vector<u32> build_pair_chain(bool combine) {
    std::vector<u32> m{spv::MagicNumber, 0x00010300u, 0, 0, 0};
    const auto op{[&m](spv::Op op, std::initializer_list<u32> words, const std::vector<u32>& tail = {}) {
        m.push_back(static_cast<u32>((1 + words.size() + tail.size()) << 16) | static_cast<u32>(op));
        m.insert(m.end(), words.begin(), words.end());
        m.insert(m.end(), tail.begin(), tail.end());
    }};
    enum : u32 { Void = 1, U32, UVec2, UVec3, Runtime, Block, BlockPtr, WordPtr, InputPtr, Out, LocalId, Zero, One, Prime, Golden,
                 FType, MainType, F, V, FLabel, A, B, C, D, E, R, Main, MainLabel, Loaded, Lane, First };
    const u32 argument{combine ? u32{UVec2} : u32{U32}};
    op(spv::OpCapability, {spv::CapabilityShader});
    op(spv::OpMemoryModel, {spv::AddressingModelLogical, spv::MemoryModelGLSL450});
    op(spv::OpEntryPoint, {spv::ExecutionModelGLCompute, Main}, [] {
        std::vector<u32> w{literal("main")};
        w.push_back(LocalId);
        return w;
    }());
    op(spv::OpExecutionMode, {Main, spv::ExecutionModeLocalSize, kLanes, 1, 1});
    op(spv::OpName, {F}, literal(combine ? "chain_pair" : "chain_split"));
    op(spv::OpDecorate, {Runtime, spv::DecorationArrayStride, 4});
    op(spv::OpDecorate, {Block, spv::DecorationBlock});
    op(spv::OpMemberDecorate, {Block, 0, spv::DecorationOffset, 0});
    op(spv::OpDecorate, {Out, spv::DecorationDescriptorSet, 0});
    op(spv::OpDecorate, {Out, spv::DecorationBinding, 0});
    op(spv::OpDecorate, {LocalId, spv::DecorationBuiltIn, spv::BuiltInLocalInvocationId});
    op(spv::OpTypeVoid, {Void});
    op(spv::OpTypeInt, {U32, 32, 0});
    op(spv::OpTypeVector, {UVec2, U32, 2});
    op(spv::OpTypeVector, {UVec3, U32, 3});
    op(spv::OpTypeRuntimeArray, {Runtime, U32});
    op(spv::OpTypeStruct, {Block, Runtime});
    op(spv::OpTypePointer, {BlockPtr, spv::StorageClassStorageBuffer, Block});
    op(spv::OpTypePointer, {WordPtr, spv::StorageClassStorageBuffer, U32});
    op(spv::OpTypePointer, {InputPtr, spv::StorageClassInput, UVec3});
    op(spv::OpTypeFunction, {FType, UVec2, argument});
    op(spv::OpTypeFunction, {MainType, Void});
    op(spv::OpConstant, {U32, Zero, 0});
    op(spv::OpConstant, {U32, One, 1});
    op(spv::OpConstant, {U32, Prime, 0x01000193u});
    op(spv::OpConstant, {U32, Golden, 0x9e3779b9u});
    op(spv::OpVariable, {BlockPtr, Out, spv::StorageClassStorageBuffer});
    op(spv::OpVariable, {InputPtr, LocalId, spv::StorageClassInput});
    op(spv::OpFunction, {UVec2, F, spv::FunctionControlDontInlineMask, FType});
    op(spv::OpFunctionParameter, {argument, V});
    op(spv::OpLabel, {FLabel});
    if (combine) {
        op(spv::OpCompositeExtract, {U32, A, V, 0});
        op(spv::OpCompositeExtract, {U32, B, V, 1});
        op(spv::OpIMul, {U32, C, A, Prime});
        op(spv::OpBitwiseXor, {U32, D, C, Golden});
        op(spv::OpBitwiseXor, {U32, E, B, A});
    } else {
        op(spv::OpIMul, {U32, C, V, Prime});
        op(spv::OpBitwiseXor, {U32, D, C, Golden});
        op(spv::OpIAdd, {U32, E, V, One});
    }
    op(spv::OpCompositeConstruct, {UVec2, R, D, E});
    op(spv::OpReturnValue, {R});
    op(spv::OpFunctionEnd, {});
    op(spv::OpFunction, {Void, Main, spv::FunctionControlMaskNone, MainType});
    op(spv::OpLabel, {MainLabel});
    op(spv::OpLoad, {UVec3, Loaded, LocalId});
    op(spv::OpCompositeExtract, {U32, Lane, Loaded, 0});
    u32 next{First};
    u32 x{next++};   // (the chain's value)
    op(spv::OpIMul, {U32, x, Lane, Golden});
    if (combine) {
        const u32 c{next++};
        op(spv::OpCompositeConstruct, {UVec2, c, x, Lane});
        x = c;
    }
    for (u32 k = 0; k < CHAIN_CALL; ++k) {
        const u32 call{next++}, ex{next++}, ey{next++};
        op(spv::OpFunctionCall, {UVec2, call, F, x});
        op(spv::OpCompositeExtract, {U32, ex, call, 0});
        op(spv::OpCompositeExtract, {U32, ey, call, 1});   // (depth-dead: never used)
        if (combine) {
            const u32 c{next++};
            op(spv::OpCompositeConstruct, {UVec2, c, ex, ey});
            x = c;
        } else {
            x = ex;
        }
    }
    if (combine) {
        const u32 a{next++}, b{next++}, o{next++};
        op(spv::OpCompositeExtract, {U32, a, x, 0});
        op(spv::OpCompositeExtract, {U32, b, x, 1});
        op(spv::OpBitwiseXor, {U32, o, a, b});
        x = o;
    }
    const u32 pointer{next++};
    op(spv::OpAccessChain, {WordPtr, pointer, Out, Zero, Lane});
    op(spv::OpStore, {pointer, x});
    op(spv::OpReturn, {});
    op(spv::OpFunctionEnd, {});
    m[3] = next;
    return m;
}

void save(const std::string& name, const std::vector<u32>& words) {
    std::ofstream file(out_dir / name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * sizeof(u32)));
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
        std::exit(2);
    }
}

std::vector<u32> table() {
    std::mt19937 rng{0x5eed0de7u};
    std::vector<u32> t(kTexels);
    for (u32& x : t) x = 0x3f800000u | (static_cast<u32>(rng()) & 0x007fffffu);   // (floats in [1, 2): no NaN, no denormal)
    return t;
}

std::vector<u32> reference(const std::string& name, const std::vector<u32>& t) {
    std::vector<u32> out(kLanes);
    for (u32 lane = 0; lane < kLanes; ++lane) {
        u32 x{lane * 0x9e3779b9u};
        if (name == "depth-call" || name == "depth-dead") {
            for (u32 k = 0; k < CHAIN_CALL; ++k) x = (x * 0x01000193u) ^ 0x9e3779b9u;
        } else if (name == "depth-combine") {
            u32 y{lane};
            for (u32 k = 0; k < CHAIN_CALL; ++k) {
                const u32 nx{(x * 0x01000193u) ^ 0x9e3779b9u};
                y ^= x;
                x = nx;
            }
            x ^= y;
        } else if (name == "depth-arith") {
            for (u32 k = 0; k < CHAIN_ARITH; ++k) x = ((x ^ key_a(k)) * 0x01000193u) + key_b(k);
        } else {
            for (u32 k = 0; k < CHAIN_TEXEL; ++k) x = (t[x & (kTexels - 1)] + key_a(k)) ^ key_b(k);
        }
        out[lane] = x;
    }
    return out;
}

std::vector<u32> run(const std::string& name, const std::vector<u32>& code, const std::vector<u32>& t, bool pieces,
                     size_t* steps) {
    spirv_run::Machine m{code};
    m.storage[0].assign(kLanes, 0);
    if (name == "depth-plain" || name == "depth-seg") {
        if (pieces) {
            u32 at{};
            for (u32 j = 0; j < kPieces.size(); ++j) {
                m.texels[{1, j}] = {std::vector<u32>(t.begin() + at, t.begin() + at + kPieces[j]), 0xffffffffu};
                at += kPieces[j];
            }
        } else {
            m.texels[{1, 0}] = {t, 0xffffffffu};
        }
    }
    for (u32 lane = 0; lane < kLanes; ++lane) m.RunEntry({0, 0, 0}, {lane, 0, 0});
    *steps = m.steps;
    return m.storage[0];
}

/// One program: off and on, both run on the CPU against the reference; on == off with BoundForwardedDepth applied
void program(const std::string& name, const std::function<std::vector<u32>(bool)>& make, bool pieces, const std::vector<u32>& t) {
    const std::vector<u32> off{make(false)};
    const std::vector<u32> on{make(true)};
    save(name + "-off.spv", off);
    save(name + "-on.spv", on);
    const std::vector<u32> want{reference(name, t)};
    size_t steps_off{}, steps_on{};
    const std::vector<u32> got_off{run(name, off, t, pieces, &steps_off)};
    const std::vector<u32> got_on{run(name, on, t, pieces, &steps_on)};
    if (got_off != want) fail(name, "the module without the bound differs from the reference on the CPU");
    if (got_on != want) fail(name, "the module with the bound differs from the reference on the CPU");
    if (got_on != got_off) fail(name, "the modules with and without the bound give different words on the CPU");
    std::vector<u32> applied{off};
    u32 materialized{};
#ifdef MSL_DEPTH
    materialized = Backend::SPIRV::BoundForwardedDepth(applied);
    if (applied != on) fail(name, "the module with the flag is not the plain one with BoundForwardedDepth applied");
    std::printf("%s: off depth %u, on depth %u, %u values materialized, %zu -> %zu words\n", name.c_str(),
                Backend::SPIRV::ForwardedDepth(off), Backend::SPIRV::ForwardedDepth(on), materialized, off.size(), on.size());
    // (the conservative mode, for a SPIRV-Cross other than the one modeled: at least as many values stored, the same words)
    std::vector<u32> wary{off};
    const u32 wary_n{Backend::SPIRV::BoundForwardedDepth(wary, Backend::SPIRV::MSL_NESTING_LEVELS, true)};
    if (wary_n < materialized) fail(name, "the conservative mode stores fewer values than the model");
    size_t steps_wary{};
    if (run(name, wary, t, pieces, &steps_wary) != want) fail(name, "the conservative module differs from the reference on the CPU");
    std::printf("%s: conservative %u values materialized\n", name.c_str(), wary_n);
#endif
    save(name + "-expected.bin", want);
    std::printf("MODULE name=%s off_words=%zu on_words=%zu materialized=%u cpu_off=%s cpu_on=%s steps_off=%zu steps_on=%zu "
                "lanes=%u pieces=%d\n", name.c_str(), off.size(), on.size(), materialized, got_off == want ? "reference" : "DIFFERENT",
                got_on == want ? "reference" : "DIFFERENT", steps_off, steps_on, kLanes, pieces ? 1 : 0);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: msl_depth_ir <output folder>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    try {
        const std::vector<u32> t{table()};
        save("depth-table.bin", t);
        const auto chain{[](bool texel, bool pieces) {
            return [texel, pieces](bool bound) {
                Fixture f;
                build_chain(f, texel);
                RuntimeInfo rt{};
                if (pieces) rt.segmented = {{SegEntry::Kind::TexBuf, 0, static_cast<u8>(kPieces.size())}};
                Backend::Bindings bindings{};
                return Backend::SPIRV::EmitSPIRV(renderer_profile(bound), rt, f.program, bindings);
            };
        }};
        program("depth-plain", chain(true, false), false, t);
        program("depth-seg", chain(true, true), true, t);
        program("depth-arith", chain(false, false), false, t);
        const auto words{[](std::function<std::vector<u32>()> build) {
            return [build](bool bound) {
                std::vector<u32> code{build()};
#ifdef MSL_DEPTH
                if (bound) Backend::SPIRV::BoundForwardedDepth(code);
#else
                (void)bound;
#endif
                return code;
            };
        }};
        program("depth-call", words(build_call_chain), false, t);
        program("depth-combine", words([] { return build_pair_chain(true); }), false, t);
        program("depth-dead", words([] { return build_pair_chain(false); }), false, t);
        std::printf("PROBE out_binding=0 texbuf_binding=1 local_size_x=%u workgroups=1 texels=%u pieces=%u,%u,%u table_format=R32_SFLOAT "
                    "chain_texel=%u chain_arith=%u chain_call=%u\n", kLanes, kTexels, kPieces[0], kPieces[1], kPieces[2],
                    CHAIN_TEXEL, CHAIN_ARITH, CHAIN_CALL);
    } catch (const std::exception& e) {
        std::printf("FAIL: %s\n", e.what());
        return 1;
    }
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
