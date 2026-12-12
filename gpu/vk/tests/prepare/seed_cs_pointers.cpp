// The seed's compute programs answer the storage buffer pass's pointer question from their control section (issue 940:
// left to the run-time search, one hung the GPU in Kokiri Forest): vk_bank.cpp's CsLayout and seed_cs_buffer_word, cut.
#include "check.h"
#include "src_rules.h"
#include "std_all.h"
thread_local const uint8_t* seed_cs_control = nullptr;
#include "cut/seed_cs_layout.inc"
TEST_CASE("the seed's compute programs take c0's uniform and storage buffer table entries for pointers, nothing else") {
    auto want = [](uint32_t offset, bool expected) { CAPTURE(offset); CHECK(seed_cs_buffer_word(offset) == expected); };
    uint8_t control[0xd8]{};
    control[0xa9] = 5;   // (push constants: 5 words, the area rounded to 32 bytes: tables from 0x30)
    control[0xb1] = 2, control[0xb2] = 3, control[0xb3] = 4, control[0xb6] = 1;
    want(0x30, false);   // (nothing given: not the seed's)
    seed_cs_control = control;
    for (uint32_t o : {0x30u, 0x40u, 0x50u, 0x60u, 0x70u}) want(o, true);   // (2 uniform buffers at 0x30, 3 storage at 0x50)
    for (uint32_t o : {0x0u, 0x8u, 0x10u, 0x18u, 0x20u, 0x28u, 0x34u, 0x38u, 0x58u, 0x78u, 0x80u, 0x88u, 0x90u, 0xa0u, 0x880u})
        want(o, false);   // (workgroup counts, push area, an entry's high word and size, texture handles, past the layout)
    control[0xb1] = 0, control[0xb2] = 20, control[0xa9] = 0;   // (more slots than the 16 the back end binds)
    want(0x10, true), want(0x100, true), want(0x110, false);
    seed_cs_control = nullptr;
    const std::string ask = repo_block("gpu/vk/vk_shader.cpp", "bool IsCbufStorageBufferPointer(u32 index, u32 offset) override {");
    src_in_order(ask, {"seed_cs_control", "seed_cs_buffer_word(offset)", "ReadCbufValue("});
}
