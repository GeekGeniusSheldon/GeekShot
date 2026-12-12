// The mesh fallback's attribute regions in a pool of the records buffer on Intel's Mesa driver (mma_layout.h
// mesh_fallback_global_attributes: 5.3-6.9 ms a dispatch in workgroup memory, 2.6-2.8 in a slot, 739acd67). The switch, the
// cache stamp, every access through the accessors, the slot taken by a bounded wait and handed back, the host's pool.
#include <cstdint>
#include "check.h"
#include "gpu/vk/compat/longshot_env.h"
#include "text_checks.h"

enum VkDriverId { VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS = 5,
                  VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6 };
#include "cut/mesh_pages_wanted.inc"

static const std::string kSpirv = "gpu/vk/eden/shader_recompiler/backend/spirv/";
static void need(const std::string& text, const std::string& what, const char* why) {
    CHECK_MESSAGE(src_has(text, what), why, " (", what, " not found)");
}

TEST_CASE("the switch: Intel's Mesa driver, RX_VK_MESH_GLOBAL_ATTRS over it; its stamp bit") {
    CHECK(mesh_pages_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, nullptr));
    CHECK(!mesh_pages_wanted(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, "0"));
    CHECK(!mesh_pages_wanted(VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, nullptr));
    CHECK(!mesh_pages_wanted(VK_DRIVER_ID_NVIDIA_PROPRIETARY, nullptr));
    CHECK(!mesh_pages_wanted(VK_DRIVER_ID_MESA_RADV, nullptr));
    CHECK(mesh_pages_wanted(VK_DRIVER_ID_MESA_RADV, "1"));
    const std::string init = must_block(read_repo_file("gpu/vk/vk_coopmat.cpp"), "void coopmat_init(");
    const std::string args = flat(must_between(init, "mesh_fallback_global_attributes = mesh_pages_wanted(", ";"));
    need(args, "dev.driver_id", "mesh_pages_wanted is not given the driver");
    need(args, "settings_start().mesh_global_attrs", "mesh_pages_wanted is not given the setting");
    check_stamp_bit("mesh_fallback_global_attributes");
}

TEST_CASE("DefineMesh: the region in a slot only for the fallback's mesh stages, other GPUs' SPIR-V unchanged") {
    const std::string define = must_block(read_repo_file(kSpirv + "spirv_emit_context.cpp"), "void EmitContext::DefineMesh(");
    const std::string c = flat(must_between(define, "mesh_attributes_global = ", ";"));
    for (const char* n : {"mesh_fallback_global_attributes", "mesh_fallback", "stage == Stage::Mesh", "<= MESH_FALLBACK_POOL_SLOT_BYTES"})
        need(c, n, "mesh_attributes_global is not limited");
    const size_t named = must_at(define, "Name(mesh_attributes, \"isbe_attributes\");");
    CHECK(must_at(define, "if (!mesh_attributes_global) {") < named);
    CHECK(must_at(define, "mesh_map = DefineVariable") > named);
    CHECK(must_at(define, "if (mesh_attributes_global) {") > must_at(define, "Name(mesh_primitive_count, \"isbe_primitive_count\");"));
    const size_t c0 = must_at(define, "mesh_attribute_claim = OpFunction");
    const std::string claim = define.substr(c0, must_at(define, "OpFunctionEnd();", c0) - c0);
    for (const char* n : {"const Id is_first{OpIEqual(U1, local, u32_zero_value)}", "OpBranchConditional(is_first, first_label, end_label)",
                          "OpAtomicIAdd(U32[1], pool_word(u32_zero_value)", "Const(MESH_FALLBACK_POOL_SLOTS - 1)",
                          "Const(MESH_FALLBACK_POOL_SLOT_SHIFT)", "OpAtomicLoad(U32[1], slot_word", "Const(MESH_FALLBACK_POOL_WAIT)",
                          "MeshFallbackWarpCounter(WARP_COUNTER_POOL_WAITS)", "OpLoopMerge(done, next, spv::LoopControlMask::DontUnroll)",
                          "OpStore(mesh_attribute_ticket_shared, ticket)"})
        need(claim, n, "the slot's claim: a ticket by thread 0, its slot and generation, a bounded counted wait, handed on");
}

