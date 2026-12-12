// The storage buffer tables searched in a loop on Intel (mma_layout.h global_table_loop): Mesa inlined ~70 written-out
// entries per global access and its compiler did not finish. The switch (Intel Mesa, dynamic indexing, RX_VK_GM_LOOP
// over it), the program cache's stamp, and the loop testing what the written-out form tests, entry by entry.
#include "check.h"
#include "source_text.h"
#include "gpu/vk/compat/longshot_env.h"

enum VkDriverId { VK_DRIVER_ID_MESA_RADV = 3, VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS = 5,
                  VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA = 6 };
#include "cut/table_loop_wanted.inc"

TEST_CASE("the loop on Intel's Mesa driver with dynamic indexing, RX_VK_GM_LOOP over it") {
    const auto mesa = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, radv = VK_DRIVER_ID_MESA_RADV, nv = VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    CHECK(table_loop_wanted(mesa, true, nullptr));
    CHECK(!table_loop_wanted(mesa, false, nullptr));
    CHECK(!table_loop_wanted(mesa, true, "0"));
    CHECK(!table_loop_wanted(VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, true, nullptr));
    CHECK(!table_loop_wanted(nv, true, nullptr));
    CHECK(!table_loop_wanted(radv, true, nullptr));
    CHECK(table_loop_wanted(radv, true, "1"));
    CHECK(table_loop_wanted(radv, true, "true"));
    CHECK(!table_loop_wanted(nv, false, "1"));
}
