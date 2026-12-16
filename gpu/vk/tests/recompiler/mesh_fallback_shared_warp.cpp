// The mesh fallback's warp in workgroup memory (mma_layout.h mesh_fallback_shared_warp): a fallback stage with ballots, votes
// or shuffles held to 32 lanes spilled on an Iris Xe; its 32-thread workgroup can stand for the warp instead, through words of
// workgroup memory (emit_spirv_warp.cpp). The switch (the policy's mesh_shared_warp under RX_VK_MESH_SHARED_WARP), the cache
// stamp, the planner, the words and their wait, every warp operation's shared form, the regions, the prologue and the
// host's counters.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"
#include "text_checks.h"

#include "cut/shared_warp_wanted.inc"

static const std::string kSpirv = "gpu/vk/eden/shader_recompiler/backend/spirv/";
static void need(const std::string& text, const std::string& what, const char* why) {
    CHECK_MESSAGE(src_has(text, what), why, " (", what, " not found)");
}

TEST_CASE("the switch: the policy's default, RX_VK_MESH_SHARED_WARP over it") {
    struct Case { bool policy; const char* env; bool want; const char* name; };
    for (const Case& c : {Case{true, nullptr, true, "the policy's on, unset"}, Case{false, nullptr, false, "the policy's off, unset"},
                          Case{true, "", true, "the policy's on, empty"}, Case{false, "", false, "the policy's off, empty"},
                          Case{true, "0", false, "the policy's on, =0"}, Case{true, "off", false, "the policy's on, =off"},
                          Case{false, "1", true, "the policy's off, =1"}, Case{false, "on", true, "the policy's off, =on"}}) {
        CAPTURE(c.name);
        CHECK(shared_warp_wanted(c.policy, c.env) == c.want);
    }
    const std::string init = must_block(read_repo_file("gpu/vk/vk_coopmat.cpp"), "void coopmat_init(");
    std::smatch call;
    REQUIRE_MESSAGE(std::regex_search(init, call, std::regex(R"(mesh_fallback_shared_warp = shared_warp_wanted\(([^;]+)\);)")),
                    "coopmat_init does not set mesh_fallback_shared_warp from shared_warp_wanted");
    const std::string args = flat(call[1]);
    need(args, "dev.policy.mesh_shared_warp", "shared_warp_wanted is not given the policy");
    need(args, "\"RX_VK_MESH_SHARED_WARP\"", "shared_warp_wanted is not given the switch");
    need(init, "\"vk: mesh_shared_warp=%d (effective, RX_VK_MESH_SHARED_WARP over the policy default)\"",
         "the effective shared warp setting is not logged");
    need(init, "Shader::Backend::SPIRV::mesh_fallback_shared_warp ? 1 : 0);", "the log does not use the effective setting");
    std::smatch check;
    REQUIRE_MESSAGE(std::regex_search(init, check, std::regex(R"(mesh_fallback_shared_warp_check =\s*([^;]+);)")),
                    "the check is not RX_VK_MESH_SHARED_WARP_CHECK over the switch");
    CHECK(src_has(flat(check[1]), "mesh_fallback_shared_warp &&"));
    CHECK(src_has(std::string(check[1]), "\"RX_VK_MESH_SHARED_WARP_CHECK\""));
}

TEST_CASE("the switch and its check each have their own bit of the translator's stamp") {
    check_stamp_bit("mesh_fallback_shared_warp");
    check_stamp_bit("mesh_fallback_shared_warp_check");
}

