// A mesh program whose NVN2 control section says topology 1 draws points, not lines (issue 302: the shadow-map grass around
// Link read as lines drew long thin stripes). The control section's 1 becomes GL's 0 (points), the translator takes it, a
// point has one index byte, the SPIR-V says OutputPoints and PrimitivePointIndicesEXT, the epilogue stores a scalar index,
// and the generics a point mesh program leaves unwritten are gl_PointCoord (s, t, 0, 1).
#include <cstdint>
#include "check.h"
#include "text_checks.h"

using u32 = uint32_t;
static uint32_t gl_topology(uint32_t control) {
    struct { uint32_t topology; } mesh{control};
#include "cut/mesh_registers_topology.inc"
    ;
    return topology;
}
struct MeshInfoCorners {
    u32 topology;
#include "cut/mesh_info_corners.inc"
};

TEST_CASE("control topology 1 is points, 3 triangles; a point has one index byte") {
    CHECK(gl_topology(1) == 0);
    CHECK(gl_topology(3) == 4);
    CHECK(MeshInfoCorners{0}.Corners() == 1);
    CHECK(MeshInfoCorners{1}.Corners() == 2);
    CHECK(MeshInfoCorners{4}.Corners() == 3);
}

TEST_CASE("the translator and the back end take point output") {
    const std::string eden = "gpu/vk/eden/shader_recompiler/";
    const std::string translate = read_repo_file(eden + "frontend/maxwell/translate_program.cpp");
    const size_t at = must_at(translate, "if (program.mesh.topology != 4");
    const std::string check = translate.substr(at, must_at(translate, "throw NotImplementedException", at) - at);
    CHECK_MESSAGE(src_has(check, "program.mesh.topology != 0"), "the translator still rejects point output (topology 0)");

    const std::string context = read_repo_file(eden + "backend/spirv/spirv_emit_context.cpp");
    const std::string define = must_block(context, "void EmitContext::DefineMesh(");
    // (whole blocks of 32 primitives: the program writes the index bytes of every primitive block)
    CHECK(src_has(define, "mesh_map_bytes = 4 + mesh_info.Corners() * Common::DivCeil(mesh_info.max_primitives, 32U) * 32"));
    CHECK_MESSAGE(std::regex_search(define, std::regex(R"(corners == 1\s*\?\s*spv::BuiltIn::PrimitivePointIndicesEXT)")),
                  "points do not output PrimitivePointIndicesEXT");
    CHECK(src_has(define, "TypeArray(U32[corners], primitive_count)"));

    const std::string emit = read_repo_file(eden + "backend/spirv/emit_spirv.cpp");
    const size_t mc = must_at(emit, "case Stage::Mesh:");
    const std::string mesh_case = emit.substr(mc, must_at(emit, "break;", mc) - mc);
    CHECK_MESSAGE(std::regex_search(mesh_case, std::regex(R"(Corners\(\) == 1\s*\?\s*spv::ExecutionMode::OutputPoints)")),
                  "point output does not declare OutputPoints");

    const std::string epilogue = must_block(read_repo_file(eden + "backend/spirv/emit_spirv_mesh.cpp"), "void MeshEpilogue(");
    CHECK(src_has(epilogue, "const u32 corners{mesh.Corners()};"));
    CHECK_MESSAGE(std::regex_search(epilogue, std::regex(R"(corners == 1 \? indices\[0\])")),
                  "a point's index must be stored as a scalar (U32[1] is not a vector)");
}

TEST_CASE("the point sprite's coordinate stands for the generics a point mesh program leaves unwritten") {
    const std::string eden = "gpu/vk/eden/shader_recompiler/";
    CHECK(src_has(read_repo_file(eden + "runtime_info.h"), "std::bitset<32> point_coord_generics{};"));
    const std::string shader = read_repo_file("gpu/vk/vk_shader.cpp");
    const std::string mesh_translation = shader.substr(must_at(shader, "void translate_mesh_into("));
    const size_t f = must_at(mesh_translation, "Shader::RuntimeInfo frt{};");
    const std::string fragment = mesh_translation.substr(f, must_at(mesh_translation, "EmitSPIRV(", f) - f);
    std::smatch m;
    REQUIRE_MESSAGE(std::regex_search(fragment, m, std::regex(R"(if \(mesh_t->program\.mesh\.topology == 0\)([\s\S]*?)frt\.point_coord_generics\.set\(i\);)")),
                    "point_coord_generics is not set for point mesh programs only");
    const std::string set = m[1];
    CHECK_MESSAGE(std::regex_search(set, std::regex(R"(fs->program\.info\.loads\.Generic\(i\)\s*&&\s*!mesh_t->program\.info\.stores\.Generic\(i\))")),
                  "point_coord_generics must be what the fragment reads and the mesh never writes");
    const std::string inputs = must_block(read_repo_file(eden + "backend/spirv/spirv_emit_context.cpp"), "void EmitContext::DefineInputs(");
    CHECK_MESSAGE(std::regex_search(inputs, std::regex(R"(runtime_info\.point_coord_generics\.any\(\)\)\)\s*\{\s*point_coord = DefineInput\(\*this, F32\[2\], true, spv::BuiltIn::PointCoord\);)")),
                  "PointCoord is not declared when a generic is replaced by it");
    const std::string get = must_block(read_repo_file(eden + "backend/spirv/emit_spirv_context_get_set.cpp"), "Id EmitGetAttribute(");
    const std::string generic = get.substr(must_at(get, "if (IR::IsGeneric(attr))"));
    const size_t replaced = generic.find("point_coord_generics.test(index)");
    CHECK_MESSAGE((replaced != std::string::npos && replaced < must_at(generic, "ctx.input_generics.at(index)")),
                  "a replaced generic must be read from PointCoord before its own input is looked up");
    const std::string body = must_block(generic, "if (ctx.stage == Stage::Fragment && ctx.runtime_info.point_coord_generics.test(index))");
    for (const char* need : {"ctx.point_coord, ctx.Const(element)", "element < 2", "element == 3 ? 1.0f : 0.0f"})
        CHECK_MESSAGE(src_has(body, need), "a replaced generic must be (PointCoord.s, PointCoord.t, 0, 1): no ", need);
}
