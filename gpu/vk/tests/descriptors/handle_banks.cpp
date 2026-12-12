// The texture/image handle readers (vk_shader.cpp stage_cbuf_word, descriptor_handle; vk_draw.cpp handle_of: cut) over
// synthetic constant banks: inline c1, bound user banks as the stream's place sees them (ub_read, never the game's
// memory now), the driver's c0/c2, bounds, shifts, secondary words, and the VM's handle programs.
#include "check.h"
#include "std_all.h"
constexpr int kNvnStages = 8;
struct nvn_p_bind_buf { uint64_t addr = 0, size = 0; };
struct NvnState { nvn_p_bind_buf ubo[kNvnStages][16]{}; };
struct Stage { int nvn_stage = 2; std::vector<uint8_t> c1; };
namespace Shader {
struct TextureDescriptor {
  uint32_t handle_program = ~0U, cbuf_index = 1, cbuf_offset = 0, size_shift = 3;
  bool has_secondary = false, shift_single_word = false;
  uint32_t shift_left = 0, secondary_cbuf_index = 3, secondary_cbuf_offset = 0, secondary_shift_left = 8;
};
struct ImageDescriptor { uint32_t handle_program = ~0U, cbuf_index = 1, cbuf_offset = 0, size_shift = 3; };
}  // namespace Shader
uint32_t driver_bank_word(const NvnState&, int bank, int stage, uint32_t offset) {
  return bank == 0 || bank == 2 ? 0x1000U + uint32_t(bank * 256 + stage * 16) + offset : 0;
}
uint8_t recorded[32]{}, live_bytes[32]{};
int recorded_reads = 0, live_reads = 0, vm_reads = 0;
void ub_read(uint64_t addr, void* out, size_t n) { ++recorded_reads, memcpy(out, recorded + addr - 4096, n); }
struct Host { void gpu_read(uint64_t addr, void* out, size_t n) { ++live_reads, memcpy(out, live_bytes + addr - 4096, n); } } host_object;
Host* host = &host_object;
uint32_t stage_handle(const NvnState&, const Stage&, uint32_t program, uint32_t element = 0) { return ++vm_reads, 0xABC000U + program + (element << 12); }
#include "cut/hb_readers.inc"
#include "cut/hb_handle_of.inc"
#include "cut/hb_descriptor_handles.inc"

TEST_CASE("handles read from every kind of bank") {
  NvnState s;
  Stage st;
  st.c1.resize(16);
  for (uint32_t off = 0; off < 16; off += 4) {
    uint32_t v = 1 + off;
    memcpy(st.c1.data() + off, &v, 4), v = 2 + off, memcpy(recorded + off, &v, 4), v = 3 + off, memcpy(live_bytes + off, &v, 4);
  }
  s.ubo[2][0] = {4096, 16};
  Shader::TextureDescriptor t;
  Shader::ImageDescriptor i;
  auto all = [&](uint32_t bank, uint32_t offset, uint32_t want, const char* label) {
    INFO(label);
    t = {}, i = {}, t.cbuf_index = i.cbuf_index = bank, t.cbuf_offset = i.cbuf_offset = offset;
    CHECK(handle_of(s, st, t, 0) == want);
    CHECK(handle_of(s, st, i, 0) == want);
    CHECK(descriptor_handle(s, st, t) == want);
    CHECK(descriptor_handle(s, st, i) == want);
  };
  all(1, 4, 5, "inline c1");
  all(3, 4, 6, "bound user bank");
  all(0, 4, driver_bank_word(s, 0, 2, 4), "driver c0");
  all(2, 4, driver_bank_word(s, 2, 2, 4), "driver c2");
  all(1, 13, 0, "short inline");
  all(3, 13, 0, "bounded user");
  all(4, 0, 0, "unbound user");
  all(19, 0, 0, "unsupported bank");
  s.ubo[2][0].size = 0, all(3, 12, 14, "unsized binding"), s.ubo[2][0].size = 16;
  t = {}, t.shift_single_word = true, t.shift_left = 2;
  CHECK(descriptor_handle(s, st, t) == 1U << 2);
  CHECK(handle_of(s, st, t, 1) == 9U << 2);
  t = {}, t.has_secondary = true;
  CHECK(descriptor_handle(s, st, t) == (1U | (2U << 8)));
  CHECK(handle_of(s, st, t, 1) == (9U | (10U << 8)));
  t.cbuf_index = 0, t.secondary_cbuf_index = 1;
  CHECK(descriptor_handle(s, st, t) == (driver_bank_word(s, 0, 2, 0) | (1U << 8)));
  t.secondary_cbuf_index = 2;
  CHECK(descriptor_handle(s, st, t) == (driver_bank_word(s, 0, 2, 0) | (driver_bank_word(s, 2, 2, 0) << 8)));
  st.nvn_stage = -1, all(3, 0, 0, "invalid user stage"), st.nvn_stage = 2;
  t = {}, i = {}, t.handle_program = i.handle_program = 3;
  const int before = recorded_reads + live_reads;
  CHECK(handle_of(s, st, t, 9) == 0xABC003U + (9U << 12));
  CHECK(descriptor_handle(s, st, t) == 0xABC003);
  CHECK(descriptor_handle(s, st, i) == 0xABC003);
  CHECK(vm_reads == 3);
  CHECK(recorded_reads + live_reads == before);
  CHECK(live_reads == 0);
}
