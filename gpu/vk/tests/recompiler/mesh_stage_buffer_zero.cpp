// A mesh program's stage buffer (its map and attribute regions in workgroup memory) starts at zero: an index byte the game's
// mesh program leaves unwritten was what the last workgroup left, and on AMD drew long thin triangles across the foliage's
// shadow map. The prologue zeroes both with straight-line clamped stores (its entry block is a phi predecessor), before the
// primitive count and the barrier, in every mesh program with threads.
#include "check.h"
#include "text_checks.h"

TEST_CASE("the mesh prologue zeroes the stage buffer before the count and its barrier") {
    const std::string prologue = must_block(read_repo_file("gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_mesh.cpp"),
                                            "void EmitMeshPrologue(");
    const std::string mesh = prologue.substr(must_at(prologue, "if (ctx.stage != Stage::Mesh)"));
    CHECK(src_has(mesh, "zero_all(ctx.mesh_map, ctx.mesh_map_bytes)"));
    CHECK(src_has(mesh, "zero_all(ctx.mesh_attributes, ctx.mesh_attribute_words)"));
    const size_t zero_at = must_at(mesh, "zero_all(ctx.mesh_map");
    const size_t count_at = must_at(mesh, "ctx.OpStore(ctx.mesh_primitive_count, ctx.u32_zero_value)");
    const size_t barrier_at = must_at(mesh, "Barrier(ctx)", count_at);
    CHECK(zero_at < count_at);
    CHECK(count_at < barrier_at);
    const std::string zero_fn = must_block(mesh, "const auto zero_all = [&]");
    for (const char* branch : {"If(ctx", "OpBranch", "OpSelectionMerge"})
        CHECK_MESSAGE(!src_has(zero_fn, branch), "the zeroing branches: the prologue's entry block is a phi predecessor");
    CHECK_MESSAGE(src_has(zero_fn, "Clamped(ctx,"), "the zeroing stores are not clamped into their arrays");
    CHECK_MESSAGE(src_has(mesh, "if (ctx.mesh_threads) {\n        const Id invocation{LocalInvocation(ctx)};\n        const auto zero_all = [&]"),
                  "the zeroing is no longer for every mesh program with threads");
}
