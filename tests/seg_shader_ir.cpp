// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) Descriptors bound as pieces (RuntimeInfo::segmented, reports/2026-11-14-full-range-design.md section 4) and texel codecs
// (RuntimeInfo::texel_codecs, reports/2026-11-14-texel-formats-design.md section 4) through the real back end, from synthetic IR:
// storage buffer loads, stores and atomics, the global memory fallbacks' searches (single buffers, native candidates and tables,
// written out and in the loop), and texel and image buffer fetches, size queries, reads, writes and atomics. Each program is
// emitted plain (nothing in pieces, no codec) and segmented. The plain modules are what the back end made before the fields
// existed: tests/test_seg_shader.py --base-tree builds this file against an older tree (SEG_SHADER_BASE: one without
// RuntimeInfo::segmented; TEXEL_CODEC_BASE: one without RuntimeInfo::texel_codecs) and compares them byte for byte. The
// segmented ones are checked here: each piece array at its descriptor's binding, every piece reached by a constant index, the
// pieces measured, the accesses in DontInline helpers, and the capabilities and addressing model the plain module's (no
// PhysicalStorageBuffer, no dynamic descriptor indexing). Each texel codec's module is checked for its carrier image types and
// tables, its decode and encode functions are run on the CPU (tests/spirv_run.h) against reference conversions written from the
// Vulkan specification (every input of the 8- and 16-bit formats, a large random set and the rounding boundaries for 32-bit
// ones), and its whole entry point is run over texel buffers held in memory, bound whole and as pieces. spirv-val runs in the
// driver.
//   seg_shader_ir <output folder>    writes plain-*.spv (and, without SEG_SHADER_BASE, seg-*.spv and arm-e.spv; and without
//                                    either base, codec-*.spv, codecseg-*.spv, texel-probe.spv and its probe-*.bin vectors)
#include <algorithm>
#include <array>
#include <cmath>
#include <bit>
#include <tuple>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <spirv/unified1/spirv.hpp>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"

#if !defined(SEG_SHADER_BASE) && !defined(TEXEL_CODEC_BASE)
#define TEXEL_CODECS 1   // (this tree: RuntimeInfo::texel_codecs)
#include "spirv_run.h"
#endif
#if defined(TEXEL_CODECS) && !defined(NULL_SHADER_BASE)
#define NULL_SHADER 1   // (this tree: Profile::emulate_null_descriptors in the back end; NULL_SHADER_BASE: a tree before it)
#endif

using namespace Shader;
namespace {
#ifdef SEG_SHADER_BASE
// (the older tree has no RuntimeInfo::segmented: the lists below are made, and only the plain programs emitted)
struct SegEntry {
    enum class Kind : u8 { Storage, Table, TexBuf, ImgBuf };
    Kind kind;
    u16 desc;
    u8 pieces;
};
#endif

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

/// A program's IR and the pools it lives in, made fresh for every module emitted from it
struct Fixture {
    ObjectPool<IR::Inst> insts{256};
    std::deque<IR::Block> blocks;
    IR::Program program;
    IR::Block& block() { return blocks.emplace_back(insts); }
    void node(IR::Block& b) {
        IR::AbstractSyntaxNode n{};
        n.type = IR::AbstractSyntaxNode::Type::Block;
        n.data.block = &b;
        program.syntax_list.push_back(n);
    }
    void single(IR::Block& b) {   // (a program of one block)
        program.blocks = {&b};
        program.post_order_blocks = {&b};
        node(b);
    }
    void finish() {
        IR::AbstractSyntaxNode ret{};
        ret.type = IR::AbstractSyntaxNode::Type::Return;
        program.syntax_list.push_back(ret);
    }
};

IR::Value append(IR::Block& b, IR::Opcode op, std::initializer_list<IR::Value> args, u32 flags = 0) {
    return IR::Value{&*b.PrependNewInst(b.end(), op, args, flags)};
}

/// (tests/test_msl_depth.py: seg_shader_ir <folder> --msl-depth emits every module with Profile::bound_forwarded_depth, on a tree
/// that has it)
bool msl_depth_mode = false;

/// What vk_shader.cpp make_profile tells the translator (the device's own answers set to this Mac's: MoltenVK on an M4 Max)
Profile renderer_profile() {
    Profile p{};
    p.supported_spirv = 0x00010600;
    p.unified_descriptor_binding = true;
    p.support_descriptor_aliasing = true;
    p.support_int8 = p.support_int16 = p.support_int64 = true;
    p.support_uniform_and_storage_buffer_8bit = p.support_storage_buffer_8bit = true;
    p.support_uniform_and_storage_buffer_16bit = p.support_storage_buffer_16bit = true;
    p.support_vertex_instance_id = false;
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
    p.support_float32_atomic_add = false;
    p.support_derivative_control = true;
    p.support_native_ndc = false;
    p.support_scaled_attributes = false;
    p.support_multi_viewport = true;
    p.support_sampled_image_array_nonuniform_indexing = true;
    p.warp_size_potentially_larger_than_guest = false;
    p.max_subgroup_size = 32;
    p.min_ssbo_alignment = 16;
#if __has_include("shader_recompiler/backend/spirv/msl_depth.h")
    p.bound_forwarded_depth = msl_depth_mode;
#endif
    return p;
}


std::vector<u32> emit(Fixture& f, const Profile& profile, const RuntimeInfo& runtime_info) {
    Backend::Bindings bindings{};
    return Backend::SPIRV::EmitSPIRV(profile, runtime_info, f.program, bindings);
}

void save(const std::string& name, const std::vector<u32>& code) {
    std::ofstream file(out_dir / (name + ".spv"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(code.data()), static_cast<std::streamsize>(code.size() * sizeof(u32)));
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
        std::exit(2);
    }
}

/// A constant buffer descriptor, unless CollectShaderInfoPass found the program reading it already
void add_cbuf(Info& info, u32 index) {
    for (const ConstantBufferDescriptor& desc : info.constant_buffer_descriptors)
        if (desc.index == index) return;
    info.constant_buffer_descriptors.push_back({index, 1});
}

// ---- the programs ----

/// Compute: every storage buffer load, store and atomic on descriptor 0 at a lane's offset (and an immediate one), descriptor
/// 1 (bound whole in every variant) beside it. exchange64: also StorageAtomicExchange64, whose fallback without 64-bit atomics
/// stores a u64 through a u32x2 pointer (invalid SPIR-V before this change too; the renderer always has 64-bit atomics)
void build_storage(Fixture& f, bool exchange64) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 lane{ir.LocalInvocationIdX()};
    const IR::U32 at{ir.ShiftLeftLogical(lane, ir.Imm32(4u))};
    const IR::U32 at3{ir.IAdd(at, ir.Imm32(3u))};
    const IR::U32 at2{ir.IAdd(at, ir.Imm32(2u))};
    const IR::Value d0{ir.Imm32(0u)}, d1{ir.Imm32(1u)};
    using Op = IR::Opcode;
    const IR::Value word{append(b, Op::LoadStorage32, {d0, at})};
    append(b, Op::LoadStorageU8, {d0, at3});
    append(b, Op::LoadStorageS8, {d0, at3});
    append(b, Op::LoadStorageU16, {d0, at2});
    append(b, Op::LoadStorageS16, {d0, at2});
    const IR::Value pair{append(b, Op::LoadStorage64, {d0, at})};
    const IR::Value quad{append(b, Op::LoadStorage128, {d0, at})};
    append(b, Op::WriteStorage32, {d0, ir.Imm32(64u), word});   // (an immediate offset)
    append(b, Op::WriteStorageU8, {d0, at3, word});
    append(b, Op::WriteStorageS8, {d0, at3, word});
    append(b, Op::WriteStorageU16, {d0, at2, word});
    append(b, Op::WriteStorageS16, {d0, at2, word});
    append(b, Op::WriteStorage64, {d0, at, pair});
    append(b, Op::WriteStorage128, {d0, at, quad});
    for (const Op op : {Op::StorageAtomicIAdd32, Op::StorageAtomicSMin32, Op::StorageAtomicUMin32, Op::StorageAtomicSMax32,
                        Op::StorageAtomicUMax32, Op::StorageAtomicInc32, Op::StorageAtomicDec32, Op::StorageAtomicAnd32,
                        Op::StorageAtomicOr32, Op::StorageAtomicXor32, Op::StorageAtomicExchange32})
        append(b, op, {d0, at, word});
    append(b, Op::StorageAtomicCompareExchange32, {d0, at, word, ir.Imm32(7u)});
    for (const Op op : {Op::StorageAtomicIAdd64, Op::StorageAtomicSMin64, Op::StorageAtomicUMin64, Op::StorageAtomicSMax64,
                        Op::StorageAtomicUMax64, Op::StorageAtomicAnd64, Op::StorageAtomicOr64, Op::StorageAtomicXor64})
        append(b, op, {d0, at, ir.Imm64(u64{5})});
    if (exchange64) append(b, Op::StorageAtomicExchange64, {d0, at, ir.Imm64(u64{5})});
    append(b, Op::StorageAtomicIAdd32x2, {d0, at, pair});
    append(b, Op::StorageAtomicExchange32x2, {d0, at, pair});
    append(b, Op::StorageAtomicAddF32, {d0, at, ir.Imm32(1.0f)});
    const IR::Value floats{ir.CompositeConstruct(ir.Imm32(1.0f), ir.Imm32(2.0f))};
    append(b, Op::StorageAtomicAddF32x2, {d0, at, floats});
    append(b, Op::StorageAtomicMinF32x2, {d0, at, floats});
    append(b, Op::StorageAtomicMaxF32x2, {d0, at, floats});
    append(b, Op::WriteStorage32, {d1, at, append(b, Op::LoadStorage32, {d1, at})});
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, true});
}

/// A fragment stage's storage buffer read and write (a graphics stage: no page table, no PhysicalStorageBuffer)
void build_fragment(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Fragment;
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 at{ir.ShiftLeftLogical(IR::U32{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))}, ir.Imm32(2u))};
    const IR::Value d0{ir.Imm32(0u)};
    append(b, IR::Opcode::WriteStorage32, {d0, ir.IAdd(at, ir.Imm32(4u)), append(b, IR::Opcode::LoadStorage32, {d0, at})});
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Fragment, {1, 1, 1}};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
}

/// Compute: global accesses no storage buffer was tracked to, searched in descriptor 0 (c3+0x10, a native candidate when
/// native_global_bounds) and descriptor 1, a table of four entries at c0+0x40
void build_global(Fixture& f, bool native_bounds) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U64 base{ir.PackUint2x32(ir.CompositeConstruct(ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x80u)),
                                                              ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x84u))))};
    const IR::U64 address{ir.IAdd(base, ir.UConvert(64, IR::U32{ir.ShiftLeftLogical(ir.LocalInvocationIdX(), ir.Imm32(4u))}))};
    const IR::U32 word{ir.LoadGlobal32(address)};
    const IR::Value pair{ir.LoadGlobal64(address)};
    const IR::Value quad{ir.LoadGlobal128(address)};
    ir.WriteGlobal32(address, word);
    ir.WriteGlobal64(address, pair);
    ir.WriteGlobal128(address, quad);
    ir.WriteGlobalU8(address, word);
    (void)ir.GlobalAtomicIAdd(address, word);
    (void)ir.GlobalAtomicCompareExchange(address, word, ir.Imm32(3u));
    (void)ir.GlobalAtomicF32Add(address, ir.Imm32(1.0f));
    ir.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);   // (c3 the program reads; c0 the table's, read by the back end alone)
    add_cbuf(f.program.info, 3);
    f.program.info.used_constant_buffer_types |= IR::Type::U32 | IR::Type::U32x2;
    f.program.info.storage_buffers_descriptors.push_back({3, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x40, 4, true});
    f.program.info.native_global_bounds = native_bounds;
}

/// Compute: a uniform texel buffer's fetch and size, a storage texel buffer's read, write and atomics
void build_texel(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 texel{ir.IAdd(ir.LocalInvocationIdX(), IR::U32{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))})};
    IR::TextureInstInfo texbuf{};
    texbuf.type.Assign(TextureType::Buffer);
    IR::TextureInstInfo imgbuf{};
    imgbuf.type.Assign(TextureType::Buffer);
    imgbuf.image_format.Assign(ImageFormat::R32_UINT);
    const IR::Value zero{ir.Imm32(0u)};
    using Op = IR::Opcode;
    const IR::Value fetched{append(b, Op::ImageFetch, {zero, texel, IR::Value{}, zero, IR::Value{}}, texbuf.raw)};
    const IR::Value size{append(b, Op::ImageQueryDimensions, {zero, zero, IR::Value{true}}, texbuf.raw)};
    const IR::Value read{append(b, Op::ImageRead, {zero, texel}, imgbuf.raw)};
    IR::IREmitter mid{b};
    const IR::Value color{mid.CompositeConstruct(mid.CompositeExtract(read, 0), mid.BitCast<IR::U32>(IR::F32{mid.CompositeExtract(fetched, 1)}),
                                                 mid.CompositeExtract(size, 0), mid.Imm32(1u))};
    append(b, Op::ImageWrite, {zero, texel, color}, imgbuf.raw);
    append(b, Op::ImageAtomicIAdd32, {zero, texel, mid.Imm32(1u)}, imgbuf.raw);
    append(b, Op::ImageAtomicExchange32, {zero, texel, mid.Imm32(2u)}, imgbuf.raw);
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.texture_buffer_descriptors.push_back({.has_secondary = false, .cbuf_index = 0, .cbuf_offset = 0x80,
                                                         .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
                                                         .secondary_shift_left = 0, .count = 1, .size_shift = 0});
    f.program.info.image_buffer_descriptors.push_back({.format = ImageFormat::R32_UINT, .is_written = true, .is_read = true,
                                                       .is_integer = true, .cbuf_index = 0, .cbuf_offset = 0x88, .count = 1,
                                                       .size_shift = 2});
    f.program.info.uses_image_buffers = true;
}

/// (the GPU probe's arm E, reports/SegmentProbe-files) Compute, 64 lanes: w = workgroup * 64 + lane; c0 word 0: words, word 1:
/// mode. Mode 0: out[w] = segmented[w]; mode 1: segmented[w] = out[w]; for w < words. Descriptor 0 the segmented buffer,
/// 1 the output, each read and written as 32-bit words. (The probe pins this module's SHA-256: change it only with SegProbe)
void build_arm_e(Fixture& f) {
    IR::Block& entry{f.block()};
    IR::Block& copy_out{f.block()};
    IR::Block& middle{f.block()};
    IR::Block& copy_in{f.block()};
    IR::Block& end{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.program.blocks = {&entry, &copy_out, &middle, &copy_in, &end};
    f.program.post_order_blocks = {&end, &copy_in, &middle, &copy_out, &entry};
    IR::IREmitter ir{entry};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    const IR::U32 words{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0u))};
    const IR::U32 mode{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(4u))};
    const IR::U1 inside{ir.ILessThan(w, words, false)};
    const IR::U1 out_cond{ir.ConditionRef(ir.LogicalAnd(inside, ir.IEqual(mode, ir.Imm32(0u))))};
    const IR::U1 in_cond{ir.ConditionRef(ir.LogicalAnd(inside, ir.IEqual(mode, ir.Imm32(1u))))};
    const IR::U32 at{ir.ShiftLeftLogical(w, ir.Imm32(2u))};
    entry.AddBranch(&copy_out);
    entry.AddBranch(&middle);
    copy_out.AddBranch(&middle);
    middle.AddBranch(&copy_in);
    middle.AddBranch(&end);
    copy_in.AddBranch(&end);
    const IR::Value seg{ir.Imm32(0u)}, out{ir.Imm32(1u)};
    append(copy_out, IR::Opcode::WriteStorage32, {out, at, append(copy_out, IR::Opcode::LoadStorage32, {seg, at})});
    append(copy_in, IR::Opcode::WriteStorage32, {seg, at, append(copy_in, IR::Opcode::LoadStorage32, {out, at})});
    f.node(entry);
    IR::AbstractSyntaxNode n{};
    n.type = IR::AbstractSyntaxNode::Type::If;
    n.data.if_node = {out_cond, &copy_out, &middle};
    f.program.syntax_list.push_back(n);
    f.node(copy_out);
    n = {};
    n.type = IR::AbstractSyntaxNode::Type::EndIf;
    n.data.end_if.merge = &middle;
    f.program.syntax_list.push_back(n);
    f.node(middle);
    n = {};
    n.type = IR::AbstractSyntaxNode::Type::If;
    n.data.if_node = {in_cond, &copy_in, &end};
    f.program.syntax_list.push_back(n);
    f.node(copy_in);
    n = {};
    n.type = IR::AbstractSyntaxNode::Type::EndIf;
    n.data.end_if.merge = &end;
    f.program.syntax_list.push_back(n);
    f.node(end);
    IR::IREmitter tail{end};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, true});
}

/// (texel codecs) Compute, 64 lanes, w = workgroup * 64 + lane: texel w of texture buffer 0 fetched, texel w of image buffer 0 read
/// (untyped) and texture buffer 0's size, to storage buffer 0, 48 bytes a lane (words 0-3 the fetch's bits, 4-7 the read, 8 the
/// size); then texel w of image buffer `written` written (untyped) with storage buffer 1's 16 bytes at 16w. written 1: a second image
/// buffer, only written (the codec modules); written 0: image buffer 0, read and then written (the GPU probe's module). Bindings:
/// storage buffer 0 at 0, 1 at 1, the texture buffer at 2, the image buffers from 3
void build_texel_codec(Fixture& f, u32 written) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    IR::TextureInstInfo texbuf{};
    texbuf.type.Assign(TextureType::Buffer);
    IR::TextureInstInfo read{};
    read.type.Assign(TextureType::Buffer);
    read.image_format.Assign(ImageFormat::Typeless);
    IR::TextureInstInfo write{read};
    write.descriptor_index.Assign(written);
    const IR::Value zero{ir.Imm32(0u)};
    using Op = IR::Opcode;
    const IR::Value fetched{append(b, Op::ImageFetch, {zero, w, IR::Value{}, zero, IR::Value{}}, texbuf.raw)};
    const IR::Value size{append(b, Op::ImageQueryDimensions, {zero, zero, IR::Value{true}}, texbuf.raw)};
    const IR::Value got{append(b, Op::ImageRead, {zero, w}, read.raw)};
    const IR::U32 out{ir.IMul(w, ir.Imm32(48u))};
    const IR::Value fetched_bits{ir.CompositeConstruct(ir.BitCast<IR::U32>(IR::F32{ir.CompositeExtract(fetched, 0)}),
                                                       ir.BitCast<IR::U32>(IR::F32{ir.CompositeExtract(fetched, 1)}),
                                                       ir.BitCast<IR::U32>(IR::F32{ir.CompositeExtract(fetched, 2)}),
                                                       ir.BitCast<IR::U32>(IR::F32{ir.CompositeExtract(fetched, 3)}))};
    append(b, Op::WriteStorage128, {zero, out, fetched_bits});
    append(b, Op::WriteStorage128, {zero, ir.IAdd(out, ir.Imm32(16u)), got});
    append(b, Op::WriteStorage32, {zero, ir.IAdd(out, ir.Imm32(32u)), ir.CompositeExtract(size, 0)});
    const IR::Value color{append(b, Op::LoadStorage128, {ir.Imm32(1u), ir.ShiftLeftLogical(w, ir.Imm32(4u))})};
    append(b, Op::ImageWrite, {zero, w, color}, write.raw);
    ir.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, false});
    f.program.info.texture_buffer_descriptors.push_back({.has_secondary = false, .cbuf_index = 0, .cbuf_offset = 0x80,
                                                         .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
                                                         .secondary_shift_left = 0, .count = 1, .size_shift = 0});
    f.program.info.image_buffer_descriptors.push_back({.format = ImageFormat::Typeless, .is_written = written == 0, .is_read = true,
                                                       .is_integer = false, .cbuf_index = 0, .cbuf_offset = 0x88, .count = 1,
                                                       .size_shift = 0});
    if (written == 1)
        f.program.info.image_buffer_descriptors.push_back({.format = ImageFormat::Typeless, .is_written = true, .is_read = false,
                                                           .is_integer = false, .cbuf_index = 0, .cbuf_offset = 0x90, .count = 1,
                                                           .size_shift = 0});
    f.program.info.uses_image_buffers = true;
}

