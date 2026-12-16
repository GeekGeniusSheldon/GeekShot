// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) The warp operations of vertex-side programs through the real back end (reports/2026-11-14-subgroup-vertex.md), without
// game files or a GPU, for tests/test_subgroup_vertex.py. Each program reads four words per invocation from binding 0
// (in[4i..4i+3]; i the VertexIndex of a vertex program, the PrimitiveId of a tessellation evaluation one), makes one warp operation
// of them as the Maxwell translator does (SHFL, VOTE, S2R LaneId and the lane masks, and the Ampere lowering's R2UR, MATCH.ALL,
// REDUX.SUM and LDSM barrier shapes) and writes two words to binding 1 (out[2i], out[2i+1]). Each is emitted twice:
//   native:   every stage with subgroups, what every GPU but MoltenVK is told (Profile::supported_subgroup_stages all set);
//   moltenvk: the stages vk_shader.cpp make_profile gives MoltenVK (argv[2], from test_subgroup_vertex.py's build of make_profile).
// Both run on the CPU (tests/spirv_run.h) for every invocation: the moltenvk module as it is (it must have no subgroup operation
// left), the native one in a subgroup of one active invocation, lane 0 of 32. Both are compared with the guest's warp for the
// same case: lane 0 of a 32-lane warp whose other lanes are not active, from PTX ISA's definitions (shfl's pseudocode, vote,
// %lanemask_*): model() below. A shuffle that reads another lane in bounds reads a lane that is not active: undefined on the guest
// (PTX shfl) and in SPIR-V; there the moltenvk module must give the lane's own value, and the native run gives it too.
//   subgroup_vertex_ir <output folder> <MoltenVK's supported_subgroup_stages, hex>
// writes <stage>-<op>-native.spv, <stage>-<op>-moltenvk.spv, the inputs and each program's moltenvk words (<stage>-<op>-expected.bin).
// Vertex programs run for 32768 invocations: every SHFL index, clamp and segmentation mask (in1 & 31, in2 & 31, (in2 >> 8) & 31)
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
#include <string>
#include <vector>

#include <spirv/unified1/spirv.hpp>
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"
#include "spirv_run.h"

