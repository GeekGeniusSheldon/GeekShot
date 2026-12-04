// (longshot) The PCIe link between the CPU and a discrete GPU, as the start sees it (vk_pcie_link.cpp pcie_link_probe): the
// GB/s a short probe measures each way once the device is made, the link the OS says was negotiated (Linux: sysfs, from the
// GPU up to its root port; Windows: the PCI bus driver's link properties, the same way up). One "vk: pcie link:" line says
// all of it, for a player's report: the mirrors (vk_memory.cpp mirror_sync) bring the pages the CPU wrote to VRAM every
// submission, and the write-backs bring the GPU's back, and on a card behind a narrow link (a laptop's x8, a x4 slot, an
// eGPU) that traffic costs a lot more than on a x16 one. Nothing changes with the link: the line only says what it is.
// RX_VK_PCIE_PROBE=0 leaves the probe out (a driver that mishandles it). The idea of a measured probe is HeyListen's
// (Sacrappy, GPL-3) and ProjectReLink's; no code was taken, it is Longshot's own.
// Plain code with no Vulkan calls: tests/test_pcie_link.py runs it.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mkwvk {

/// Once, after the device is made (create_device): on a discrete GPU, the probe and the OS's link, logged (RX_VK_PCIE_PROBE=0:
/// neither). pci_bus_info: the device has VK_EXT_pci_bus_info (its PCI address)
void pcie_link_probe(bool pci_bus_info);

namespace pcie_link {

/// A link's speed in GT/s from Linux's current_link_speed or max_link_speed ("16.0 GT/s PCIe", "8 GT/s", "2.5 GT/s PCIe");
/// 0 for anything else ("Unknown", empty)
inline double parse_gts(const char* s) {
    if (!s) return 0;
    char* end = nullptr;
    const double v = strtod(s, &end);
    if (end == s || !(v > 0)) return 0;
    while (*end == ' ') end++;
    return strncmp(end, "GT/s", 4) == 0 ? v : 0;
}
/// Windows' DEVPKEY_PciDevice_CurrentLinkSpeed and MaxLinkSpeed: the Link Status register's code, 1 (2.5 GT/s) to 6 (64 GT/s);
/// 0 for any other
inline double code_gts(uint32_t code) {
    static const double gts[] = {0, 2.5, 5, 8, 16, 32, 64};
    return code < sizeof gts / sizeof gts[0] ? gts[code] : 0;
}
/// What a link carries each way, in GB/s, its line code taken off (8b/10b up to 5 GT/s, 128b/130b from 8, FLIT's 242/256 at
/// 64) and nothing else: a measured copy gets 75 to 90 % of it. 0 when either is not known
inline double link_gbps(double gts, unsigned width) {
    if (!(gts > 0) || !width) return 0;
    const double code = gts <= 5 ? 0.8 : gts < 64 ? 128.0 / 130.0 : 242.0 / 256.0;
    return gts * width * code / 8;
}
/// A directory name that is a PCI address as sysfs writes it ("0000:01:00.0"): the hops from a GPU to its root port
inline bool pci_address(const char* s) {
    if (!s || strlen(s) != 12 || s[4] != ':' || s[7] != ':' || s[10] != '.') return false;
    for (int i = 0; i < 12; i++)
        if (i != 4 && i != 7 && i != 10 && !((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
            return false;
    return true;
}

/// One end of a link: its speed and width, and where it is (a PCI address, or "the GPU", "1 up"... where the OS gives none)
struct Hop {
    double gts = 0;
    unsigned width = 0;
    char where[24] = "";
    double gbps() const { return link_gbps(gts, width); }
};
/// The link as the OS has it: the narrowest of the hops from the GPU up, now and at most (now can be lower: a GPU at rest
/// drops its link's speed, NVIDIA's to 2.5 GT/s, until it has work), and the GPU's own. hops 0: nothing read, why says why
struct Negotiated {
    Hop now, most, own_now, own_most;
    int hops = 0;
    bool saw_gpu = false;
    const char* why = "";
    /// A hop's speeds and widths (now, at most) from the GPU up: own the first one's, and the narrowest of each kept, the
    /// first of equals (the one nearest the GPU). A hop with neither known is not counted, even for the GPU
    void add(double gts_now, unsigned width_now, double gts_most, unsigned width_most, const char* where) {
        const bool gpu = !saw_gpu;
        saw_gpu = true;
        const auto keep = [&](Hop& h, double gts, unsigned width) {
            const double g = link_gbps(gts, width);
            if (g > 0 && (!(h.gbps() > 0) || g < h.gbps())) {
                h.gts = gts, h.width = width;
                snprintf(h.where, sizeof h.where, "%s", where);
            }
        };
        if (gpu) {
            keep(own_now, gts_now, width_now);
            keep(own_most, gts_most, width_most);
        }
        if (!(link_gbps(gts_now, width_now) > 0) && !(link_gbps(gts_most, width_most) > 0)) return;
        hops++;
        keep(now, gts_now, width_now);
        keep(most, gts_most, width_most);
    }
};

} // namespace pcie_link
} // namespace mkwvk
