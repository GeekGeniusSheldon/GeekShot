// (longshot) The PCIe link between the CPU and a discrete GPU, as the start sees it (vk_pcie_link.cpp pcie_link_probe): the
// GB/s a short probe measures each way once the device is made, the link the OS says was negotiated (Linux: sysfs, from the
// GPU up to its root port; Windows: the PCI bus driver's link properties of the GPU alone, as the root port and a switch's
// ports had none on the PCs checked, so the link's ceiling and a narrower one further up are not known there). One
// "vk: pcie link:" line says all of it, for a player's report: the mirrors (vk_memory.cpp mirror_sync) bring the pages the
// CPU wrote to VRAM every submission, and the write-backs bring the GPU's back, and on a card behind a narrow link (a
// laptop's x8, a x4 slot, an eGPU) that traffic costs a lot more than on a x16 one. Nothing changes with the link: the
// line only says what it is. RX_VK_PCIE_PROBE=0 leaves the probe out (a driver that mishandles it). The idea of a measured
// probe is HeyListen's (Sacrappy, GPL-3) and ProjectReLink's; no code was taken, it is Longshot's own. Plain code with no
// Vulkan calls: gpu/vk/tests/device/pcie_link.cpp runs it.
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

/// One end of a link: its speed and width, and where it is (a PCI address, or "the GPU" where the OS gives none)
struct Hop {
    double gts = 0;
    unsigned width = 0;
    char where[24] = "";
    double gbps() const { return link_gbps(gts, width); }
};
/// The link as the OS has it: the narrowest of the hops from the GPU up, now and at most (now can be lower: a GPU at rest
/// drops its link's speed, NVIDIA's to 2.5 GT/s, until it has work), and the GPU's own. hops 0: nothing read, why says why.
/// ends: every device of the path given to add, read or not; no_now, no_most: those of them whose current link, or whose
/// maximum, was not known (a path is read whole only when both are 0)
struct Negotiated {
    Hop now, most, own_now, own_most;
    int hops = 0, ends = 0, no_now = 0, no_most = 0;
    bool saw_gpu = false;
    const char* why = "";
    /// A hop's speeds and widths (now, at most) from the GPU up: own the first one's, and the narrowest of each kept, the
    /// first of equals (the one nearest the GPU). A hop with neither known is not counted, even for the GPU
    void add(double gts_now, unsigned width_now, double gts_most, unsigned width_most, const char* where) {
        const bool gpu = !saw_gpu;
        saw_gpu = true;
        ends++;
        if (!(link_gbps(gts_now, width_now) > 0)) no_now++;
        if (!(link_gbps(gts_most, width_most) > 0)) no_most++;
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

/// A hop as the line says it: "16 GT/s x16 (31.5 GB/s, the GPU)", or "not known"
inline void hop_text(char* out, size_t size, const Hop& h) {
    if (h.gbps() > 0) snprintf(out, size, "%g GT/s x%u (%.1f GB/s, %s)", h.gts, h.width, h.gbps(), h.where);
    else snprintf(out, size, "not known");
}
/// The OS's part of the "vk: pcie link:" line (pcie_link_probe). Each link has two ends that each give its speed (now:
/// the same at both; at most: what that end supports, the link's being the lower), and the path from a GPU to its root
/// port has both ends of each of its links: the links are half the ends, counted only when every end was read whole (an
/// end not read can hide a narrower link, and an end without its maximum a lower ceiling: the line says how many). One
/// hop read is one end alone (Windows: the GPU's, the other end not queried), whose "at most" is that end's, not the link's
inline void os_text(char* out, size_t size, const Negotiated& n) {
    char now[96], most[96];
    hop_text(now, sizeof now, n.now), hop_text(most, sizeof most, n.most);
    if (n.hops >= 2) {
        char own_now[96], own_most[96];
        hop_text(own_now, sizeof own_now, n.own_now), hop_text(own_most, sizeof own_most, n.own_most);
        if (!n.no_now && !n.no_most) {
            const int links = (n.hops + 1) / 2;
            snprintf(out, size, "the OS's link over %d link%s: narrowest now %s, at most %s; the GPU's own now %s, at most %s",
                     links, links == 1 ? "" : "s", now, most, own_now, own_most);
        } else {
            char lack_now[64] = "", lack_most[96] = "";
            if (n.no_now) snprintf(lack_now, sizeof lack_now, " (%d end%s gave no current link)", n.no_now, n.no_now == 1 ? "" : "s");
            if (n.no_most)
                snprintf(lack_most, sizeof lack_most, " (%d end%s gave no maximum, so the link can top out lower)", n.no_most,
                         n.no_most == 1 ? "" : "s");
            snprintf(out, size, "the OS's link, %d of the path's %d ends read: narrowest read now %s%s, at most %s%s; the GPU's "
                     "own now %s, at most %s", n.hops, n.ends, now, lack_now, most, lack_most, own_now, own_most);
        }
    } else if (n.hops) {
        if (n.ends <= 1)
            snprintf(out, size, "the OS's link, one end read: now %s, and that end supports up to %s (the other end is not read "
                     "here, so the link itself can top out lower)", now, most);
        else
            snprintf(out, size, "the OS's link, one end of the path's %d read: now %s, and that end supports up to %s (the other "
                     "ends gave no speed, so the link itself can top out lower)", n.ends, now, most);
    } else {
        snprintf(out, size, "the OS's link not read (%s)", n.why);
    }
}

} // namespace pcie_link
} // namespace mkwvk
