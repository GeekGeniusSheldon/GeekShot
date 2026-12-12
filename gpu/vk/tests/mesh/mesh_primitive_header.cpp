// A mesh stage's per-primitive outputs (vk_shader.cpp parse_code, translate_mesh_into; cut). NVN2 names them in a VTG header
// whose output map lists them, the one the console's driver binds as the pass-through geometry program's. The game puts it
// in the mesh stage's own area, where its control section points (+0x64 its offset, +0x68 its size, 0x80; both 0 in a
// mesh stage with none), and binds no header-only stage: read only from one, the translation had no per-primitive
// outputs, and a fragment stage reading one got (0, 0, 0, 1). The Phantom Ganon paintings' brush strokes and blots, each
// coloured per primitive, were drawn black.
#include "check.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

using u32 = uint32_t;
constexpr uint32_t kAmpereHeader = 128;
namespace Shader {
struct ProgramHeader { uint8_t bytes[0x50]; };
enum class Stage { Task, Mesh };
}   // namespace Shader
namespace program_hooks {
struct Words { static Words of(const uint8_t*, size_t) { return {}; } };
}   // namespace program_hooks
struct NvnState {};
struct Code {
    uint64_t key = 0;
    int stage = -1;
    bool has_words = false;
    program_hooks::Words words;
    bool early_fragment_tests = false, isbe = false, header_only = false, ok = false;
    uint32_t mesh_threads = 0, payload_bytes = 0, max_vertices = 0, max_primitives = 0, topology = 0;
    uint8_t sph[sizeof(Shader::ProgramHeader)]{};
    bool has_primitive_header = false;
    uint8_t primitive_header[sizeof(Shader::ProgramHeader)]{};
};
struct Env {
    Env(const NvnState&, const Code&, Shader::Stage) {}
    void set_mesh(const std::array<u32, 3>&, const uint8_t* header) { given = header; }
    const uint8_t* given = nullptr;
};

/// parse_code up to its code: the control section's fields and the headers
static Code parse_head(const uint8_t* ctl, const std::vector<uint8_t>& area) {
    Code c;
    uint32_t len;
    uint16_t st;
    std::memcpy(&len, ctl + 0x38, 4);
    std::memcpy(&st, ctl + 0x56, 2);
    c.stage = st;
#include "cut/mesh_primitive_header_parse.inc"
    c.ok = true;
    return c;
}
/// the per-primitive header translate_mesh_into gives the mesh stage's translation (null: none)
static const uint8_t* header_given(const Code& mesh, const Code* prim) {
    const NvnState s;
    const std::array<u32, 3> mesh_regs{};
#include "cut/mesh_primitive_header_given.inc"
    return menv.given;
}

static void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
/// A stage of this shape: its code 0x100 bytes (its own header first), then 0x80 more; +0x64 / +0x68 as given, and a
/// per-primitive header there when one fits (else at 0x100)
struct Stage {
    std::array<uint8_t, 0xd8> ctl{};
    std::vector<uint8_t> area = std::vector<uint8_t>(0x180);
    Stage(uint16_t stage, uint32_t at, uint32_t size) {
        put32(ctl.data() + 0x38, 0x100), put32(ctl.data() + 0x40, 0x100), put32(ctl.data() + 0x44, 0x180);
        std::memcpy(ctl.data() + 0x56, &stage, 2);
        put32(ctl.data() + 0x64, at), put32(ctl.data() + 0x68, size);
        area[0x35] = 0xf0, area[0x36] = 0x30;   // (its own header: position, generic 1 xy per vertex)
        const size_t h = at <= area.size() && area.size() - at >= 0x50 ? at : 0x100;
        put32(area.data() + h, 0x010c1081);   // (the per-primitive one: generic 0 xyzw)
        area[h + 0x36] = 0x0f;
    }
};

TEST_CASE("a mesh stage's per-primitive output map is read from where its control section points") {
    const Stage mesh(7, 0x100, 0x80);
    const Code c = parse_head(mesh.ctl.data(), mesh.area);
    REQUIRE(c.has_primitive_header);
    CHECK(std::memcmp(c.primitive_header, mesh.area.data() + 0x100, sizeof c.primitive_header) == 0);
    CHECK(c.sph[0x36] == 0x30);
    const uint8_t* given = header_given(c, nullptr);
    REQUIRE(given != nullptr);
    CHECK(given[0x36] == 0x0f);   // (generic 0, the strokes' colour, per primitive)
}

TEST_CASE("a header-only stage bound with the mesh stage still names them") {
    const Stage mesh(7, 0x100, 0x80);
    const Code c = parse_head(mesh.ctl.data(), mesh.area);
    Code prim;
    prim.header_only = true;
    prim.sph[0x36] = 0x01;
    CHECK(header_given(c, &prim) == prim.sph);
}

TEST_CASE("a mesh stage that names none, or one past its area, has none") {
    for (const Stage& mesh : {Stage(7, 0, 0), Stage(7, 0x140, 0x80), Stage(7, 0x100, 0x10), Stage(7, ~0u - 8, 0x80)}) {
        const Code c = parse_head(mesh.ctl.data(), mesh.area);
        CHECK_FALSE(c.has_primitive_header);
        CHECK(header_given(c, nullptr) == nullptr);
    }
}

TEST_CASE("a header whose declared size runs past the stage's area is not read") {
    const Stage mesh(7, 0x130, 0x80);   // (its first 0x50 bytes fit, its 0x80 do not)
    const Code c = parse_head(mesh.ctl.data(), mesh.area);
    CHECK_FALSE(c.has_primitive_header);
    CHECK(header_given(c, nullptr) == nullptr);
}

TEST_CASE("bytes there that are not a geometry program's VTG header are not read as one") {
    // (sph type 2, a pixel stage's kind; a VTG header of a vertex program, shader type 1; constants)
    for (const uint32_t word : {0x010c1082u, 0x010c0481u, 0u}) {
        Stage mesh(7, 0x100, 0x80);
        put32(mesh.area.data() + 0x100, word);
        const Code c = parse_head(mesh.ctl.data(), mesh.area);
        CHECK_FALSE(c.has_primitive_header);
        CHECK(header_given(c, nullptr) == nullptr);
    }
}

TEST_CASE("a task stage's and a compute stage's fields there are not a header") {
    for (uint16_t stage : {6, 5}) {   // (compute: +0x64 shared memory, +0x68 local memory)
        const Stage s(stage, 0x100, 0x80);
        CHECK_FALSE(parse_head(s.ctl.data(), s.area).has_primitive_header);
    }
}
