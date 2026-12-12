// The PCIe link's rules (pcie_link.h) on made-up values: speeds, a link's GB/s, the narrowest hop now and at most, the line's
// text; and the probe runs once the device is made, on a discrete GPU, RX_VK_PCIE_PROBE=0 leaving it out before it measures.
#include "check.h"
#include "gpu/vk/pcie_link.h"
#include "std_all.h"
using namespace mkwvk::pcie_link;
static bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }
TEST_CASE("the link's rules and its line") {
    CHECK(near(parse_gts("16.0 GT/s PCIe\n"), 16));
    CHECK(near(parse_gts("8 GT/s"), 8));
    CHECK(near(parse_gts("2.5 GT/s PCIe"), 2.5));
    CHECK((parse_gts("Unknown") == 0 && parse_gts("") == 0 && parse_gts(nullptr) == 0 && parse_gts("16") == 0 && parse_gts("-8 GT/s") == 0));
    CHECK((code_gts(1) == 2.5 && code_gts(3) == 8 && code_gts(4) == 16 && code_gts(6) == 64));
    CHECK((code_gts(0) == 0 && code_gts(7) == 0 && code_gts(0xffffffffu) == 0));
    CHECK(near(link_gbps(2.5, 16), 4.0));                  // (8b/10b)
    CHECK(near(link_gbps(8, 16), 8.0 * 16 * 128 / 130 / 8));   // (PCIe 3.0 x16: 15.75)
    CHECK(near(link_gbps(16, 4), 16.0 * 4 * 128 / 130 / 8));   // (PCIe 4.0 x4: 7.88)
    CHECK((link_gbps(0, 16) == 0 && link_gbps(16, 0) == 0));
    CHECK((pci_address("0000:01:00.0") && pci_address("0000:c1:00.1") && pci_address("10000:01:00.0") == false));
    CHECK((!pci_address("pci0000:00") && !pci_address("0000:01:00") && !pci_address("0000:0g:00.0") && !pci_address(nullptr)));
    {   // (a laptop's GPU at rest: its own link at 2.5 GT/s x8 now, 16 GT/s x8 at most; the root port 16 GT/s x16 at most)
        Negotiated n;
        n.add(2.5, 8, 16, 8, "0000:01:00.0");
        n.add(2.5, 8, 16, 16, "0000:00:01.1");
        n.add(0, 0, 0, 0, "0000:00:00.0");   // (no link: not a hop)
        CHECK(n.hops == 2);
        CHECK((n.now.gts == 2.5 && n.now.width == 8 && !strcmp(n.now.where, "0000:01:00.0")));   // (the first of equals)
        CHECK((n.most.gts == 16 && n.most.width == 8 && !strcmp(n.most.where, "0000:01:00.0")));
        CHECK((n.own_now.gts == 2.5 && n.own_most.width == 8));
    }
    {   // (an eGPU: the card at x16, a Thunderbolt bridge further up at 8 GT/s x4)
        Negotiated n;
        n.add(16, 16, 16, 16, "the GPU");
        n.add(16, 16, 16, 16, "1 up from the GPU");
        n.add(8, 4, 8, 4, "2 up from the GPU");
        CHECK((n.hops == 3 && n.most.gts == 8 && n.most.width == 4 && !strcmp(n.most.where, "2 up from the GPU")));
        CHECK((n.own_most.gts == 16 && n.own_most.width == 16 && !strcmp(n.own_most.where, "the GPU")));
    }
    {   // (a hop with only its maximum known still counts)
        Negotiated n;
        n.add(0, 0, 8, 8, "the GPU");
        CHECK((n.hops == 1 && n.now.gbps() == 0 && n.most.gts == 8));
    }
    {   // (an unreadable GPU must not make its readable parent the GPU's own link)
        Negotiated n;
        n.add(0, 0, 0, 0, "0000:01:00.0");
        n.add(8, 8, 16, 16, "0000:00:01.1");
        CHECK((n.hops == 1 && n.now.gts == 8 && n.most.gts == 16));
        CHECK((n.own_now.gbps() == 0 && n.own_most.gbps() == 0));
    }
    char line[512];   // (vk_pcie_link.cpp's os[512])
    {   // (Windows: the GPU's own link alone, an RTX 5080 that can do 32 GT/s in a slot whose root port stops at 16; the
        Negotiated n;
        n.add(16, 16, 32, 16, "the GPU");
        os_text(line, sizeof line, n);
        CHECK(!strstr(line, "narrowest"));
        CHECK((strstr(line, "now 16 GT/s x16 (31.5 GB/s, the GPU)") && strstr(line, "32 GT/s x16 (63.0 GB/s, the GPU)")));
        CHECK(strstr(line, "the other end"));
    }
    {   // (Linux: the GPU and its root port, the two ends of one link)
        Negotiated n;
        n.add(2.5, 8, 16, 8, "0000:01:00.0");
        n.add(2.5, 8, 16, 16, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK(strstr(line, "the OS's link over 1 link: narrowest now 2.5 GT/s x8 (2.0 GB/s, 0000:01:00.0), at most 16 GT/s x8"));
    }
    {   // (behind a switch: the GPU, the switch's two ports and the root port, two links)
        Negotiated n;
        n.add(16, 16, 16, 16, "0000:03:00.0");
        n.add(16, 16, 16, 16, "0000:02:00.0");
        n.add(8, 4, 8, 4, "0000:01:00.0");
        n.add(8, 4, 16, 16, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK(strstr(line, "over 2 links: narrowest now 8 GT/s x4 (3.9 GB/s, 0000:01:00.0)"));
    }
    {   // (behind a switch, the upstream leg unreadable: the GPU and the switch port facing it read, the switch's upstream
        Negotiated n;
        n.add(16, 16, 16, 16, "0000:03:00.0");
        n.add(16, 16, 16, 16, "0000:02:00.0");
        n.add(0, 0, 0, 0, "0000:01:00.0");
        n.add(0, 0, 0, 0, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK((!strstr(line, "over 1 link") && !strstr(line, "over 2 links")));
        CHECK(strstr(line, "2 of the path's 4 ends read"));
    }
    {   // (a PCIe 5.0 GPU in a 4.0 slot: both ends' current link read, the root port's maximum not; the GPU's 32 GT/s must
        Negotiated n;
        n.add(16, 16, 32, 16, "0000:01:00.0");
        n.add(16, 16, 0, 0, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK(!strstr(line, "over 1 link"));
        CHECK(strstr(line, "now 16 GT/s x16 (31.5 GB/s, 0000:01:00.0)"));
        CHECK(strstr(line, "1 end gave no maximum"));
    }
    {   // (behind a switch, every maximum read but two ends' current link not: no link count, no "narrowest now" end to end)
        Negotiated n;
        n.add(0, 0, 16, 16, "0000:03:00.0");
        n.add(16, 16, 16, 16, "0000:02:00.0");
        n.add(0, 0, 8, 4, "0000:01:00.0");
        n.add(16, 16, 16, 16, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK((!strstr(line, "over 2 links") && strstr(line, "2 ends gave no current link")));
    }
    {   // (Linux: the GPU unreadable, its root port read: one end of a path of two, not the OS giving one end alone)
        Negotiated n;
        n.add(0, 0, 0, 0, "0000:01:00.0");
        n.add(8, 8, 16, 16, "0000:00:01.1");
        os_text(line, sizeof line, n);
        CHECK((strstr(line, "one end of the path's 2 read") && strstr(line, "the other ends gave no speed")));
    }
    {   // (the longest line: every part known at its widest, many ends missing both: it fits, nothing cut off)
        Negotiated n;
        n.add(32, 16, 64, 16, "10000:c1:00.0");
        n.add(16, 16, 64, 16, "10000:c0:01.1");
        for (int i = 0; i < 20; i++) n.add(0, 0, 0, 0, "10000:00:00.0");
        os_text(line, sizeof line, n);
        CHECK((strlen(line) + 1 < sizeof line && strstr(line, "the GPU's own now") && strstr(line, "at most 64 GT/s x16")));
    }
    {   // (Windows: the other end is not queried at all, so the line must not say the OS gave nothing for it)
        Negotiated n;
        n.add(16, 16, 32, 16, "the GPU");
        os_text(line, sizeof line, n);
        CHECK((strstr(line, "the other end is not read") && !strstr(line, "the OS gives no speed")));
    }
    {
        Negotiated n;
        n.why = "sysfs gives no link speed";
        os_text(line, sizeof line, n);
        CHECK(!strcmp(line, "the OS's link not read (sysfs gives no link speed)"));
    }
}
