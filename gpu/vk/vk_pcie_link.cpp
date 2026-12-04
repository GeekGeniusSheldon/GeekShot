// (longshot) The PCIe link between the CPU and a discrete GPU, once at the start (pcie_link.h: why, and the rules).
//
// The probe: a 32 MB buffer in system memory (host-cached where the device has such memory, as the captures' buffers the
// mirrors' syncs read are) and one in VRAM, copied into each other kRounds times in one command buffer, each copy between
// two timestamps with a barrier before the second, and the fastest round kept each way: a GPU at rest has its link at its
// lowest speed and raises it once it has work, so the first rounds can be slow. About 30 ms on a PCIe 3.0 x4 link, a few on
// x16. Raw Vulkan, as the allocator is made later (replay_start), and everything freed after. Then the OS's link, by the
// device's PCI address (VK_EXT_pci_bus_info): Linux's sysfs (current_ and max_link_speed and _width of each PCI device
// from the GPU's up to its root port), or on Windows the PCI bus driver's DEVPKEY_PciDevice_ properties of the GPU's device
// node and its parents (cfgmgr32, loaded here: the renderer's DLL does not link it).
#include "pcie_link.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <cfgmgr32.h>
#else
#include <climits>
#include <cstdlib>
#endif

#include "vk_internal.h"

namespace mkwvk {
namespace {

constexpr VkDeviceSize kProbeBytes = 32u << 20;
constexpr uint32_t kRounds = 6;

struct Measured {
    double up = 0, down = 0;   // (GB/s: host to device, device to host; 0 not measured)
    const char* why = "";      // (why not)
};

uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid) {
    for (uint32_t i = 0; i < dev.memory.memoryTypeCount; i++) {
        const VkMemoryPropertyFlags f = dev.memory.memoryTypes[i].propertyFlags;
        if ((bits >> i & 1u) && (f & want) == want && !(f & avoid)) return i;
    }
    return UINT32_MAX;
}

struct ProbeBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    bool make(bool host) {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = kProbeBytes;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(dev.device, &bi, nullptr, &buffer) != VK_SUCCESS) return false;
        VkMemoryRequirements r{};
        vkGetBufferMemoryRequirements(dev.device, buffer, &r);
        constexpr VkMemoryPropertyFlags kVisible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, kLocal = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        uint32_t t = host ? memory_type(r.memoryTypeBits, kVisible | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, kLocal)
                          : memory_type(r.memoryTypeBits, kLocal, kVisible);
        if (t == UINT32_MAX) t = host ? memory_type(r.memoryTypeBits, kVisible, kLocal) : memory_type(r.memoryTypeBits, kLocal, 0);
        if (t == UINT32_MAX) return false;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = r.size, ai.memoryTypeIndex = t;
        if (vkAllocateMemory(dev.device, &ai, nullptr, &memory) != VK_SUCCESS) return false;
        if (vkBindBufferMemory(dev.device, buffer, memory, 0) != VK_SUCCESS) return false;
        if (host) {   // (its pages touched first, so the copies time the link and not the OS handing out pages)
            void* map = nullptr;
            if (vkMapMemory(dev.device, memory, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS || !map) return false;
            // (vkFreeMemory unmaps it; no flush: what the bytes are does not matter, only that the pages are there)
            memset(map, 0x5a, (size_t)kProbeBytes);
        }
        return true;
    }
    void drop() {
        if (buffer) vkDestroyBuffer(dev.device, buffer, nullptr);
        if (memory) vkFreeMemory(dev.device, memory, nullptr);
        buffer = VK_NULL_HANDLE, memory = VK_NULL_HANDLE;
    }
};

void transfer_done(VkCommandBuffer cmd) {
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT, mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT, mb.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
}

