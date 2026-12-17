// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, MetalScratch) Real back end modules for tests/test_private_memory.py: synthetic IR programs with local memory (Maxwell
// LDL/STL: IR LoadLocal/WriteLocal, the Private array spirv_emit_context.cpp DefineLocalMemory makes of the size the program
// declares) and shared memory, through CollectShaderInfoPass and EmitSPIRV with the profile vk_shader.cpp make_profile gives on this
// Mac (tests/set_for_lengths_ir.cpp's). Word offsets come from c0 (computed indexes) or are immediates (constant ones).
//   private_memory_ir <output folder>   writes <name>.spv for each program and prints one MODULE line each: its stage, the local and
//                                       shared memory it declares, whether its offsets are computed, and its words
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

/// What vk_shader.cpp make_profile tells the translator on this Mac (tests/set_for_lengths_ir.cpp's)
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

/// Local memory of local_bytes (and shared memory of shared_bytes): a word stored and read back at a word offset from c0 (computed)
/// or at word 3 (constant), and the word read written to a storage buffer so the program has an effect
void local(Fixture& f, Stage stage, u32 local_bytes, u32 shared_bytes, bool computed) {
    f.program.local_memory_size = local_bytes;
    f.program.shared_memory_size = shared_bytes;
    IR::Block& b{f.begin(stage)};
    IR::IREmitter ir{b};
    const IR::U32 c0{ir.GetCbuf(ir.Imm32(0u), ir.Imm32(0x40u))};
    IR::U32 word{ir.Imm32(0u)};
    if (local_bytes) {
        const IR::U32 at{computed ? IR::U32{ir.BitwiseAnd(c0, ir.Imm32((local_bytes / 4) - 1))} : ir.Imm32(3u)};
        ir.WriteLocal(at, c0);
        word = ir.LoadLocal(at);
    }
    if (shared_bytes) {
        const IR::U32 at{ir.ShiftLeftLogical(ir.BitwiseAnd(c0, ir.Imm32((shared_bytes / 4) - 1)), ir.Imm32(2u))};
        ir.WriteShared(32, at, word);
        word = IR::U32{ir.LoadShared(32, false, at)};
    }
    const IR::Value d0{ir.Imm32(0u)};
    append(b, IR::Opcode::WriteStorage32, {d0, ir.ShiftLeftLogical(c0, ir.Imm32(2u)), word});
    f.finish(b);
    f.program.info.constant_buffer_descriptors.push_back({0, 1});
    f.program.info.used_constant_buffer_types |= IR::Type::U32;
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, true});
}

int emit(const char* name, u32 local_bytes, u32 shared_bytes, bool computed, const std::function<void(Fixture&)>& build) {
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
    const char* stage{f.program.stage == Stage::Compute ? "compute" : f.program.stage == Stage::VertexB ? "vertex" : "fragment"};
    std::printf("MODULE name=%s stage=%s local_memory=%u shared_memory=%u computed=%d uses_local_memory=%d words=%zu\n", name, stage,
                local_bytes, shared_bytes, (int)computed, (int)f.program.info.uses_local_memory, code.size());
    return 0;
}

}   // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: private_memory_ir <output folder>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    struct Case { const char* name; Stage stage; u32 local, shared; bool computed; };
    const Case cases[] = {
        {"compute_none", Stage::Compute, 0, 0, true},
        {"compute_local_64", Stage::Compute, 64, 0, true},
        {"compute_local_4k", Stage::Compute, 4096, 0, true},
        {"compute_local_64k", Stage::Compute, 65536, 0, true},
        {"compute_local_const", Stage::Compute, 1024, 0, false},
        {"compute_local_shared", Stage::Compute, 1024, 4096, true},
        {"vertex_local_256", Stage::VertexB, 256, 0, true},
        {"fragment_local_16k", Stage::Fragment, 16384, 0, true},
    };
    try {
        int bad = 0;
        for (const Case& c : cases)
            bad += emit(c.name, c.local, c.shared, c.computed, [&c](Fixture& f) { local(f, c.stage, c.local, c.shared, c.computed); });
        return bad ? 1 : 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: the back end threw: %s\n", e.what());
        return 1;
    }
}