TEST_CASE("the planner") {
    const std::string ctx = read_repo_file(kSpirv + "spirv_emit_context.cpp");
    const size_t c0 = must_at(ctx, "EmitContext::EmitContext(");
    const std::string ctor = ctx.substr(c0, must_at(ctx, "EmitContext::~EmitContext()") - c0);   // (its initializers have braces)
    CHECK_MESSAGE(must_at(ctor, "PlanSharedWarp(program);") < must_at(ctor, "DefineInterfaces(program);"),
                  "PlanSharedWarp must run before DefineInterfaces, whose inputs depend on it");
    const std::string plan = must_block(ctx, "void EmitContext::PlanSharedWarp(");
    const std::string head = plan.substr(0, must_at(plan, "std::vector<const IR::Block*> open;"));
    for (const char* n : {"runtime_info.mesh_fallback", "Stage::Task", "Stage::Mesh", "mesh_fallback_shared_warp",
                          "program.workgroup_size[0] != 32",
                          "program.workgroup_size[1] != 1 || program.workgroup_size[2] != 1"})
        need(head, n, "the planner is not limited to the fallback's one-warp workgroups");
    // (what the shared warp cannot stand for: lanes in one thread in program order, or reads of the stage's outputs)
    const size_t r0 = must_at(plan, "case IR::Opcode::QuadBroadcast:");
    const std::string refused = plan.substr(r0, must_at(plan, "return;", r0) - r0);
    for (const char* op : {"QuadBroadcast", "QuadSwap", "FSwizzleAdd", "MatrixMulAddF16", "SubgroupBarrier", "IsbeReadOutput"})
        need(refused, std::string("case IR::Opcode::") + op + ":", "the planner takes a stage with it");
    for (const char* op : {"SubgroupBallot", "VoteAll", "VoteAny", "VoteEqual", "ShuffleIndex", "ShuffleUp", "ShuffleDown",
                           "ShuffleButterfly"})
        need(plan, std::string("case IR::Opcode::") + op + ":", "the planner gives it no words");
    need(plan, "if (loops) {\n                    return;", "the planner takes a site inside a loop");
    const size_t ret0 = must_at(plan, "case IR::AbstractSyntaxNode::Type::Return:");
    need(plan.substr(ret0, must_at(plan, "break;", ret0) - ret0), "if (!open.empty() || loops) {",
         "the planner takes a return inside an if or a loop");
    need(plan, "warp_word_count = (std::max)(words + WARP_REGION_WORDS * static_cast<u32>(warp_region_ifs.size()), 1U);",
         "the words planned are not the sites' and the regions'");
    const std::string define = must_block(ctx, "void EmitContext::DefineSharedWarp(");
    need(define, "TypeArray(U32[1], SConst(static_cast<s32>(warp_word_count)))", "the words' array type may be a block's");
    need(define, "spv::StorageClass::Workgroup", "the words are not in workgroup memory");
    need(define, "OpLoopMerge(done, next, spv::LoopControlMask::DontUnroll)", "the wait is not a loop");
    need(define, "Const(WARP_WAIT)", "the wait is not bounded");
    need(define, "OpAtomicLoad(U32[1], pointer", "the wait is not an atomic read of the word");
    need(define, "MeshFallbackWarpCounter(WARP_COUNTER_WAITS)", "the wait is not counted when it gives up");
    need(define, "spv::MemorySemanticsMask::Acquire | spv::MemorySemanticsMask::WorkgroupMemory", "the wait does not acquire");
    need(define, "const Id seen{OpAtomicLoad(U32[1], pointer, Const(static_cast<u32>(spv::Scope::Workgroup)),\n"
                 "                               Const(static_cast<u32>(semantics)))};",
         "the wait does not use the workgroup acquire semantics");
    need(must_block(ctx, "void EmitContext::DefineMesh("), "DefineSharedWarp();", "DefineMesh does not make the shared warp");
    const std::string inputs = must_block(ctx, "void EmitContext::DefineInputs(");
    need(inputs, "const bool subgroup_free{warp_shared && !warp_shared_check};", "DefineInputs does not know the stage is subgroup-free");
    CHECK_MESSAGE(src_count(inputs, "&& !subgroup_free") >= 2, "DefineInputs still declares the subgroup's inputs");
    const std::string caps = must_block(read_repo_file(kSpirv + "emit_spirv.cpp"), "void SetupCapabilities(");
    need(caps, "const bool subgroup_free{ctx.warp_shared && !ctx.warp_shared_check};", "SetupCapabilities does not know it");
    need(caps, "profile.SupportsSubgroupStage(ctx.stage) && !subgroup_free", "the subgroup's capabilities are still added");
}

