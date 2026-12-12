// What the PC says of its graphics driver when Vulkan lists no device (gpu/vk/compat/longshot_no_gpu.h through pick_device,
// cut from gpu/vk/vk_main.cpp), on made-up /sys and /proc trees: NVIDIA's driver not loaded on a real-time kernel, on
// another, loaded with no Vulkan device, anything else unknown; the graphics cards' PCI ids in the line.
#include "check.h"
#include "gpu/vk/compat/longshot_no_gpu.h"
#include <filesystem>
#include <map>
#include <cstdint>
#include <cstdlib>
#include <cstdarg>
#include <string>
#include <vector>
using VkPhysicalDevice = int;
struct VkPhysicalDeviceProperties { char deviceName[256]; uint32_t apiVersion, driverVersion, vendorID, deviceID; int deviceType; };
struct Device { int instance, physical, memory; VkPhysicalDeviceProperties props; } dev;
struct Card { uint32_t vendor, device; };
static std::vector<std::string> gpu_device_names;
static std::vector<Card> gpu_device_cards;
static struct { int gpu_device; } opts;
namespace gpu_choice { static int menu_device(int, int) { return -1; } }
#define VK_API_VERSION_MAJOR(v) ((v) >> 22)
#define VK_API_VERSION_MINOR(v) (((v) >> 12) & 1023)
#define VK_API_VERSION_1_3 ((1u << 22) | (3u << 12))
#define VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU 2
#define VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU 1
static void settings_init() {}
static void set_gpu_count(int) {}
static void vkEnumeratePhysicalDevices(int, uint32_t *n, VkPhysicalDevice *) { *n = 0; }
static void vkGetPhysicalDeviceProperties(int, VkPhysicalDeviceProperties *) {}
static void vkGetPhysicalDeviceMemoryProperties(int, int *) {}
static std::string logged;
static void logf(const char *format, ...) {
    char b[1024];
    va_list a; va_start(a, format); vsnprintf(b, sizeof b, format, a); va_end(a);
    logged += std::string(b) + "\n";
}
static const char *fixture_root;
#define longshot_no_gpu_probe(root, g) longshot_no_gpu_probe(fixture_root, g)
#include "cut/ng_pick_device.inc"

using Files = std::map<std::string, std::string>;
static Files card(const std::string& slot, const char* vendor, const char* device, const char* cls) {
    const std::string base = "sys/bus/pci/devices/" + slot + "/";
    return {{base + "vendor", std::string(vendor) + "\n"}, {base + "device", std::string(device) + "\n"}, {base + "class", std::string(cls) + "\n"}};
}
static Files with(Files a, const Files& b) { a.insert(b.begin(), b.end()); return a; }

TEST_CASE("the cause of no Vulkan device, and the cards") {
    const Files rtx = with(with(card("0000:01:00.0", "0x10de", "0x2d05", "0x030000"), card("0000:01:00.1", "0x10de", "0x22eb", "0x040300")),
                           card("0000:00:14.0", "0x8086", "0x7ae0", "0x0c0330"));   // (a card, its HDMI sound, a USB controller)
    const Files amd = card("0000:03:00.0", "0x1002", "0x744c", "0x030000"), rt = {{"sys/kernel/realtime", "1\n"}};
    const std::string prt = "#1 SMP PREEMPT_RT Thu Nov 13 2026\n";
    const struct { const char* name; Files files; const char *cause, *cards; } pcs[] = {
        {"rt", with(with(rtx, rt), {{"proc/sys/kernel/version", prt}, {"sys/module/nvidia_drm/", ""}}), "nvidia-rt", "10de:2d05"},
        {"rt-version", with(rtx, {{"proc/sys/kernel/version", prt}}), "nvidia-rt", "10de:2d05"},
        {"unloaded", with(rtx, {{"proc/sys/kernel/version", "#1 SMP PREEMPT_DYNAMIC Thu Nov 13 2026\n"}}), "nvidia-unloaded", "10de:2d05"},
        {"not-rt", with(rtx, {{"sys/kernel/realtime", "0\n"}}), "nvidia-unloaded", "10de:2d05"},
        {"loaded", with(with(rtx, rt), {{"sys/module/nvidia/", ""}}), "nvidia-vulkan", "10de:2d05"},
        {"amd", with(amd, rt), "unknown", "1002:744c"},
        {"hybrid", with(with(rtx, amd), rt), "unknown", "10de:2d05"},
        {"empty", {}, "unknown", ""}};
    for (const auto& pc : pcs) {
        CAPTURE(pc.name);
        TempDir root;
        for (const auto& [name, text] : pc.files) {
            const std::filesystem::path p = root.path / name;
            if (name.ends_with("/")) std::filesystem::create_directories(p);
            else std::filesystem::create_directories(p.parent_path()), write_file(p.string(), text.data(), text.size());
        }
        const std::string at = root.path.string();
        fixture_root = at.c_str(), logged.clear();
        CHECK(!pick_device());
        const size_t from = logged.find("vk: no Vulkan device (cause ");
        REQUIRE(from != std::string::npos);
        const std::string line = logged.substr(from, logged.find('\n', from) - from);
        CAPTURE(line);
        CHECK(line.starts_with(std::string("vk: no Vulkan device (cause ") + pc.cause + ")"));
        CHECK(line.find(pc.cards) != std::string::npos);
        CHECK((line.find("10de:22eb") == std::string::npos && line.find("8086:7ae0") == std::string::npos));
    }
}
