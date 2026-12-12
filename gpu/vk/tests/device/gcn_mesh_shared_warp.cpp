// The mesh fallback keeps its warp in workgroup memory where compute runs at 64 lanes on AMD's Windows driver (GCN: RX 580,
// Vega; #1204, #717, #1836: minutes-long compiles and specks), and on Mesa's Intel driver; elsewhere on the subgroup.
// vk_coopmat.cpp shared_warp_wanted over the real device_policy() on made-up PCs, RX_VK_MESH_SHARED_WARP both ways.
#include "check.h"
#include "source_text.h"
#include "device_policy.h"
using namespace mkwvk;
static struct Dev { VkDriverId driver_id{}; DeviceFacts facts{}; DevicePolicy policy{}; } dev;
#include "cut/gcn_shared_warp_wanted.inc"

TEST_CASE("the mesh fallback's warp in workgroup memory, on the PCs that need it") {
    struct C { const char* name; uint32_t vendor, device; VkDriverId driver; uint32_t version; bool windows, io16;
               uint32_t lanes, most, sg32; const char* env; bool want; };
    const auto AMD = VK_DRIVER_ID_AMD_PROPRIETARY, RADV = VK_DRIVER_ID_MESA_RADV, INTEL = VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA;
    const C cases[] = {
        {"RX 580 2048SP, AMD Windows (#1204)", 0x1002, 0x6FDF, AMD, 0x800117, 1, 1, 64, 64, 0, nullptr, true},
        {"Radeon Pro 580, AMD Windows (#1836)", 0x1002, 0x67DF, AMD, 0x800117, 1, 1, 64, 64, 0, nullptr, true},
        {"RX 580, RADV", 0x1002, 0x67DF, RADV, 0, 0, 0, 64, 64, 0, nullptr, false},
        {"RX 580, RADV, switch 1", 0x1002, 0x67DF, RADV, 0, 0, 0, 64, 64, 0, "1", true},
        {"Vega 64, RADV", 0x1002, 0x687F, RADV, 0, 0, 1, 64, 64, 0, nullptr, false},
        {"Vega 64, AMD Windows", 0x1002, 0x687F, AMD, 0x800117, 1, 1, 64, 64, 0, nullptr, true},
        {"RX 580, AMD on Linux", 0x1002, 0x67DF, AMD, 0x800117, 0, 1, 64, 64, 0, nullptr, false},
        {"RX 5700, AMD Windows (32 lanes held)", 0x1002, 0x731F, AMD, 0x800161, 1, 1, 64, 64, 0x20, nullptr, false},
        {"RX 6700 XT, AMD Windows", 0x1002, 0x73DF, AMD, 0x800161, 1, 1, 64, 64, 0xFF, nullptr, false},
        {"RX 6800 XT, RADV", 0x1002, 0x73BF, RADV, 0, 0, 1, 64, 64, 0xFF, nullptr, false},
        {"RTX 3090, NVIDIA Linux", 0x10DE, 0x2204, VK_DRIVER_ID_NVIDIA_PROPRIETARY, 0, 0, 1, 32, 32, 0, nullptr, false},
        {"Iris Xe, Mesa Intel", 0x8086, 0x9A49, INTEL, 0, 0, 1, 32, 32, 0xFF, nullptr, true},
        {"llvmpipe, 8 lanes", 0x10005, 0, VK_DRIVER_ID_MESA_LLVMPIPE, 0, 0, 1, 8, 8, 0, nullptr, false},
        {"RX 580 2048SP, AMD Windows, switch 0", 0x1002, 0x6FDF, AMD, 0x800117, 1, 1, 64, 64, 0, "0", false},
        {"RX 580 2048SP, AMD Windows, switch empty", 0x1002, 0x6FDF, AMD, 0x800117, 1, 1, 64, 64, 0, "", true},
        {"RX 6700 XT, AMD Windows, switch 1", 0x1002, 0x73DF, AMD, 0x800161, 1, 1, 64, 64, 0xFF, "1", true},
        {"Iris Xe, Mesa Intel, switch off", 0x8086, 0x9A49, INTEL, 0, 0, 1, 32, 32, 0xFF, "off", false},
    };
    for (const C& c : cases) {
        CAPTURE(c.name);
        DeviceFacts f;
        f.vendor_id = c.vendor, f.device_id = c.device, f.driver_id = c.driver, f.driver_version = c.version;
        f.device_type = c.vendor == 0x10005 ? VK_PHYSICAL_DEVICE_TYPE_CPU
                        : c.driver == INTEL ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        f.driver_info = c.driver == AMD ? "24.9.1 (AMD proprietary shader compiler)" : "";
        f.device_name = c.name;
        f.windows = c.windows;
        f.vram_heap = 8192ull << 20, f.allowed_at_start = 7400ull << 20, f.ram = 16384ull << 20;
        f.cpus_all = f.cpus_usable = 12, f.cores_usable = 6;
        f.buffer_device_address = true;
        f.storage_io16 = c.io16;
        f.subgroup_size = c.lanes, f.subgroup_max = c.most, f.sg32_stages = c.sg32;
        dev = Dev{};
        dev.driver_id = c.driver, dev.facts = f, dev.policy = device_policy(f);
        CHECK(shared_warp_wanted(dev.policy.mesh_shared_warp, c.env) == c.want);
        if (!c.env) {
            std::string all;
            device_policy_log(dev.policy, f, [&](const char* line) { all += line, all += "\n"; });
            CHECK(src_has(all, std::string(" mesh_shared_warp_default=") + (c.want ? "1" : "0")));
        }
    }
}