Measured measure() {
    Measured m;
    uint32_t families = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &families, nullptr);
    std::vector<VkQueueFamilyProperties> fp(families);
    vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &families, fp.data());
    const uint32_t valid_bits = dev.queue_family < families ? fp[dev.queue_family].timestampValidBits : 0;
    if (!valid_bits || !(dev.props.limits.timestampPeriod > 0)) {
        m.why = "the queue has no timestamps";
        return m;
    }
    ProbeBuffer host, vram;
    VkQueryPool pool = VK_NULL_HANDLE;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool submitted = false, done = false;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP, qi.queryCount = kRounds * 3;
    VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpi.queueFamilyIndex = dev.queue_family;
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    const bool made = vkCreateQueryPool(dev.device, &qi, nullptr, &pool) == VK_SUCCESS &&
                      vkCreateCommandPool(dev.device, &cpi, nullptr, &cmd_pool) == VK_SUCCESS &&
                      vkCreateFence(dev.device, &fi, nullptr, &fence) == VK_SUCCESS;
    if (made) {
        VkCommandBufferAllocateInfo cba{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cba.commandPool = cmd_pool, cba.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, cba.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(dev.device, &cba, &cmd) != VK_SUCCESS) cmd = VK_NULL_HANDLE;
    }
    if (!host.make(true) || !vram.make(false)) m.why = "no memory for the probe's buffers";
    else if (!cmd) m.why = "no query pool, command buffer or fence";
    else {
        VkCommandBufferBeginInfo cbb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbb.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(cmd, &cbb) != VK_SUCCESS) m.why = "the probe's command buffer could not begin";
        else {
            vkCmdResetQueryPool(cmd, pool, 0, kRounds * 3);
            const VkBufferCopy whole{0, 0, kProbeBytes};
            for (uint32_t r = 0; r < kRounds; r++) {   // (each round: a stamp, up, a stamp, down, a stamp)
                vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, r * 3);
                vkCmdCopyBuffer(cmd, host.buffer, vram.buffer, 1, &whole);
                transfer_done(cmd);
                vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, r * 3 + 1);
                vkCmdCopyBuffer(cmd, vram.buffer, host.buffer, 1, &whole);
                transfer_done(cmd);
                vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, r * 3 + 2);
            }
            if (vkEndCommandBuffer(cmd) != VK_SUCCESS) m.why = "the probe's command buffer could not end";
            else {
                VkCommandBufferSubmitInfo csi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
                csi.commandBuffer = cmd;
                VkSubmitInfo2 si{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
                si.commandBufferInfoCount = 1, si.pCommandBufferInfos = &csi;
                {
                    std::lock_guard lk(dev.present_mu);
                    submitted = vkQueueSubmit2(dev.queue, 1, &si, fence) == VK_SUCCESS;
                }
                done = submitted && vkWaitForFences(dev.device, 1, &fence, VK_TRUE, 5000000000ull) == VK_SUCCESS;
                uint64_t t[kRounds * 3] = {};
                if (!submitted) m.why = "the probe's submit was refused";
                else if (!done) m.why = "the probe did not complete in 5 s";
                else if (vkGetQueryPoolResults(dev.device, pool, 0, kRounds * 3, sizeof t, t, sizeof t[0],
                                               VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) != VK_SUCCESS)
                    m.why = "the probe's timestamps were not read";
                else {
                    const uint64_t mask = valid_bits >= 64 ? ~0ull : (1ull << valid_bits) - 1;
                    const double ns_tick = dev.props.limits.timestampPeriod;
                    const auto gbps = [&](uint64_t a, uint64_t b) {
                        const uint64_t ticks = (b - a) & mask;
                        return ticks ? (double)kProbeBytes / (ticks * ns_tick) : 0.0;   // (bytes per ns: GB/s)
                    };
                    for (uint32_t r = 0; r < kRounds; r++) {
                        m.up = std::max(m.up, gbps(t[r * 3], t[r * 3 + 1]));
                        m.down = std::max(m.down, gbps(t[r * 3 + 1], t[r * 3 + 2]));
                    }
                }
            }
        }
    }
    if (submitted && !done) return m;   // (the GPU may still use them: left, as coopmat's test leaves its own)
    if (fence) vkDestroyFence(dev.device, fence, nullptr);
    if (cmd_pool) vkDestroyCommandPool(dev.device, cmd_pool, nullptr);
    if (pool) vkDestroyQueryPool(dev.device, pool, nullptr);
    host.drop(), vram.drop();
    return m;
}