#ifndef SEG_SHADER_BASE
// ---- the checks of a segmented module against its plain one ----

struct Inst {
    spv::Op op;
    std::vector<u32> words;
};

struct Module {
    std::vector<Inst> insts;
    std::set<u32> capabilities;
    u32 addressing{};
    u32 entry{};
    std::map<u32, u32> constants;              // (32-bit integer constants)
    std::map<u32, std::pair<u32, u32>> pointers;   // (pointer type: storage class, pointee)
    std::map<u32, std::pair<u32, u32>> arrays;     // (array type: element, length constant)
    std::map<u32, u32> variable_types;         // (variable: its pointer type)
    std::map<u32, u32> bindings;               // (variable: its binding)
    std::map<u32, u32> function_of;            // (instruction index: the function it is in)
    std::map<u32, u32> controls;               // (function: its function control)
    std::map<u32, std::string> names;
    // (NullShader's checks)
    std::map<u32, u32> storage_classes;        // (variable: its storage class)
    std::map<u32, std::vector<u32>> structs;   // (struct type: its members)
    std::map<u32, u32> runtime_arrays;         // (runtime array type: element)
    std::map<u32, u32> strides;                // (array type: ArrayStride)
    std::map<std::pair<u32, u32>, u32> member_offsets;
    std::map<std::pair<u32, u32>, std::string> member_names;
    std::map<u32, u32> constant_types;         // (constant: its type)
    std::map<u32, std::pair<u32, u32>> ints;   // (int type: width, signedness)
    std::map<u32, size_t> defined_at;          // (result id: its instruction's index; typed results only)
};

/// Whether op's words start with a result type and a result id (the ops these checks follow)
bool typed_result(spv::Op op) {
    switch (op) {
    case spv::Op::OpAccessChain: case spv::Op::OpLoad: case spv::Op::OpSelect: case spv::Op::OpULessThan:
    case spv::Op::OpULessThanEqual: case spv::Op::OpArrayLength: case spv::Op::OpShiftLeftLogical:
    case spv::Op::OpShiftRightLogical: case spv::Op::OpBitwiseAnd: case spv::Op::OpINotEqual: case spv::Op::OpFunctionCall:
    case spv::Op::OpIAdd: case spv::Op::OpLogicalAnd: case spv::Op::OpVariable: case spv::Op::OpConstant:
    case spv::Op::OpConstantNull: case spv::Op::OpImageQuerySize:
        return true;
    default:
        return false;
    }
}

Module parse(const std::vector<u32>& code) {
    Module m;
    u32 function{};
    for (size_t at = 5; at < code.size();) {
        const u32 count{code[at] >> 16};
        if (count == 0 || at + count > code.size()) throw std::runtime_error("bad SPIR-V");
        Inst inst{static_cast<spv::Op>(code[at] & 0xffff), std::vector<u32>(code.begin() + at + 1, code.begin() + at + count)};
        const auto& w{inst.words};
        switch (inst.op) {
        case spv::Op::OpCapability: m.capabilities.insert(w[0]); break;
        case spv::Op::OpMemoryModel: m.addressing = w[0]; break;
        case spv::Op::OpEntryPoint: m.entry = w[1]; break;
        case spv::Op::OpConstant:
            m.constants[w[1]] = w[2];
            m.constant_types[w[1]] = w[0];
            break;
        case spv::Op::OpTypePointer: m.pointers[w[0]] = {w[1], w[2]}; break;
        case spv::Op::OpTypeArray: m.arrays[w[0]] = {w[1], w[2]}; break;
        case spv::Op::OpTypeRuntimeArray: m.runtime_arrays[w[0]] = w[1]; break;
        case spv::Op::OpTypeStruct: m.structs[w[0]] = std::vector<u32>(w.begin() + 1, w.end()); break;
        case spv::Op::OpTypeInt: m.ints[w[0]] = {w[1], w[2]}; break;
        case spv::Op::OpVariable:
            m.variable_types[w[1]] = w[0];
            m.storage_classes[w[1]] = w[2];
            break;
        case spv::Op::OpDecorate:
            if (w[1] == static_cast<u32>(spv::DecorationBinding)) m.bindings[w[0]] = w[2];
            if (w[1] == static_cast<u32>(spv::DecorationArrayStride)) m.strides[w[0]] = w[2];
            break;
        case spv::Op::OpMemberDecorate:
            if (w[2] == static_cast<u32>(spv::DecorationOffset)) m.member_offsets[{w[0], w[1]}] = w[3];
            break;
        case spv::Op::OpMemberName: m.member_names[{w[0], w[1]}] = reinterpret_cast<const char*>(w.data() + 2); break;
        case spv::Op::OpName: m.names[w[0]] = reinterpret_cast<const char*>(w.data() + 1); break;
        case spv::Op::OpFunction:
            function = w[1];
            m.controls[function] = w[2];
            break;
        case spv::Op::OpFunctionEnd: function = 0; break;
        default: break;
        }
        if (typed_result(inst.op) && w.size() >= 2) m.defined_at[w[1]] = m.insts.size();
        m.function_of[static_cast<u32>(m.insts.size())] = function;
        m.insts.push_back(std::move(inst));
        at += count;
    }
    return m;
}

/// A descriptor bound as pieces: its binding, the plain module's element count there (1 for a single descriptor), the pieces
/// array's, and how its pieces are measured
struct Expect {
    u32 binding;
    u32 plain_count;
    u32 seg_count;
    bool image;
};

std::set<u32> variables_at(const Module& m, u32 binding) {
    std::set<u32> out;
    for (const auto& [variable, b] : m.bindings)
        if (b == binding && m.variable_types.contains(variable)) out.insert(variable);
    return out;
}

u32 array_length(const Module& m, u32 variable) {   // (0: not an array)
    const auto pointer{m.pointers.find(m.variable_types.at(variable))};
    if (pointer == m.pointers.end()) return 0;
    const auto array{m.arrays.find(pointer->second.second)};
    return array == m.arrays.end() ? 0 : m.constants.at(array->second.second);
}

void check(const std::string& name, const std::vector<u32>& plain_code, const std::vector<u32>& seg_code,
           const std::vector<Expect>& expects, bool dynamic_pieces, bool helpers_from_main) {
    const Module plain{parse(plain_code)}, seg{parse(seg_code)};
    if (plain.capabilities != seg.capabilities) fail(name, "capabilities differ from the plain module's");
    if (plain.addressing != seg.addressing) fail(name, "addressing model differs from the plain module's");
    std::set<u32> plain_bindings, seg_bindings;
    for (const auto& [v, b] : plain.bindings) plain_bindings.insert(b);
    for (const auto& [v, b] : seg.bindings) seg_bindings.insert(b);
    if (plain_bindings != seg_bindings) fail(name, "binding numbers differ from the plain module's");
    const bool psb{seg.capabilities.contains(static_cast<u32>(spv::CapabilityPhysicalStorageBufferAddresses))};
    size_t helpers{};
    for (const auto& [function, title] : seg.names)
        if (title.rfind("seg_", 0) == 0) {
            ++helpers;
            if (seg.controls.at(function) != static_cast<u32>(spv::FunctionControlDontInlineMask))
                fail(name, title + " is not DontInline");
        }
    if (helpers_from_main && helpers == 0) fail(name, "no segmented helper");
    for (const Expect& e : expects) {
        const std::set<u32> plain_vars{variables_at(plain, e.binding)}, seg_vars{variables_at(seg, e.binding)};
        if (plain_vars.empty() || plain_vars.size() != seg_vars.size()) fail(name, "binding " + std::to_string(e.binding) + "'s variables");
        for (const u32 v : plain_vars)
            if (std::max(array_length(plain, v), 1u) != e.plain_count) fail(name, "plain binding " + std::to_string(e.binding) + " is an array");
        std::set<u32> reached;
        size_t measured{}, dynamic{}, from_main{};
        std::set<u32> loaded;   // (images loaded from a piece)
        std::set<u32> chains;   // (access chains into the pieces)
        for (const u32 v : seg_vars) {
            if (array_length(seg, v) != e.seg_count)
                fail(name, "binding " + std::to_string(e.binding) + " is not an array of " + std::to_string(e.seg_count));
        }
        for (size_t i = 0; i < seg.insts.size(); ++i) {
            const Inst& inst{seg.insts[i]};
            if (inst.op == spv::Op::OpAccessChain && inst.words.size() >= 4 && seg_vars.contains(inst.words[2])) {
                chains.insert(inst.words[1]);
                const auto constant{seg.constants.find(inst.words[3])};
                if (constant == seg.constants.end()) ++dynamic;
                else if (constant->second >= e.seg_count) fail(name, "a piece index past the array");
                else reached.insert(constant->second);
                if (seg.function_of.at(static_cast<u32>(i)) == seg.entry) ++from_main;
            }
        }
        for (const Inst& inst : seg.insts) {
            if (inst.op == spv::Op::OpLoad && inst.words.size() >= 3 && chains.contains(inst.words[2])) loaded.insert(inst.words[1]);
            if (!e.image && inst.op == spv::Op::OpArrayLength && chains.contains(inst.words[2])) ++measured;
            if (e.image && inst.op == spv::Op::OpImageQuerySize && loaded.contains(inst.words[2])) ++measured;
        }
        if (dynamic && !dynamic_pieces) fail(name, "a piece indexed dynamically");
        if (!dynamic_pieces && reached.size() != e.seg_count) fail(name, "not every piece reached by a constant index");
        if (measured == 0) fail(name, "the pieces are not measured");
        if (helpers_from_main && from_main && !e.image) fail(name, "main reaches a storage piece itself, not through its helper");
        std::printf("%s binding %u: %u -> %u descriptors, %zu of them by constant index, %zu dynamic, %zu measured, psb=%d\n",
                    name.c_str(), e.binding, e.plain_count, e.seg_count, reached.size(), dynamic, measured, psb ? 1 : 0);
    }
    std::printf("%s: %zu helpers, capabilities and addressing as plain\n", name.c_str(), helpers);
}
#endif

/// One program, plain and with its descriptors in pieces
void run_case(const std::string& name, const std::function<void(Fixture&)>& build, const Profile& profile,
              [[maybe_unused]] const std::vector<SegEntry>* segmented = nullptr,
              [[maybe_unused]] const std::vector<std::pair<u32, std::pair<u32, u32>>>& expect = {}, [[maybe_unused]] bool image = false,
              [[maybe_unused]] bool dynamic_pieces = false, [[maybe_unused]] bool helpers_from_main = true) {
    std::vector<u32> plain;
    {
        Fixture f;
        build(f);
        plain = emit(f, profile, {});
        save("plain-" + name, plain);
    }
#ifndef SEG_SHADER_BASE
    if (!segmented) return;
    RuntimeInfo rt{};
    rt.segmented = *segmented;
    Fixture f;
    build(f);
    const std::vector<u32> seg{emit(f, profile, rt)};
    save("seg-" + name, seg);
    std::vector<Expect> expects;
    for (const auto& [binding, counts] : expect) expects.push_back({binding, counts.first, counts.second, image});
    check(name, plain, seg, expects, dynamic_pieces, helpers_from_main);
    {   // (and the same again: the helpers come out the same, in the same order)
        Fixture again;
        build(again);
        if (emit(again, profile, rt) != seg) fail(name, "a second emission differs");
    }
#endif
}

#ifdef TEXEL_CODECS
// ---- texel codecs (RuntimeInfo::texel_codecs): the modules' structure, and their functions and entry points run on the CPU ----

using spirv_run::Val;

u32 float_bits(float f) {
    u32 u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}
float bits_float(u32 u) {
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}

// The reference conversions, written from the Vulkan specification's text (Fixed-Point Data Conversions, Conversion to RGBA, the
// formats' bit layouts) and nothing of the back end's: a b-bit unsigned normalized code c reads c / (2^b - 1), one IEEE float
// division; an 8-bit signed one max(c / 127, -1); a float written is clamped to [0, 1] ([-1, 1]) and times 2^b - 1 (exact in a
// double), rounded to the nearest integer, halfway to the even one (std::nearbyint), NaN 0
u32 ref_unorm(u32 code, u32 bits) {
    return float_bits(static_cast<float>(code) / static_cast<float>((1u << bits) - 1));
}
u32 ref_snorm8(u32 code) {
    const int s{static_cast<int>(static_cast<std::int8_t>(static_cast<std::uint8_t>(code)))};
    return float_bits(std::max(static_cast<float>(s) / 127.0f, -1.0f));
}
u32 ref_quantize(u32 value, u32 bits) {
    const float f{bits_float(value)};
    if (std::isnan(f)) return 0;
    return static_cast<u32>(std::nearbyint(std::clamp(static_cast<double>(f), 0.0, 1.0) * static_cast<double>((1u << bits) - 1)));
}
u32 ref_snorm8_encode(u32 value) {
    const float f{bits_float(value)};
    if (std::isnan(f)) return 0;
    return static_cast<u32>(static_cast<int>(std::nearbyint(std::clamp(static_cast<double>(f), -1.0, 1.0) * 127.0))) & 0xffu;
}
u32 sign_extend8(u32 code) {
    return static_cast<u32>(static_cast<int>(static_cast<std::int8_t>(static_cast<std::uint8_t>(code))));
}
/// A 16-bit packed format's fields from bit 0 up: (component, r g b a as 0 1 2 3; its bits), from VkFormat's layouts
std::vector<std::pair<int, u32>> packed_fields(TexelCodec codec) {
    switch (codec) {
    case TexelCodec::R5G6B5: return {{2, 5}, {1, 6}, {0, 5}};             // (R5G6B5_UNORM_PACK16: R 15..11, G 10..5, B 4..0)
    case TexelCodec::B5G6R5: return {{0, 5}, {1, 6}, {2, 5}};             // (B 15..11, G 10..5, R 4..0)
    case TexelCodec::A1R5G5B5: return {{2, 5}, {1, 5}, {0, 5}, {3, 1}};   // (A 15, R 14..10, G 9..5, B 4..0)
    case TexelCodec::B5G5R5A1: return {{3, 1}, {0, 5}, {1, 5}, {2, 5}};   // (B 15..11, G 10..6, R 5..1, A 0)
    case TexelCodec::A4B4G4R4: return {{0, 4}, {1, 4}, {2, 4}, {3, 4}};   // (A 15..12, B 11..8, G 7..4, R 3..0)
    default: return {};
    }
}
/// What a view of the format reads for these elements: the components' bits, a missing alpha 1.0 (an integer format's 1)
std::array<u32, 4> ref_decode(TexelCodec codec, const std::array<u32, 3>& e) {
    const u32 one{float_bits(1.0f)};
    switch (codec) {
    case TexelCodec::Rgb32Float: return {e[0], e[1], e[2], one};
    case TexelCodec::Rgb8Unorm: return {ref_unorm(e[0], 8), ref_unorm(e[1], 8), ref_unorm(e[2], 8), one};
    case TexelCodec::Rgb8Snorm: return {ref_snorm8(e[0]), ref_snorm8(e[1]), ref_snorm8(e[2]), one};
    case TexelCodec::Rgb8Uint: return {e[0], e[1], e[2], 1};
    case TexelCodec::Rgb8Sint: return {sign_extend8(e[0]), sign_extend8(e[1]), sign_extend8(e[2]), 1};
    default: {
        std::array<u32, 4> c{0, 0, 0, one};
        u32 at{};
        for (const auto& [component, bits] : packed_fields(codec)) {
            c[component] = ref_unorm((e[0] >> at) & ((1u << bits) - 1), bits);
            at += bits;
        }
        return c;
    }
    }
}
/// What a view of the format writes for these components' bits: the elements (one for a packed format)
std::array<u32, 3> ref_encode(TexelCodec codec, const std::array<u32, 4>& c) {
    switch (codec) {
    case TexelCodec::Rgb32Float: return {c[0], c[1], c[2]};
    case TexelCodec::Rgb8Unorm: return {ref_quantize(c[0], 8), ref_quantize(c[1], 8), ref_quantize(c[2], 8)};
    case TexelCodec::Rgb8Snorm: return {ref_snorm8_encode(c[0]), ref_snorm8_encode(c[1]), ref_snorm8_encode(c[2])};
    case TexelCodec::Rgb8Uint:
    case TexelCodec::Rgb8Sint: return {c[0] & 0xffu, c[1] & 0xffu, c[2] & 0xffu};
    default: {
        u32 word{}, at{};
        for (const auto& [component, bits] : packed_fields(codec)) {
            word |= ref_quantize(c[component], bits) << at;
            at += bits;
        }
        return {word, 0, 0};
    }
    }
}
u32 element_max(TexelCodec codec) {
    const u32 bytes{TexelCarrierBytes(codec)};
    return bytes == 4 ? 0xffffffffu : (1u << (8 * bytes)) - 1;
}

/// Float bits a write is tried with: zeros, ones, infinities, NaNs with payloads, denormals, the largest and the neighbours of
/// 1.0, and every rounding boundary of 1, 15, 31, 63, 127 and 255 steps ((k + 1/2) / steps) with the four floats either side,
/// positive and negative
std::vector<u32> write_values() {
    std::vector<u32> v{0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x3f000000, 0xbf000000, 0x7f800000, 0xff800000, 0x7fc00000,
                       0xffc00000, 0x7f800001, 0xff800001, 0x7fffffff, 0xffffffff, 0x00000001, 0x80000001, 0x007fffff, 0x807fffff,
                       0x00800000, 0x80800000, 0x3f7fffff, 0x3f800001, 0xbf7fffff, 0xbf800001, 0x7f7fffff, 0xff7fffff, 0x3b800000,
                       0x3b808081, 0x3c010204, 0x40000000, 0xc0000000, 0x00000080, 0x000000ff, 0x0000ff00, 0x12345678, 0x87654321};
    for (const u32 steps : {1u, 15u, 31u, 63u, 127u, 255u}) {
        for (u32 k = 0; k < steps; ++k) {
            const float middle{static_cast<float>((k + 0.5) / steps)};
            float x{middle};
            for (int i = 0; i < 4; ++i) x = std::nextafter(x, 0.0f);
            for (int i = 0; i < 9; ++i, x = std::nextafter(x, 2.0f)) {
                v.push_back(float_bits(x));
                v.push_back(float_bits(-x));
            }
        }
    }
    return v;
}

