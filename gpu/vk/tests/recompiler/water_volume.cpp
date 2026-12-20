// SPDX-License-Identifier: GPL-3.0-or-later
#include <array>

#include "check.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/program.h"
#include "shader_recompiler/object_pool.h"
#include "shader_recompiler/ir_opt/water_volume_pass.h"

using namespace Shader;

namespace {
enum class Case {
    Water, Reordered, DifferentUV, Perspective, Offset, NoRound, NoLookup, ModifiedDepth, Alias, ExtraRead,
    TwoIDs, TwoDepths, OtherTarget, DuplicateChannel,
};

void CheckWater(Case test, bool extra_fallback_use = false) {
    const bool match = test == Case::Water || test == Case::Reordered;
    const bool reordered = test == Case::Reordered;
    ObjectPool<IR::Inst> pool;
    IR::Block entry{pool}, front{pool}, merge{pool};
    struct StageIR { IR::Program program; } vertex, fragment;
    auto* vs = &vertex;
    auto* fs = &fragment;
    auto& program = fs->program;
    program.stage = Stage::Fragment;
    program.blocks = {&entry, &front, &merge};
    program.info.texture_descriptors.resize(4);
    program.info.storage_buffers_descriptors.resize(1);
    if (test != Case::Perspective) program.info.interpolation[0] = Interpolation::NoPerspective;
    entry.AddBranch(&front);
    entry.AddBranch(&merge);
    front.AddBranch(&merge);

    IR::IREmitter start{entry}, body{front}, end{merge};
    const auto x = start.GetAttribute(IR::Attribute::Generic0X);
    const auto y = start.GetAttribute(IR::Attribute::Generic0Y);
    std::array<u32, 4> slots = reordered ? std::array<u32, 4>{1, 3, 0, 2} : std::array<u32, 4>{0, 1, 2, 3};
    if (test == Case::Alias) slots[2] = slots[1];
    std::array<IR::Inst*, 4> reads{};
    std::array<IR::Value, 4> coords{};
    auto sample = [&](IR::IREmitter& ir, u32 i) {
        coords[i] = ir.CompositeConstruct(x, test == Case::DifferentUV && i == 2 ? ir.Imm32(0.5f) : y);
        IR::TextureInstInfo info{};
        info.type.Assign(TextureType::Color2D);
        info.descriptor_index.Assign(slots[i]);
        const auto offset = test == Case::Offset && i == 1 ? ir.CompositeConstruct(ir.Imm32(1u), ir.Imm32(0u)) : IR::Value{};
        auto* read = &*ir.block->PrependNewInst(ir.block->end(), IR::Opcode::ImageSampleImplicitLod,
                                                {{}, coords[i], {}, offset}, info.raw);
        reads[i] = read;
        return IR::F32{ir.CompositeExtract(IR::Value{read}, 0)};
    };
    const auto other = sample(start, 0);
    const auto far_depth = sample(start, 3);
    if (extra_fallback_use) {
        auto* fallback = reads[test == Case::TwoIDs ? 0 : 3];
        start.Reference(start.CompositeExtract(IR::Value{fallback}, 1));
    }
    IR::F32 id, depth;
    if (reordered) {
        depth = sample(body, 2);
        id = sample(body, 1);
    } else {
        id = sample(body, 1);
        depth = sample(body, 2);
    }
    if (test == Case::ExtraRead) body.Reference(body.CompositeExtract(IR::Value{reads[2]}, 1));
    const auto rounded = test == Case::NoRound ? id : IR::F32{body.FPRoundEven(id)};
    const auto z = test == Case::ModifiedDepth ? IR::F32{body.FPAdd(depth, body.Imm32(1.0f))} : depth;
    // The branch that sampled the front faces supplies both values at the merge.
    auto merged = [&](IR::F32 value, IR::U32 fallback) {
        const auto bits = body.BitCast<IR::U32>(value);
        auto phi = merge.PrependNewInst(merge.begin(), IR::Opcode::Phi);
        phi->SetFlags(IR::Type::U32);
        phi->AddPhiOperand(&entry, fallback);
        phi->AddPhiOperand(&front, bits);
        return end.BitCast<IR::F32>(IR::U32{IR::Value{&*phi}});
    };
    const auto fallback_id = test == Case::TwoIDs ? start.BitCast<IR::U32>(IR::F32{start.FPRoundEven(other)}) : start.Imm32(0u);
    const auto fallback_z = test == Case::TwoDepths ? start.BitCast<IR::U32>(far_depth) : start.Imm32(0u);
    const auto index = merged(rounded, fallback_id);
    const auto address = test == Case::NoLookup ? end.Imm32(0u) : IR::U32{end.ConvertFToS(32, index)};
    auto load = merge.PrependNewInst(merge.end(), IR::Opcode::LoadStorage32, {end.Imm32(0u), address});
    end.SetFragColor(0, 0, merged(z, fallback_z));
    end.SetFragColor(0, 1, IR::F32{end.FPMin(far_depth, end.Imm32(1.0f))});
    end.SetFragColor(0, 2, end.BitCast<IR::F32>(IR::U32{IR::Value{&*load}}));
    end.SetFragColor(test == Case::OtherTarget ? 1 : 0, 3, other);
    if (test == Case::DuplicateChannel) end.SetFragColor(0, 3, index);
    struct { decltype(program.info.stores) previous_stage_stores; } frt{};
#include "cut/water_volume_setup.inc"
    CHECK(program.info.loads[IR::Attribute::PositionX] == match);
    CHECK(program.info.loads[IR::Attribute::PositionY] == match);
    for (u32 i = 0; i < reads.size(); ++i) {
        CAPTURE(i);
        const auto& read = *reads[i];
        CHECK(read.Flags<IR::TextureInstInfo>().descriptor_index == slots[i]);
        if (!match || (i != 1 && i != 2)) {
            CHECK(read.GetOpcode() == IR::Opcode::ImageSampleImplicitLod);
            CHECK(read.Arg(1) == coords[i]);
            continue;
        }
        CHECK(read.GetOpcode() == IR::Opcode::ImageFetch);
        if (read.GetOpcode() != IR::Opcode::ImageFetch) continue;
        CHECK(read.Arg(2).IsEmpty());
        CHECK(read.Arg(3).U32() == 0);
        CHECK(read.Arg(4).IsEmpty());
        const auto* xy = read.Arg(1).Inst();
        REQUIRE(xy->GetOpcode() == IR::Opcode::CompositeConstructU32x2);
        for (u32 axis = 0; axis < 2; ++axis) {
            const auto* pixel = xy->Arg(axis).Inst();
            REQUIRE(pixel->GetOpcode() == IR::Opcode::ConvertU32F32);
            const auto* coord = pixel->Arg(0).Inst();
            REQUIRE(coord->GetOpcode() == IR::Opcode::GetAttribute);
            CHECK(coord->Arg(0).Attribute() == (axis ? IR::Attribute::PositionY : IR::Attribute::PositionX));
        }
    }
}
} // namespace

TEST_CASE("the water ID and depth follow their uses across descriptor and instruction reordering") {
    SUBCASE("front ID first") { CheckWater(Case::Water); }
    SUBCASE("depth first and both descriptors moved") { CheckWater(Case::Reordered); }
}

TEST_CASE("similar shaders keep filtering unless both front reads match") {
    for (Case test : {Case::DifferentUV, Case::Perspective, Case::Offset, Case::NoRound, Case::NoLookup,
                      Case::ModifiedDepth, Case::Alias, Case::ExtraRead, Case::TwoIDs, Case::TwoDepths,
                      Case::OtherTarget, Case::DuplicateChannel}) {
        CAPTURE(test);
        CheckWater(test);
    }
}

TEST_CASE("a second candidate remains ambiguous when another channel is read") {
    SUBCASE("two volume IDs") { CheckWater(Case::TwoIDs, true); }
    SUBCASE("two depths") { CheckWater(Case::TwoDepths, true); }
}
