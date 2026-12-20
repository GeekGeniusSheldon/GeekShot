// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <optional>

#include "shader_recompiler/frontend/ir/breadth_first_search.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/frontend/ir/program.h"

namespace Shader::Optimization {
namespace water_volume_detail {

using IR::Inst;
using IR::Opcode;
using IR::Value;

// The four inputs share a screen-linear XY varying. Separate vector constructors
// and register copies can still refer to the same two scalar values.
inline bool ScreenUV(const IR::Program& program, const Inst& read, const Inst*& uv) {
    const auto info = read.Flags<IR::TextureInstInfo>();
    if (info.type != TextureType::Color2D || info.is_depth || info.has_bias || info.has_lod_clamp ||
        !read.Arg(0).IsEmpty() || !read.Arg(2).IsEmpty() || !read.Arg(3).IsEmpty()) return false;
    const auto* xy = read.Arg(1).TryInstRecursive();
    if (!xy || xy->GetOpcode() != Opcode::CompositeConstructF32x2) return false;
    if (uv) return uv->Arg(0).Resolve() == xy->Arg(0).Resolve() && uv->Arg(1).Resolve() == xy->Arg(1).Resolve();
    const auto* x = xy->Arg(0).TryInstRecursive();
    const auto* y = xy->Arg(1).TryInstRecursive();
    if (!x || !y || x->GetOpcode() != Opcode::GetAttribute || y->GetOpcode() != Opcode::GetAttribute) return false;
    const auto attr = x->Arg(0).Attribute();
    if (!IR::IsGeneric(attr) || IR::GenericAttributeElement(attr) != 0 || u32(y->Arg(0).Attribute()) != u32(attr) + 1 ||
        program.info.interpolation[IR::GenericAttributeIndex(attr)] != Interpolation::NoPerspective) return false;
    uv = xy;
    return true;
}

inline bool ReadsX(const Inst* inst, const Inst* read) {
    return inst && inst->GetOpcode() == Opcode::CompositeExtractF32x4 && inst->Arg(1) == Value{0u} &&
           inst->Arg(0).TryInstRecursive() == read;
}

// Follow only register casts and control-flow merges. Arithmetic on the way
// to the red output would mean this is not the unmodified front depth.
inline bool PassesDepth(Value red, const Inst* read) {
    return IR::BreadthFirstSearch(red, [read](const Inst* inst) -> std::optional<bool> {
        if (ReadsX(inst, read)) return true;
        return {};
    }, [](Value v) {
        const auto* inst = v.TryInstRecursive();
        if (!inst) return Value{};
        switch (inst->GetOpcode()) {
        case Opcode::Phi:
        case Opcode::BitCastF32U32:
        case Opcode::BitCastU32F32:
        case Opcode::CompositeExtractF32x4: return v;
        default: return Value{};
        }
    }).has_value();
}

// The rounded ID indexes the volume table whose properties feed the blue output.
inline bool IndexesVolume(Value blue, const Inst* read) {
    return IR::BreadthFirstSearch(blue, [read](const Inst* inst) -> std::optional<bool> {
        if (inst->GetOpcode() != Opcode::LoadStorage32) return {};
        return IR::BreadthFirstSearch(inst->Arg(1), [read](const Inst* index) -> std::optional<bool> {
            if (index->GetOpcode() == Opcode::FPRoundEven32 && ReadsX(index->Arg(0).TryInstRecursive(), read)) return true;
            return {};
        });
    }).has_value();
}

} // namespace water_volume_detail

// The front-face ID and depth textures match the water target pixel for pixel.
// Filtering across an empty neighbor can change the ID or leave a dark seam
// in the depth. Only replace the pair once both roles are unambiguous.
inline bool WaterVolumeFrontPass(IR::Program& program) {
    using namespace water_volume_detail;
    if (program.stage != Stage::Fragment || program.info.texture_descriptors.size() != 4 ||
        program.info.storage_buffers_descriptors.empty()) return false;
    struct Sample { IR::Block* block; Inst* read; };
    std::array<Sample, 4> samples{};
    std::array<Value, 4> outputs{};
    const Inst* uv = nullptr;
    for (IR::Block* block : program.blocks) {
        for (Inst& inst : block->Instructions()) {
            if (inst.GetOpcode() == Opcode::SetFragColor) {
                const auto channel = inst.Arg(1).U32();
                if (inst.Arg(0) != Value{0u} || channel >= outputs.size() || !outputs[channel].IsEmpty()) return false;
                outputs[channel] = inst.Arg(2);
            } else if (inst.GetOpcode() == Opcode::ImageSampleImplicitLod) {
                const u32 slot = inst.Flags<IR::TextureInstInfo>().descriptor_index;
                if (slot >= samples.size() || samples[slot].read || !ScreenUV(program, inst, uv)) return false;
                samples[slot] = {block, &inst};
            }
        }
    }
    for (const auto& sample : samples) if (!sample.read) return false;
    for (const auto& output : outputs) if (output.IsEmpty()) return false;

    // A sample with another use still makes its role ambiguous.
    Sample depth{}, id{};
    for (const auto& sample : samples) {
        if (PassesDepth(outputs[0], sample.read)) {
            if (depth.read) return false;
            depth = sample;
        }
        if (IndexesVolume(outputs[2], sample.read)) {
            if (id.read) return false;
            id = sample;
        }
    }
    if (!depth.read || !id.read || id.read == depth.read || id.block != depth.block) return false;
    if (id.read->UseCount() != 1 || depth.read->UseCount() != 1) return false;

    for (Inst* read : {id.read, depth.read}) {
        IR::IREmitter ir{*id.block, IR::Block::InstructionList::s_iterator_to(*read)};
        const IR::U32 x{ir.ConvertFToU(32, ir.GetAttribute(IR::Attribute::PositionX))};
        const IR::U32 y{ir.ConvertFToU(32, ir.GetAttribute(IR::Attribute::PositionY))};
        read->ReplaceOpcode(Opcode::ImageFetch);
        read->SetArg(1, ir.CompositeConstruct(x, y));
        read->SetArg(2, Value{});
        read->SetArg(3, ir.Imm32(0u));
        read->SetArg(4, Value{});
    }
    program.info.loads.Set(IR::Attribute::PositionX);
    program.info.loads.Set(IR::Attribute::PositionY);
    return true;
}

} // namespace Shader::Optimization