/// Every decode and encode of codec's module run on the CPU against the reference: decode on every input of the 8- and 16-bit
/// formats (each of the 2^24 texels of the 3 x 8-bit ones, each 16-bit word) and, for the 32-bit one, every combination of the
/// specials and a large random set; the bits above an element's width ignored; encode on the specials and boundaries in every
/// component, a large random set over all float bits and one in [0, 1] and [-1, 0]; and every code decoded and encoded again
/// itself (but the 8-bit signed -128, which reads -1.0 and writes -127)
void test_codec_functions(const std::string& name, const std::vector<u32>& code, TexelCodec codec) {
    spirv_run::Machine m{code};
    const std::string suffix{TexelCodecName(codec)};
    const u32 decode{m.FunctionNamed("texel_decode_" + suffix)};
    const u32 encode{m.FunctionNamed("texel_encode_" + suffix)};
    if (!decode || !encode) {
        fail(name, "no texel_decode_" + suffix + " or texel_encode_" + suffix);
        return;
    }
    const u32 k{TexelCarrierElements(codec)};
    const u32 top{element_max(codec)};
    size_t decodes{}, encodes{}, wrong{};
    const auto report{[&](const char* what, const std::array<u32, 4>& in, const std::array<u32, 4>& got, const std::array<u32, 4>& want) {
        if (wrong++ < 10)
            std::printf("  %s %s of %08x %08x %08x %08x: %08x %08x %08x %08x, not %08x %08x %08x %08x\n", name.c_str(), what, in[0], in[1],
                        in[2], in[3], got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
    }};
    std::vector<Val> elements(k);
    const auto decoded{[&](const std::array<u32, 3>& e) {
        for (u32 j = 0; j < k; ++j) elements[j].w[0] = e[j];
        ++decodes;
        return m.Call(decode, elements).w;
    }};
    std::vector<Val> color(1);
    const auto encoded{[&](const std::array<u32, 4>& c) {
        color[0].w = c;
        ++encodes;
        const Val v{m.Call(encode, color)};
        return k == 1 ? std::array<u32, 3>{v.w[0], 0, 0} : std::array<u32, 3>{v.w[0], v.w[1], v.w[2]};
    }};
    const auto check_decode{[&](const std::array<u32, 3>& e) {
        const std::array<u32, 4> got{decoded(e)}, want{ref_decode(codec, e)};
        if (got != want) report("decode", {e[0], e[1], e[2], 0}, got, want);
    }};
    const auto check_encode{[&](const std::array<u32, 4>& c) {
        const std::array<u32, 3> got{encoded(c)}, want{ref_encode(codec, c)};
        if (got != want) report("encode", c, {got[0], got[1], got[2], 0}, {want[0], want[1], want[2], 0});
    }};
    std::mt19937 rng{0x7e7ec0deu + static_cast<u32>(codec)};
    const std::vector<u32> specials{write_values()};
    if (k == 1) {
        for (u32 word = 0; word <= 0xffff; ++word) check_decode({word, 0, 0});
    } else if (codec != TexelCodec::Rgb32Float) {
        for (u32 t = 0; t < (1u << 24); ++t) check_decode({t & 0xff, (t >> 8) & 0xff, t >> 16});
    } else {
        for (size_t a = 0; a < 36; ++a)
            for (size_t b = 0; b < 36; ++b)
                for (size_t c = 0; c < 36; ++c) check_decode({specials[a], specials[b], specials[c]});
        for (u32 i = 0; i < (1u << 18); ++i) check_decode({static_cast<u32>(rng()), static_cast<u32>(rng()), static_cast<u32>(rng())});
    }
    if (top != 0xffffffffu) {
        for (u32 i = 0; i < 4096; ++i) {
            std::array<u32, 3> e{}, high{};
            for (u32 j = 0; j < 3; ++j) e[j] = static_cast<u32>(rng()) & top, high[j] = e[j] | (static_cast<u32>(rng()) & ~top);
            if (decoded(high) != decoded(e)) report("decode (bits above the element)", {high[0], high[1], high[2], 0}, decoded(high), decoded(e));
        }
    }
    const auto pick{[&] { return specials[static_cast<u32>(rng()) % specials.size()]; }};
    for (const u32 value : specials) {
        for (u32 p = 0; p < 4; ++p) {
            std::array<u32, 4> c{pick(), pick(), pick(), pick()};
            c[p] = value;
            check_encode(c);
        }
    }
    const auto random_in{[&](u32 low, u32 high) { return low + static_cast<u32>(rng()) % (high - low + 1); }};
    for (u32 i = 0; i < (1u << 18); ++i)
        check_encode({static_cast<u32>(rng()), static_cast<u32>(rng()), static_cast<u32>(rng()), static_cast<u32>(rng())});
    for (u32 i = 0; i < (1u << 18); ++i)
        check_encode({random_in(0, 0x3f800000), random_in(0, 0x3f800000), random_in(0, 0x3f800000), random_in(0, 0x3f800000)});
    for (u32 i = 0; i < (1u << 16); ++i)
        check_encode({random_in(0x80000000, 0xbf800000), random_in(0x80000000, 0xbf800000), random_in(0x80000000, 0xbf800000),
                      random_in(0x80000000, 0xbf800000)});
    size_t round_trips{};
    const auto round_trip{[&](const std::array<u32, 3>& e) {
        const std::array<u32, 4> c{decoded(e)};
        const std::array<u32, 3> again{encoded(c)};
        std::array<u32, 3> want{e};
        if (codec == TexelCodec::Rgb8Snorm)
            for (u32& x : want) x = x == 0x80 ? 0x81 : x;
        ++round_trips;
        if (again != want) report("round trip", {e[0], e[1], e[2], 0}, {again[0], again[1], again[2], 0}, {want[0], want[1], want[2], 0});
    }};
    if (k == 1) {
        for (u32 word = 0; word <= 0xffff; ++word) round_trip({word, 0, 0});
    } else if (codec != TexelCodec::Rgb32Float) {
        for (u32 c = 0; c < 256; ++c) round_trip({c, (c + 85) & 0xff, (c + 170) & 0xff});
    } else {
        for (u32 i = 0; i < (1u << 16); ++i) round_trip({static_cast<u32>(rng()), static_cast<u32>(rng()), static_cast<u32>(rng())});
    }
    std::printf("%s functions: %zu decodes, %zu encodes, %zu round trips, %zu instructions run on the CPU: %s\n", name.c_str(), decodes,
                encodes, round_trips, m.steps, wrong ? "DIFFER from the reference" : "all bit-exact against the reference");
    if (wrong) fail(name, std::to_string(wrong) + " codec results differ from the reference");
}

/// Elements split into pieces: cuts at about equal steps, each moved one element on, so that a texel of 3 elements lies across a
/// cut; of four pieces or more the second is empty (its OpImageQuerySize 0: passed over)
std::vector<std::vector<u32>> split(const std::vector<u32>& elements, u32 pieces) {
    std::vector<std::vector<u32>> out(pieces);
    size_t at{};
    for (u32 j = 0; j < pieces; ++j) {
        size_t end{j + 1 == pieces ? elements.size() : std::min(elements.size(), elements.size() * (j + 1) / pieces + 1)};
        if (pieces >= 4 && j == 1) end = at;
        out[j].assign(elements.begin() + static_cast<std::ptrdiff_t>(at), elements.begin() + static_cast<std::ptrdiff_t>(end));
        at = end;
    }
    return out;
}

/// A storage texel buffer's or texture buffer's view (pieces 0: bound whole) in the machine at binding
void bind_view(spirv_run::Machine& m, u32 binding, const std::vector<u32>& elements, u32 max, u32 pieces) {
    if (!pieces) {
        m.texels[{binding, 0}] = {elements, max};
        return;
    }
    const std::vector<std::vector<u32>> parts{split(elements, pieces)};
    for (u32 j = 0; j < pieces; ++j) m.texels[{binding, j}] = {parts[j], max};
}
std::vector<u32> view_elements(spirv_run::Machine& m, u32 binding, u32 pieces, size_t* bad_writes, size_t* reads_past) {
    std::vector<u32> out;
    for (u32 j = 0; j < std::max(pieces, 1u); ++j) {
        const spirv_run::TexelView& view{m.texels.at({binding, j})};
        out.insert(out.end(), view.elements.begin(), view.elements.end());
        *bad_writes += view.bad_writes;
        *reads_past += view.reads_past;
    }
    return out;
}

/// The codec module's whole entry point (build_texel_codec(f, 1)) run on the CPU for 128 lanes over texel buffers in memory (the
/// texture buffer 100 texels, image buffer 0 90, image buffer 1 110, each with a part of a texel after its last whole one), bound
/// whole or as pieces (pieces: the texture buffer's and the two image buffers'), and its stores compared with the reference: lanes
/// past a buffer's last whole texel read (0, 0, 0, 0) and write nothing, every element past them is kept, no write leaves a view.
/// (NullShader) presence: a module made with Profile::emulate_null_descriptors, pushed these presence bits (bit 0 the texture
/// buffer, 1 and 2 the image buffers); a descriptor whose bit is clear is bound to a null dummy (a zeroed 16-byte view of its
/// carrier, in each piece) and reads (0, 0, 0, 0), sizes 0 and takes no write. ~0: a module without presence bits
void test_codec_entry(const std::string& name, const std::vector<u32>& code, TexelCodec codec, const std::array<u32, 3>& pieces,
                      u32 presence = ~0u) {
    constexpr u32 lanes{128}, tex_texels{100}, read_texels{90}, write_texels{110};
    const u32 k{TexelCarrierElements(codec)};
    const u32 top{element_max(codec)};
    const u32 partial{k > 1 ? k - 1 : 0};
    const auto present{[&](u32 bit) { return presence == ~0u || ((presence >> bit) & 1) != 0; }};
    const u32 dummy_elements{16 / TexelCarrierBytes(codec)};
    std::mt19937 rng{0xc0dec0deu + static_cast<u32>(codec)};
    const auto random_elements{[&](u32 count) {
        std::vector<u32> v(count);
        for (u32& x : v) x = static_cast<u32>(rng()) & top;
        return v;
    }};
    const std::vector<u32> texbuf{random_elements(tex_texels * k + partial)};
    const std::vector<u32> read{random_elements(read_texels * k + partial)};
    const std::vector<u32> before(write_texels * k + partial, 0xa5a5a5a5u & top);
    const std::vector<u32> specials{write_values()};
    std::vector<u32> colors(lanes * 4);
    for (u32& x : colors) x = rng() & 1 ? specials[static_cast<u32>(rng()) % specials.size()] : static_cast<u32>(rng());
    spirv_run::Machine m{code};
    m.storage[0].assign(lanes * 12, 0);
    m.storage[1] = colors;
    if (presence != ~0u) {
        m.push.assign(Backend::SPIRV::PRESENCE_PUSH_OFFSET / 4 + 1, 0);
        m.push.back() = presence;
    }
    const auto bind{[&](u32 binding, u32 bit, const std::vector<u32>& elements, u32 piece_count) {
        if (present(bit)) {
            bind_view(m, binding, elements, top, piece_count);
        } else {   // (a dummy in every slot)
            for (u32 j = 0; j < std::max(piece_count, 1u); ++j) m.texels[{binding, j}] = {std::vector<u32>(dummy_elements, 0), top};
        }
    }};
    bind(2, 0, texbuf, pieces[0]);
    bind(3, 1, read, pieces[1]);
    bind(4, 2, before, pieces[2]);
    for (u32 group = 0; group < lanes / 64; ++group)
        for (u32 lane = 0; lane < 64; ++lane) m.RunEntry({group, 0, 0}, {lane, 0, 0});
    std::vector<u32> want_out(lanes * 12, 0);
    std::vector<u32> want_written{present(2) ? before : std::vector<u32>(dummy_elements * std::max(pieces[2], 1u), 0)};
    const auto texel{[&](const std::vector<u32>& v, u32 w) { return std::array<u32, 3>{v[w * k], k > 1 ? v[w * k + 1] : 0, k > 1 ? v[w * k + 2] : 0}; }};
    for (u32 w = 0; w < lanes; ++w) {
        if (w < tex_texels && present(0)) {
            const std::array<u32, 4> c{ref_decode(codec, texel(texbuf, w))};
            std::copy(c.begin(), c.end(), want_out.begin() + w * 12);
        }
        if (w < read_texels && present(1)) {
            const std::array<u32, 4> c{ref_decode(codec, texel(read, w))};
            std::copy(c.begin(), c.end(), want_out.begin() + w * 12 + 4);
        }
        want_out[w * 12 + 8] = present(0) ? tex_texels : 0;
        if (w < write_texels && present(2)) {
            const std::array<u32, 3> e{ref_encode(codec, {colors[w * 4], colors[w * 4 + 1], colors[w * 4 + 2], colors[w * 4 + 3]})};
            for (u32 j = 0; j < k; ++j) want_written[w * k + j] = e[j];
        }
    }
    size_t bad_writes{}, reads_past{};
    const std::vector<u32> written{view_elements(m, 4, pieces[2], &bad_writes, &reads_past)};
    (void)view_elements(m, 2, pieces[0], &bad_writes, &reads_past);
    (void)view_elements(m, 3, pieces[1], &bad_writes, &reads_past);
    size_t wrong_out{}, wrong_written{};
    for (size_t i = 0; i < want_out.size(); ++i) {
        if (m.storage[0][i] != want_out[i] && wrong_out++ < 6)
            std::printf("  %s: lane %zu word %zu: %08x, not %08x\n", name.c_str(), i / 12, i % 12, m.storage[0][i], want_out[i]);
    }
    if (written.size() != want_written.size()) {
        ++wrong_written;
    } else {
        for (size_t i = 0; i < want_written.size(); ++i) {
            if (written[i] != want_written[i] && wrong_written++ < 6)
                std::printf("  %s: written element %zu: %08x, not %08x\n", name.c_str(), i, written[i], want_written[i]);
        }
    }
    std::printf("%s entry point%s: %u lanes over texel buffers in %u, %u and %u pieces (0: whole), %zu instructions: %zu output "
                "words and %zu written elements differ, %zu writes outside a view, %zu reads past one\n",
                name.c_str(), presence == ~0u ? "" : (" (presence " + std::to_string(presence) + ")").c_str(), lanes, pieces[0],
                pieces[1], pieces[2], m.steps, wrong_out, wrong_written, bad_writes, reads_past);
    if (wrong_out || wrong_written || bad_writes || reads_past) fail(name, "the entry point's results differ from the reference");
}

/// An image buffer of a codec module: its binding and descriptor index, its codec, and whether it is read and written
struct ImgBufExpect {
    u32 binding, index;
    TexelCodec codec;
    bool read, written;
};
bool normalized_codec(TexelCodec codec) {
    return IsTexelCarrierCodec(codec) && codec != TexelCodec::Rgb32Float && codec != TexelCodec::Rgb8Uint && codec != TexelCodec::Rgb8Sint;
}

/// What a codec module declares: the texture buffer (binding 2) an image of U32 texels (S32 for NativeSint), Dim Buffer, Sampled 1,
/// format Unknown; a carrier codec's image buffer U32, Sampled 2, the carrier's format (no Unknown format storage image),
/// StorageImageExtendedFormats with an R8 or R16 one; the decode, encode and write functions it needs and no other write; and its
/// tables (Function variables with a constant initializer) where a normalized format's components are decoded, none otherwise
void check_codec_module(const std::string& name, const std::vector<u32>& code, TexelCodec texbuf_codec,
                        const std::vector<ImgBufExpect>& imgbufs) {
    const Module m{parse(code)};
    struct ImageType {
        u32 sampled_type, dim, sampled, format;
    };
    std::map<u32, ImageType> images;
    std::map<u32, std::pair<u32, u32>> ints;   // (width, signedness)
    size_t tables{};
    for (const Inst& inst : m.insts) {
        if (inst.op == spv::Op::OpTypeImage) images[inst.words[0]] = {inst.words[1], inst.words[2], inst.words[6], inst.words[7]};
        if (inst.op == spv::Op::OpTypeInt) ints[inst.words[0]] = {inst.words[1], inst.words[2]};
        if (inst.op == spv::Op::OpVariable && inst.words.size() >= 4 && inst.words[2] == static_cast<u32>(spv::StorageClassFunction))
            ++tables;
    }
    const auto image_at{[&](u32 binding) -> std::optional<ImageType> {
        const std::set<u32> vars{variables_at(m, binding)};
        if (vars.size() != 1) return std::nullopt;
        u32 type{m.pointers.at(m.variable_types.at(*vars.begin())).second};
        if (const auto array{m.arrays.find(type)}; array != m.arrays.end()) type = array->second.first;
        const auto it{images.find(type)};
        return it == images.end() ? std::nullopt : std::optional<ImageType>{it->second};
    }};
    const auto sampled_int{[&](const ImageType& t, u32 signedness) {
        const auto it{ints.find(t.sampled_type)};
        return it != ints.end() && it->second.first == 32 && it->second.second == signedness;
    }};
    const auto texbuf{image_at(2)};
    if (!texbuf || texbuf->dim != static_cast<u32>(spv::DimBuffer) || texbuf->sampled != 1 || texbuf->format != 0 ||
        !sampled_int(*texbuf, texbuf_codec == TexelCodec::NativeSint ? 1 : 0))
        fail(name, "the texture buffer's image is not one of " + std::string(texbuf_codec == TexelCodec::NativeSint ? "S32" : "U32") +
                       " texels, Dim Buffer, Sampled 1, format Unknown");
    std::set<std::string> functions;
    for (const auto& [id, title] : m.names)
        if (m.controls.contains(id)) functions.insert(title);
    std::vector<std::string> want, never;
    if (IsTexelCarrierCodec(texbuf_codec)) want.push_back(std::string("texel_decode_") + TexelCodecName(texbuf_codec));
    bool narrow{}, normalized{normalized_codec(texbuf_codec)};
    std::string formats;
    for (const ImgBufExpect& e : imgbufs) {
        const bool carrier{IsTexelCarrierCodec(e.codec)};
        const u32 bytes{TexelCarrierBytes(e.codec)};
        const u32 carrier_format{static_cast<u32>(bytes == 1 ? spv::ImageFormatR8ui : bytes == 2 ? spv::ImageFormatR16ui : spv::ImageFormatR32ui)};
        const auto img{image_at(e.binding)};
        const std::string where{"image buffer binding " + std::to_string(e.binding)};
        if (!img || img->dim != static_cast<u32>(spv::DimBuffer) || img->sampled != 2) {
            fail(name, where + " is not a storage texel buffer");
        } else if (carrier && (img->format != carrier_format || !sampled_int(*img, 0))) {
            fail(name, where + " is not its carrier, U32 texels of format " + std::to_string(carrier_format));
        } else if (!carrier && img->format != 0) {
            fail(name, where + " changed without a codec");
        }
        formats += " " + (carrier ? std::to_string(carrier_format) : std::string("unknown"));
        narrow |= carrier && bytes != 4;
        normalized |= normalized_codec(e.codec);
        const std::string write{"texel_write_imgbuf" + std::to_string(e.index)};
        if (carrier && e.read) want.push_back(std::string("texel_decode_") + TexelCodecName(e.codec));
        if (carrier && e.written) {
            want.push_back(std::string("texel_encode_") + TexelCodecName(e.codec));
            want.push_back(write);
        } else {
            never.push_back(write);
        }
    }
    for (const std::string& f : want)
        if (!functions.contains(f)) fail(name, "no function " + f);
    for (const std::string& f : never)
        if (functions.contains(f)) fail(name, "a function " + f + " for an image buffer with no codec write");
    const bool extended{m.capabilities.contains(static_cast<u32>(spv::CapabilityStorageImageExtendedFormats))};
    if (extended != narrow) fail(name, "StorageImageExtendedFormats declared where no R8 or R16 carrier is, or not where one is");
    if ((tables != 0) != normalized) fail(name, std::to_string(tables) + " tables, where a normalized format's components need them");
    std::printf("%s: texture buffer %s texels, image buffer formats%s, %zu tables, %zu functions, StorageImageExtendedFormats %d\n",
                name.c_str(), texbuf_codec == TexelCodec::NativeSint ? "S32" : "U32", formats.c_str(), tables, functions.size(),
                extended ? 1 : 0);
}

void save_vector(const std::string& name, const std::vector<u32>& values, u32 bytes) {
    std::ofstream file(out_dir / (name + ".bin"), std::ios::binary);
    for (const u32 v : values) file.write(reinterpret_cast<const char*>(&v), bytes);   // (little-endian on both CPUs)
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
        std::exit(2);
    }
}

