// Image buffer, storage image and texture buffer arrays are arrays in the SPIR-V: a handle read at a dynamic offset of a
// constant buffer is a descriptor array (Shader::Info's count). Synthetic compute programs through the real texture pass and
// back end (below): each translates, passes spirv-val and declares every binding with
// Info's count; programs indexing nonuniformly carry NonUniform decorations (an atomic's texel pointer too) and that
// kind's capability.
#include <algorithm>
#include <cstdarg>
#include <sstream>
#include <map>
#include <set>
#include "check.h"
#include "spirv_words.h"
static std::string g_out;   // (what the programs' run printed, a line a case)
static int out_printf(const char* fmt, ...) {
    char line[1024];
    va_list a;
    va_start(a, fmt);
    const int n = std::vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    g_out += line;
    return n;
}
#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/backend/spirv/mma_layout.h"
#include "shader_recompiler/environment.h"
#include "shader_recompiler/frontend/ir/ir_emitter.h"
#include "shader_recompiler/host_translate_info.h"
#include "shader_recompiler/ir_opt/passes.h"
#include "shader_recompiler/object_pool.h"

using namespace Shader;

struct TestEnvironment final : Environment {
    TestEnvironment() { stage = Stage::Compute; }
    u64 ReadInstruction(u32) override { return 0; }
    u32 ReadCbufValue(u32, u32) override { return 1; }
    TextureType ReadTextureType(u32) override { return TextureType::Color2D; }
    TexturePixelFormat ReadTexturePixelFormat(u32) override { return {}; }
    bool IsTexturePixelFormatInteger(u32) override { return false; }
    u32 ReadViewportTransformState() override { return 1; }
    u32 TextureBoundBuffer() const override { return 0; }
    u32 LocalMemorySize() const override { return 0; }
    u32 SharedMemorySize() const override { return 0; }
    std::array<u32, 3> WorkgroupSize() const override { return {64, 1, 1}; }
    bool HasHLEMacroState() const override { return false; }
    std::optional<ReplaceConstant> GetReplaceConstBuffer(u32, u32) override { return std::nullopt; }
    void Dump(u64, u64) override {}
};

enum class Kind { TextureBuffer, ImageBuffer, Texture, Image, ImageBufferAtomic, ImageAtomic };

struct Array {
    Kind kind;
    u32 count;   // (1: a handle at a constant offset, a single descriptor)
};

struct Case {
    std::string name;
    std::vector<Array> arrays;
    bool nonuniform;      // (the device indexes every kind of descriptor array nonuniformly: NonUniform decorations)
    bool fetch_bounds;    // (Shader::Backend::SPIRV::fetch_bounds and fetch_bounds_buffers: texel fetches bounded by the size)
};

// The texture pass's limit with no device limits (HostTranslateInfo::DEFAULT_DESCRIPTOR_LIMIT) reads 16 bytes a
// descriptor: a base 8 * count bytes before that end leaves room for count descriptors of 8 bytes
constexpr u32 kCbufEnd = 16 * HostTranslateInfo::DEFAULT_DESCRIPTOR_LIMIT;

IR::U32 Handle(IR::IREmitter& ir, u32 cbuf, u32 count, const IR::U32& element) {
    if (count == 1) {
        return ir.GetCbuf(ir.Imm32(cbuf), ir.Imm32(0x40));
    }
    const IR::U32 offset{ir.IAdd(ir.Imm32(kCbufEnd - 8 * count), IR::U32{ir.ShiftLeftLogical(element, ir.Imm32(3))})};
    return ir.GetCbuf(ir.Imm32(cbuf), offset);
}

IR::Value AsU32x4(IR::IREmitter& ir, const IR::Value& color) {
    std::array<IR::U32, 4> parts;
    for (size_t i = 0; i < parts.size(); ++i) {
        parts[i] = ir.BitCast<IR::U32, IR::F32>(IR::F32{ir.CompositeExtract(color, i)});
    }
    return ir.CompositeConstruct(parts[0], parts[1], parts[2], parts[3]);
}