#ifdef __linux__
double sysfs_number(const std::string& path, bool speed) {
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return 0;
    char line[64] = "";
    const bool ok = fgets(line, sizeof line, f) != nullptr;
    fclose(f);
    if (!ok) return 0;
    return speed ? pcie_link::parse_gts(line) : (double)strtoul(line, nullptr, 10);
}
pcie_link::Negotiated os_link(const VkPhysicalDevicePCIBusInfoPropertiesEXT& pci) {
    pcie_link::Negotiated n;
    char at[64];
    snprintf(at, sizeof at, "/sys/bus/pci/devices/%04x:%02x:%02x.%x", pci.pciDomain, pci.pciBus, pci.pciDevice, pci.pciFunction);
    char real[PATH_MAX];
    if (!realpath(at, real)) {
        n.why = "the GPU is not in /sys/bus/pci/devices";
        return n;
    }
    // (/sys/devices/pci0000:00/0000:00:01.1/0000:01:00.0/0000:02:00.0/0000:03:00.0: from the GPU up, each PCI device's link)
    for (std::string p = real;;) {
        const size_t slash = p.rfind('/');
        if (slash == std::string::npos || !pcie_link::pci_address(p.c_str() + slash + 1)) break;
        n.add(sysfs_number(p + "/current_link_speed", true), (unsigned)sysfs_number(p + "/current_link_width", false),
              sysfs_number(p + "/max_link_speed", true), (unsigned)sysfs_number(p + "/max_link_width", false), p.c_str() + slash + 1);
        p.resize(slash);
    }
    if (!n.hops) n.why = "sysfs gives no link speed";
    return n;
}
#elif defined(_WIN32)
pcie_link::Negotiated os_link(const VkPhysicalDevicePCIBusInfoPropertiesEXT& pci) {
    pcie_link::Negotiated n;
    static const HMODULE cfg = LoadLibraryExW(L"cfgmgr32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto list_size = cfg ? (decltype(&CM_Get_Device_ID_List_SizeW))(void*)GetProcAddress(cfg, "CM_Get_Device_ID_List_SizeW") : nullptr;
    const auto list = cfg ? (decltype(&CM_Get_Device_ID_ListW))(void*)GetProcAddress(cfg, "CM_Get_Device_ID_ListW") : nullptr;
    const auto locate = cfg ? (decltype(&CM_Locate_DevNodeW))(void*)GetProcAddress(cfg, "CM_Locate_DevNodeW") : nullptr;
    const auto prop = cfg ? (decltype(&CM_Get_DevNode_PropertyW))(void*)GetProcAddress(cfg, "CM_Get_DevNode_PropertyW") : nullptr;
    const auto parent = cfg ? (decltype(&CM_Get_Parent))(void*)GetProcAddress(cfg, "CM_Get_Parent") : nullptr;
    if (!list_size || !list || !locate || !prop || !parent) {
        n.why = "cfgmgr32 was not loaded";
        return n;
    }
    // (devpkey.h, pciprop.h)
    static const DEVPROPKEY bus_number = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 23};
    static const DEVPROPKEY address = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 30};
    const auto pci_key = [](ULONG id) {
        return DEVPROPKEY{{0x3ab22e31, 0x8264, 0x4b4e, {0x9a, 0xf5, 0xa8, 0xd2, 0xd8, 0xe3, 0x3e, 0x62}}, id};
    };
    const DEVPROPKEY speed_now = pci_key(9), width_now = pci_key(10), speed_most = pci_key(11), width_most = pci_key(12);
    const auto u32 = [&](DEVINST node, const DEVPROPKEY& key, uint32_t& v) {
        DEVPROPTYPE type = 0;
        ULONG size = sizeof v;
        return prop(node, &key, &type, (PBYTE)&v, &size, 0) == CR_SUCCESS && type == DEVPROP_TYPE_UINT32 && size == sizeof v;
    };
    static const wchar_t display[] = L"{4d36e968-e325-11ce-bfc1-08002be10318}";   // (GUID_DEVCLASS_DISPLAY)
    const ULONG flags = CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT;
    ULONG chars = 0;
    std::vector<wchar_t> ids;
    if (list_size(&chars, display, flags) == CR_SUCCESS && chars) {
        ids.assign(chars, 0);
        if (list(display, ids.data(), chars, flags) != CR_SUCCESS) ids.clear();
    }
    DEVINST gpu = 0;
    for (const wchar_t* id = ids.data(); !ids.empty() && *id && !gpu; id += wcslen(id) + 1) {
        DEVINST node = 0;
        uint32_t bus = 0, addr = 0;
        if (locate(&node, (DEVINSTID_W)id, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS && u32(node, bus_number, bus) &&
            u32(node, address, addr) && bus == pci.pciBus && (addr >> 16) == pci.pciDevice && (addr & 0xffff) == pci.pciFunction)
            gpu = node;
    }
    if (!gpu) {
        n.why = "no display device at the GPU's PCI address";
        return n;
    }
    // (from the GPU up: each node with a link speed of its own, the bridges and the root port; the walk ends at the first
    // without, the PCI bus's root)
    DEVINST node = gpu;
    for (int up = 0; up < 16; up++) {
        uint32_t sn = 0, wn = 0, sm = 0, wm = 0;
        const bool now = u32(node, speed_now, sn) && u32(node, width_now, wn);
        const bool most = u32(node, speed_most, sm) && u32(node, width_most, wm);
        if (!now && !most) break;
        char where[24];
        if (up) snprintf(where, sizeof where, "%d up from the GPU", up);
        else snprintf(where, sizeof where, "the GPU");
        n.add(pcie_link::code_gts(sn), wn, pcie_link::code_gts(sm), wm, where);
        DEVINST next = 0;
        if (parent(&next, node, 0) != CR_SUCCESS) break;
        node = next;
    }
    if (!n.hops) n.why = "Windows gives no link speed for the GPU";
    return n;
}
#else
pcie_link::Negotiated os_link(const VkPhysicalDevicePCIBusInfoPropertiesEXT&) {
    pcie_link::Negotiated n;
    n.why = "not read on this OS";
    return n;
}
#endif