/// The GPU probe's module (reports/TexelCodec-files/probe): build_texel_codec(f, 0) with R32G32B32_SFLOAT texels at the texture
/// buffer (an R32 UINT view, 3 elements a texel) and R8G8B8_UNORM texels at the image buffer (an R8 UINT view), read and then
/// written. Its inputs and the outputs the reference gives for them are written beside it, and the module is run on the CPU over
/// them first: 16 workgroups of 64 lanes, 1000 texels in each buffer (and a part of one after), so that lanes 1000 to 1023 read
/// zeros and write nothing
void probe_module(const Profile& profile) {
    constexpr u32 groups{16}, lanes{groups * 64}, tex_texels{1000}, img_texels{1000};
    RuntimeInfo rt{};
    rt.texel_codecs = {{SegEntry::Kind::TexBuf, 0, TexelCodec::Rgb32Float}, {SegEntry::Kind::ImgBuf, 0, TexelCodec::Rgb8Unorm}};
    Fixture f;
    build_texel_codec(f, 0);
    const std::vector<u32> code{emit(f, profile, rt)};
    save("texel-probe", code);
    check_codec_module("texel-probe", code, TexelCodec::Rgb32Float, {{3, 0, TexelCodec::Rgb8Unorm, true, true}});
    std::mt19937 rng{0x9e3779b9u};
    const std::vector<u32> specials{write_values()};
    std::vector<u32> texbuf(tex_texels * 3 + 2);
    for (size_t i = 0; i < texbuf.size(); ++i) texbuf[i] = i < specials.size() ? specials[i] : static_cast<u32>(rng());
    std::vector<u32> imgbuf(img_texels * 3 + 1);
    for (size_t i = 0; i < imgbuf.size(); ++i) imgbuf[i] = i < 256 ? static_cast<u32>(i) : static_cast<u32>(rng()) & 0xffu;
    std::vector<u32> colors(lanes * 4);
    for (size_t i = 0; i < colors.size(); ++i) colors[i] = i < specials.size() ? specials[i] : rng() & 1 ? static_cast<u32>(rng()) : float_bits(static_cast<float>(rng() % 1000001) / 1e6f);
    spirv_run::Machine m{code};
    m.storage[0].assign(lanes * 12, 0);
    m.storage[1] = colors;
    m.texels[{2, 0}] = {texbuf, 0xffffffffu};
    m.texels[{3, 0}] = {imgbuf, 0xffu};
    for (u32 group = 0; group < groups; ++group)
        for (u32 lane = 0; lane < 64; ++lane) m.RunEntry({group, 0, 0}, {lane, 0, 0});
    std::vector<u32> want_out(lanes * 12, 0);
    std::vector<u32> want_imgbuf{imgbuf};
    for (u32 w = 0; w < lanes; ++w) {
        if (w < tex_texels) {
            const std::array<u32, 4> c{ref_decode(TexelCodec::Rgb32Float, {texbuf[w * 3], texbuf[w * 3 + 1], texbuf[w * 3 + 2]})};
            std::copy(c.begin(), c.end(), want_out.begin() + w * 12);
        }
        if (w < img_texels) {
            const std::array<u32, 4> c{ref_decode(TexelCodec::Rgb8Unorm, {imgbuf[w * 3], imgbuf[w * 3 + 1], imgbuf[w * 3 + 2]})};
            std::copy(c.begin(), c.end(), want_out.begin() + w * 12 + 4);
            const std::array<u32, 3> e{ref_encode(TexelCodec::Rgb8Unorm, {colors[w * 4], colors[w * 4 + 1], colors[w * 4 + 2], colors[w * 4 + 3]})};
            for (u32 j = 0; j < 3; ++j) want_imgbuf[w * 3 + j] = e[j];
        }
        want_out[w * 12 + 8] = tex_texels;
    }
    const spirv_run::TexelView& after{m.texels.at({3, 0})};
    const size_t outside{after.bad_writes + m.texels.at({2, 0}).reads_past + after.reads_past};
    if (m.storage[0] != want_out || after.elements != want_imgbuf || outside)
        fail("texel-probe", "the probe module run on the CPU differs from the reference");
    save_vector("probe-texbuf", texbuf, 4);
    save_vector("probe-imgbuf", imgbuf, 1);
    save_vector("probe-colors", colors, 4);
    save_vector("probe-expected-out", want_out, 4);
    save_vector("probe-expected-imgbuf", want_imgbuf, 1);
    std::printf("texel-probe: run on the CPU over its vectors: %s (%zu instructions)\n",
                m.storage[0] == want_out && after.elements == want_imgbuf && !outside ? "the reference's outputs" : "DIFFERENT", m.steps);
    std::printf("PROBE out_binding=0 colors_binding=1 texbuf_binding=2 imgbuf_binding=3 local_size_x=64 workgroups=%u lanes=%u "
                "texbuf_texels=%u texbuf_elements=%zu imgbuf_texels=%u imgbuf_elements=%zu out_words_per_lane=12\n",
                groups, lanes, tex_texels, texbuf.size(), img_texels, imgbuf.size());
}
#endif

#ifdef NULL_SHADER
// ---- NullShader (Profile::emulate_null_descriptors, reports/2026-11-14-null-shader.md): the storage guard, the presence bits and
// the segmented helpers' last piece, in the modules' structure, and their entry points run on the CPU (tests/spirv_run.h). The
// renderer profile above keeps the bit off: every module before this section is what every other GPU gets, byte for byte the base
// tree's (--base-tree); the null-* modules are this Mac's ----

Profile with_null(Profile p) {
    p.emulate_null_descriptors = true;
    return p;
}

/// The program's direct storage accesses: each is one access in the module (every profile here has descriptor aliasing)
size_t direct_storage_ops(const IR::Program& program) {
    size_t n{};
    for (IR::Block* const block : program.blocks)
        for (const IR::Inst& inst : *block) {
            const std::string_view name{IR::NameOf(inst.GetOpcode())};
            n += name.starts_with("LoadStorage") || name.starts_with("WriteStorage") || name.starts_with("StorageAtomic");
        }
    return n;
}

const Inst* defined(const Module& m, u32 id) {
    const auto it{m.defined_at.find(id)};
    return it == m.defined_at.end() ? nullptr : &m.insts[it->second];
}

/// Whether id is the OpArrayLength of a U32 view (stride 4) of the storage buffer at binding, in words or shifted to another
/// view's elements
bool u32_length_of(const Module& m, u32 id, u32 binding) {
    const Inst* in{defined(m, id)};
    if (in && (in->op == spv::Op::OpShiftLeftLogical || in->op == spv::Op::OpShiftRightLogical)) in = defined(m, in->words[2]);
    if (!in || in->op != spv::Op::OpArrayLength) return false;
    const u32 var{in->words[2]};
    if (!m.bindings.contains(var) || m.bindings.at(var) != binding || !m.variable_types.contains(var)) return false;
    const u32 block{m.pointers.at(m.variable_types.at(var)).second};
    const u32 array{m.structs.at(block).at(in->words[3])};
    return m.runtime_arrays.contains(array) && m.strides.contains(array) && m.strides.at(array) == 4;
}

/// A module with the bit on: each direct storage access of the program is in main either a load guarded inline (its index a
/// select of index < the U32 view's OpArrayLength of its binding, else 0, and the value it loads selected by the same test) or a
/// call to a null_ssbo / seg_ssbo helper; no other access chain in main reaches a storage buffer; every null_ssbo helper is
/// DontInline and measures its U32 view
void check_null_storage(const std::string& name, const std::vector<u32>& code, size_t want) {
    const Module m{parse(code)};
    size_t loads{}, calls{}, bare{}, helpers{};
    for (size_t i = 0; i < m.insts.size(); ++i) {
        const Inst& in{m.insts[i]};
        if (m.function_of.at(static_cast<u32>(i)) != m.entry) continue;
        if (in.op == spv::Op::OpFunctionCall) {
            const auto it{m.names.find(in.words[2])};
            if (it != m.names.end() && (it->second.starts_with("null_ssbo") || it->second.starts_with("seg_ssbo"))) ++calls;
            continue;
        }
        if (in.op != spv::Op::OpAccessChain || !m.storage_classes.contains(in.words[2]) ||
            m.storage_classes.at(in.words[2]) != static_cast<u32>(spv::StorageClassStorageBuffer))
            continue;
        const u32 binding{m.bindings.at(in.words[2])};
        const Inst* select{in.words.size() == 5 ? defined(m, in.words[4]) : nullptr};
        const Inst* cond{select && select->op == spv::Op::OpSelect ? defined(m, select->words[2]) : nullptr};
        bool ok{cond && cond->op == spv::Op::OpULessThan && cond->words[2] == select->words[3] &&
                u32_length_of(m, cond->words[3], binding) && m.constants.contains(select->words[4]) &&
                m.constants.at(select->words[4]) == 0};
        if (ok) {   // (the chain loaded right after, and that value selected by the same test)
            ok = i + 2 < m.insts.size() && m.insts[i + 1].op == spv::Op::OpLoad && m.insts[i + 1].words[2] == in.words[1] &&
                 m.insts[i + 2].op == spv::Op::OpSelect && m.insts[i + 2].words[2] == cond->words[1] &&
                 m.insts[i + 2].words[3] == m.insts[i + 1].words[1];
        }
        ok ? ++loads : ++bare;
    }
    for (const auto& [function, title] : m.names) {
        if (!title.starts_with("null_ssbo") || !m.controls.contains(function)) continue;
        ++helpers;
        if (m.controls.at(function) != static_cast<u32>(spv::FunctionControlDontInlineMask)) fail(name, title + " is not DontInline");
        bool measured{};
        for (size_t i = 0; i < m.insts.size(); ++i)
            measured |= m.function_of.at(static_cast<u32>(i)) == function && m.insts[i].op == spv::Op::OpArrayLength;
        if (!measured) fail(name, title + " measures no U32 view");
    }
    if (bare) fail(name, std::to_string(bare) + " direct storage accesses in main without their guard");
    if (loads + calls != want)
        fail(name, std::to_string(loads + calls) + " guards for the program's " + std::to_string(want) + " direct storage accesses");
    std::printf("%s: %zu direct storage accesses, %zu guarded loads and %zu helper calls, %zu null_ssbo helpers, %zu unguarded\n",
                name.c_str(), want, loads, calls, helpers, bare);
}

/// Each segmented helper of kind (seg_ssbo, seg_imgbuf) measures all of its pieces, the last one too (OpArrayLength,
/// OpImageQuerySize): the last piece guarded; without the bit the last one takes what is left, unmeasured
void check_last_piece(const std::string& name, const std::vector<u32>& code, std::string_view kind, u32 pieces, bool guarded) {
    const Module m{parse(code)};
    const spv::Op measure{kind == "seg_ssbo" ? spv::Op::OpArrayLength : spv::Op::OpImageQuerySize};
    size_t helpers{}, wrong{};
    for (const auto& [function, title] : m.names) {
        if (!title.starts_with(kind) || !m.controls.contains(function)) continue;
        ++helpers;
        size_t measured{};
        for (size_t i = 0; i < m.insts.size(); ++i)
            measured += m.function_of.at(static_cast<u32>(i)) == function && m.insts[i].op == measure;
        if (measured != (guarded ? pieces : pieces - 1)) {
            ++wrong;
            std::printf("  %s: %s measures %zu of its %u pieces\n", name.c_str(), title.c_str(), measured, pieces);
        }
    }
    if (!helpers || wrong) fail(name, std::string(kind) + " helpers that do not measure their last piece as they should");
    std::printf("%s: %zu %.*s helpers, each measuring %u of %u pieces\n", name.c_str(), helpers, static_cast<int>(kind.size()),
                kind.data(), guarded ? pieces : pieces - 1, pieces);
}

/// The presence member: a push constant block's member named "presence", its Offset, its words (an array whose length is an S32
/// constant: a type of its own)
struct PresenceMember {
    bool found{};
    u32 offset{}, words{};
    bool s32_length{};
    u32 block{}, index{};
};
PresenceMember presence_member(const Module& m) {
    for (const auto& [key, title] : m.member_names) {
        if (title != "presence") continue;
        const u32 type{m.structs.at(key.first).at(key.second)};
        const u32 length{m.arrays.at(type).second};
        return {true, m.member_offsets.at(key), m.constants.at(length), m.ints.at(m.constant_types.at(length)).second == 1, key.first,
                key.second};
    }
    return {};
}

/// The presence bits function reads, in order: a word of the presence member (a constant index) loaded and ANDed with a constant
/// mask of one bit gives word * 32 + that bit; a computed word or mask (a dynamic element) gives ~0
std::vector<u32> presence_reads(const Module& m, u32 function) {
    const PresenceMember pm{presence_member(m)};
    std::vector<u32> bits;
    if (!pm.found) return bits;
    std::map<u32, u32> words;   // (access chain or load: the word it reads, ~0 dynamic)
    for (size_t i = 0; i < m.insts.size(); ++i) {
        if (m.function_of.at(static_cast<u32>(i)) != function) continue;
        const Inst& in{m.insts[i]};
        if (in.op == spv::Op::OpAccessChain && in.words.size() == 5 && m.variable_types.contains(in.words[2]) &&
            m.pointers.at(m.variable_types.at(in.words[2])).second == pm.block && m.constants.contains(in.words[3]) &&
            m.constants.at(in.words[3]) == pm.index) {
            words[in.words[1]] = m.constants.contains(in.words[4]) ? m.constants.at(in.words[4]) : ~0u;
        } else if (in.op == spv::Op::OpLoad && words.contains(in.words[2])) {
            words[in.words[1]] = words.at(in.words[2]);
        } else if (in.op == spv::Op::OpBitwiseAnd && words.contains(in.words[2])) {
            const u32 word{words.at(in.words[2])};
            const bool constant_mask{m.constants.contains(in.words[3]) && std::popcount(m.constants.at(in.words[3])) == 1};
            bits.push_back(word == ~0u || !constant_mask ? ~0u : word * 32 + static_cast<u32>(std::countr_zero(m.constants.at(in.words[3]))));
        }
    }
    return bits;
}

/// The presence member as it should be: none when the module reads no bit (words 0), else at Offset 88 (PRESENCE_PUSH_OFFSET), of
/// words words, its length an S32 constant
void check_presence_member(const std::string& name, const std::vector<u32>& code, u32 words) {
    const PresenceMember pm{presence_member(parse(code))};
    if (words == 0) {
        if (pm.found) fail(name, "a presence member where nothing reads one");
        return;
    }
    if (!pm.found) {
        fail(name, "no presence member");
        return;
    }
    if (pm.offset != Backend::SPIRV::PRESENCE_PUSH_OFFSET) fail(name, "the presence member at offset " + std::to_string(pm.offset));
    if (pm.words != words) fail(name, "the presence member has " + std::to_string(pm.words) + " words, not " + std::to_string(words));
    if (!pm.s32_length) fail(name, "the presence member's length is not an S32 constant (its type would be shared)");
    std::printf("%s: presence member at offset %u, %u words\n", name.c_str(), pm.offset, pm.words);
}

/// (run on the CPU) Compute, 64 lanes a workgroup, lane w = workgroup * 64 + lane, its 16 bytes at 16w of storage buffer 0: loads
/// of 32, 8, 16, 64 and 128 bits (u8 at 16w + 5, s8 + 6, u16 + 10, s16 + 14), their values to storage buffer 1 (32 words a lane);
/// then stores of 128, 64, 32, 16 and 8 bits, every 32-bit atomic, the increment and decrement loops, a compare-exchange and a float
/// add, their returns to storage buffer 1 (words 12 to 24); last an 8-bit store at 16w, the first byte a piece can start at
void build_storage_run(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    const IR::U32 at{ir.ShiftLeftLogical(w, ir.Imm32(4u))};
    const IR::U32 out{ir.ShiftLeftLogical(w, ir.Imm32(7u))};
    const auto plus{[&](const IR::U32& v, u32 n) { return IR::U32{ir.IAdd(v, ir.Imm32(n))}; }};
    const IR::Value d0{ir.Imm32(0u)}, d1{ir.Imm32(1u)};
    using Op = IR::Opcode;
    const auto put{[&](u32 word, const IR::Value& v) { append(b, Op::WriteStorage32, {d1, plus(out, word * 4), v}); }};
    const IR::Value word{append(b, Op::LoadStorage32, {d0, at})};
    const IR::Value u8{append(b, Op::LoadStorageU8, {d0, plus(at, 5)})};
    const IR::Value s8{append(b, Op::LoadStorageS8, {d0, plus(at, 6)})};
    const IR::Value u16{append(b, Op::LoadStorageU16, {d0, plus(at, 10)})};
    const IR::Value s16{append(b, Op::LoadStorageS16, {d0, plus(at, 14)})};
    const IR::Value pair{append(b, Op::LoadStorage64, {d0, at})};
    const IR::Value quad{append(b, Op::LoadStorage128, {d0, at})};
    put(0, word);
    put(1, u8);
    put(2, s8);
    put(3, u16);
    put(4, s16);
    append(b, Op::WriteStorage64, {d1, plus(out, 24), pair});
    append(b, Op::WriteStorage128, {d1, plus(out, 32), quad});
    const IR::Value turned{ir.CompositeConstruct(ir.CompositeExtract(quad, 1), ir.CompositeExtract(quad, 2),
                                                 ir.CompositeExtract(quad, 3), ir.CompositeExtract(quad, 0))};
    append(b, Op::WriteStorage128, {d0, at, turned});
    append(b, Op::WriteStorage64, {d0, plus(at, 8), pair});
    append(b, Op::WriteStorage32, {d0, plus(at, 4), u16});
    append(b, Op::WriteStorageU16, {d0, plus(at, 2), word});
    append(b, Op::WriteStorageS16, {d0, plus(at, 14), u8});
    append(b, Op::WriteStorageU8, {d0, plus(at, 1), s16});
    append(b, Op::WriteStorageS8, {d0, plus(at, 7), word});
    struct Atomic {
        Op op;
        u32 offset, value;
    };
    u32 slot{12};
    for (const Atomic& a : {Atomic{Op::StorageAtomicIAdd32, 8, 3}, Atomic{Op::StorageAtomicSMin32, 8, 0x80000005u},
                            Atomic{Op::StorageAtomicUMin32, 12, 0x10000}, Atomic{Op::StorageAtomicSMax32, 12, 7},
                            Atomic{Op::StorageAtomicUMax32, 8, 0x7fffffffu}, Atomic{Op::StorageAtomicAnd32, 0, 0xff00ff00u},
                            Atomic{Op::StorageAtomicOr32, 4, 0x11}, Atomic{Op::StorageAtomicXor32, 0, 0xffff},
                            Atomic{Op::StorageAtomicExchange32, 4, 0x1234}, Atomic{Op::StorageAtomicInc32, 12, 0xffffffffu},
                            Atomic{Op::StorageAtomicDec32, 8, 0x1000}})
        put(slot++, append(b, a.op, {d0, plus(at, a.offset), ir.Imm32(a.value)}));
    put(slot++, append(b, Op::StorageAtomicCompareExchange32, {d0, plus(at, 8), word, ir.Imm32(0x600du)}));
    put(slot++, ir.BitCast<IR::U32>(IR::F32{append(b, Op::StorageAtomicAddF32, {d0, plus(at, 4), ir.Imm32(1.5f)})}));
    append(b, Op::WriteStorageU8, {d0, at, ir.Imm32(0xc3u)});
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, true});
}

constexpr u32 kRunLanes{320};   // (build_storage_run's lanes: 256 inside a 4096-byte range, 64 past it)

struct StorageRun {
    std::vector<u32> out;
    std::vector<std::vector<u32>> pieces;   // (storage buffer 0's memory after the run: whole, or each piece's)
    size_t reads_past{}, reads_at_zero{}, writes_past{}, atomics{};
};
/// build_storage_run's module over storage buffer 0 bound as these pieces (memory, bound bytes; one: bound whole), lanes 0 to
/// lanes - 1, one after the other
StorageRun run_storage(const std::vector<u32>& code, u32 lanes, const std::vector<std::pair<std::vector<u32>, u32>>& pieces) {
    spirv_run::Machine m{code};
    for (u32 j = 0; j < pieces.size(); ++j) {
        m.storage_elements[{0, j}] = pieces[j].first;
        m.storage_range[{0, j}] = pieces[j].second;
    }
    m.storage[1].assign(kRunLanes * 32, 0);
    for (u32 l = 0; l < lanes; ++l) m.RunEntry({l / 64, 0, 0}, {l % 64, 0, 0});
    StorageRun r{m.storage[1], {}, m.storage_reads_past, m.storage_reads_at_zero, m.storage_writes_past, m.atomics};
    for (u32 j = 0; j < pieces.size(); ++j) r.pieces.push_back(m.storage_elements.at({0, j}));
    return r;
}

