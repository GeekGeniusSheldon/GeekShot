// Position fetch is off by default on AMD's Windows driver with the proprietary shader compiler (#3625), on elsewhere:
// the device policy's rt_fetch_default_off from the device's facts, and wanted(), the decision vk_rt_scene.cpp
// scene_device_made takes fetch_ok from (fetch_ok picks the GI and reflection shaders and the bottom levels' flags).
#include "check.h"
#include "device_policy.h"
#include "rt_fetch_rule.h"

static_assert(rt_fetch_rule::kDriverAmdProprietary == (uint32_t)VK_DRIVER_ID_AMD_PROPRIETARY, "the rule's constant is the Vulkan enum");

TEST_CASE("position fetch default: AMD Windows proprietary compiler is off, others on") {
  using namespace rt_fetch_rule;
  const char* pro = "26.11.2 (proprietary shader compiler)";
  CHECK_FALSE(default_on(true, 1, pro));
  CHECK(default_on(false, 1, pro));
  CHECK(default_on(true, 1, "26.11.2 (LLVM 19)"));
  CHECK(default_on(true, 1, nullptr));
  CHECK(default_on(true, 4, pro));   // not AMD's driver
  CHECK(default_on(true, 3, pro));
}

TEST_CASE("the device policy turns the default off from the device's facts") {
  using namespace mkwvk;
  struct D { const char* name; bool windows; VkDriverId driver; const char* info; bool off; };
  const D devices[] = {
      {"RX 6900 XT, AMD Windows proprietary compiler", true, VK_DRIVER_ID_AMD_PROPRIETARY, "26.11.2 (AMD proprietary shader compiler)", true},
      {"RX 5700, AMD Windows proprietary compiler (RDNA 1)", true, VK_DRIVER_ID_AMD_PROPRIETARY, "25.9.1 (AMD proprietary shader compiler)", true},
      {"RX 9070 XT, AMD Windows LLPC", true, VK_DRIVER_ID_AMD_PROPRIETARY, "26.10.1 (LLPC)", false},
      {"AMD proprietary, not Windows", false, VK_DRIVER_ID_AMD_PROPRIETARY, "26.11.2 (AMD proprietary shader compiler)", false},
      {"RADV", false, VK_DRIVER_ID_MESA_RADV, "Mesa 26.2.5", false},
      {"NVIDIA Windows", true, VK_DRIVER_ID_NVIDIA_PROPRIETARY, "581.57", false},
  };
  for (const D& d : devices) {
    CAPTURE(d.name);
    DeviceFacts f;
    f.windows = d.windows, f.driver_id = d.driver, f.driver_info = d.info;
    CHECK(device_policy(f).rt_fetch_default_off == d.off);
  }
}

TEST_CASE("fetch_ok: the feature, RX_VK_RT_FETCH and the policy's default") {
  using namespace rt_fetch_rule;
  // wanted(feature asked and present, switch set, its value, default off)
  CHECK_FALSE(wanted(true, false, 0, true));    // affected driver, unset: off (the workaround)
  CHECK(wanted(true, false, 0, false));         // fetch-capable NVIDIA or RADV, unset: on
  CHECK(wanted(true, true, 1, true));           // =1 forces it on the affected driver
  CHECK(wanted(true, true, -1, true));          // a negative value is nonzero: on, as the extension request reads it
  CHECK(wanted(true, true, 2, true));
  CHECK_FALSE(wanted(true, true, 0, false));    // =0 off everywhere
  CHECK_FALSE(wanted(false, false, 0, false));  // no feature: off, whatever the default
  CHECK_FALSE(wanted(false, true, 1, true));    // =1 cannot give a device the feature
}