std::vector<u32> Emit(const Case& c, Info& info_out) {
    ObjectPool<IR::Inst> inst_pool;
    IR::Block block{inst_pool};
    IR::Program program;
    program.stage = Stage::Compute;
    program.workgroup_size = {64, 1, 1};
    program.blocks.push_back(&block);
    program.post_order_blocks.push_back(&block);
    IR::AbstractSyntaxNode node{};
    node.type = IR::AbstractSyntaxNode::Type::Block;
    node.data.block = &block;
    program.syntax_list.push_back(node);
    IR::AbstractSyntaxNode ret{};
    ret.type = IR::AbstractSyntaxNode::Type::Return;
    program.syntax_list.push_back(ret);

    IR::IREmitter ir{block};
    const IR::U32 lane{ir.LocalInvocationIdX()};   // (each invocation its own element: nonuniform)
    const IR::U32 next{ir.IAdd(lane, ir.Imm32(1))};
    IR::TextureInstInfo out{};   // (where sampled reads are stored: a single image buffer bound at c0[0x100])
    out.type.Assign(TextureType::Buffer);
    out.image_format.Assign(ImageFormat::R32_UINT);
    u32 cbuf{2};
    for (const Array& array : c.arrays) {
        const IR::U32 handle{Handle(ir, cbuf++, array.count, lane)};
        IR::TextureInstInfo info{};
        info.image_format.Assign(ImageFormat::R32_UINT);
        switch (array.kind) {
        case Kind::ImageBuffer: {
            info.type.Assign(TextureType::Buffer);
            const IR::Value texel{ir.ImageRead(handle, lane, info)};
            ir.ImageWrite(handle, next, texel, info);
            break;
        }
        case Kind::Image: {
            info.type.Assign(TextureType::Color2D);
            const IR::Value texel{ir.ImageRead(handle, ir.CompositeConstruct(lane, ir.Imm32(0)), info)};
            ir.ImageWrite(handle, ir.CompositeConstruct(next, ir.Imm32(1)), texel, info);
            break;
        }
        case Kind::TextureBuffer: {
            info.type.Assign(TextureType::Buffer);
            const IR::Value texel{ir.ImageFetch(handle, lane, {}, {}, {}, info)};
            ir.ImageWrite(ir.Imm32(0x100), lane, AsU32x4(ir, texel), out);
            break;
        }
        case Kind::Texture: {
            info.type.Assign(TextureType::Color2D);
            const IR::Value texel{
                ir.ImageFetch(handle, ir.CompositeConstruct(lane, ir.Imm32(0)), {}, ir.Imm32(0), {}, info)};
            ir.ImageWrite(ir.Imm32(0x100), next, AsU32x4(ir, texel), out);
            break;
        }
        case Kind::ImageBufferAtomic: {
            info.type.Assign(TextureType::Buffer);
            const IR::U32 old{ir.ImageAtomicIAdd(handle, lane, ir.Imm32(1), info)};
            ir.ImageWrite(ir.Imm32(0x100), lane, ir.CompositeConstruct(old, old, old, old), out);
            break;
        }
        case Kind::ImageAtomic: {
            info.type.Assign(TextureType::Color2D);
            const IR::U32 old{ir.ImageAtomicIAdd(handle, ir.CompositeConstruct(lane, ir.Imm32(0)), ir.Imm32(1), info)};
            ir.ImageWrite(ir.Imm32(0x100), lane, ir.CompositeConstruct(old, old, old, old), out);
            break;
        }
        }
    }
    ir.Epilogue();

    TestEnvironment env;
    HostTranslateInfo host_info{};
    host_info.support_snorm_render_buffer = true;
    host_info.ApplyDescriptorLimitPolicy();   // (as TranslateProgram: no device limits, the defaults)
    Optimization::TexturePass(env, program, host_info);
    Optimization::DeadCodeEliminationPass(program);
    Optimization::CollectShaderInfoPass(env, program);
    info_out = program.info;

    Profile profile{};
    profile.supported_spirv = 0x00010600;
    profile.support_int64 = true;
    profile.support_sampled_image_array_nonuniform_indexing = c.nonuniform;
    profile.support_storage_image_array_nonuniform_indexing = c.nonuniform;
    profile.support_uniform_texel_buffer_array_nonuniform_indexing = c.nonuniform;
    profile.support_storage_texel_buffer_array_nonuniform_indexing = c.nonuniform;
    Backend::SPIRV::fetch_bounds = c.fetch_bounds;
    Backend::SPIRV::fetch_bounds_buffers = c.fetch_bounds;
    return Backend::SPIRV::EmitSPIRV(profile, program);
}

template <typename Descriptors>
std::string Counts(const Descriptors& descriptors) {
    std::string text;
    for (const auto& desc : descriptors) {
        text += (text.empty() ? "" : ",") + std::to_string(desc.count);
    }
    return text;
}