/// The storage guard on the CPU (profile's modules of build_storage_run): plain, the module without the bit over a 4096-byte range
/// for the 256 lanes inside it, is the reference. With the bit: (1) the same range for all 320 lanes: the 256 give the reference's
/// words and memory, the 64 past it read 0, return 0 from every atomic and write nothing; (2) a null dummy's 1-byte range (its 64
/// KiB of zeros): every load 0, every atomic 0, the dummy still zeros, no store; (3) in pieces of 1024, 2048 and 1024 bytes, and
/// (4) of 2048, 2048 and a dummy: as (1), nothing written past the last piece or into the dummy (an 8-bit view's own OpArrayLength
/// of a 1-byte range is 1: the store at its byte 0 is the 8-bit case). The control: without the bit the pieces' module writes past
/// its last piece, which (3) would see
void test_storage_cpu(const std::string& name, const Profile& profile) {
    const auto emit_run{[&](const Profile& p, const std::vector<SegEntry>& segmented) {
        Fixture f;
        build_storage_run(f);
        RuntimeInfo rt{};
        rt.segmented = segmented;
        return emit(f, p, rt);
    }};
    const std::vector<SegEntry> three{{SegEntry::Kind::Storage, 0, 3}};
    const std::vector<u32> plain{emit_run(profile, {})}, guarded{emit_run(with_null(profile), {})};
    const std::vector<u32> seg_plain{emit_run(profile, three)}, seg_guarded{emit_run(with_null(profile), three)};
    save(name, guarded);
    save(name + "-seg", seg_guarded);
    std::vector<u32> data(kRunLanes * 4);
    for (size_t i = 0; i < data.size(); ++i) data[i] = 0x9e3779b9u * static_cast<u32>(i + 1);
    const auto slice{[&](size_t from, size_t to, size_t extra) {   // (words; extra zero words past the range)
        std::vector<u32> v(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(to));
        v.resize(v.size() + extra, 0);
        return v;
    }};
    const StorageRun ref{run_storage(plain, 256, {{data, 4096}})};
    size_t wrong{};
    const auto expect{[&](bool ok, const std::string& what) {
        if (!ok) {
            ++wrong;
            std::printf("  %s: %s\n", name.c_str(), what.c_str());
        }
    }};
    const auto outs_match{[&](const StorageRun& r) {
        return std::equal(ref.out.begin(), ref.out.begin() + 256 * 32, r.out.begin()) &&
               std::all_of(r.out.begin() + 256 * 32, r.out.end(), [](u32 x) { return x == 0; });
    }};
    const auto clean{[&](const StorageRun& r, bool zero_reads_allowed) {
        return r.writes_past == 0 && r.reads_past == 0 && (zero_reads_allowed || r.reads_at_zero == 0);
    }};
    const StorageRun whole{run_storage(guarded, kRunLanes, {{data, 4096}})};
    expect(outs_match(whole), "bound whole: the words differ from the reference's (inside) or are not 0 (past the range)");
    expect(whole.pieces[0] == ref.pieces[0], "bound whole: the memory differs from the reference's, or was written past the range");
    expect(clean(whole, false), "bound whole: an access past the range");
    const StorageRun dummy{run_storage(guarded, kRunLanes, {{std::vector<u32>(16384, 0), 1}})};
    expect(std::all_of(dummy.out.begin(), dummy.out.end(), [](u32 x) { return x == 0; }), "a dummy: a load or atomic not 0");
    expect(std::all_of(dummy.pieces[0].begin(), dummy.pieces[0].end(), [](u32 x) { return x == 0; }), "a dummy: written");
    expect(clean(dummy, true), "a dummy: an access past its byte");
    const std::vector<u32> front(ref.pieces[0].begin(), ref.pieces[0].begin() + 1024);   // (the reference's 4096 bytes)
    const auto joined{[&](const StorageRun& r, const std::vector<size_t>& words) {
        std::vector<u32> v;
        for (size_t j = 0; j < words.size(); ++j) v.insert(v.end(), r.pieces[j].begin(), r.pieces[j].begin() + static_cast<std::ptrdiff_t>(words[j]));
        return v;
    }};
    const auto tails_zero{[&](const StorageRun& r, const std::vector<size_t>& words) {
        for (size_t j = 0; j < words.size(); ++j)
            if (!std::all_of(r.pieces[j].begin() + static_cast<std::ptrdiff_t>(words[j]), r.pieces[j].end(), [](u32 x) { return x == 0; }))
                return false;
        return true;
    }};
    const StorageRun a{run_storage(seg_guarded, kRunLanes, {{slice(0, 256, 0), 1024}, {slice(256, 768, 0), 2048},
                                                           {slice(768, 1024, 1024), 1024}})};
    expect(outs_match(a), "in 3 pieces: the words differ");
    expect(joined(a, {256, 512, 256}) == front && tails_zero(a, {256, 512, 256}), "in 3 pieces: the memory differs, or past the last");
    expect(clean(a, false), "in 3 pieces: an access past a piece");
    const StorageRun d{run_storage(seg_guarded, kRunLanes, {{slice(0, 512, 0), 2048}, {slice(512, 1024, 0), 2048},
                                                           {std::vector<u32>(1024, 0), 1}})};
    expect(outs_match(d), "in 2 pieces and a dummy: the words differ");
    expect(joined(d, {512, 512}) == front && tails_zero(d, {512, 512, 0}), "in 2 pieces and a dummy: the memory or the dummy changed");
    expect(clean(d, false), "in 2 pieces and a dummy: an access past a piece");
    const StorageRun control{run_storage(seg_plain, kRunLanes, {{slice(0, 256, 0), 1024}, {slice(256, 768, 0), 2048},
                                                               {slice(768, 1024, 1024), 1024}})};
    expect(control.writes_past > 0, "the control (no bit) wrote nothing past its last piece: the pieces' runs could see no such write");
    std::printf("%s: storage guard on the CPU: reference %zu atomics; whole %zu, dummy %zu (%zu clamped reads), 3 pieces %zu, "
                "2 pieces and a dummy %zu atomics; control (no bit) %zu writes past its last piece; %zu differences\n",
                name.c_str(), ref.atomics, whole.atomics, dummy.atomics, dummy.reads_at_zero, a.atomics, d.atomics,
                control.writes_past, wrong);
    if (wrong) fail(name, "the storage guard's CPU runs differ from what a null descriptor and robustBufferAccess2 give");
}

/// (run on the CPU) Compute, lane w: texture buffer 0's texel w fetched and its size, image buffer 0's (R32 UINT) texel w read, an
/// atomic add of 0x100 to it, then w + 0x10000 written there; fetch (its bits), size, read and the atomic's return to storage
/// buffer 0 (4 words a lane). Bindings: storage buffer 0 at 0, the texture buffer at 1, the image buffer at 2
void build_texel_run(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    IR::TextureInstInfo texbuf{};
    texbuf.type.Assign(TextureType::Buffer);
    IR::TextureInstInfo imgbuf{};
    imgbuf.type.Assign(TextureType::Buffer);
    imgbuf.image_format.Assign(ImageFormat::R32_UINT);
    const IR::Value zero{ir.Imm32(0u)};
    using Op = IR::Opcode;
    const IR::Value fetched{append(b, Op::ImageFetch, {zero, w, IR::Value{}, zero, IR::Value{}}, texbuf.raw)};
    const IR::Value size{append(b, Op::ImageQueryDimensions, {zero, zero, IR::Value{true}}, texbuf.raw)};
    const IR::Value read{append(b, Op::ImageRead, {zero, w}, imgbuf.raw)};
    const IR::Value old{append(b, Op::ImageAtomicIAdd32, {zero, w, ir.Imm32(0x100u)}, imgbuf.raw)};
    IR::IREmitter mid{b};
    const IR::Value color{mid.CompositeConstruct(mid.IAdd(w, mid.Imm32(0x10000u)), mid.Imm32(0u), mid.Imm32(0u), mid.Imm32(0u))};
    append(b, Op::ImageWrite, {zero, w, color}, imgbuf.raw);
    const IR::U32 out{mid.ShiftLeftLogical(w, mid.Imm32(4u))};
    append(b, Op::WriteStorage32, {zero, out, mid.BitCast<IR::U32>(IR::F32{mid.CompositeExtract(fetched, 0)})});
    append(b, Op::WriteStorage32, {zero, mid.IAdd(out, mid.Imm32(4u)), mid.CompositeExtract(size, 0)});
    append(b, Op::WriteStorage32, {zero, mid.IAdd(out, mid.Imm32(8u)), mid.CompositeExtract(read, 0)});
    append(b, Op::WriteStorage32, {zero, mid.IAdd(out, mid.Imm32(12u)), old});
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.texture_buffer_descriptors.push_back({.has_secondary = false, .cbuf_index = 0, .cbuf_offset = 0x80,
                                                         .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
                                                         .secondary_shift_left = 0, .count = 1, .size_shift = 0});
    f.program.info.image_buffer_descriptors.push_back({.format = ImageFormat::R32_UINT, .is_written = true, .is_read = true,
                                                       .is_integer = true, .cbuf_index = 0, .cbuf_offset = 0x88, .count = 1,
                                                       .size_shift = 0});
    f.program.info.uses_image_buffers = true;
}

/// The presence bits on the CPU (build_texel_run, texel fetches bounded as on this Mac): the texture buffer (bit 0) 100 texels, the
/// image buffer (bit 1) 90; a descriptor whose bit is clear is bound to a null dummy (4 zero texels, in each piece). Each lane's
/// words against the model: present, a fetch inside the buffer gives its texel, the size 100, a read and the atomic inside the
/// image buffer its texel, and the write lands; absent or past the end (the image buffer's R2 bound too): 0, size 0, nothing
/// written, and no access leaves a view. The module without the bit, for the 90 lanes inside both, gives the model's words too
void test_texel_cpu(const std::string& name, const std::vector<SegEntry>& segmented) {
    const bool bounds{Backend::SPIRV::fetch_bounds}, bounds_buffers{Backend::SPIRV::fetch_bounds_buffers};
    Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = true;   // (Apple's: mma_layout.h)
    const auto emit_run{[&](const Profile& p) {
        Fixture f;
        build_texel_run(f);
        RuntimeInfo rt{};
        rt.segmented = segmented;
        return emit(f, p, rt);
    }};
    const std::vector<u32> plain{emit_run(renderer_profile())}, guarded{emit_run(with_null(renderer_profile()))};
    Backend::SPIRV::fetch_bounds = bounds;
    Backend::SPIRV::fetch_bounds_buffers = bounds_buffers;
    save(name, guarded);
    u32 tex_pieces{}, img_pieces{};
    for (const SegEntry& e : segmented) (e.kind == SegEntry::Kind::TexBuf ? tex_pieces : img_pieces) = e.pieces;
    constexpr u32 tex_texels{100}, img_texels{90}, lanes{128};
    std::mt19937 rng{0x0babe5u};
    std::vector<u32> texbuf(tex_texels), imgbuf(img_texels);
    for (u32& x : texbuf) x = static_cast<u32>(rng());
    for (u32& x : imgbuf) x = static_cast<u32>(rng()) & 0x00ffffffu;
    size_t wrong{};
    const auto run{[&](const std::vector<u32>& code, u32 presence, u32 run_lanes) {
        spirv_run::Machine m{code};
        m.storage[0].assign(lanes * 4, 0);
        if (presence != ~0u) {
            m.push.assign(Backend::SPIRV::PRESENCE_PUSH_OFFSET / 4 + 1, 0);
            m.push.back() = presence;
        }
        const bool tex_present{presence == ~0u || (presence & 1) != 0}, img_present{presence == ~0u || (presence & 2) != 0};
        const auto bind{[&](u32 binding, bool present, const std::vector<u32>& elements, u32 pieces) {
            if (present) {
                bind_view(m, binding, elements, 0xffffffffu, pieces);
            } else {
                for (u32 j = 0; j < std::max(pieces, 1u); ++j) m.texels[{binding, j}] = {std::vector<u32>(4, 0), 0xffffffffu};
            }
        }};
        bind(1, tex_present, texbuf, tex_pieces);
        bind(2, img_present, imgbuf, img_pieces);
        for (u32 l = 0; l < run_lanes; ++l) m.RunEntry({l / 64, 0, 0}, {l % 64, 0, 0});
        size_t bad_writes{}, reads_past{};
        (void)view_elements(m, 1, tex_pieces, &bad_writes, &reads_past);
        const std::vector<u32> after{view_elements(m, 2, img_pieces, &bad_writes, &reads_past)};
        size_t differ{};
        for (u32 l = 0; l < run_lanes; ++l) {
            const bool texel_in{tex_present && l < tex_texels}, image_in{img_present && l < img_texels};
            const std::array<u32, 4> want{texel_in ? texbuf[l] : 0u, tex_present ? tex_texels : 0u, image_in ? imgbuf[l] : 0u,
                                          image_in ? imgbuf[l] : 0u};
            for (u32 k = 0; k < 4; ++k)
                if (m.storage[0][l * 4 + k] != want[k] && differ++ < 6)
                    std::printf("  %s (presence %d): lane %u word %u: %08x, not %08x\n", name.c_str(), static_cast<int>(presence), l, k,
                                m.storage[0][l * 4 + k], want[k]);
        }
        std::vector<u32> want_after{img_present ? imgbuf : std::vector<u32>(4 * std::max(img_pieces, 1u), 0)};
        if (img_present)
            for (u32 l = 0; l < std::min(run_lanes, img_texels); ++l) want_after[l] = l + 0x10000;
        if (after != want_after) ++differ, std::printf("  %s (presence %d): the image buffer's texels differ\n", name.c_str(), static_cast<int>(presence));
        if (bad_writes || reads_past)
            ++differ, std::printf("  %s (presence %d): %zu writes and %zu reads past a view\n", name.c_str(), static_cast<int>(presence), bad_writes, reads_past);
        wrong += differ;
        return m.steps;
    }};
    if (segmented.empty()) (void)run(plain, ~0u, img_texels);   // (the model, checked against the module without the bit)
    size_t steps{};
    for (const u32 presence : {3u, 2u, 1u, 0u}) steps += run(guarded, presence, lanes);
    std::printf("%s: presence bits on the CPU (texture buffer in %u pieces, image buffer in %u; 0: whole), presence 3, 2, 1 and 0 "
                "over %u lanes, %zu instructions: %zu differences\n", name.c_str(), tex_pieces, img_pieces, lanes, steps, wrong);
    if (wrong) fail(name, "the presence bits' CPU runs differ from what null descriptors give");
}

TextureDescriptor texture_desc(TextureType type, u32 count, u32 offset, bool multisample = false) {
    return {.type = type, .is_depth = false, .is_multisample = multisample, .is_integer = false, .has_secondary = false,
            .cbuf_index = 0, .cbuf_offset = offset, .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
            .secondary_shift_left = 0, .count = count, .size_shift = 0};
}
ImageDescriptor image_desc(TextureType type, u32 count, u32 offset) {
    return {.type = type, .format = ImageFormat::R32_UINT, .is_written = true, .is_read = true, .is_integer = true, .cbuf_index = 0,
            .cbuf_offset = offset, .count = count, .size_shift = 0};
}

/// Fragment: every sampled image type's size query (and levels; samples for the multisampled one) and a LOD query, a handle
/// table's (4 textures) at an index read from c0, and every storage image type's read, write and atomic. Descriptors: textures
/// 1D, 1D array, 2D, 2D array, 3D, cube, cube array, 2D multisampled, the table; images 1D, 1D array, 2D, 2D array, 3D
constexpr std::array<TextureType, 8> kSampledTypes{TextureType::Color1D, TextureType::ColorArray1D, TextureType::Color2D,
                                                   TextureType::ColorArray2D, TextureType::Color3D, TextureType::ColorCube,
                                                   TextureType::ColorArrayCube, TextureType::Color2D};
constexpr std::array<TextureType, 5> kStorageTypes{TextureType::Color1D, TextureType::ColorArray1D, TextureType::Color2D,
                                                   TextureType::ColorArray2D, TextureType::Color3D};
void build_images(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Fragment;
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 x{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))};
    using Op = IR::Opcode;
    for (u32 d = 0; d <= kSampledTypes.size(); ++d) {
        IR::TextureInstInfo info{};
        info.type.Assign(d == kSampledTypes.size() ? TextureType::Color2D : kSampledTypes[d]);
        info.descriptor_index.Assign(d);
        const IR::Value index{d == kSampledTypes.size() ? IR::Value{x} : IR::Value{ir.Imm32(0u)}};   // (the table: dynamic)
        (void)append(b, Op::ImageQueryDimensions, {index, ir.Imm32(0u), IR::Value{d == 7}}, info.raw);
        if (d == 2) {
            const IR::Value coords{ir.CompositeConstruct(ir.Imm32(0.25f), ir.Imm32(0.75f))};
            (void)append(b, Op::ImageQueryLod, {ir.Imm32(0u), coords}, info.raw);
        }
    }
    for (u32 d = 0; d < kStorageTypes.size(); ++d) {
        IR::TextureInstInfo info{};
        info.type.Assign(kStorageTypes[d]);
        info.descriptor_index.Assign(d);
        info.image_format.Assign(ImageFormat::R32_UINT);
        const u32 dims{kStorageTypes[d] == TextureType::Color1D ? 1u : kStorageTypes[d] == TextureType::ColorArray1D ||
                                                                           kStorageTypes[d] == TextureType::Color2D ? 2u : 3u};
        const IR::Value coords{dims == 1 ? IR::Value{x} : dims == 2 ? ir.CompositeConstruct(x, x) : ir.CompositeConstruct(x, x, x)};
        const IR::Value read{append(b, Op::ImageRead, {ir.Imm32(0u), coords}, info.raw)};
        append(b, Op::ImageWrite, {ir.Imm32(0u), coords, read}, info.raw);
        (void)append(b, Op::ImageAtomicIAdd32, {ir.Imm32(0u), coords, ir.Imm32(1u)}, info.raw);
    }
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Fragment, {1, 1, 1}};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    for (u32 d = 0; d < kSampledTypes.size(); ++d)
        f.program.info.texture_descriptors.push_back(texture_desc(kSampledTypes[d], 1, 0x80 + 8 * d, d == 7));
    f.program.info.texture_descriptors.push_back(texture_desc(TextureType::Color2D, 4, 0x100));
    for (u32 d = 0; d < kStorageTypes.size(); ++d) f.program.info.image_descriptors.push_back(image_desc(kStorageTypes[d], 1, 0x140 + 8 * d));
}

/// Fragment: a texel fetch of a 2D texture (bounded by FetchInBounds, not a presence reader: a dummy's texels are 0) and nothing
/// else of a descriptor: with the bit on, byte for byte as without it
void build_sample(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Fragment;
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 x{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))};
    IR::TextureInstInfo info{};
    info.type.Assign(TextureType::Color2D);
    (void)append(b, IR::Opcode::ImageFetch, {ir.Imm32(0u), ir.CompositeConstruct(x, x), IR::Value{}, ir.Imm32(0u), IR::Value{}}, info.raw);
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Fragment, {1, 1, 1}};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.texture_descriptors.push_back(texture_desc(TextureType::Color2D, 1, 0x80));
}

// ---- the presence map (backend/bindings.h's numbering, through the real back end) for the synthetic programs of
// reports/TexelDesc-files/presence-programs.json, which the parent compares with TexelDesc's (vk_draw.cpp build_descriptors') ----

constexpr std::array<const char*, 4> kPresenceKinds{"texture_buffer", "image_buffer", "texture", "image"};
struct PresenceStage {
    std::string stage;   // (compute, vertex, fragment, task_cs, mesh_cs, generated_vertex)
    std::array<std::vector<u32>, 4> counts;   // (by kPresenceKinds: each descriptor's count, in its Info list's order)
};
struct PresenceProgram {
    std::string name;
    std::vector<PresenceStage> stages;
};
/// TexelDesc's programs (presence-programs.json e8c4c619...), used when the driver passes none
std::vector<PresenceProgram> builtin_presence_programs() {
    return {{"compute", {{"compute", {{{1, 1}, {1}, {1, 4}, {1}}}}}},
            {"graphics", {{"vertex", {{{1}, {}, {2}, {}}}}, {"fragment", {{{1}, {1, 1}, {1, 3}, {1}}}}}},
            {"mesh-fallback", {{"task_cs", {{{1}, {}, {1}, {}}}}, {"mesh_cs", {{{}, {1}, {2}, {1}}}},
                               {"generated_vertex", {{{}, {}, {}, {}}}}, {"fragment", {{{1}, {}, {1, 2}, {}}}}}},
            {"wide", {{"compute", {{{1, 1}, {1}, {16, 12}, {1, 1}}}}}}};
}
/// The driver's text form of presence-programs.json: "program <name>", then "stage <stage> <tb> <ib> <tex> <img>" lines, each list
/// its counts joined by commas, "-" for none
std::vector<PresenceProgram> read_presence_programs(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot read " + path);
    std::vector<PresenceProgram> out;
    std::string word;
    while (file >> word) {
        if (word == "program") {
            out.emplace_back();
            file >> out.back().name;
        } else if (word == "stage" && !out.empty()) {
            PresenceStage s;
            file >> s.stage;
            for (auto& list : s.counts) {
                std::string text;
                file >> text;
                for (size_t at = 0; text != "-" && at < text.size();) {
                    const size_t comma{std::min(text.find(',', at), text.size())};
                    list.push_back(static_cast<u32>(std::stoul(text.substr(at, comma - at))));
                    at = comma + 1;
                }
            }
            out.back().stages.push_back(std::move(s));
        } else {
            throw std::runtime_error("bad presence program line at " + word);
        }
    }
    return out;
}

