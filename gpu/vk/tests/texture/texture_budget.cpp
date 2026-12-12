// The texture cache's budget by the card (gpu/vk/texture_budget.h), and texture_frame takes it or RX_VK_VRAM_MB alone;
// vram_budget= of an old options file is one of Longshot's own lines, read by nothing.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/texture_budget.h"
using namespace mkwvk::texture_rule;
constexpr uint64_t MB = 1ull << 20, GB = 1ull << 30, RAM = 32 * GB;

TEST_CASE("a dedicated card: its size class, at most 11 GB, at most 75% of what the driver allows") {
  CHECK(dedicated_bytes(3500 * MB, 4 * GB, RAM) == 2200 * MB);
  CHECK(dedicated_bytes(2000 * MB, 4 * GB, RAM) == 1500 * MB);
  CHECK(dedicated_bytes(5500 * MB, 6 * GB, RAM) == 3584 * MB);
  CHECK(dedicated_bytes(7300 * MB, 8 * GB, RAM) > 4778 * MB);
  CHECK(dedicated_bytes(7300 * MB, 8 * GB, RAM) < 4779 * MB);
  CHECK(dedicated_bytes(8000 * MB, 8 * GB, RAM) == dedicated_bytes(7300 * MB, 8 * GB, RAM));
  CHECK(dedicated_bytes(4000 * MB, 8 * GB, RAM) == 3000 * MB);
  CHECK(dedicated_bytes(11200 * MB, 12 * GB, RAM) == 7168 * MB);
  CHECK(dedicated_bytes(15000 * MB, 16 * GB, RAM) == 11000 * MB);
  CHECK(dedicated_bytes(23000 * MB, 24 * GB, RAM) == 11000 * MB);
  CHECK(dedicated_bytes(0, 8 * GB, RAM) == dedicated_bytes(7300 * MB, 8 * GB, RAM));
  CHECK(dedicated_bytes(0, 0, RAM) == 4096 * MB);
  CHECK(dedicated_bytes(7300 * MB, 8 * GB, 8 * GB) == 3285 * MB);   // (under 12 GB of RAM)
  CHECK(dedicated_bytes(0, 8 * GB, 8 * GB) == 4096 * MB);
  CHECK(dedicated_bytes(5500 * MB, 6 * GB, 8 * GB) == 3584 * MB);
  CHECK(dedicated_bytes(7300 * MB, 8 * GB, 0) == dedicated_bytes(7300 * MB, 8 * GB, RAM));
}

TEST_CASE("an integrated GPU: 45% up to 8.5 GB, else 70%, at most 6 GB (8 with ASTC on the CPU), 2.2 GB on a small heap") {
  CHECK(integrated_bytes(8000 * MB, 8 * GB, false) == 3600 * MB);
  CHECK(integrated_bytes(10000 * MB, 16 * GB, false) == 6144 * MB);
  CHECK(integrated_bytes(12214 * MB, 6 * GB, false) == 6144 * MB);
  CHECK(integrated_bytes(12214 * MB, 6 * GB, true) == 8192 * MB);
  CHECK(integrated_bytes(12214 * MB, 4 * GB, true) == 2200 * MB);
  CHECK(integrated_bytes(3000 * MB, 4 * GB, false) == 1350 * MB);
  CHECK(integrated_bytes(6000 * MB, 4 * GB, false) == 2200 * MB);
  CHECK(integrated_bytes(0, 8 * GB, false) == 4096 * MB);
}