TEST_CASE("the warp operations' shared forms, the regions and the prologue") {
    const std::string warp = read_repo_file(kSpirv + "emit_spirv_warp.cpp");
    const std::string arrival = must_block(warp, "void WarpOr(");
    need(arrival, "spv::MemorySemanticsMask::AcquireRelease | spv::MemorySemanticsMask::WorkgroupMemory",
         "the arrival RMW does not publish and carry workgroup data");
    need(arrival, "ctx.OpAtomicOr(ctx.U32[1], WarpWord(ctx, word), WarpScope(ctx), ctx.Const(static_cast<u32>(semantics)), bits);",
         "the arrival RMW does not use the ordering semantics");
    need(must_block(warp, "Id WarpScope("), "spv::Scope::Workgroup", "the arrival RMW does not use workgroup scope");
    struct Pub { const char* fn; const char* word; };
    for (const Pub& p : {Pub{"Id SharedBallot(", "word + 1"}, Pub{"Id SharedShuffle(", "word + 32"},
                         Pub{"Id SharedBroadcast(", "word + 1"}, Pub{"void WarpOpenRegion(", "word + 1"}}) {
        CAPTURE(p.fn);
        const std::string body = must_block(warp, p.fn);
        const size_t signal = must_at(body, std::string("WarpOr(ctx, ") + p.word + ", ctx.warp_bit);");
        const size_t wait = must_at(body, std::string("WarpWait(ctx, ") + p.word + ",");
        const std::string before = body.substr(0, signal);
        CHECK_MESSAGE((signal < wait && (src_has(before, "WarpOr(ctx, word,") || src_has(before, "ctx.OpAtomicExchange("))),
                      "does not publish data before signaling and waiting");
    }
    struct Shared { const char* fn; const char* form; };
    for (const Shared& s : {Shared{"Id EmitLaneId(", "ctx.warp_lane"}, Shared{"Id EmitVoteAll(", "SharedBallot(ctx, pred)"},
                            Shared{"Id EmitVoteAny(", "SharedBallot(ctx, pred)"}, Shared{"Id EmitVoteEqual(", "SharedBallot(ctx, pred)"},
                            Shared{"Id EmitSubgroupBallot(", "SharedBallot(ctx, pred)"}, Shared{"Id EmitSubgroupEqMask(", "ctx.warp_bit"},
                            Shared{"Id EmitSubgroupLtMask(", "SharedLtMask(ctx)"}, Shared{"Id EmitSubgroupLeMask(", "SharedLeMask(ctx)"},
                            Shared{"Id EmitSubgroupGtMask(", "SharedLeMask(ctx)"}, Shared{"Id EmitSubgroupGeMask(", "SharedLtMask(ctx)"},
                            Shared{"Id EmitShuffleIndex(", "SharedShuffle(ctx, value, src_thread_id)"},
                            Shared{"Id EmitShuffleUp(", "SharedShuffle(ctx, value, src_thread_id)"},
                            Shared{"Id EmitShuffleDown(", "SharedShuffle(ctx, value, src_thread_id)"},
                            Shared{"Id EmitShuffleButterfly(", "SharedShuffle(ctx, value, src_thread_id)"}}) {
        CAPTURE(s.fn);
        const std::string body = must_block(warp, s.fn);
        need(body, "if (ctx.warp_shared) {", "no shared form");
        need(body, s.form, "the shared form");
    }
    need(must_block(warp, "Id EmitShuffleIndex("), "SharedBroadcast(ctx, value, lane.U32() & 31)", "a constant lane's shuffle is not one word");
    for (const char* fn : {"Id SharedBallot(", "Id SharedShuffle(", "Id SharedBroadcast("}) {
        CAPTURE(fn);
        const std::string body = must_block(warp, fn);
        need(body, "WarpWait(ctx, word", "does not wait for the lanes it reads");
        need(body, "ctx.warp_region", "does not wait within its region");
    }
    const std::string region = must_block(warp, "void WarpOpenRegion(");
    need(region, "ctx.warp_region_ifs.contains(body)", "a region is not opened only for the ifs planned");
    need(region, "WarpWait(ctx, word + 1, ctx.warp_region);", "a region is not opened after every lane around has said");
    need(region, "ctx.warp_regions.push_back(ctx.warp_region);", "a region does not keep the one around");
    need(must_block(warp, "void WarpCloseRegion("), "ctx.warp_region = ctx.warp_regions.back();", "a region's end does not restore");
    const std::string traverse = must_block(read_repo_file(kSpirv + "emit_spirv.cpp"), "void Traverse(");
    const std::string cond_if = traverse.substr(must_at(traverse, "case IR::AbstractSyntaxNode::Type::If: {"));
    CHECK_MESSAGE(must_at(cond_if, "WarpOpenRegion(ctx, node.data.if_node.body") < must_at(cond_if, "ctx.OpSelectionMerge(endif_label"),
                  "the region is opened after its if's merge instruction");
    const std::string end_if = traverse.substr(must_at(traverse, "case IR::AbstractSyntaxNode::Type::EndIf:"));
    need(end_if.substr(0, must_at(end_if, "break;")), "WarpCloseRegion(ctx);", "an if's end does not close its region");
    const std::string prologue = must_block(warp, "void WarpPrologue(");
    need(prologue, "ctx.local_invocation_id", "the lane is not the invocation's place in the workgroup");
    need(prologue, "ctx.Const(0xffffffffU)", "the whole warp is not the first region");
    need(prologue, "ctx.OpStore(WarpWord(ctx, at), ctx.u32_zero_value);", "the words do not start at zero");
    const std::string body = must_block(read_repo_file(kSpirv + "emit_spirv_mesh.cpp"), "void EmitMeshPrologue(");
    const size_t first_barrier = must_at(body, "Barrier(ctx);");
    CHECK_MESSAGE(must_at(body, "WarpPrologue(ctx);") < first_barrier, "the words are zeroed after the prologue's first barrier");
    CHECK_MESSAGE(must_at(body, "ctx.mesh_fallback_epilogue_word = ctx.AddLocalVariable(") < must_at(body, "WarpPrologue(ctx);"),
                  "the epilogue's variable comes after the shared warp's instructions in the entry block");
}

