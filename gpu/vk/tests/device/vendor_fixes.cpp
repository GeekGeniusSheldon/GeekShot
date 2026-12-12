// The translation's vendor workarounds (device_policy.h fetch_bounds, nan_bits, gather_offset) on GPUs players have: each
// on only where it is for, none on NVIDIA's driver; the developer mod's settings force each either way (0 Auto, 1 Off,
// 2 On); the device's facts filled before the device, and the translator and its cache stamp told all three.
#include "check.h"
#include "device_policy.h"
using namespace mkwvk;

TEST_CASE("each fix on for the GPUs it is for, and forced either way by its setting") {
    struct D { const char* name; uint32_t vendor; VkDriverId driver; VkPhysicalDeviceType type; const char* info; const char* want; };
    const VkPhysicalDeviceType dgpu = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU, igpu = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    const D devices[] = {
        {"RTX 3090, NVIDIA Linux", 0x10DE, VK_DRIVER_ID_NVIDIA_PROPRIETARY, dgpu, "580.105.08", "000"},
        {"RTX 4070 laptop, NVIDIA Windows", 0x10DE, VK_DRIVER_ID_NVIDIA_PROPRIETARY, dgpu, "581.57", "000"},
        {"GTX 1650, NVK", 0x10DE, VK_DRIVER_ID_MESA_NVK, dgpu, "Mesa 26.0.1", "000"},
        {"RX 6700 XT, AMD Windows RDNA 2", 0x1002, VK_DRIVER_ID_AMD_PROPRIETARY, dgpu, "26.10.1 (AMD proprietary shader compiler)", "111"},
        {"RX 5700, AMD Windows RDNA 1", 0x1002, VK_DRIVER_ID_AMD_PROPRIETARY, dgpu, "25.9.1 (AMD proprietary shader compiler)", "111"},
        {"RX 9070 XT, AMD Windows LLPC", 0x1002, VK_DRIVER_ID_AMD_PROPRIETARY, dgpu, "26.10.1 (LLPC)", "101"},
        {"RX 7600, AMD Windows, no driverInfo", 0x1002, VK_DRIVER_ID_AMD_PROPRIETARY, dgpu, "", "101"},
        {"AMD naming another shader compiler", 0x1002, VK_DRIVER_ID_AMD_PROPRIETARY, dgpu, "26.10.1 (LLPC shader compiler)", "101"},
        {"RX 580, RADV", 0x1002, VK_DRIVER_ID_MESA_RADV, dgpu, "Mesa 26.2.5", "101"},
        {"Steam Deck, RADV", 0x1002, VK_DRIVER_ID_MESA_RADV, igpu, "Mesa 25.1.0", "101"},
        {"RX 6800, AMDVLK", 0x1002, VK_DRIVER_ID_AMD_OPEN_SOURCE, dgpu, "2025.Q2.1 (LLPC)", "101"},
        {"UHD Graphics, Intel Windows", 0x8086, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, igpu, "101.7088", "101"},
        {"Iris Xe, Intel Windows", 0x8086, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, igpu, "101.7092", "101"},
        {"Arc B580, Intel Windows", 0x8086, VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS, dgpu, "101.8132", "101"},
        {"Iris Xe, ANV", 0x8086, VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, igpu, "Mesa 26.0.1", "101"},
        {"llvmpipe", 0x10005, VK_DRIVER_ID_MESA_LLVMPIPE, VK_PHYSICAL_DEVICE_TYPE_CPU, "Mesa 26.0.1 (LLVM 20.1.8)", "100"},
    };
    const auto bits = [](const DevicePolicy& x) {
        return std::string{char('0' + x.fetch_bounds), char('0' + x.nan_bits), char('0' + x.gather_offset)};
    };
    for (const D& d : devices) {
        CAPTURE(d.name);
        DeviceFacts f;
        f.vendor_id = d.vendor, f.driver_id = d.driver, f.device_type = d.type, f.driver_info = d.info;
        DevicePolicy x = device_policy(f);
        CHECK(bits(x) == d.want);
        device_policy_settings(x, f, LsSettings{});   // (every setting Auto: as it was)
        CHECK(bits(x) == d.want);
        for (int n = 0; n < 3; n++)
            for (int v : {1, 2, 0}) {
                CAPTURE(n);
                CAPTURE(v);
                LsSettings s{};
                (n == 0 ? s.fetch_bounds : n == 1 ? s.nan_bits : s.gather_offset) = v;
                DevicePolicy y = device_policy(f);
                device_policy_settings(y, f, s);
                std::string want = d.want;
                if (v) want[n] = v == 2 ? '1' : '0';
                CHECK(bits(y) == want);
            }
    }
}