static int emit_cases(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: image_arrays_ir <output folder>\n");
        return 2;
    }
    const std::filesystem::path folder{argv[1]};
    std::filesystem::create_directories(folder);
    const std::array<std::pair<const char*, std::vector<Array>>, 12> programs{{
        {"imgbuf-1", {{Kind::ImageBuffer, 1}}},
        {"img-1", {{Kind::Image, 1}}},
        {"texbuf-1", {{Kind::TextureBuffer, 1}}},
        {"imgbuf-atomic-1", {{Kind::ImageBufferAtomic, 1}}},
        {"img-atomic-1", {{Kind::ImageAtomic, 1}}},
        {"mixed-1", {{Kind::TextureBuffer, 1}, {Kind::ImageBuffer, 1}, {Kind::Texture, 1}, {Kind::Image, 1}}},
        {"imgbuf-2", {{Kind::ImageBuffer, 2}}},
        {"img-3", {{Kind::Image, 3}}},
        {"texbuf-2", {{Kind::TextureBuffer, 2}}},
        {"imgbuf-atomic-2", {{Kind::ImageBufferAtomic, 2}}},
        {"img-atomic-3", {{Kind::ImageAtomic, 3}}},
        {"mixed", {{Kind::TextureBuffer, 2}, {Kind::ImageBuffer, 2}, {Kind::Texture, 2}, {Kind::Image, 3}}},
    }};
    std::vector<Case> cases;
    for (const auto& [name, arrays] : programs) {
        cases.push_back({name, arrays, false, false});
        cases.push_back({std::string{name} + "-nonuniform", arrays, true, false});
        if (std::string_view{name}.starts_with("texbuf") || std::string_view{name}.starts_with("mixed")) {
            cases.push_back({std::string{name} + "-bounds", arrays, false, true});
        }
    }
    for (const Case& c : cases) {
        Info info;
        std::vector<u32> words;
        try {
            words = Emit(c, info);
        } catch (const std::exception& e) {
            out_printf("%s refused: %s\n", c.name.c_str(), e.what());
            continue;
        }
        std::ofstream file(folder / (c.name + ".spv"), std::ios::binary);
        file.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
        if (!file) {
            std::fprintf(stderr, "%s: not written\n", c.name.c_str());
            return 3;
        }
        out_printf("%s %zu texbuf:%s imgbuf:%s tex:%s img:%s\n", c.name.c_str(), words.size(),
                    Counts(info.texture_buffer_descriptors).c_str(), Counts(info.image_buffer_descriptors).c_str(),
                    Counts(info.texture_descriptors).c_str(), Counts(info.image_descriptors).c_str());
    }
    return 0;
}

namespace {
const char* const KINDS[] = {"texbuf", "imgbuf", "tex", "img"};   // (Eden's binding order)
using KindCounts = std::map<std::string, std::vector<u32>>;
struct Declared { KindCounts found; std::set<u32> non_uniform, capabilities; std::vector<u32> texel_pointers; };

Declared declared(const std::vector<u32>& words) {
    enum : u32 { OP_CAPABILITY = 17, OP_TYPE_IMAGE = 25, OP_TYPE_SAMPLED_IMAGE = 27, OP_TYPE_ARRAY = 28, OP_TYPE_POINTER = 32,
                 OP_CONSTANT = 43, OP_VARIABLE = 59, OP_IMAGE_TEXEL_POINTER = 60, OP_DECORATE = 71, DIM_BUFFER = 5,
                 UNIFORM_CONSTANT = 0, BINDING = 33, NON_UNIFORM = 5300 };
    Declared d;
    std::map<u32, std::pair<u32, u32>> images, arrays, pointers, variables;
    std::map<u32, u32> constants, bindings;
    std::set<u32> sampled;
    for (const SpvInst& in : spv_instructions(words)) {
        const auto& o = in.args;
        if (in.op == OP_CAPABILITY) d.capabilities.insert(o[0]);
        else if (in.op == OP_TYPE_IMAGE) images[o[0]] = {o[2], o[6]};
        else if (in.op == OP_TYPE_SAMPLED_IMAGE) sampled.insert(o[0]);
        else if (in.op == OP_TYPE_ARRAY) arrays[o[0]] = {o[1], o[2]};
        else if (in.op == OP_CONSTANT) constants[o[1]] = o[2];
        else if (in.op == OP_TYPE_POINTER) pointers[o[0]] = {o[1], o[2]};
        else if (in.op == OP_VARIABLE) variables[o[1]] = {o[0], o[2]};
        else if (in.op == OP_IMAGE_TEXEL_POINTER) d.texel_pointers.push_back(o[1]);
        else if (in.op == OP_DECORATE && o[1] == BINDING) bindings[o[0]] = o[2];
        else if (in.op == OP_DECORATE && o[1] == NON_UNIFORM) d.non_uniform.insert(o[0]);
    }
    for (const char* k : KINDS) d.found[k] = {};
    std::vector<std::pair<u32, u32>> bound;   // (binding, variable)
    for (const auto& [v, b] : bindings) if (variables.count(v)) bound.push_back({b, v});
    std::sort(bound.begin(), bound.end());
    for (const auto& [b, v] : bound) {
        const auto [pointer, storage] = variables[v];
        if (storage != UNIFORM_CONSTANT) continue;
        u32 element = pointers[pointer].second, count = 1;
        if (arrays.count(element)) count = constants[arrays[element].second], element = arrays[element].first;
        std::string kind;
        if (sampled.count(element)) kind = "tex";
        else {
            const auto [dim, use] = images[element];
            kind = dim == DIM_BUFFER ? (use == 1 ? "texbuf" : "imgbuf") : "img";
        }
        d.found[kind].push_back(count);
    }
    return d;
}

std::string program_of(std::string name) {
    for (const std::string s : {"-nonuniform", "-bounds"})
        if (name.size() > s.size() && name.compare(name.size() - s.size(), s.size(), s) == 0) return name.substr(0, name.size() - s.size());
    return name;
}
}  // namespace