TEST_CASE("every fallback access to the region chooses; the prologue takes a slot, the epilogue hands it back") {
    const std::string mesh = read_repo_file(kSpirv + "emit_spirv_mesh.cpp");
    const std::string barrier = must_block(mesh, "void Barrier(EmitContext& ctx)");
    need(barrier, "if (ctx.mesh_attributes_global)", "the barriers do not make the slot's writes seen");
    need(barrier, "UniformMemory", "the barriers do not make the slot's writes seen");
    std::string rest = mesh;
    for (const char* m : {"Id LoadAttribute(", "void StoreAttribute(", "void CopyLines(", "void ConvertDepth("}) {
        const std::string b = must_block(mesh, m);
        if (m[0] == 'I' || m[5] == 'S') need(b, "ctx.mesh_attributes_global", "an accessor does not choose the slot");
        rest.erase(rest.find(b), b.size());
    }
    CHECK_MESSAGE(src_count(rest, "SharedWord(ctx, ctx.mesh_attributes,") == 0, "an access to the region not through the accessors");
    for (const auto& [m, n] : {std::pair{"void MeshFallbackEpilogue(", "LoadAttribute(ctx, index)"},
                               {"Id EmitIsbeReadOutput(", "LoadAttribute("}, {"void EmitIsbeWriteAttribute(", "StoreAttribute("},
                               {"void EmitMeshPrologue(", "ctx.OpFunctionCall(ctx.void_id, ctx.mesh_attribute_claim"},
                               {"void EmitMeshPrologue(", "u64{MESH_FALLBACK_POOL_OFFSET} + MESH_FALLBACK_POOL_HEADER_BYTES"},
                               {"void EmitMeshPrologue(", "StoreAttribute(ctx, Clamped("}})
        need(must_block(mesh, m), n, m);
    const std::string prologue = must_block(mesh, "void EmitMeshPrologue(");
    CHECK_MESSAGE(must_at(prologue, "mesh_attribute_claim") < must_at(prologue, "StoreAttribute(ctx, Clamped("),
                  "the region is zeroed before the workgroup has its slot");
    const std::string epilogue = must_block(mesh, "void MeshFallbackEpilogue(");
    const size_t last = epilogue.rfind("if (ctx.mesh_attributes_global)");
    REQUIRE(last != std::string::npos);
    for (const char* n : {"Barrier(ctx);", "ctx.OpAtomicExchange(ctx.U32[1], PoolWord(", "ctx.Const(MESH_FALLBACK_POOL_SLOT_SHIFT)"})
        need(epilogue.substr(last), n, "the epilogue's end does not hand the slot back after every read, to the next generation");
    CHECK_MESSAGE(last > epilogue.rfind("ctx.AddLabel(done);"), "the slot is handed back before the records are copied from it");
}

TEST_CASE("the host makes the pool and clears its header before each draw's stages") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string buffers = must_block(draw, "bool fallback_buffers_of(");
    need(buffers, "mesh_fallback_global_attributes", "fallback_buffers_of makes no pool");
    need(buffers, "MESH_FALLBACK_POOL_OFFSET + Shader::Backend::SPIRV::MESH_FALLBACK_POOL_BYTES", "the records buffer is not sized for it");
    const std::string record = flat(must_block(draw, "bool fallback_record("));
    const size_t fill = must_at(record, "vkCmdFillBuffer(cmd, f->records, Shader::Backend::SPIRV::MESH_FALLBACK_POOL_OFFSET, "
                                        "Shader::Backend::SPIRV::MESH_FALLBACK_POOL_HEADER_BYTES, 0)");
    const size_t first = must_at(record, "send(stages[0]");
    CHECK(record.rfind("full_barrier(cmd);", fill) != std::string::npos);   // (after the draw before)
    const size_t next = record.find("full_barrier(cmd);", fill);
    CHECK((next != std::string::npos && next < first));                     // (before this draw's stages)
    CHECK(fill < must_at(record, "vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE"));
}
