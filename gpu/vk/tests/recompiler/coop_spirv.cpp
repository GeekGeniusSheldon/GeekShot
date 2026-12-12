// Cooperative-matrix capability setup (emit_spirv.cpp) and vk_coopmat.cpp's self-test builder: the self-test module, and
// native, software and ordinary programs (with a device-scope barrier, logical and physical addressing) all validate, and
// the memory model becomes VulkanKHR only for a native matrix, the addressing kept.
#include "check.h"
#include <functional>
#include <sirit/sirit.h>
#include "cut/coop_test_shader.inc"

static std::vector<uint32_t> program(bool cooperative, bool mma_software, bool physical = false) {
    using namespace Sirit;
    Module ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    const auto addressing = physical ? spv::AddressingModel::PhysicalStorageBuffer64 : spv::AddressingModel::Logical;
    ctx.SetMemoryModel(addressing, spv::MemoryModel::GLSL450);
    if (physical) {
        ctx.AddCapability(spv::Capability::PhysicalStorageBufferAddresses);
        ctx.AddExtension("SPV_KHR_physical_storage_buffer");
    }
    struct { bool uses_cooperative_matrix; } info{cooperative};
#include "cut/eden_coop_setup.inc"
    const Id void_t = ctx.TypeVoid(), u32 = ctx.TypeUInt(32);
    const Id main = ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, ctx.TypeFunction(void_t));
    ctx.AddLabel();
    // Native programs can contain device-scope barriers (emit_spirv_barriers.cpp).
    const auto semantics = spv::MemorySemanticsMask::AcquireRelease | spv::MemorySemanticsMask::UniformMemory |
        spv::MemorySemanticsMask::WorkgroupMemory | spv::MemorySemanticsMask::AtomicCounterMemory |
        spv::MemorySemanticsMask::ImageMemory;
    ctx.OpMemoryBarrier(ctx.Constant(u32, uint32_t(spv::Scope::Device)), ctx.Constant(u32, uint32_t(semantics)));
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    ctx.AddEntryPoint(spv::ExecutionModel::GLCompute, main, "main");
    ctx.AddExecutionMode(main, spv::ExecutionMode::LocalSize, 32U, 1U, 1U);
    auto code = ctx.Assemble();
    const auto model = cooperative && !mma_software ? spv::MemoryModel::VulkanKHR : spv::MemoryModel::GLSL450;
    for (size_t i = 5; i < code.size(); i += code[i] >> 16)
        if ((code[i] & 0xffff) == uint32_t(spv::Op::OpMemoryModel)) {
            CHECK_MESSAGE(code[i + 1] == uint32_t(addressing), "addressing changed unexpectedly");
            CHECK_MESSAGE(code[i + 2] == uint32_t(model), "memory model changed unexpectedly");
        }
    return code;
}

TEST_CASE("cooperative-matrix modules validate") {
    TempDir dir;
    const std::pair<const char*, std::vector<uint32_t>> modules[] = {
        {"matrix self-test", build_shader([](TestShader&) {})},
        {"native matrix with device barrier", program(true, false)},
        {"software matrix", program(true, true)},
        {"ordinary shader", program(false, false)},
        {"native matrix with physical addressing", program(true, false, true)},
        {"software matrix with physical addressing", program(true, true, true)},
        {"ordinary shader with physical addressing", program(false, false, true)},
    };
    int i = 0;
    for (const auto& [name, words] : modules) {
        CAPTURE(name);
        const std::string path = dir / ("case" + std::to_string(i++) + ".spv");
        write_file(path, words.data(), words.size() * 4);
        CHECK(spirv_valid(path));
    }
}