TEST_CASE("descriptor arrays are declared as arrays, every module validates") {
    const std::map<std::string, std::vector<std::pair<std::string, u32>>> ARRAYS = {
        {"imgbuf-2", {{"imgbuf", 2}}}, {"img-3", {{"img", 3}}}, {"texbuf-2", {{"texbuf", 2}}},
        {"imgbuf-atomic-2", {{"imgbuf", 2}}}, {"img-atomic-3", {{"img", 3}}},
        {"mixed", {{"texbuf", 2}, {"imgbuf", 2}, {"tex", 2}, {"img", 3}}}};
    const std::map<std::string, u32> NONUNIFORM_CAPABILITY = {{"texbuf", 5311}, {"imgbuf", 5312}, {"tex", 5307}, {"img", 5309}};
    TempDir dir;
    g_out.clear();
    std::string folder = dir.path.string();
    char* argv[] = {const_cast<char*>("image_arrays"), folder.data(), nullptr};
    REQUIRE(emit_cases(2, argv) == 0);
    std::istringstream lines(g_out);
    std::string line;
    int cases = 0;
    while (std::getline(lines, line)) {
        cases++;
        const std::string name = line.substr(0, line.find(' '));
        const std::string rest = line.substr(line.find(' ') + 1);
        CAPTURE(name);
        REQUIRE_MESSAGE(rest.rfind("refused: ", 0) != 0, "translation ", rest);
        KindCounts info;
        std::istringstream fields(rest);
        std::string f;
        fields >> f;   // (the words)
        while (fields >> f) {
            const std::string kind = f.substr(0, f.find(':'));
            std::vector<u32>& v = info[kind];
            std::istringstream nums(f.substr(f.find(':') + 1));
            std::string n;
            while (std::getline(nums, n, ',')) if (!n.empty()) v.push_back(std::stoul(n));
        }
        const std::string path = dir / (name + ".spv");
        CHECK(spirv_valid(path));
        const std::string program = program_of(name);
        const auto want = ARRAYS.count(program) ? ARRAYS.at(program) : std::vector<std::pair<std::string, u32>>{};
        std::vector<std::pair<std::string, u32>> made;
        for (const char* k : KINDS) for (u32 c : info[k]) if (c > 1) made.push_back({k, c});
        CHECK_MESSAGE(made == want, "the texture pass made other arrays");
        const Declared d = declared(spv_read(path));
        CHECK_MESSAGE(d.found == info, "the module declares other descriptors than Shader::Info has");
        const bool nonuniform = name.size() > 11 && name.compare(name.size() - 11, 11, "-nonuniform") == 0;
        if (nonuniform && !want.empty()) {
            CHECK_MESSAGE(!d.non_uniform.empty(), "no NonUniform decoration");
            for (u32 t : d.texel_pointers) CHECK_MESSAGE(d.non_uniform.count(t), "an atomic's texel pointer is not decorated NonUniform");
            for (const auto& [kind, count] : want) CHECK_MESSAGE(d.capabilities.count(NONUNIFORM_CAPABILITY.at(kind)), "no ", kind, " nonuniform capability");
        } else {
            CHECK_MESSAGE(d.non_uniform.empty(), "NonUniform decorations without arrays indexed nonuniformly");
        }
    }
    CHECK(cases == 28);   // (12 programs, each plain and nonuniform; texbuf-1, texbuf-2, mixed-1 and mixed also with fetch bounds)
}