using namespace Shader;
namespace {

constexpr u32 kInvocations{32768};   // (vertex programs: every SHFL b, c and segmentation mask for lane 0)
constexpr u32 kTessInvocations{1024};
constexpr u32 kAllStages{0x7fffffffu};

enum class Op {
    LaneId, VoteAll, VoteAny, VoteEq, Ballot, MaskEq, MaskLt, MaskLe, MaskGt, MaskGe, ShflIdx, ShflIdxImm, ShflUp, ShflDown,
    ShflBfly, R2ur, MatchAll, ReduxSum, WarpBarrier,
};
constexpr std::array<std::pair<Op, const char*>, 19> kOps{{
    {Op::LaneId, "laneid"}, {Op::VoteAll, "vote-all"}, {Op::VoteAny, "vote-any"}, {Op::VoteEq, "vote-eq"},
    {Op::Ballot, "ballot"}, {Op::MaskEq, "mask-eq"}, {Op::MaskLt, "mask-lt"}, {Op::MaskLe, "mask-le"},
    {Op::MaskGt, "mask-gt"}, {Op::MaskGe, "mask-ge"}, {Op::ShflIdx, "shfl-idx"}, {Op::ShflIdxImm, "shfl-idx-imm"},
    {Op::ShflUp, "shfl-up"}, {Op::ShflDown, "shfl-down"}, {Op::ShflBfly, "shfl-bfly"}, {Op::R2ur, "r2ur"},
    {Op::MatchAll, "match-all"}, {Op::ReduxSum, "redux-sum"}, {Op::WarpBarrier, "warp-barrier"},
}};
constexpr u32 kImmLane{5};   // (shfl-idx-imm: SHFL.IDX with an immediate lane and segmentation mask 0, the back end's broadcast path)

std::filesystem::path out_dir;
int failures = 0;

void fail(const std::string& name, const std::string& what) {
    if (failures < 40) std::printf("FAIL %s: %s\n", name.c_str(), what.c_str());
    ++failures;
}

struct TestEnvironment final : Environment {
    explicit TestEnvironment(Stage s) { stage = s; }
    u64 ReadInstruction(u32) override { return 0; }
    u32 ReadCbufValue(u32, u32) override { return 0; }
    TextureType ReadTextureType(u32) override { return TextureType::Buffer; }
    TexturePixelFormat ReadTexturePixelFormat(u32) override { return TexturePixelFormat::R8_UNORM; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 0; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return 0; }
    u32 SharedMemorySize() const override { return 0; }
    std::array<u32, 3> WorkgroupSize() const override { return {1, 1, 1}; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return std::nullopt; }
    void Dump(u64, u64) override {}
};

struct Fixture {
    ObjectPool<IR::Inst> insts{1024};
    std::deque<IR::Block> blocks;
    IR::Program program;
};

IR::Value append(IR::Block& b, IR::Opcode op, std::initializer_list<IR::Value> args, u32 flags = 0) {
    return IR::Value{&*b.PrependNewInst(b.end(), op, args, flags)};
}

/// What vk_shader.cpp make_profile tells the translator on this Mac (MoltenVK on an M4 Max), as tests/msl_depth_ir.cpp has it,
/// with the stages that have subgroups
Profile renderer_profile(u32 subgroup_stages) {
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
    p.supported_subgroup_stages = subgroup_stages;
    p.support_viewport_index_layer_non_geometry = true;
    p.support_typeless_image_loads = true;
    p.support_demote_to_helper_invocation = true;
    p.support_int64_atomics = true;
    p.support_derivative_control = true;
    p.support_multi_viewport = true;
    p.support_sampled_image_array_nonuniform_indexing = true;
    p.max_subgroup_size = 32;   // (M4 Max: 32 lanes at most, so warp_size_potentially_larger_than_guest is off)
    p.min_ssbo_alignment = 16;
    return p;
}

IR::U32 u32_of(const IR::U1& c, IR::IREmitter& ir) {
    return IR::U32{ir.Select(c, ir.Imm32(1u), ir.Imm32(0u))};
}

/// The lowest lane of a ballot, as the Ampere lowering's R2UR and MATCH.ALL find it (FLO of the reversed ballot): -1 for none
IR::U32 lowest_lane(IR::IREmitter& ir, const IR::U32& ballot) {
    return ir.FindUMsb(ir.BitwiseAnd(ballot, IR::U32{ir.INeg(ballot)}));
}

void build(Fixture& f, Stage stage, Op op) {
    IR::Block& b{f.blocks.emplace_back(f.insts)};
    f.program.stage = stage;
    f.program.blocks = {&b};
    f.program.post_order_blocks = {&b};
    IR::AbstractSyntaxNode node{};
    node.type = IR::AbstractSyntaxNode::Type::Block;
    node.data.block = &b;
    f.program.syntax_list.push_back(node);
    IR::IREmitter ir{b};
    ir.Prologue();
    const IR::U32 index{ir.GetAttributeU32(stage == Stage::VertexB ? IR::Attribute::VertexId : IR::Attribute::PrimitiveId)};
    const IR::U32 at{ir.ShiftLeftLogical(index, ir.Imm32(4u))};
    const auto in{[&](u32 k) {
        return IR::U32{append(b, IR::Opcode::LoadStorage32, {ir.Imm32(0u), IR::U32{ir.IAdd(at, ir.Imm32(4 * k))}})};
    }};
    const IR::U32 in0{in(0)}, in1{in(1)}, in2{in(2)}, in3{in(3)};
    const IR::U1 pred{ir.INotEqual(ir.BitwiseAnd(in0, ir.Imm32(1u)), ir.Imm32(0u))};
    // (SHFL's c operand as warp_shuffle.cpp ShuffleOperation takes it: clamp in bits 0-4, the segmentation mask in 8-12)
    const IR::U32 clamp{ir.BitFieldExtract(in2, ir.Imm32(0u), ir.Imm32(5u))};
    const IR::U32 seg{ir.BitFieldExtract(in2, ir.Imm32(8u), ir.Imm32(5u))};
    IR::U32 r{ir.Imm32(0u)}, p{ir.Imm32(0u)};
    const auto shuffled{[&](const IR::U32& result) {
        r = result;
        p = u32_of(ir.GetInBoundsFromOp(result), ir);
    }};
    switch (op) {
    case Op::LaneId: r = ir.LaneId(); break;
    case Op::VoteAll: r = u32_of(ir.VoteAll(pred), ir); break;
    case Op::VoteAny: r = u32_of(ir.VoteAny(pred), ir); break;
    case Op::VoteEq: r = u32_of(ir.VoteEqual(pred), ir); break;
    case Op::Ballot: r = ir.SubgroupBallot(pred); break;
    case Op::MaskEq: r = ir.SubgroupEqMask(); break;
    case Op::MaskLt: r = ir.SubgroupLtMask(); break;
    case Op::MaskLe: r = ir.SubgroupLeMask(); break;
    case Op::MaskGt: r = ir.SubgroupGtMask(); break;
    case Op::MaskGe: r = ir.SubgroupGeMask(); break;
    case Op::ShflIdx: shuffled(ir.ShuffleIndex(in0, in1, clamp, seg)); break;
    case Op::ShflIdxImm: shuffled(ir.ShuffleIndex(in0, ir.Imm32(kImmLane), clamp, ir.Imm32(0u))); break;
    case Op::ShflUp: shuffled(ir.ShuffleUp(in0, in1, clamp, seg)); break;
    case Op::ShflDown: shuffled(ir.ShuffleDown(in0, in1, clamp, seg)); break;
    case Op::ShflBfly: shuffled(ir.ShuffleButterfly(in0, in1, clamp, seg)); break;
    case Op::R2ur: {   // (R2UR: the value of the lowest lane whose predicate (in3 bit 0) holds)
        const IR::U32 ballot{ir.SubgroupBallot(ir.INotEqual(ir.BitwiseAnd(in3, ir.Imm32(1u)), ir.Imm32(0u)))};
        r = ir.ShuffleIndex(in0, lowest_lane(ir, ballot), ir.Imm32(31u), ir.Imm32(0u));
        p = ballot;
        break;
    }
    case Op::MatchAll: {   // (MATCH.ALL: every active lane's value is the lowest active lane's)
        const IR::U32 ballot{ir.SubgroupBallot(ir.Imm1(true))};
        const IR::U32 first{ir.ShuffleIndex(in0, lowest_lane(ir, ballot), ir.Imm32(31u), ir.Imm32(0u))};
        r = u32_of(ir.VoteAll(ir.IEqual(in0, first)), ir);
        p = ballot;
        break;
    }
    case Op::ReduxSum: {   // (REDUX.SUM: each lane's value through SHFL.IDX, inactive lanes counted zero by the ballot)
        const IR::U32 ballot{ir.SubgroupBallot(ir.Imm1(true))};
        IR::U32 sum{ir.Imm32(0u)};
        for (u32 lane = 0; lane < 32; ++lane) {
            const IR::U32 value{ir.ShuffleIndex(in0, ir.Imm32(lane), ir.Imm32(31u), ir.Imm32(0u))};
            const IR::U1 active{ir.INotEqual(ir.BitwiseAnd(ir.ShiftRightLogical(ballot, ir.Imm32(lane)), ir.Imm32(1u)),
                                             ir.Imm32(0u))};
            sum = IR::U32{ir.IAdd(sum, IR::U32{ir.Select(active, value, ir.Imm32(0u))})};
        }
        r = sum;
        p = ballot;
        break;
    }
    case Op::WarpBarrier:   // (the LDSM barrier, MEMBAR bit 20: the warp's lanes meet)
        ir.SubgroupBarrier();
        r = in0;
        break;
    }
    const IR::U32 out_at{ir.ShiftLeftLogical(index, ir.Imm32(3u))};
    append(b, IR::Opcode::WriteStorage32, {ir.Imm32(1u), out_at, r});
    append(b, IR::Opcode::WriteStorage32, {ir.Imm32(1u), IR::U32{ir.IAdd(out_at, ir.Imm32(4u))}, p});
    ir.Epilogue();
    IR::AbstractSyntaxNode ret{};
    ret.type = IR::AbstractSyntaxNode::Type::Return;
    f.program.syntax_list.push_back(ret);
    TestEnvironment env{stage};
    Optimization::CollectShaderInfoPass(env, f.program);
    f.program.info.storage_buffers_descriptors.push_back({0, 0x10, 1, false});
    f.program.info.storage_buffers_descriptors.push_back({0, 0x20, 1, true});
}

// ---- the guest's warp: lane 0 of 32, the other lanes not active (PTX ISA: shfl's pseudocode, vote, ballot, %lanemask_*) ----

struct Want {
    u32 r, p;
    bool defined;   // (r: false where the guest reads a lane that is not active)
};

enum class Mode { Idx, Up, Down, Bfly };

/// PTX ISA shfl (the pre-sync form SHFL is): j from the mode, b, c and the segmentation mask; out of bounds, the lane's own a
Want shfl(Mode mode, u32 lane, u32 a, u32 b, u32 c, u32 seg) {
    b &= 31, c &= 31, seg &= 31;
    const std::int32_t max_lane{static_cast<std::int32_t>((lane & seg) | (c & ~seg & 31))};
    const std::int32_t min_lane{static_cast<std::int32_t>(lane & seg)};
    std::int32_t j{};
    bool in_bounds{};
    switch (mode) {
    case Mode::Up: j = static_cast<std::int32_t>(lane) - static_cast<std::int32_t>(b), in_bounds = j >= max_lane; break;
    case Mode::Down: j = static_cast<std::int32_t>(lane + b), in_bounds = j <= max_lane; break;
    case Mode::Bfly: j = static_cast<std::int32_t>(lane ^ b), in_bounds = j <= max_lane; break;
    case Mode::Idx: j = min_lane | static_cast<std::int32_t>(b & ~seg & 31), in_bounds = j <= max_lane; break;
    }
    if (!in_bounds) j = static_cast<std::int32_t>(lane);
    return {a, in_bounds ? 1u : 0u, j == static_cast<std::int32_t>(lane)};
}

Want model(Op op, const std::array<u32, 4>& in) {
    constexpr u32 lane{0};
    const u32 pred{in[0] & 1};
    const u32 clamp{in[2] & 31}, seg{(in[2] >> 8) & 31};
    switch (op) {
    case Op::LaneId: return {lane, 0, true};
    case Op::VoteAll:
    case Op::VoteAny: return {pred, 0, true};   // (all, any of the active lanes: this one)
    case Op::VoteEq: return {1, 0, true};
    case Op::Ballot: return {pred << lane, 0, true};
    case Op::MaskEq: return {1u << lane, 0, true};
    case Op::MaskLt: return {(1u << lane) - 1, 0, true};
    case Op::MaskLe: return {(2u << lane) - 1, 0, true};
    case Op::MaskGt: return {~((2u << lane) - 1), 0, true};   // (lanes 1-31, active or not)
    case Op::MaskGe: return {~((1u << lane) - 1), 0, true};
    case Op::ShflIdx: return shfl(Mode::Idx, lane, in[0], in[1], clamp, seg);
    case Op::ShflIdxImm: return shfl(Mode::Idx, lane, in[0], kImmLane, clamp, 0);
    case Op::ShflUp: return shfl(Mode::Up, lane, in[0], in[1], clamp, seg);
    case Op::ShflDown: return shfl(Mode::Down, lane, in[0], in[1], clamp, seg);
    case Op::ShflBfly: return shfl(Mode::Bfly, lane, in[0], in[1], clamp, seg);
    case Op::R2ur: {
        const u32 ballot{(in[3] & 1) << lane};
        const u32 lowest{ballot ? lane : 31u};   // (FLO of none: -1, the lane 31 SHFL takes of it)
        const Want s{shfl(Mode::Idx, lane, in[0], lowest, 31, 0)};
        return {s.r, ballot, s.defined};
    }
    case Op::MatchAll: return {1, 1u << lane, true};
    case Op::ReduxSum: return {in[0], 1u << lane, true};   // (the other lanes' reads are counted zero by the ballot)
    case Op::WarpBarrier: return {in[0], 0, true};
    }
    return {};
}

// ---- runs ----

std::vector<u32> inputs(u32 count) {
    std::vector<u32> in(count * 4);
    u32 x{0x9e3779b9u};
    const auto next{[&x] {
        x ^= x << 13, x ^= x >> 17, x ^= x << 5;
        return x;
    }};
    for (u32 i = 0; i < count; ++i) {
        // (every b (bits 0-4 of in1), clamp (in2 bits 0-4) and segmentation mask (in2 bits 8-12) once in 32768, with noise above)
        in[4 * i + 0] = next();
        in[4 * i + 1] = (i & 31) | (next() & ~31u);
        in[4 * i + 2] = ((i >> 5) & 31) | (((i >> 10) & 31) << 8) | (next() & ~0x1f1fu);
        in[4 * i + 3] = next();
    }
    return in;
}

struct Run {
    std::vector<u32> out;
    std::vector<u8> undefined;   // (per invocation: a read of a lane not active, in a subgroup of one)
    size_t subgroup_ops{};
    size_t steps{};
};

Run run(const std::vector<u32>& code, Stage stage, const std::vector<u32>& in, u32 count) {
    spirv_run::Machine m{code};
    m.storage[0] = std::vector<u32>(in.begin(), in.begin() + count * 4);
    m.storage[1].assign(count * 2, 0xa5a5a5a5u);
    m.subgroup_lane = 0;
    Run result;
    result.undefined.resize(count);
    const u32 builtin{stage == Stage::VertexB ? static_cast<u32>(spv::BuiltInVertexIndex) : static_cast<u32>(spv::BuiltInPrimitiveId)};
    for (u32 i = 0; i < count; ++i) {
        m.builtin_values[builtin] = i;
        const size_t before{m.subgroup_undefined_reads};
        m.RunEntry({0, 0, 0}, {0, 0, 0});
        result.undefined[i] = m.subgroup_undefined_reads != before;
    }
    result.out = m.storage[1];
    result.subgroup_ops = m.subgroup_ops;
    result.steps = m.steps;
    return result;
}

void save(const std::string& name, const std::vector<u32>& words) {
    std::ofstream file(out_dir / name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * sizeof(u32)));
    if (!file) {
        std::fprintf(stderr, "could not write %s\n", name.c_str());
        std::exit(2);
    }
}

