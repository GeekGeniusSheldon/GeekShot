// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) Real back end modules for tests/test_set_for_lengths.py: synthetic IR programs through CollectShaderInfoPass and
// EmitSPIRV with the profile vk_shader.cpp make_profile gives on this Mac (MoltenVK on an M4 Max), with and without a storage
// buffer's length (OpArrayLength) in their SPIR-V. The global memory search measures every single storage buffer
// (spirv_emit_context.cpp DefineGlobalMemoryFunctions); direct storage accesses, and global accesses with no storage buffer to
// search, measure none.
//   set_for_lengths_ir <output folder>   writes <name>.spv for each program and prints one MODULE line each: its stage, whether
//                                        it uses global memory, its descriptors' counts by kind (in ensure_layout's order) and
//                                        how many OpArrayLength instructions it has
#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <spirv/unified1/spirv.hpp>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"

using namespace Shader;
namespace {

std::filesystem::path out_dir;

struct TestEnvironment final : Environment {
    explicit TestEnvironment(Stage s) { stage = s; }
    u64 ReadInstruction(u32) override { return 0; }
    u32 ReadCbufValue(u32, u32) override { return 0; }
    TextureType ReadTextureType(u32) override { return TextureType::Color2D; }
    TexturePixelFormat ReadTexturePixelFormat(u32) override { return TexturePixelFormat::R8_UNORM; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 0; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return 0; }
    u32 SharedMemorySize() const override { return 0; }
    std::array<u32, 3> WorkgroupSize() const override { return {64, 1, 1}; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return std::nullopt; }
    void Dump(u64, u64) override {}
};

/// A program of one block, its IR and the pools it lives in
struct Fixture {
    ObjectPool<IR::Inst> insts{256};
    std::deque<IR::Block> blocks;
    IR::Program program;
    IR::Block& begin(Stage stage) {
        IR::Block& b{blocks.emplace_back(insts)};
        program.stage = stage;
        program.workgroup_size = {64, 1, 1};
        program.blocks = {&b};
        program.post_order_blocks = {&b};
        IR::AbstractSyntaxNode n{};
        n.type = IR::AbstractSyntaxNode::Type::Block;
        n.data.block = &b;
        program.syntax_list.push_back(n);
        return b;
    }
    void finish(IR::Block& b) {
        IR::IREmitter{b}.Epilogue();
        IR::AbstractSyntaxNode ret{};
        ret.type = IR::AbstractSyntaxNode::Type::Return;
        program.syntax_list.push_back(ret);
        TestEnvironment env{program.stage};
        Optimization::CollectShaderInfoPass(env, program);
    }
};

IR::Value append(IR::Block& b, IR::Opcode op, std::initializer_list<IR::Value> args) {
    return IR::Value{&*b.PrependNewInst(b.end(), op, args, 0)};
}

/// What vk_shader.cpp make_profile tells the translator on this Mac (the same answers as tests/seg_shader_ir.cpp's)
Profile renderer_profile() {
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
    return p;
}

void add_cbuf(Info& info, u32 index) {
    for (const ConstantBufferDescriptor& desc : info.constant_buffer_descriptors)
        if (desc.index == index) return;
    info.constant_buffer_descriptors.push_back({index, 1});
}

/// Global loads, stores and atomics at an address from c3. single: with the NVN storage buffer at c3+0x10 the search measures
/// (AddNVNStorageBuffers' kind); without it, nothing to search: the page table only
void global(Fixture& f, Stage stage, bool single) {
    IR::Block& b{f.begin(stage)};
    IR::IREmitter ir{b};
    const IR::U64 address{ir.PackUint2x32(ir.CompositeConstruct(ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x80u)),
                                                                 ir.GetCbuf(ir.Imm32(3u), ir.Imm32(0x84u))))};
    const IR::U32 word{ir.LoadGlobal32(address)};
    ir.WriteGlobal32(address, word);
    if (stage == Stage::Compute) (void)ir.GlobalAtomicIAdd(address, word);
    f.finish(b);
    add_cbuf(f.program.info, 3);
    f.program.info.used_constant_buffer_types |= IR::Type::U32 | IR::Type::U32x2;
    if (single) f.program.info.storage_buffers_descriptors.push_back({3, 0x10, 1, true});
}

/// A storage buffer read and written directly at an offset from c0 (the storage buffer pass's kind): no length
void storage(Fixture& f, Stage stage) {
    IR::Block& b{f.begin(stage)};
    IR::IREmitter ir{b};
    const IR::U32 at{ir.ShiftLeftLogical(IR::U32{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))}, ir.Imm32(2u))};
    const IR::Value d0{ir.Imm32(0u)};
    append(b, IR::Opcode::WriteStorage32, {d0, ir.IAdd(at, ir.Imm32(4u)), append(b, IR::Opcode::LoadStorage32, {d0, at})});
    f.finish(b);
    add_cbuf(f.program.info, 0);
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
}

template <class List> std::string counts(const List& list) {
    std::string s;
    for (const auto& d : list) s += (s.empty() ? "" : ",") + std::to_string(d.count);
    return s.empty() ? "-" : s;
}

int emit(const char* name, const std::function<void(Fixture&)>& build) {
    Fixture f;
    build(f);
    Backend::Bindings bindings{};
    const std::vector<u32> code{Backend::SPIRV::EmitSPIRV(renderer_profile(), RuntimeInfo{}, f.program, bindings)};
    std::ofstream file(out_dir / (std::string(name) + ".spv"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(code.data()), static_cast<std::streamsize>(code.size() * sizeof(u32)));
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name);
        return 1;
    }
    unsigned lengths = 0;
    for (size_t at = 5; at < code.size() && (code[at] >> 16);) {
        lengths += (code[at] & 0xffffu) == static_cast<u32>(spv::Op::OpArrayLength);
        at += code[at] >> 16;
    }
    const Info& i{f.program.info};
    const char* stage{f.program.stage == Stage::Compute ? "compute" : f.program.stage == Stage::VertexB ? "vertex" : "fragment"};
    std::printf("MODULE name=%s stage=%s uses_global_memory=%d cbufs=%s ssbos=%s texture_buffers=%s image_buffers=%s textures=%s "
                "images=%s array_length_ops=%u words=%zu\n",
                name, stage, (int)i.uses_global_memory, counts(i.constant_buffer_descriptors).c_str(),
                counts(i.storage_buffers_descriptors).c_str(), counts(i.texture_buffer_descriptors).c_str(),
                counts(i.image_buffer_descriptors).c_str(), counts(i.texture_descriptors).c_str(),
                counts(i.image_descriptors).c_str(), lengths, code.size());
    return 0;
}

}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: set_for_lengths_ir <output folder>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    try {
        int bad = 0;
        bad += emit("compute_global", [](Fixture& f) { global(f, Stage::Compute, true); });
        bad += emit("compute_global_bare", [](Fixture& f) { global(f, Stage::Compute, false); });
        bad += emit("compute_storage", [](Fixture& f) { storage(f, Stage::Compute); });
        bad += emit("vertex_global", [](Fixture& f) { global(f, Stage::VertexB, true); });
        bad += emit("vertex_storage", [](Fixture& f) { storage(f, Stage::VertexB); });
        bad += emit("fragment_storage", [](Fixture& f) { storage(f, Stage::Fragment); });
        return bad ? 1 : 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: the back end threw: %s\n", e.what());
        return 1;
    }
}