/// One stage of a presence program: each element of each descriptor read once, with an immediate index, in the numbering's order
/// (texture buffers and textures by a size query, image buffers and storage images, R32 UINT 2D, by a read)
void build_presence_stage(Fixture& f, const PresenceStage& s, Stage stage) {
    IR::Block& b{f.block()};
    f.program.stage = stage;
    const bool workgroups{stage == Stage::Compute || stage == Stage::Task || stage == Stage::Mesh};
    f.program.workgroup_size = {workgroups ? 32u : 1u, 1, 1};
    if (stage == Stage::Task || stage == Stage::Mesh) {
        f.program.mesh.payload_words = 1;
        f.program.mesh.max_vertices = stage == Stage::Mesh ? 1 : 0;
        f.program.mesh.max_primitives = stage == Stage::Mesh ? 1 : 0;
        f.program.output_vertices = stage == Stage::Mesh ? 1 : 0;
    }
    f.single(b);
    IR::IREmitter ir{b};
    // (a mesh stage's Prologue declares the fallback epilogue's variables, EmitMeshPrologue: every translated program has one)
    if (stage == Stage::Task || stage == Stage::Mesh) ir.Prologue();
    using Op = IR::Opcode;
    for (u32 kind = 0; kind < 4; ++kind)
        for (u32 d = 0; d < s.counts[kind].size(); ++d)
            for (u32 e = 0; e < s.counts[kind][d]; ++e) {
                IR::TextureInstInfo info{};
                info.descriptor_index.Assign(d);
                info.type.Assign(kind < 2 ? TextureType::Buffer : TextureType::Color2D);
                if (kind % 2 == 0) {
                    (void)append(b, Op::ImageQueryDimensions, {ir.Imm32(e), ir.Imm32(0u), IR::Value{true}}, info.raw);
                } else {
                    info.image_format.Assign(ImageFormat::R32_UINT);
                    const IR::Value coords{kind == 1 ? IR::Value{ir.Imm32(0u)} : ir.CompositeConstruct(ir.Imm32(0u), ir.Imm32(0u))};
                    (void)append(b, Op::ImageRead, {ir.Imm32(e), coords}, info.raw);
                }
            }
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{stage, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    u32 offset{0x80};
    for (const u32 c : s.counts[0])
        f.program.info.texture_buffer_descriptors.push_back({.has_secondary = false, .cbuf_index = 0, .cbuf_offset = offset += 8,
                                                             .shift_left = 0, .secondary_cbuf_index = 0, .secondary_cbuf_offset = 0,
                                                             .secondary_shift_left = 0, .count = c, .size_shift = 0});
    for (const u32 c : s.counts[1])
        f.program.info.image_buffer_descriptors.push_back({.format = ImageFormat::R32_UINT, .is_written = false, .is_read = true,
                                                           .is_integer = true, .cbuf_index = 0, .cbuf_offset = offset += 8, .count = c,
                                                           .size_shift = 0});
    for (const u32 c : s.counts[2]) f.program.info.texture_descriptors.push_back(texture_desc(TextureType::Color2D, c, offset += 8));
    for (const u32 c : s.counts[3]) f.program.info.image_descriptors.push_back(image_desc(TextureType::Color2D, c, offset += 8));
    f.program.info.uses_image_buffers = !s.counts[1].empty();
}

/// Each presence program's stages emitted in order with one Bindings and the bit on, as vk_shader.cpp translate_into and
/// translate_mesh_into do (the mesh fallback's generated vertex stage from the mesh program with its Info emptied); every bit read
/// taken from the module (presence_reads) and compared with the numbering's (a counter over the stages' elements in order); each
/// stage's member covers its own highest bit; Program::presence_words is ceil(total / 32). Prints the PRESENCE lines
/// tests/test_seg_shader.py writes presence-map.json from
void presence_map(const std::vector<PresenceProgram>& programs, const Profile& renderer) {
    const Profile on{with_null(renderer)};
    for (const PresenceProgram& program : programs) {
        Backend::Bindings bindings{};
        u32 counter{};
        std::string stages;
        IR::Program mesh_program_info{};   // (the mesh stage's MeshInfo, for the generated vertex stage)
        for (size_t index = 0; index < program.stages.size(); ++index) {
            const PresenceStage& s{program.stages[index]};
            stages += (index ? "," : "") + s.stage;
            RuntimeInfo rt{};
            Stage stage{Stage::Compute};
            if (s.stage == "vertex") stage = Stage::VertexB;
            else if (s.stage == "fragment") stage = Stage::Fragment;
            else if (s.stage == "task_cs") stage = Stage::Task, rt.mesh_fallback = true;
            else if (s.stage == "mesh_cs") stage = Stage::Mesh, rt.mesh_fallback = true, rt.mesh_fallback_task = true,
                                           rt.mesh_fallback_task_threads = 32;
            else if (s.stage == "generated_vertex") stage = Stage::VertexB, rt.mesh_fallback = true, rt.mesh_fallback_vertex = true;
            else if (s.stage != "compute") throw std::runtime_error("unknown presence stage " + s.stage);
            rt.mesh_fallback_capacity = Backend::SPIRV::MESH_FALLBACK_CAPACITY;
            Fixture f;
            build_presence_stage(f, s, stage);
            if (s.stage == "generated_vertex") {
                for (const auto& list : s.counts)
                    if (!list.empty()) throw std::runtime_error("a generated vertex stage with descriptors");
                f.program.info = Info{};
                f.program.mesh = mesh_program_info.mesh;
            }
            if (s.stage == "mesh_cs") mesh_program_info.mesh = f.program.mesh;
            const std::vector<u32> code{Backend::SPIRV::EmitSPIRV(on, rt, f.program, bindings)};
            const std::string module{"null-presence-" + program.name + "-" + std::to_string(index) + "-" + s.stage};
            save(module, code);
            const Module m{parse(code)};
            const std::vector<u32> read{presence_reads(m, m.entry)};
            size_t at{};
            u32 highest{};
            bool any{};
            for (u32 kind = 0; kind < 4; ++kind)
                for (u32 d = 0; d < s.counts[kind].size(); ++d)
                    for (u32 e = 0; e < s.counts[kind][d]; ++e, ++counter, ++at) {
                        const u32 bit{at < read.size() ? read[at] : ~0u};
                        if (bit != counter)
                            fail(module, std::string("element ") + std::to_string(e) + " of " + kPresenceKinds[kind] + " " +
                                             std::to_string(d) + " reads bit " + std::to_string(static_cast<int>(bit)) + ", not " +
                                             std::to_string(counter));
                        std::printf("PRESENCE program=%s stage=%zu kind=%s desc=%u element=%u bit=%u\n", program.name.c_str(), index,
                                    kPresenceKinds[kind], d, e, bit);
                        highest = counter, any = true;
                    }
            if (read.size() != at) fail(module, std::to_string(read.size()) + " presence reads for " + std::to_string(at) + " elements");
            check_presence_member(module, code, any ? highest / 32 + 1 : 0);
        }
        const u32 words{bindings.presence_read ? (bindings.presence + 31) / 32 : 0};
        if (bindings.presence != counter) fail(program.name, "Bindings::presence " + std::to_string(bindings.presence) + ", not " + std::to_string(counter));
        if (words != (counter + 31) / 32) fail(program.name, "presence words " + std::to_string(words));
        std::printf("PRESENCE_PROGRAM name=%s stages=%s total=%u words=%u\n", program.name.c_str(), stages.c_str(), counter, words);
    }
}

/// Everything of NullShader's: the modules with the bit on (spirv-val by the driver), their structure, and the CPU runs
void null_shader(const Profile& renderer, const Profile& native_fadd, const Profile& narrow, const char* presence_file) {
    using Kind = SegEntry::Kind;
    const Profile on{with_null(renderer)};
    const auto module_of{[](const std::function<void(Fixture&)>& build, const Profile& p, const std::vector<SegEntry>& segmented,
                            size_t* direct = nullptr) {
        Fixture f;
        build(f);
        if (direct) *direct = direct_storage_ops(f.program);
        RuntimeInfo rt{};
        rt.segmented = segmented;
        return emit(f, p, rt);
    }};
    // (the storage guard: every direct access guarded, no presence member; the segmented helpers measure their last piece)
    const std::vector<SegEntry> storage3{{Kind::Storage, 0, 3}}, arm_e4{{Kind::Storage, 0, 4}};
    const std::vector<std::tuple<std::string, std::function<void(Fixture&)>, Profile, std::vector<SegEntry>>> storage_cases{
        {"null-storage", [](Fixture& f) { build_storage(f, true); }, on, {}},
        {"null-storage-native-fadd", [](Fixture& f) { build_storage(f, true); }, with_null(native_fadd), {}},
        {"null-storage-narrow", [](Fixture& f) { build_storage(f, false); }, with_null(narrow), {}},
        {"null-fragment", build_fragment, on, {}},
        {"null-arm-e", build_arm_e, on, {}},
        {"null-global", [](Fixture& f) { build_global(f, false); }, on, {}},
        {"null-global-native", [](Fixture& f) { build_global(f, true); }, on, {}},
        {"nullseg-storage", [](Fixture& f) { build_storage(f, true); }, on, storage3},
        {"nullseg-storage-narrow", [](Fixture& f) { build_storage(f, false); }, with_null(narrow), storage3},
        {"nullseg-arm-e", build_arm_e, on, arm_e4},
        {"nullseg-global", [](Fixture& f) { build_global(f, false); }, on, {{Kind::Storage, 0, 3}, {Kind::Table, 1, 2}}}};
    for (const auto& [name, build, profile, segmented] : storage_cases) {
        size_t direct{};
        const std::vector<u32> code{module_of(build, profile, segmented, &direct)};
        save(name, code);
        check_null_storage(name, code, direct);
        check_presence_member(name, code, 0);
        if (!segmented.empty() && segmented[0].kind == Kind::Storage && name.find("global") == std::string::npos) {
            check_last_piece(name, code, "seg_ssbo", segmented[0].pieces, true);
            check_last_piece(name + " (no bit)", module_of(build, renderer, segmented), "seg_ssbo", segmented[0].pieces, false);
        }
        if (module_of(build, profile, segmented) != code) fail(name, "a second emission differs");
    }
    {   // (the miss log, RX_VK_MISS_LOG's c0+0xff0: its counter and pairs guarded by its length)
        const auto build{[](Fixture& f) {
            build_global(f, false);
            // (before the table: the back end finds the log by its descriptor index in ssbos, which counts single descriptors)
            auto& list{f.program.info.storage_buffers_descriptors};
            list.insert(list.begin() + 1, {0, 0xff0, 1, true});
        }};
        const std::vector<u32> code{module_of(build, on, {})};
        save("null-global-misslog", code);
        const Module m{parse(code)};
        u32 miss{~0u};
        for (const auto& [variable, binding] : m.bindings)
            if (m.names.contains(variable) && m.names.at(variable) == "ssbo1") miss = binding;   // (the second single descriptor)
        size_t lengths{};
        for (const Inst& in : m.insts)
            lengths += in.op == spv::Op::OpArrayLength && m.bindings.contains(in.words[2]) && m.bindings.at(in.words[2]) == miss;
        if (miss == ~0u || lengths == 0) fail("null-global-misslog", "the miss log's accesses not guarded by its length");
        std::printf("null-global-misslog: %zu OpArrayLength of the miss log (binding %u)\n", lengths, miss);
    }
    // (the presence bits: the texel and image programs read them, a member at 88; a program reading none is unchanged)
    for (const bool bounds : {false, true}) {
        Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = bounds;
        const std::string suffix{bounds ? "-bounds" : ""};
        const std::vector<std::pair<std::string, std::vector<SegEntry>>> texel_cases{
            {"null-texel" + suffix, {}}, {"nullseg-texel-texbuf" + suffix, {{Kind::TexBuf, 0, 3}}},
            {"nullseg-texel-imgbuf" + suffix, {{Kind::ImgBuf, 0, 2}}}};
        for (const auto& [name, segmented] : texel_cases) {
            const std::vector<u32> code{module_of(build_texel, on, segmented)};
            save(name, code);
            check_presence_member(name, code, 1);
            const Module m{parse(code)};
            const std::vector<u32> reads{presence_reads(m, m.entry)};
            // (the texture buffer's fetch and size, bit 0; the image buffer's read, write and two atomics, bit 1)
            if (reads != std::vector<u32>{0, 0, 1, 1, 1, 1}) fail(name, "the texel program reads other presence bits");
            if (!segmented.empty() && segmented[0].kind == Kind::ImgBuf) check_last_piece(name, code, "seg_imgbuf", 2, true);
        }
        Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = false;
    }
    {
        const std::vector<u32> code{module_of(build_images, on, {})};
        save("null-images", code);
        check_presence_member("null-images", code, 1);
        const Module m{parse(code)};
        std::vector<u32> want;
        for (u32 d = 0; d < kSampledTypes.size(); ++d) {
            want.push_back(d);
            if (d == 2) want.push_back(d);   // (the LOD query)
        }
        want.push_back(~0u);   // (the table, at a dynamic index: base 8 plus it, clamped to 3)
        for (u32 d = 0; d < kStorageTypes.size(); ++d) want.insert(want.end(), {12 + d, 12 + d, 12 + d});
        const std::vector<u32> reads{presence_reads(m, m.entry)};
        if (reads != want) fail("null-images", "the images' presence reads are not each element's bit");
        std::printf("null-images: %zu presence reads, each its element's bit\n", reads.size());
    }
    {
        Fixture a;
        Fixture b;
        build_sample(a);
        build_sample(b);
        const std::vector<u32> with_bit{emit(a, on, {})};
        save("null-sample", with_bit);
        if (with_bit != emit(b, renderer, {})) fail("null-sample", "the profile bit alone changed a program that reads no bit");
        check_presence_member("null-sample", with_bit, 0);
        std::printf("null-sample: with the bit and nothing to guard, byte for byte as without it\n");
    }
    // (the texel codecs with the bit: every module validates; on the CPU with every bit set, none, and the texture buffer's alone)
    Profile codecs{on};
    codecs.support_texel_codecs = true;
    const std::vector<SegEntry> codec_pieces{{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}, {Kind::ImgBuf, 1, 4}};
    for (u32 c = static_cast<u32>(TexelCodec::NativeUint); c < static_cast<u32>(TexelCodec::Count); ++c) {
        const TexelCodec codec{static_cast<TexelCodec>(c)};
        const bool carrier{IsTexelCarrierCodec(codec)};
        RuntimeInfo rt{};
        rt.texel_codecs = {{Kind::TexBuf, 0, codec}};
        if (carrier) {
            rt.texel_codecs.push_back({Kind::ImgBuf, 0, codec});
            rt.texel_codecs.push_back({Kind::ImgBuf, 1, codec});
        }
        Fixture f;
        build_texel_codec(f, 1);
        const std::vector<u32> code{emit(f, codecs, rt)};
        save(std::string("nullcodec-") + TexelCodecName(codec), code);
        check_presence_member(std::string("nullcodec-") + TexelCodecName(codec), code, 1);
        rt.segmented = codec_pieces;
        Fixture g;
        build_texel_codec(g, 1);
        const std::vector<u32> seg{emit(g, codecs, rt)};
        save(std::string("nullcodecseg-") + TexelCodecName(codec), seg);
        if (!carrier) continue;
        for (const u32 presence : {7u, 0u, 1u}) {
            test_codec_entry(std::string("nullcodec-") + TexelCodecName(codec), code, codec, {0, 0, 0}, presence);
            test_codec_entry(std::string("nullcodecseg-") + TexelCodecName(codec), seg, codec, {3, 2, 4}, presence);
        }
    }
    // (the CPU runs)
    test_storage_cpu("null-run-storage", renderer);
    test_storage_cpu("null-run-storage-narrow", narrow);
    test_texel_cpu("null-run-texel", {});
    test_texel_cpu("null-run-texel-seg", {{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}});
    presence_map(presence_file ? read_presence_programs(presence_file) : builtin_presence_programs(), renderer);
}

// ---- MslArrayPtr (reports/2026-11-14-msl-arrayptr.md): every compare-exchange loop the back end writes for a storage buffer, and a
// storage buffer table's global atomics and loops, run on the CPU in programs MslArrayPtr's GPU probe runs too (its generator
// includes this file). A descriptor bound as pieces has its loops written out in the piece (CasLoopHere): SPIRV-Cross's MSL cannot
// pass a pointer into a storage buffer array to a function. Each run's words go to <module>.cpurun, which test_seg_shader.py
// --changed-segmented compares with the base tree's: the same results before and after ----

/// (run on the CPU and the GPU) Compute, 64 lanes a workgroup, lane w = workgroup * 64 + lane, its 16 bytes at 16w of storage buffer
/// 0: an increment loop at +0 (to 0xffffffff), a decrement loop at +4 (from 0x1000), a float add of 1.5 at +8 (a loop where the
/// device has no float add), f32x2 add, min and max of (1, 2) at +12 (packed halves), then an 8-bit store of w at +1 and a 16-bit
/// one at +6 (the narrow profile's loops); each atomic's return to storage buffer 1, 8 words a lane at 32w
void build_cas_run(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    const IR::U32 at{ir.ShiftLeftLogical(w, ir.Imm32(4u))};
    const IR::U32 out{ir.ShiftLeftLogical(w, ir.Imm32(5u))};
    const auto plus{[&](const IR::U32& v, u32 n) { return IR::U32{ir.IAdd(v, ir.Imm32(n))}; }};
    const IR::Value d0{ir.Imm32(0u)}, d1{ir.Imm32(1u)};
    using Op = IR::Opcode;
    const auto put{[&](u32 word, const IR::Value& v) { append(b, Op::WriteStorage32, {d1, plus(out, word * 4), v}); }};
    put(0, append(b, Op::StorageAtomicInc32, {d0, at, ir.Imm32(0xffffffffu)}));
    put(1, append(b, Op::StorageAtomicDec32, {d0, plus(at, 4), ir.Imm32(0x1000u)}));
    put(2, ir.BitCast<IR::U32>(IR::F32{append(b, Op::StorageAtomicAddF32, {d0, plus(at, 8), ir.Imm32(1.5f)})}));
    const IR::Value pair{ir.CompositeConstruct(ir.Imm32(1.0f), ir.Imm32(2.0f))};
    put(3, append(b, Op::StorageAtomicAddF32x2, {d0, plus(at, 12), pair}));
    put(4, append(b, Op::StorageAtomicMinF32x2, {d0, plus(at, 12), pair}));
    put(5, append(b, Op::StorageAtomicMaxF32x2, {d0, plus(at, 12), pair}));
    append(b, Op::WriteStorageU8, {d0, plus(at, 1), w});
    append(b, Op::WriteStorageU16, {d0, plus(at, 6), w});
    IR::IREmitter tail{b};
    tail.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, true});
}

