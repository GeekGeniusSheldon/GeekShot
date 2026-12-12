// Integrated AMD GPUs (the Radeon 860M, PCI 1002:1114, #1040; the desktop iGPUs 1002:164E and 1002:13C0) decode ASTC on
// the GPU by default once uploads split across bounded submissions: device_policy.h's astc_on_cpu default line, cut, is
// false on every PC (RX_VK_ASTC_CPU=1 still forces the CPU: the device policy's own check).
#include "check.h"

#include <cstdint>

namespace {
struct Facts {
    uint32_t vendor_id = 0, device_id = 0;
    bool windows = false;
    bool amd() const { return vendor_id == 0x1002; }
};
struct Policy { bool astc_on_cpu = false; };

bool astc_on_cpu(bool windows, uint32_t vendor, uint32_t device) {
    Facts f;
    f.windows = windows, f.vendor_id = vendor, f.device_id = device;
    (void)f;
    Policy p;
#include "cut/policy_astc_on_cpu.inc"
    ;
    return p.astc_on_cpu;
}
}  // namespace

TEST_CASE("ASTC decodes on the GPU by default on every PC") {
    constexpr uint32_t AMD = 0x1002, NVIDIA = 0x10DE;
    const struct { bool windows; uint32_t vendor, device; const char* why; } cases[] = {
        {true, AMD, 0x1114, "860M (PCI 1002:1114) still decodes ASTC on the CPU by default"},
        {true, AMD, 0x164E, "Ryzen 7000 desktop iGPU still decodes ASTC on the CPU by default"},
        {true, AMD, 0x13C0, "Ryzen 9000 desktop iGPU still decodes ASTC on the CPU by default"},
        {true, AMD, 0x164F, "another AMD id does not stay on the GPU decoder"},
        {true, NVIDIA, 0x1114, "the 860M's id on another vendor"},
        {false, AMD, 0x1114, "off Windows the default is not the GPU"},
    };
    for (const auto& c : cases) {
        CAPTURE(c.why);
        CHECK(!astc_on_cpu(c.windows, c.vendor, c.device));
    }
}