TEST_CASE("the shared warp's constants and the host's counters") {
    const std::string text = read_repo_file(kSpirv + "emit_spirv.h");
    std::map<std::string, int> v;
    for (const auto& m : all_matches(text, std::regex(R"(constexpr u32 (WARP_\w+) = (\d+);)"))) v[m[1]] = std::stoi(m[2]);
    for (const char* name : {"WARP_REGION_WORDS", "WARP_BALLOT_WORDS", "WARP_SHUFFLE_WORDS", "WARP_BROADCAST_WORDS", "WARP_COUNTER_BYTES",
                             "WARP_COUNTER_WAITS", "WARP_COUNTER_COMPARED", "WARP_COUNTER_DIFFERENT", "WARP_COUNTER_POOL_WAITS"})
        REQUIRE_MESSAGE(v.count(name), "emit_spirv.h has no ", name);
    CHECK_MESSAGE(v["WARP_SHUFFLE_WORDS"] == 33, "a shuffle's words are not 32 values and an arrival word");
    const int counters[] = {v["WARP_COUNTER_WAITS"], v["WARP_COUNTER_COMPARED"], v["WARP_COUNTER_DIFFERENT"], v["WARP_COUNTER_POOL_WAITS"]};
    CHECK(std::set<int>(std::begin(counters), std::end(counters)).size() == 4);
    for (int c : counters) {
        CHECK(c % 4 == 0);
        CHECK(c + 4 <= v["WARP_COUNTER_BYTES"]);
    }
    need(text, "constexpr u32 WARP_WAIT = 1u << 16;", "the wait's bound changed");
    need(must_block(text, "inline u64 MeshFallbackRecordsBytes("), "mesh_fallback_global_attributes",
         "the counters' place does not follow the records' end with the attribute pool");

    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string buffers = must_block(draw, "bool fallback_buffers_of(");
    need(buffers, "MeshFallbackCounters() ? Shader::Backend::SPIRV::WARP_COUNTER_BYTES : 0", "no room for the counters");
    need(buffers, "VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;", "the counters cannot be copied out");   // (longshot: always, MeshCountDraws)
    const std::string record = must_block(draw, "bool fallback_record(");
    const size_t clear = must_at(record, "vkCmdFillBuffer(cmd, f->records, Shader::Backend::SPIRV::MeshFallbackRecordsBytes()");
    const size_t first_send = must_at(record, "send(stages[0]");
    const size_t read = must_at(record, "fallback_warp_counters(cmd, *f);");
    bool before = false, after = false;
    for (size_t b = record.find("full_barrier(cmd);"); b != std::string::npos; b = record.find("full_barrier(cmd);", b + 1)) {
        before |= clear < b && b < first_send;
        after |= first_send < b && b < read;
    }
    CHECK_MESSAGE(before, "the counters' clear is not ordered before the draw's stages by a barrier");
    CHECK_MESSAGE(after, "the counters are copied out before the barrier after the draw's stages");
    const std::string counters_fn = must_block(draw, "void fallback_warp_counters(");
    need(counters_fn, "spirv::MeshFallbackRecordsBytes()", "the counters are copied from elsewhere");
    need(counters_fn, "f.warp_counters_cleared", "the counters are read before they were cleared");
}