void hop_text(char* out, size_t size, const pcie_link::Hop& h) {
    if (h.gbps() > 0) snprintf(out, size, "%g GT/s x%u (%.1f GB/s, %s)", h.gts, h.width, h.gbps(), h.where);
    else snprintf(out, size, "not known");
}

} // namespace

void pcie_link_probe(bool pci_bus_info) {
    if (dev.props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) return;   // (an integrated GPU has no link of its own)
    if (!env_on_or("RX_VK_PCIE_PROBE", 1)) {   // (a driver that mishandles the probe: none of it)
        logf("vk: pcie link: not probed (RX_VK_PCIE_PROBE=0)");
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const Measured m = measure();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    pcie_link::Negotiated n;
    if (pci_bus_info) {
        VkPhysicalDevicePCIBusInfoPropertiesEXT pci{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PCI_BUS_INFO_PROPERTIES_EXT};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &pci;
        vkGetPhysicalDeviceProperties2(dev.physical, &p2);
        n = os_link(pci);
    } else {
        n.why = "the driver has no VK_EXT_pci_bus_info";
    }
    char measured[160], os[400];
    if (m.up > 0 || m.down > 0)
        snprintf(measured, sizeof measured, "measured %.1f GB/s host to device, %.1f device to host (%u MB, best of %u rounds, %.0f ms)",
                 m.up, m.down, (unsigned)(kProbeBytes >> 20), kRounds, ms);
    else
        snprintf(measured, sizeof measured, "not measured (%s)", m.why);
    if (n.hops) {
        char now[96], most[96], own_now[96], own_most[96];
        hop_text(now, sizeof now, n.now), hop_text(most, sizeof most, n.most);
        hop_text(own_now, sizeof own_now, n.own_now), hop_text(own_most, sizeof own_most, n.own_most);
        snprintf(os, sizeof os, "the OS's link over %d hops: narrowest now %s, at most %s; the GPU's own now %s, at most %s", n.hops,
                 now, most, own_now, own_most);
    } else {
        snprintf(os, sizeof os, "the OS's link not read (%s)", n.why);
    }
    logf("vk: pcie link: %s; %s", measured, os);
}

} // namespace mkwvk