/// build_cas_run's storage buffer 0 for lanes lanes: values every GPU computes exactly (the float add's halves and sums of small
/// numbers), the counters below their limits and at them
std::vector<u32> cas_run_data(u32 lanes) {
    std::vector<u32> d(lanes * 4);
    for (u32 w = 0; w < lanes; ++w) {
        const auto half{[](float v) {
            u32 x;
            std::memcpy(&x, &v, 4);
            return x;
        }};
        d[4 * w] = w % 5 == 0 ? 0xffffffffu : w * 0x01010101u;          // (the increment: wraps at 0xffffffff)
        d[4 * w + 1] = w % 7 == 0 ? 0u : (w % 3 == 0 ? 0x2000u : w);   // (the decrement: 0 and above 0x1000 give 0x1000)
        d[4 * w + 2] = half(static_cast<float>(w) * 0.25f - 8.0f);
        // (two halves: (w % 9 - 4) / 2 and (w % 6) / 4, exact in f16, as are their sums with 1 and 2)
        const u32 lo{spirv_run::Machine::HalfOf(half((static_cast<float>(w % 9) - 4.0f) * 0.5f))};
        const u32 hi{spirv_run::Machine::HalfOf(half(static_cast<float>(w % 6) * 0.25f))};
        d[4 * w + 3] = lo | hi << 16;
    }
    return d;
}

/// A run's words, as <module>.cpurun holds them: storage buffer 1 (or 0: the table run's), then each piece's memory, then the
/// storage reads past, reads at zero, writes past and atomics counted
std::vector<u32> cas_run(const std::vector<u32>& code, u32 lanes, const std::vector<std::pair<std::vector<u32>, u32>>& pieces) {
    spirv_run::Machine m{code};
    for (u32 j = 0; j < pieces.size(); ++j) {
        m.storage_elements[{0, j}] = pieces[j].first;
        m.storage_range[{0, j}] = pieces[j].second;
    }
    m.storage[1].assign(lanes * 8, 0);
    for (u32 l = 0; l < lanes; ++l) m.RunEntry({l / 64, 0, 0}, {l % 64, 0, 0});
    std::vector<u32> words{m.storage[1]};
    for (u32 j = 0; j < pieces.size(); ++j) words.insert(words.end(), m.storage_elements.at({0, j}).begin(), m.storage_elements.at({0, j}).end());
    for (const size_t n : {m.storage_reads_past, m.storage_reads_at_zero, m.storage_writes_past, m.atomics}) words.push_back(static_cast<u32>(n));
    return words;
}

/// The table run's addresses: entry k of the table at kTableBase + k * kTableStride, 4096 bytes each; storage buffer 0 (c3+0x10)
/// far from them. Outside both of the page table's windows
constexpr u64 kTableBase{0x2000000000ull}, kTableStride{0x10000ull}, kTableOut{0x3000000000ull};

/// (run on the CPU and the GPU) Compute, lane w: a storage buffer table (descriptor 1, four entries at c0+0x40, 4096 bytes each)
/// reached only through global addresses: c3+0x80 holds entry 2's; at A = that + 16w, a load of +0, an atomic add of 3 at +4, a
/// compare-exchange at +8 expecting the word loaded there (it stores 0x600d), a float add of 1.5 at +12 (the global loop where
/// the device has no float add) and an 8-bit store of w at +1 (the global byte loop). Through storage buffer 0 (descriptor 0,
/// c3+0x10, a single one, bound whole: the bit guards it): the four returns at 32w, then an increment loop at 32w + 16 (to
/// 0xffffffff, its function given the buffer's block) and its return at 32w + 20
void build_table_run(Fixture& f) {
    IR::Block& b{f.block()};
    f.program.stage = Stage::Compute;
    f.program.workgroup_size = {64, 1, 1};
    f.single(b);
    IR::IREmitter ir{b};
    const IR::U32 w{ir.IAdd(ir.IMul(ir.WorkgroupIdX(), ir.Imm32(64u)), ir.LocalInvocationIdX())};
    const IR::U64 base{ir.PackUint2x32(ir.CompositeConstruct(ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x80u)),
                                                              ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x84u))))};
    const IR::U64 a{ir.IAdd(base, ir.UConvert(64, IR::U32{ir.ShiftLeftLogical(w, ir.Imm32(4u))}))};
    const auto at{[&](u32 n) { return IR::U64{ir.IAdd(a, ir.Imm64(u64{n}))}; }};
    const IR::U32 word{ir.LoadGlobal32(a)};
    const IR::Value added{ir.GlobalAtomicIAdd(at(4), ir.Imm32(3u))};
    const IR::U64 at8{at(8)};
    const IR::U32 expected{ir.LoadGlobal32(at8)};
    const IR::Value exchanged{ir.GlobalAtomicCompareExchange(at8, expected, ir.Imm32(0x600du))};
    const IR::Value summed{ir.GlobalAtomicF32Add(at(12), ir.Imm32(1.5f))};
    ir.WriteGlobalU8(at(1), w);
    const IR::U32 out{ir.ShiftLeftLogical(w, ir.Imm32(5u))};
    const IR::Value d0{ir.Imm32(0u)};
    using Op = IR::Opcode;
    const auto put{[&](u32 n, const IR::Value& v) { append(b, Op::WriteStorage32, {d0, ir.IAdd(out, ir.Imm32(n)), v}); }};
    put(0, word);
    put(4, added);
    put(8, exchanged);
    put(12, ir.BitCast<IR::U32>(IR::F32{summed}));
    put(20, append(b, Op::StorageAtomicInc32, {d0, ir.IAdd(out, ir.Imm32(16u)), ir.Imm32(0xffffffffu)}));
    ir.Epilogue();
    f.finish();
    TestEnvironment env{Stage::Compute, f.program.workgroup_size};
    Optimization::CollectShaderInfoPass(env, f.program);
    add_cbuf(f.program.info, 0);   // (c0 the table's, read by the back end alone; c3 the program's)
    add_cbuf(f.program.info, 3);
    f.program.info.used_constant_buffer_types |= IR::Type::U32 | IR::Type::U32x2;
    f.program.info.storage_buffers_descriptors.push_back({3, 0x10, 1, true});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x40, 4, true});
}

/// A module's binding of the variable OpName names so (~0: none)
u32 binding_named(const Module& m, const std::string& name) {
    for (const auto& [variable, title] : m.names)
        if (title == name && m.bindings.contains(variable)) return m.bindings.at(variable);
    return ~0u;
}

/// What build_table_run's run is given: c0 and c3's words, the table's four entries (entry 2 the lanes'), storage buffer 0
struct TableRunData {
    std::vector<u32> c0, c3;
    std::array<std::vector<u32>, 4> entries;
    std::vector<u32> out;
};
TableRunData table_run_data(u32 lanes) {
    TableRunData d;
    d.c0.assign(64, 0);
    d.c3.assign(64, 0);
    for (u32 k = 0; k < 4; ++k) {   // (entry k at c0+0x40+16k: its address, then its size)
        const u64 address{kTableBase + k * kTableStride};
        d.c0[0x40 / 4 + 4 * k] = static_cast<u32>(address);
        d.c0[0x40 / 4 + 4 * k + 1] = static_cast<u32>(address >> 32);
        d.c0[0x40 / 4 + 4 * k + 2] = 4096;
        d.entries[k].assign(1024, 0);
        for (u32 i = 0; i < 1024; ++i) d.entries[k][i] = 0x51ed0000u + k * 0x1000u + i;
    }
    d.c3[0x10 / 4] = static_cast<u32>(kTableOut);   // (storage buffer 0: its address and size, apart from the table's)
    d.c3[0x10 / 4 + 1] = static_cast<u32>(kTableOut >> 32);
    d.c3[0x18 / 4] = lanes * 32;
    const u64 lanes_base{kTableBase + 2 * kTableStride};
    d.c3[0x80 / 4] = static_cast<u32>(lanes_base);
    d.c3[0x84 / 4] = static_cast<u32>(lanes_base >> 32);
    for (u32 w = 0; w < lanes; ++w) {   // (entry 2: the float add's word a float, exact plus 1.5)
        const float v{static_cast<float>(w) * 0.5f - 16.0f};
        std::memcpy(&d.entries[2][4 * w + 3], &v, 4);
    }
    d.out.assign(lanes * 8, 0);
    return d;
}

/// build_table_run's module run over that data: storage buffer 0's words, then the four entries', then the counters
std::vector<u32> table_run(const std::vector<u32>& code, u32 lanes) {
    const Module parsed{parse(code)};
    const u32 c0{binding_named(parsed, "c0")}, c3{binding_named(parsed, "c3")}, out{binding_named(parsed, "ssbo0")},
        table{binding_named(parsed, "ssbo_table0")};
    if (c0 == ~0u || c3 == ~0u || out == ~0u || table == ~0u) throw std::runtime_error("the table run's bindings not found");
    const TableRunData d{table_run_data(lanes)};
    spirv_run::Machine m{code};
    m.uniform[c0] = d.c0;
    m.uniform[c3] = d.c3;
    m.storage[out] = d.out;
    for (u32 k = 0; k < 4; ++k) m.storage_elements[{table, k}] = d.entries[k];
    m.push.assign(64, 0);   // (the page table's address: 0, none)
    for (u32 l = 0; l < lanes; ++l) m.RunEntry({l / 64, 0, 0}, {l % 64, 0, 0});
    std::vector<u32> words{m.storage.at(out)};
    for (u32 k = 0; k < 4; ++k) words.insert(words.end(), m.storage_elements.at({table, k}).begin(), m.storage_elements.at({table, k}).end());
    for (const size_t n : {m.storage_reads_past, m.storage_reads_at_zero, m.storage_writes_past, m.atomics}) words.push_back(static_cast<u32>(n));
    return words;
}

void save_run(const std::string& name, const std::vector<u32>& words) {
    std::ofstream file(out_dir / (name + ".cpurun"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * sizeof(u32)));
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
        std::exit(2);
    }
}

/// The runs: build_cas_run in both profiles, bound whole and in pieces of 1024, 2048 and 1024 bytes, without and with the bit
/// (with it, 64 lanes past the range too); the pieces' words and memory must be the whole one's. build_table_run without and with
/// the bit, against a model of what it does
void msl_arrayptr(const Profile& renderer, const Profile& narrow) {
    using Kind = SegEntry::Kind;
    const std::vector<SegEntry> three{{Kind::Storage, 0, 3}};
    size_t wrong{};
    for (const auto& [suffix, profile] : {std::pair<std::string, Profile>{"", renderer}, {"-narrow", narrow}}) {
        for (const bool bit : {false, true}) {
            const u32 lanes{bit ? kRunLanes : 256U};
            const std::vector<u32> data{cas_run_data(kRunLanes)};
            const auto slice{[&](size_t from, size_t to, size_t extra) {
                std::vector<u32> v(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(to));
                v.resize(v.size() + extra, 0);
                return v;
            }};
            const std::string name{"msl-cas" + suffix + (bit ? "-null" : "")};
            std::array<std::vector<u32>, 2> runs;
            for (const bool seg : {false, true}) {
                Fixture f;
                build_cas_run(f);
                RuntimeInfo rt{};
                if (seg) rt.segmented = three;
                const std::vector<u32> code{emit(f, bit ? with_null(profile) : profile, rt)};
                save(name + (seg ? "-seg" : ""), code);
                runs[seg] = seg ? cas_run(code, lanes, {{slice(0, 256, 0), 1024}, {slice(256, 768, 0), 2048}, {slice(768, 1024, 1024), 1024}})
                                : cas_run(code, lanes, {{slice(0, 1024, 256), 4096}});
                save_run(name + (seg ? "-seg" : ""), runs[seg]);
            }
            // (the same words; the pieces' memory, joined, the whole one's; the counters but the atomics' alike)
            const size_t out_words{lanes * 8U};
            const std::vector<u32>& whole{runs[0]};
            const std::vector<u32>& seg{runs[1]};
            const bool words_same{std::equal(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(out_words), seg.begin())};
            const auto at{[&](const std::vector<u32>& v, size_t i) { return v.begin() + static_cast<std::ptrdiff_t>(out_words + i); }};
            const bool memory_same{std::equal(at(whole, 0), at(whole, 1024), at(seg, 0))};
            const bool atomics_same{whole.back() == seg.back()};
            if (!words_same || !memory_same || !atomics_same) {
                ++wrong;
                std::printf("  %s: in pieces: words %d, memory %d, atomics %u and %u\n", name.c_str(), words_same, memory_same,
                            whole.back(), seg.back());
            }
            std::printf("%s: %u lanes, whole and in 3 pieces: the same words and memory, %u atomics\n", name.c_str(), lanes, whole.back());
        }
    }
    for (const bool bit : {false, true}) {
        const std::string name{std::string("msl-table") + (bit ? "-null" : "")};
        Fixture f;
        build_table_run(f);
        const std::vector<u32> code{emit(f, bit ? with_null(renderer) : renderer, {})};
        save(name, code);
        const std::vector<u32> run{table_run(code, 256)};
        save_run(name, run);
        TableRunData model{table_run_data(256)};
        std::vector<u32>& lanes_entry{model.entries[2]};
        for (u32 w = 0; w < 256; ++w) {
            u32* const word{&lanes_entry[4 * w]};
            u32* const out{&model.out[8 * w]};
            out[0] = word[0];
            out[1] = word[1];
            word[1] += 3;
            out[2] = word[2];
            word[2] = 0x600du;
            out[3] = word[3];
            float v;
            std::memcpy(&v, &word[3], 4);
            v += 1.5f;
            std::memcpy(&word[3], &v, 4);
            word[0] = (word[0] & ~0xff00u) | (w & 0xffu) << 8;
            out[5] = out[4];   // (the increment from 0: returns 0, leaves 1)
            out[4] = 1;
        }
        std::vector<u32> want{model.out};
        for (const std::vector<u32>& entry : model.entries) want.insert(want.end(), entry.begin(), entry.end());
        const bool same{std::equal(want.begin(), want.end(), run.begin())};
        if (!same) ++wrong;
        std::printf("%s: the table's global atomics, loops and stores and storage buffer 0's increment as the model: %s; %u atomics, "
                    "%u writes past\n", name.c_str(), same ? "yes" : "NO", run.back(), run[run.size() - 2]);
    }
    if (wrong) fail("msl-arrayptr", "a compare-exchange loop's CPU run differs (in pieces from whole, or the table's from its model)");
}

// ---- TexOrder (Profile::materialize_image_reads, reports/2026-11-14-tex-order.md): SPIRV-Cross prints an OpImageRead's result,
// and a pure read helper's call, where the value is first used, after the same invocation's later writes and atomics on that image
// (MoltenVK, TO-01 on the GPU). With the flag every storage image and image buffer read, and every read helper's call, is stored to a
// variable right at the read. The order-* modules are made with the flag where the tree has it: against a tree without it (--source)
// they are the plain modules, and the rule below fails, as it must ----

/// The profile with the flag, where this tree's Profile has it
template <typename P>
P with_order(P p) {
    if constexpr (requires(P& q) { q.materialize_image_reads = true; }) {
        p.materialize_image_reads = true;
    }
    return p;
}

/// The read-in-place rule: every OpImageRead whose function does not return it, and every call of a function that returns an
/// OpImageRead's result (a read helper), is followed at once by an OpStore of that result to a Private or Function variable.
/// Returns the reads and calls that break it; *checked counts those looked at
size_t reads_out_of_place(const std::vector<u32>& code, size_t* checked) {
    struct Op { spv::Op op; std::vector<u32> w; u32 function; };
    std::vector<Op> ops;
    std::map<u32, u32> variable_class;
    u32 function{};
    for (size_t at = 5; at < code.size();) {
        const u32 count{code[at] >> 16};
        if (count == 0 || at + count > code.size()) throw std::runtime_error("bad SPIR-V");
        Op o{static_cast<spv::Op>(code[at] & 0xffff), std::vector<u32>(code.begin() + at + 1, code.begin() + at + count), 0};
        if (o.op == spv::Op::OpFunction) function = o.w[1];
        o.function = function;
        if (o.op == spv::Op::OpVariable) variable_class[o.w[1]] = o.w[2];
        if (o.op == spv::Op::OpFunctionEnd) function = 0;
        ops.push_back(std::move(o));
        at += count;
    }
    std::set<u32> reads, returned, helpers;
    for (const Op& o : ops) {
        if (o.op == spv::Op::OpImageRead) reads.insert(o.w[1]);
        if (o.op == spv::Op::OpReturnValue && reads.contains(o.w[0])) returned.insert(o.w[0]), helpers.insert(o.function);
    }
    const auto stored_at_once{[&](size_t i, u32 result) {
        if (i + 1 >= ops.size() || ops[i + 1].op != spv::Op::OpStore || ops[i + 1].w[1] != result) return false;
        const auto it{variable_class.find(ops[i + 1].w[0])};
        return it != variable_class.end() &&
               (it->second == static_cast<u32>(spv::StorageClassPrivate) || it->second == static_cast<u32>(spv::StorageClassFunction));
    }};
    size_t bad{};
    for (size_t i = 0; i < ops.size(); ++i) {
        const Op& o{ops[i]};
        const bool read{o.op == spv::Op::OpImageRead && !returned.contains(o.w[1])};
        const bool call{o.op == spv::Op::OpFunctionCall && helpers.contains(o.w[2])};
        if (!read && !call) continue;
        ++*checked;
        bad += !stored_at_once(i, o.w[1]);
    }
    return bad;
}

/// The barrier rule (TexOrder TO-03): every OpImageWrite, every atomic on an OpImageTexelPointer, and every call of a function doing
/// one of them (a write or atomic helper), outside such helpers, has an OpMemoryBarrier with ImageMemory semantics before it in its
/// block, with no image read, write, atomic or call between. A helper's own writes and atomics are ordered at its calls.
/// Returns those that break it; *checked counts those looked at
size_t writes_unfenced(const std::vector<u32>& code, size_t* checked) {
    struct Op { spv::Op op; std::vector<u32> w; u32 function; };
    std::vector<Op> ops;
    std::map<u32, u32> constants;
    std::set<u32> texel_pointers, entries;
    u32 function{};
    for (size_t at = 5; at < code.size();) {
        const u32 count{code[at] >> 16};
        if (count == 0 || at + count > code.size()) throw std::runtime_error("bad SPIR-V");
        Op o{static_cast<spv::Op>(code[at] & 0xffff), std::vector<u32>(code.begin() + at + 1, code.begin() + at + count), 0};
        if (o.op == spv::Op::OpFunction) function = o.w[1];
        o.function = function;
        if (o.op == spv::Op::OpConstant) constants[o.w[1]] = o.w[2];
        if (o.op == spv::Op::OpImageTexelPointer) texel_pointers.insert(o.w[1]);
        if (o.op == spv::Op::OpEntryPoint) entries.insert(o.w[1]);
        if (o.op == spv::Op::OpFunctionEnd) function = 0;
        ops.push_back(std::move(o));
        at += count;
    }
    const auto image_atomic{[&](const Op& o) {
        const u32 op{static_cast<u32>(o.op)};
        if (op < static_cast<u32>(spv::Op::OpAtomicLoad) || op > static_cast<u32>(spv::Op::OpAtomicXor)) return false;
        return texel_pointers.contains(o.op == spv::Op::OpAtomicStore ? o.w[0] : o.w[2]);
    }};
    std::set<u32> writers;   // (functions writing an image or taking an atomic on one, themselves or through a call)
    for (bool grew = true; grew;) {
        grew = false;
        for (const Op& o : ops) {
            const bool writes{o.op == spv::Op::OpImageWrite || image_atomic(o) ||
                              (o.op == spv::Op::OpFunctionCall && writers.contains(o.w[2]))};
            if (writes && o.function && writers.insert(o.function).second) grew = true;
        }
    }
    size_t bad{};
    for (size_t i = 0; i < ops.size(); ++i) {
        const Op& o{ops[i]};
        if (!o.function || (writers.contains(o.function) && !entries.contains(o.function))) continue;
        if (o.op != spv::Op::OpImageWrite && !image_atomic(o) && !(o.op == spv::Op::OpFunctionCall && writers.contains(o.w[2]))) continue;
        ++*checked;
        bool fenced{};
        for (size_t j = i; j-- > 0 && ops[j].function == o.function;) {
            const Op& p{ops[j]};
            if (p.op == spv::Op::OpMemoryBarrier) {
                const auto it{constants.find(p.w[1])};
                if (it != constants.end() && (it->second & static_cast<u32>(spv::MemorySemanticsImageMemoryMask))) {
                    fenced = true;
                    break;
                }
            }
            if (p.op == spv::Op::OpLabel || p.op == spv::Op::OpImageRead || p.op == spv::Op::OpImageWrite ||
                p.op == spv::Op::OpFunctionCall || image_atomic(p))
                break;
        }
        bad += !fenced;
    }
    return bad;
}

