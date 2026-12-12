// SPDX-License-Identifier: GPL-3.0-or-later
// Real Eden IR/pass/emitter regression; no game or GPU.
#include <filesystem>
#include "check.h"
#include <fstream>
#include <string>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/ir_opt/passes.h"
using namespace Shader;
struct TestEnv:Environment {
 bool integer; TextureType type; unsigned queries=0;
 TestEnv(bool i, TextureType t):integer(i),type(t){stage=Stage::Compute;}
 u64 ReadInstruction(u32)override{return 0;}
 u32 ReadCbufValue(u32,u32)override{return 1;}
 TextureType ReadTextureType(u32)override{return type;}
 TexturePixelFormat ReadTexturePixelFormat(u32)override{return {};}
 bool IsTexturePixelFormatInteger(u32)override{queries++;return integer;}
 u32 ReadViewportTransformState()override{return 1;}
 u32 TextureBoundBuffer()const override{return 0;}
 u32 LocalMemorySize()const override{return 0;}
 u32 SharedMemorySize()const override{return 0;}
 std::array<u32,3> WorkgroupSize()const override{return {1,1,1};}
 bool HasHLEMacroState()const override{return false;}
 std::optional<ReplaceConstant> GetReplaceConstBuffer(u32,u32)override{return {};}
 void Dump(u64,u64)override{}
};

// 2D and 2D-array depth sampling ignores the integer-format answer: the float and integer modules are the same and valid.
TEST_CASE("depth sampling ignores integer-format answers") {
    TempDir dir;
    for (bool array : {false, true}) {
        std::string modules[2];
        for (bool integer : {false, true}) {
            ObjectPool<IR::Inst> pool;
            IR::Block block{pool};
            IR::Program program;
            program.stage = Stage::Compute;
            program.workgroup_size = {1, 1, 1};
            program.blocks.push_back(&block);
            program.post_order_blocks.push_back(&block);
            IR::AbstractSyntaxNode body{};
            body.type = IR::AbstractSyntaxNode::Type::Block;
            body.data.block = &block;
            program.syntax_list.push_back(body);
            IR::AbstractSyntaxNode ret{};
            ret.type = IR::AbstractSyntaxNode::Type::Return;
            program.syntax_list.push_back(ret);
            IR::IREmitter ir{block};
            const auto type = array ? TextureType::ColorArray2D : TextureType::Color2D;
            IR::TextureInstInfo flags{};
            flags.type.Assign(type);
#if LS_MUTANT == 1
            flags.is_depth.Assign(0);   // (mutant: not a depth sample, so the integer answer counts)
#else
            flags.is_depth.Assign(1);
#endif
            const auto coords = array
                ? ir.CompositeConstruct(ir.Imm32(.5f), ir.Imm32(.5f), ir.Imm32(0.f))
                : ir.CompositeConstruct(ir.Imm32(.5f), ir.Imm32(.5f));
            (void)ir.ImageSampleDrefExplicitLod(ir.Imm32(0u), coords, ir.Imm32(.5f),
                                             ir.Imm32(0.f), IR::Value{}, flags);
            ir.Epilogue();
            TestEnv env(integer, type);
            Optimization::TexturePass(env, program, HostTranslateInfo{});
            Optimization::CollectShaderInfoPass(env, program);
            Profile profile{};
            profile.supported_spirv = 0x00010600;
            profile.support_int64 = true;
            auto words = Backend::SPIRV::EmitSPIRV(profile, program);
            const auto name = std::string(array ? "array" : "2d") + (integer ? "-integer" : "-float");
            CAPTURE(name);
            CHECK(env.queries == 0u);
            write_file(dir / (name + ".spv"), words.data(), words.size() * sizeof(u32));
            CHECK(spirv_valid(dir / (name + ".spv")));
            modules[integer] = read_file(dir / (name + ".spv"));
        }
        CHECK_MESSAGE(modules[0] == modules[1], "an irrelevant integer answer changed the depth SPIR-V");
    }
}