std::vector<u32> emit(Stage stage, Op op, u32 stages) {
    Fixture f;
    build(f, stage, op);
    RuntimeInfo rt{};
    Backend::Bindings bindings{};
    return Backend::SPIRV::EmitSPIRV(renderer_profile(stages), rt, f.program, bindings);
}

void program(Stage stage, const char* stage_name, Op op, const char* op_name, u32 stages, const std::vector<u32>& in, u32 count) {
    const std::string name{std::string{stage_name} + "-" + op_name};
    const std::vector<u32> native{emit(stage, op, kAllStages)};
    const std::vector<u32> moltenvk{emit(stage, op, stages)};
    save(name + "-native.spv", native);
    save(name + "-moltenvk.spv", moltenvk);
    Run n, e;
    try {
        n = run(native, stage, in, count);
        e = run(moltenvk, stage, in, count);
    } catch (const std::exception& ex) {
        fail(name, std::string{"the CPU run: "} + ex.what());
        return;
    }
    size_t defined{}, undefined{}, bad_model_e{}, bad_model_n{}, bad_own{}, bad_same{}, bad_flag{};
    for (u32 i = 0; i < count; ++i) {
        const std::array<u32, 4> words{in[4 * i], in[4 * i + 1], in[4 * i + 2], in[4 * i + 3]};
        const Want want{model(op, words)};
        const u32 er{e.out[2 * i]}, ep{e.out[2 * i + 1]}, nr{n.out[2 * i]}, np{n.out[2 * i + 1]};
        (want.defined ? defined : undefined) += 1;
        if (ep != want.p || (want.defined && er != want.r)) ++bad_model_e;
        if (np != want.p || (want.defined && nr != want.r)) ++bad_model_n;
        if (!want.defined && er != words[0]) ++bad_own;   // (the moltenvk module's choice where the guest's is undefined)
        if (er != nr || ep != np) ++bad_same;
        // (where the model says the guest reads a lane that is not active, the native module read another invocation; it may read
        // one elsewhere too, a shuffle out of bounds or one REDUX.SUM drops, which the select or the ballot then discards. The
        // moltenvk module must run no subgroup operation at all: checked below)
        if (!want.defined && !n.undefined[i]) ++bad_flag;
    }
    if (e.subgroup_ops) fail(name, "the moltenvk module still runs " + std::to_string(e.subgroup_ops) + " subgroup operations");
    if (bad_model_e) fail(name, std::to_string(bad_model_e) + " invocations of the moltenvk module differ from the guest's lane 0");
    if (bad_model_n) fail(name, std::to_string(bad_model_n) + " invocations of the native module (one active lane) differ from the guest's lane 0");
    if (bad_own) fail(name, std::to_string(bad_own) + " undefined reads of the moltenvk module are not the lane's own value");
    if (bad_same) fail(name, std::to_string(bad_same) + " invocations differ between the moltenvk and native modules");
    if (bad_flag) fail(name, std::to_string(bad_flag) + " invocations where the model says undefined read no other invocation");
    save(name + "-expected.bin", e.out);
    std::printf("OP stage=%s op=%s invocations=%u defined=%zu undefined=%zu moltenvk=%s native_one_lane=%s same=%s native_words=%zu "
                "moltenvk_words=%zu native_subgroup_ops=%zu moltenvk_subgroup_ops=%zu steps=%zu/%zu\n", stage_name, op_name, count,
                defined, undefined, bad_model_e ? "DIFFERENT" : "model", bad_model_n ? "DIFFERENT" : "model",
                bad_same ? "no" : "yes", native.size(), moltenvk.size(), n.subgroup_ops, e.subgroup_ops, n.steps, e.steps);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: subgroup_vertex_ir <output folder> <MoltenVK's supported_subgroup_stages, hex>\n");
        return 2;
    }
    out_dir = argv[1];
    std::filesystem::create_directories(out_dir);
    const u32 stages{static_cast<u32>(std::strtoul(argv[2], nullptr, 16))};
    std::printf("STAGES moltenvk=%#x native=%#x\n", stages, kAllStages);
    try {
        const std::vector<u32> in{inputs(kInvocations)};
        save("inputs.bin", in);
        for (const auto& [op, name] : kOps) program(Stage::VertexB, "vertex", op, name, stages, in, kInvocations);
        for (const Op op : {Op::LaneId, Op::Ballot, Op::MaskGt, Op::ShflIdx, Op::ShflUp})
            program(Stage::TessellationEval, "tesseval", op,
                    std::find_if(kOps.begin(), kOps.end(), [op](const auto& e) { return e.first == op; })->second, stages, in,
                    kTessInvocations);
        std::printf("PROBE inputs=inputs.bin in_binding=0 out_binding=1 in_words_per_invocation=4 out_words_per_invocation=2 "
                    "invocations=%u imm_lane=%u\n", kInvocations, kImmLane);
    } catch (const std::exception& ex) {
        std::printf("FAIL: %s\n", ex.what());
        return 1;
    }
    if (failures) {
        std::printf("%d failures\n", failures);
        return 1;
    }
    std::printf("PASS\n");
    return 0;
}
