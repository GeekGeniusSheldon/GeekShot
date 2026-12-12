// Sirit's Module::OpImageSparseRead emits OpImageSparseRead (320), not OpImageSparseTexelsResident (316), a copy-paste
// from the emitter above it (sirit/src/instructions/image.cpp): every sparse texture read EmitImageRead makes then had the
// wrong opcode and an invalid module. One sparse 2D read is assembled and its instructions counted; spirv-val too.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <sirit/sirit.h>

#include "check.h"

using u32 = std::uint32_t;
using Sirit::Id;

static std::vector<u32> sparse_read_module() {
    Sirit::Module ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::SparseResidency);
    ctx.AddCapability(spv::Capability::StorageImageReadWithoutFormat);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id f32{ctx.TypeFloat(32)};
    const Id i32{ctx.TypeInt(32, true)};
    const Id u32_t{ctx.TypeUInt(32)};
    const Id texel_t{ctx.TypeVector(f32, 4)};
    const Id sparse_t{ctx.TypeStruct(std::array<Id, 2>{u32_t, texel_t})};
    const Id coord_t{ctx.TypeVector(i32, 2)};
    const Id image_t{ctx.TypeImage(f32, spv::Dim::Dim2D, 0, false, false, 2, spv::ImageFormat::Unknown)};
    const Id void_t{ctx.TypeVoid()};
    const Id image_ptr{ctx.TypePointer(spv::StorageClass::UniformConstant, image_t)};
    const Id image{ctx.AddGlobalVariable(image_ptr, spv::StorageClass::UniformConstant)};
    ctx.Decorate(image, spv::Decoration::NonWritable);
    ctx.Decorate(image, spv::Decoration::DescriptorSet, 0);
    ctx.Decorate(image, spv::Decoration::Binding, 0);
    const Id ic0{ctx.Constant(i32, 0)};
    const Id ic1{ctx.Constant(i32, 0)};
    const Id coord{ctx.ConstantComposite(coord_t, std::array<Id, 2>{ic0, ic1})};
    const Id fn_t{ctx.TypeFunction(void_t, std::span<const Id>{})};
    const Id main_fn{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, fn_t)};
    ctx.AddEntryPoint(spv::ExecutionModel::Fragment, main_fn, "main", image);
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::OriginUpperLeft);
    ctx.AddLabel();
    const Id image_val{ctx.OpLoad(image_t, image)};
    (void)ctx.OpImageSparseRead(sparse_t, image_val, coord, std::nullopt, std::span<const Id>{});
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    return ctx.Assemble();
}

TEST_CASE("OpImageSparseRead is emitted as itself, with its image and coordinate") {
    const std::vector<u32> code = sparse_read_module();
    int reads = 0, residents = 0;
    u32 read_words = 0;
    for (size_t i = 5; i < code.size();) {
        const u32 op = code[i] & 0xFFFF, count = code[i] >> 16;
        REQUIRE(count > 0);
        if (op == 320) reads++, read_words = count;
        if (op == 316) residents++;
        i += count;
    }
    CHECK_MESSAGE(reads == 1, "OpImageSparseRead (320): a copy-paste of OpImageSparseTexelsResident in image.cpp?");
    CHECK_MESSAGE(read_words == 5, "OpImageSparseRead: opcode, result type, result, image, coordinate");
    CHECK_MESSAGE(residents == 0, "OpImageSparseTexelsResident (316) in the module");
    if (std::string(LS_SPIRV_VAL).empty()) return;   // (spirv-val is a bonus: the count above catches the bug)
    TempDir dir;
    write_file(dir / "sparse_read.spv", code.data(), code.size() * 4);
    CHECK(spirv_valid(dir / "sparse_read.spv"));
}