/// One module's entry point over lanes lanes after setup binds its buffers: its storage buffers' words and its texel views' elements
std::pair<std::map<u32, std::vector<u32>>, std::map<std::pair<u32, u32>, std::vector<u32>>> run_lanes(
    const std::vector<u32>& code, u32 lanes, const std::function<void(spirv_run::Machine&)>& setup) {
    spirv_run::Machine m{code};
    setup(m);
    for (u32 l = 0; l < lanes; ++l) m.RunEntry({l / 64, 0, 0}, {l % 64, 0, 0});
    std::map<std::pair<u32, u32>, std::vector<u32>> views;
    for (const auto& [key, view] : m.texels) views[key] = view.elements;
    return {m.storage, views};
}

void tex_read_order(const Profile& renderer) {
    using Kind = SegEntry::Kind;
    const bool bounds{Backend::SPIRV::fetch_bounds}, bounds_buffers{Backend::SPIRV::fetch_bounds_buffers};
    Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = true;   // (Apple's: mma_layout.h)
    struct Made { std::string name; std::vector<u32> on, off; };
    std::vector<Made> made;
    const auto make{[&](const std::string& name, const std::function<void(Fixture&)>& build, const Profile& profile, const RuntimeInfo& rt) {
        Fixture a, b;
        build(a);
        build(b);
        made.push_back({name, emit(a, with_order(profile), rt), emit(b, profile, rt)});
        save(name, made.back().on);
        return made.size() - 1;
    }};
    const std::vector<SegEntry> texel_pieces{{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}};
    RuntimeInfo seg{};
    seg.segmented = texel_pieces;
    const Profile null_renderer{with_null(renderer)};
    // (the image buffer program of NS4 and TO-01, whole and in pieces, without and with the NullShader bit)
    const size_t texel{make("order-texel", build_texel_run, renderer, {})};
    const size_t texel_seg{make("order-texel-seg", build_texel_run, renderer, seg)};
    const size_t null_texel{make("order-null-texel", build_texel_run, null_renderer, {})};
    const size_t null_texel_seg{make("order-null-texel-seg", build_texel_run, null_renderer, seg)};
    // (every storage image type's read, write and atomic; fragment)
    make("order-images", build_images, renderer, {});
    make("order-null-images", build_images, null_renderer, {});
    // (carrier codecs' element reads, whole and in pieces, without and with the bit)
    Profile codecs{renderer};
    codecs.support_texel_codecs = true;
    const std::vector<SegEntry> codec_pieces{{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}, {Kind::ImgBuf, 1, 4}};
    std::vector<std::pair<size_t, TexelCodec>> codec_made;
    for (const TexelCodec codec : {TexelCodec::Rgb8Unorm, TexelCodec::Rgb32Float}) {
        RuntimeInfo rt{};
        rt.texel_codecs = {{Kind::TexBuf, 0, codec}, {Kind::ImgBuf, 0, codec}, {Kind::ImgBuf, 1, codec}};
        RuntimeInfo rt_seg{rt};
        rt_seg.segmented = codec_pieces;
        const auto program{[](Fixture& f) { build_texel_codec(f, 1); }};
        const std::string name{TexelCodecName(codec)};
        codec_made.push_back({make("order-codec-" + name, program, codecs, rt), codec});
        codec_made.push_back({make("order-codecseg-" + name, program, codecs, rt_seg), codec});
        codec_made.push_back({make("order-nullcodec-" + name, program, with_null(codecs), rt), codec});
        codec_made.push_back({make("order-nullcodecseg-" + name, program, with_null(codecs), rt_seg), codec});
    }
    Backend::SPIRV::fetch_bounds = bounds;
    Backend::SPIRV::fetch_bounds_buffers = bounds_buffers;
    // 1. the rule: every read in place with the flag; the same programs without it break it (the reason the flag exists). A base
    // tree's build (--base-tree, TEX_ORDER_BASE: a tree without the flag) emits the order- modules as its plain programs only for the
    // set's sake: there the rule is not applied. A --source run against such a tree applies it, and fails
#ifdef TEX_ORDER_BASE
    constexpr bool rule{false};
#else
    constexpr bool rule{true};
#endif
    size_t checked{}, bad_total{}, off_checked{}, off_bad{}, fence_checked{}, fence_bad{}, fence_off_checked{}, fence_off_bad{};
    for (const Made& m : made) {
        size_t n{}, w{};
        const size_t bad{reads_out_of_place(m.on, &n)};
        const size_t unfenced{writes_unfenced(m.on, &w)};
        checked += n, bad_total += bad, fence_checked += w, fence_bad += unfenced;
        if (rule && n == 0) fail(m.name, "no image read or read helper call to check");
        if (rule && bad) fail(m.name, std::to_string(bad) + " of " + std::to_string(n) + " image reads or read helper calls not stored at once");
        if (rule && w == 0) fail(m.name, "no image write, image atomic or write helper call to check");
        if (rule && unfenced)
            fail(m.name, std::to_string(unfenced) + " of " + std::to_string(w) +
                             " image writes, image atomics or write helper calls without an image memory barrier before them");
        off_bad += reads_out_of_place(m.off, &off_checked);
        fence_off_bad += writes_unfenced(m.off, &fence_off_checked);
    }
    if (rule && off_bad != off_checked) fail("order", "a module without the flag stores a read at once: the rule could not tell");
    if (rule && fence_off_bad != fence_off_checked)
        fail("order", "a module without the flag has an image memory barrier before a write: the rule could not tell");
    if (!rule) std::printf("order: a base tree without the flag (TEX_ORDER_BASE): the read-in-place and barrier rules not applied\n");
    // 2. the CPU runs: each module's results with the flag the same as without it, word for word
    size_t runs{}, differ{};
    const auto same{[&](const std::string& name, const Made& m, u32 lanes, const std::function<void(spirv_run::Machine&)>& setup) {
        ++runs;
        if (run_lanes(m.on, lanes, setup) != run_lanes(m.off, lanes, setup)) ++differ, fail(name, "the CPU run with the flag differs");
    }};
    std::mt19937 rng{0x7e40d3u};
    std::vector<u32> texbuf(128), imgbuf(128);
    for (u32& x : texbuf) x = static_cast<u32>(rng());
    for (u32& x : imgbuf) x = static_cast<u32>(rng()) & 0x00ffffffu;
    for (const auto& [index, pieces] : {std::pair<size_t, u32>{texel, 0}, {texel_seg, 1}, {null_texel, 0}, {null_texel_seg, 1}}) {
        const bool null{index == null_texel || index == null_texel_seg};
        for (const u32 presence : null ? std::vector<u32>{3, 2, 1, 0} : std::vector<u32>{~0u}) {
            same(made[index].name, made[index], 128, [&, pieces, presence](spirv_run::Machine& m) {
                m.storage[0].assign(128 * 4, 0);
                if (presence != ~0u) {
                    m.push.assign(Backend::SPIRV::PRESENCE_PUSH_OFFSET / 4 + 1, 0);
                    m.push.back() = presence;
                }
                bind_view(m, 1, texbuf, 0xffffffffu, pieces ? 3 : 0);
                bind_view(m, 2, imgbuf, 0xffffffffu, pieces ? 2 : 0);
            });
        }
    }
    for (const auto& [index, codec] : codec_made) {
        const std::string& name{made[index].name};
        const bool pieces{name.find("seg-") != std::string::npos}, null{name.find("null") != std::string::npos};
        const u32 k{TexelCarrierElements(codec)}, top{element_max(codec)};
        std::vector<u32> tex(100 * k), read(90 * k), written(110 * k, 0xa5a5a5a5u & top), colors(128 * 4);
        for (u32& x : tex) x = static_cast<u32>(rng()) & top;
        for (u32& x : read) x = static_cast<u32>(rng()) & top;
        for (u32& x : colors) x = static_cast<u32>(rng());
        for (const u32 presence : null ? std::vector<u32>{7, 0, 1} : std::vector<u32>{~0u}) {
            same(name, made[index], 128, [&, pieces, presence, top](spirv_run::Machine& m) {
                m.storage[0].assign(128 * 12, 0);
                m.storage[1] = colors;
                if (presence != ~0u) {
                    m.push.assign(Backend::SPIRV::PRESENCE_PUSH_OFFSET / 4 + 1, 0);
                    m.push.back() = presence;
                }
                bind_view(m, 2, tex, top, pieces ? 3 : 0);
                bind_view(m, 3, read, top, pieces ? 2 : 0);
                bind_view(m, 4, written, top, pieces ? 4 : 0);
            });
        }
    }
    // 3. a program with no image read: the flag alone changes nothing
    Fixture a, b;
    build_storage_run(a);
    build_storage_run(b);
    if (emit(a, with_order(renderer), {}) != emit(b, renderer, {})) fail("order", "the flag changed a program with no image read");
    std::printf("order: %zu modules with Profile::materialize_image_reads: %zu of %zu image reads and read helper calls stored at once, "
                "%zu of %zu image writes, atomics and write helper calls after an image memory barrier; without the flag the same "
                "programs leave %zu of %zu reads in place to SPIRV-Cross and %zu of %zu writes without a barrier; %zu CPU runs, %zu "
                "differ from the module without the flag\n", made.size(), checked - bad_total, checked, fence_checked - fence_bad,
                fence_checked, off_bad, off_checked, fence_off_bad, fence_off_checked, runs, differ);
}
#endif

}  // namespace

int main(int argc, char** argv) {
    // (argv[2]: --msl-depth (MslDepth), or else the presence programs (NullShader))
    if (argc != 2 && argc != 3) {
        std::fprintf(stderr, "usage: seg_shader_ir <output folder> [presence programs (NullShader) | --msl-depth]\n");
        return 2;
    }
    out_dir = argv[1];
    msl_depth_mode = argc == 3 && std::strcmp(argv[2], "--msl-depth") == 0;
    std::filesystem::create_directories(out_dir);
    using Kind = SegEntry::Kind;
    try {
        const Profile renderer{renderer_profile()};
        Profile native_fadd{renderer};
        native_fadd.support_float32_atomic_add = true;
        Profile narrow{renderer};   // (no 8- or 16-bit storage, no 64-bit atomics: the loops and the fallbacks)
        narrow.support_int8 = narrow.support_int16 = false;
        narrow.support_storage_buffer_8bit = narrow.support_storage_buffer_16bit = false;
        narrow.support_uniform_and_storage_buffer_8bit = narrow.support_uniform_and_storage_buffer_16bit = false;
        narrow.support_int64_atomics = false;
        Profile aligned64{renderer};
        aligned64.min_ssbo_alignment = 64;
        const std::vector<SegEntry> storage{{Kind::Storage, 0, 3}};
        // (bindings: compute storage buffers from 0 without constant buffers, after c0 (and c3) with them)
        const auto storage_all{[](Fixture& f) { build_storage(f, true); }};
        run_case("storage", storage_all, renderer, &storage, {{0, {1, 3}}});
        run_case("storage-native-fadd", storage_all, native_fadd, &storage, {{0, {1, 3}}});
        run_case("storage-narrow", [](Fixture& f) { build_storage(f, false); }, narrow, &storage, {{0, {1, 3}}});
        const std::vector<SegEntry> two{{Kind::Storage, 0, 2}};
        run_case("fragment", build_fragment, renderer, &two, {{1, {1, 2}}});
        const std::vector<SegEntry> global{{Kind::Storage, 0, 3}, {Kind::Table, 1, 2}};
        for (const bool native : {false, true})
            for (const bool loop : {false, true}) {
                Backend::SPIRV::global_table_loop = loop;
                const std::string name{std::string("global") + (native ? "-native" : "") + (loop ? "-loop" : "")};
                run_case(name, [native](Fixture& f) { build_global(f, native); }, renderer, &global, {{2, {1, 3}}, {3, {4, 8}}},
                         false, loop, false);
                Backend::SPIRV::global_table_loop = false;
            }
        run_case("global-aligned64", [](Fixture& f) { build_global(f, false); }, aligned64, &global, {{2, {1, 3}}, {3, {4, 8}}},
                 false, false, false);
        const std::vector<SegEntry> texel_tex{{Kind::TexBuf, 0, 3}};
        const std::vector<SegEntry> texel_img{{Kind::ImgBuf, 0, 2}};
        for (const bool bounds : {false, true}) {
            Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = bounds;
            const std::string suffix{bounds ? "-bounds" : ""};
            run_case("texel-texbuf" + suffix, build_texel, renderer, &texel_tex, {{1, {1, 3}}}, true);
            run_case("texel-imgbuf" + suffix, build_texel, renderer, &texel_img, {{2, {1, 2}}}, true);
            Backend::SPIRV::fetch_bounds = Backend::SPIRV::fetch_bounds_buffers = false;
        }
        const std::vector<SegEntry> arm_e{{Kind::Storage, 0, 4}};
        run_case("arm-e", build_arm_e, renderer, &arm_e, {{1, {1, 4}}});
        // (the texel codec programs with no codec, bound whole and as pieces: as an older tree emits them, byte for byte)
        const std::vector<SegEntry> codec_pieces{{Kind::TexBuf, 0, 3}, {Kind::ImgBuf, 0, 2}, {Kind::ImgBuf, 1, 4}};
        const auto codec_program{[](Fixture& f) { build_texel_codec(f, 1); }};
        run_case("codec", codec_program, renderer, &codec_pieces, {{2, {1, 3}}, {3, {1, 2}}, {4, {1, 4}}}, true);
        run_case("probe", [](Fixture& f) { build_texel_codec(f, 0); }, renderer);
#ifndef SEG_SHADER_BASE
        // (arm E's module for the GPU probe: uniform buffer c0 at binding 0 {words, mode}, the 4 pieces at binding 1, the output
        // at binding 2, 64 lanes)
        std::filesystem::copy_file(out_dir / "seg-arm-e.spv", out_dir / "arm-e.spv", std::filesystem::copy_options::overwrite_existing);
        std::printf("ARM_E uniform_binding=0 segmented_binding=1 pieces=4 out_binding=2 local_size_x=64 words_offset=0 mode_offset=4\n");
        // (a descriptor named twice, and one that is not the program's: refused, not emitted)
        for (const auto& bad : {std::vector<SegEntry>{{Kind::Storage, 0, 2}, {Kind::Storage, 0, 3}},
                                std::vector<SegEntry>{{Kind::Table, 0, 2}}, std::vector<SegEntry>{{Kind::Storage, 9, 2}},
                                std::vector<SegEntry>{{Kind::Storage, 0, 0}}}) {
            Fixture f;
            build_storage(f, true);
            RuntimeInfo rt{};
            rt.segmented = bad;
            bool refused{};
            try {
                (void)emit(f, renderer, rt);
            } catch (const LogicError&) {
                refused = true;
            }
            if (!refused) fail("refusals", "a segmented list that does not fit was emitted");
        }
        std::printf("refusals: 4 lists that do not fit the program refused\n");
#ifdef TEXEL_CODECS
        Profile codecs{renderer};
        codecs.support_texel_codecs = true;
        {   // (the profile's bit alone changes nothing)
            size_t same{};
            const std::vector<std::pair<std::string, std::function<void(Fixture&)>>> programs{
                {"storage", storage_all}, {"fragment", build_fragment}, {"texel", build_texel}, {"codec", codec_program},
                {"arm-e", build_arm_e}};
            for (const auto& [name, build] : programs) {
                Fixture a;
                Fixture b;
                build(a);
                build(b);
                if (emit(a, renderer, {}) != emit(b, codecs, {})) fail("profile bit", name + " changed by support_texel_codecs alone");
                else ++same;
            }
            std::printf("profile bit: %zu of %zu programs the same, byte for byte, with support_texel_codecs and no codec\n", same,
                        programs.size());
        }
        // (each carrier codec at the texture buffer and both image buffers, bound whole and as pieces; and an integer format's
        // own view at the texture buffer, its texels U32 or S32)
        const auto codec_case{[&](TexelCodec codec) {
            const bool carrier{IsTexelCarrierCodec(codec)};
            const std::string name{std::string("codec-") + TexelCodecName(codec)};
            const std::string seg_name{std::string("codecseg-") + TexelCodecName(codec)};
            const TexelCodec image_codec{carrier ? codec : TexelCodec::Native};
            RuntimeInfo rt{};
            rt.texel_codecs = {{Kind::TexBuf, 0, codec}};
            if (carrier) {
                rt.texel_codecs.push_back({Kind::ImgBuf, 0, codec});
                rt.texel_codecs.push_back({Kind::ImgBuf, 1, codec});
            }
            const std::vector<ImgBufExpect> imgbufs{{3, 0, image_codec, true, false}, {4, 1, image_codec, false, true}};
            Fixture f;
            codec_program(f);
            const std::vector<u32> code{emit(f, codecs, rt)};
            save(name, code);
            check_codec_module(name, code, codec, imgbufs);
            rt.segmented = codec_pieces;
            Fixture g;
            codec_program(g);
            const std::vector<u32> seg{emit(g, codecs, rt)};
            save(seg_name, seg);
            check_codec_module(seg_name, seg, codec, imgbufs);
            check(seg_name, code, seg, {{2, 1, 3, true}, {3, 1, 2, true}, {4, 1, 4, true}}, false, true);
            Fixture again;
            codec_program(again);
            if (emit(again, codecs, rt) != seg) fail(seg_name, "a second emission differs");
            if (carrier) {
                test_codec_functions(name, code, codec);
                test_codec_entry(name, code, codec, {0, 0, 0});
                test_codec_entry(seg_name, seg, codec, {3, 2, 4});
            }
        }};
        for (u32 c = static_cast<u32>(TexelCodec::Rgb32Float); c < static_cast<u32>(TexelCodec::Count); ++c)
            codec_case(static_cast<TexelCodec>(c));
        codec_case(TexelCodec::NativeUint);
        codec_case(TexelCodec::NativeSint);
        probe_module(codecs);
        {   // (lists that do not fit the program or the profile: refused, not emitted)
            struct Bad {
                const char* why;
                std::function<void(Fixture&)> build;
                bool bit;
                std::vector<TexelEntry> list;
            };
            const std::vector<Bad> bads{
                {"without the profile's bit", codec_program, false, {{Kind::TexBuf, 0, TexelCodec::Rgb8Unorm}}},
                {"Native named", codec_program, true, {{Kind::TexBuf, 0, TexelCodec::Native}}},
                {"a typed image buffer with atomics", build_texel, true, {{Kind::ImgBuf, 0, TexelCodec::Rgb8Unorm}}},
                {"an integer view at an image buffer", codec_program, true, {{Kind::ImgBuf, 0, TexelCodec::NativeUint}}},
                {"a descriptor named twice", codec_program, true,
                 {{Kind::TexBuf, 0, TexelCodec::R5G6B5}, {Kind::TexBuf, 0, TexelCodec::Rgb8Unorm}}},
                {"past the descriptors", codec_program, true, {{Kind::ImgBuf, 2, TexelCodec::Rgb8Unorm}}},
                {"a storage buffer", codec_program, true, {{Kind::Storage, 0, TexelCodec::Rgb8Unorm}}},
                {"no such codec", codec_program, true, {{Kind::TexBuf, 0, TexelCodec::Count}}}};
            for (const Bad& bad : bads) {
                Fixture f;
                bad.build(f);
                RuntimeInfo rt{};
                rt.texel_codecs = bad.list;
                bool refused{};
                try {
                    (void)emit(f, bad.bit ? codecs : renderer, rt);
                } catch (const LogicError&) {
                    refused = true;
                }
                if (!refused) fail("codec refusals", std::string("a texel codec list emitted: ") + bad.why);
            }
            std::printf("codec refusals: %zu lists that do not fit the program or the profile refused\n", bads.size());
        }
#endif
#ifdef NULL_SHADER
        null_shader(renderer, native_fadd, narrow, argc == 3 && !msl_depth_mode ? argv[2] : nullptr);
        msl_arrayptr(renderer, narrow);
        tex_read_order(renderer);
#endif
#endif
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
