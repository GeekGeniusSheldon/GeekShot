// With the menu's HDR on and the swapchain left SDR, the log says why (vk_main.cpp create_swapchain's HDR lines): a headset,
// no colour space extension, HDR off in Windows, on in Windows with no HDR10 surface from the driver (RTX 4090), not known;
// said again only when the reason or display changes. A2B10G10R10 taken over A2R10G10B10 in either order (#1682).
#include "check.h"
#include "source_text.h"
#include "settings_stand_in.h"
#include "menu_sources.h"
#include "std_all.h"
#include <utility>
#define NEED(...) CHECK_MESSAGE((__VA_ARGS__), said)
enum VkFormat { VK_FORMAT_B8G8R8A8_UNORM = 44, VK_FORMAT_A2R10G10B10_UNORM_PACK32 = 58, VK_FORMAT_A2B10G10R10_UNORM_PACK32 = 64 };
enum VkColorSpaceKHR { VK_COLOR_SPACE_SRGB_NONLINEAR_KHR = 0, VK_COLOR_SPACE_HDR10_ST2084_EXT = 1000104008 };
struct VkSurfaceFormatKHR { VkFormat format; VkColorSpaceKHR colorSpace; };
#include "cut/hdr_sdr_enum.inc"
;
struct Device { bool swapchain_colorspace = true, hdr = false; HdrSdrWhy hdr_sdr_why = hdr_sdr_none; } dev;
struct Options { int hdr = 1; } opts;
namespace headset { bool is = false; bool on() { return is; } }   // (vk_headset.h)
int windows_says = -1;   // (system_hdr_on's answer: 1 on, 0 off, -1 not known)
const char* windows_display = "Screen A";   // (and the display it names)
int system_hdr_on(std::string* display) {
    if (display) *display = windows_display;
    return windows_says;
}
std::string said;
int lines = 0;
void logf(const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    said = b, lines++;
}
VkFormat pick(const std::vector<VkSurfaceFormatKHR>& formats) {
    VkSurfaceFormatKHR fmt = formats[0];
#include "cut/hdr_sdr_pick.inc"
    return fmt.format;
}
TEST_CASE("with HDR on and an SDR swapchain, the log says why") {
    mkwvk::test_settings().hdr_paper_white = 200, mkwvk::test_settings().hdr_peak_brightness = 1000;   // (the hdr mod's)
    const std::vector<VkSurfaceFormatKHR> sdr{{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}};
    std::vector<VkSurfaceFormatKHR> hdr = sdr;
    hdr.push_back({VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT});
    // (an HDR10 surface: taken, nothing to explain)
    NEED(pick(hdr) == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && dev.hdr && dev.hdr_sdr_why == hdr_sdr_none);
    NEED(lines == 1 && std::strstr(said.c_str(), "an HDR10 surface (format 64)"));
    // (both 10-bit HDR10 formats listed, as gamescope's WSI layer does: A2B10G10R10, in either order. On NVIDIA gamescope
    // refuses a swapchain in A2R10G10B10, which its driver doesn't have: the picture froze or the game ended (#1682))
    std::vector<VkSurfaceFormatKHR> both = hdr;
    both.push_back({VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT});
    NEED(pick(both) == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && dev.hdr && dev.hdr_sdr_why == hdr_sdr_none);
    std::swap(both[1], both[2]);
    NEED(pick(both) == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && dev.hdr && dev.hdr_sdr_why == hdr_sdr_none);
    // (A2R10G10B10 alone: still an HDR10 surface; A2B10G10R10 in another colour space: not one)
    std::vector<VkSurfaceFormatKHR> argb = sdr;
    argb.push_back({VK_FORMAT_A2R10G10B10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT});
    argb.push_back({VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR});
    NEED(pick(argb) == VK_FORMAT_A2R10G10B10_UNORM_PACK32 && dev.hdr && dev.hdr_sdr_why == hdr_sdr_none);
    NEED(lines == 1);   // (an HDR10 surface all along: not said again)
    // (Windows has HDR on, the driver lists none: the driver is named, not the setting)
    windows_says = 1;
    NEED(pick(sdr) == VK_FORMAT_B8G8R8A8_UNORM && !dev.hdr && dev.hdr_sdr_why == hdr_sdr_driver);
    NEED(lines == 2 && std::strstr(said.c_str(), "though Windows has HDR on") && std::strstr(said.c_str(), "graphics driver") &&
          !std::strstr(said.c_str(), "is HDR on in the display settings?"));
    NEED(std::strstr(said.c_str(), "the display (Screen A) lists no HDR10 surface"));   // (the display asked about is named)
    NEED(std::strstr(said.c_str(), "clean reinstall"));                                  // (and what to do)
    pick(sdr);   // (the swapchain made again, the same answer: not said again)
    NEED(lines == 2);
    // (the window moved to another display, the same answer there: said for that one, and for the first when it is back)
    windows_display = "Screen B";
    pick(sdr);
    NEED(lines == 3 && std::strstr(said.c_str(), "the display (Screen B) lists"));
    windows_display = "Screen A";
    pick(sdr);
    NEED(lines == 4);
    lines = 2;
    // (Windows has HDR off)
    windows_says = 0;
    pick(sdr);
    NEED(dev.hdr_sdr_why == hdr_sdr_os_off && lines == 3 && std::strstr(said.c_str(), "HDR is off for this display"));
    // (not known: the question as before)
    windows_says = -1;
    pick(sdr);
    NEED(dev.hdr_sdr_why == hdr_sdr_unknown && lines == 4 && std::strstr(said.c_str(), "is HDR on in the display settings?"));
    // (no VK_EXT_swapchain_colorspace: Windows not asked)
    dev.swapchain_colorspace = false, windows_says = 1;
    pick(sdr);
    NEED(dev.hdr_sdr_why == hdr_sdr_no_extension && lines == 5 && std::strstr(said.c_str(), "no VK_EXT_swapchain_colorspace"));
    NEED(std::strstr(said.c_str(), "the display lists no HDR10 surface"));   // (no display asked about: none named)
    // (HDR turned on in Windows while the game runs: said again)
    dev.swapchain_colorspace = true;
    pick(hdr);
    NEED(dev.hdr && lines == 6 && std::strstr(said.c_str(), "an HDR10 surface"));
    // (the menu's HDR off: SDR with no reason, no line)
    opts.hdr = 0;
    NEED(pick(hdr) == VK_FORMAT_B8G8R8A8_UNORM && !dev.hdr && dev.hdr_sdr_why == hdr_sdr_none && lines == 6);
    // (and on again, the same surface: said again, so a log read later has the line for this try)
    opts.hdr = 1;
    pick(hdr);
    NEED(dev.hdr && lines == 7 && std::strstr(said.c_str(), "an HDR10 surface"));
    pick(hdr);
    NEED(lines == 7);
    // (the headset on: SDR whatever the display lists, Windows not asked, and that reason in the line)
    headset::is = true, windows_says = 0;
    NEED(pick(hdr) == VK_FORMAT_B8G8R8A8_UNORM && !dev.hdr && dev.hdr_sdr_why == hdr_sdr_headset && lines == 8);
    NEED(std::strstr(said.c_str(), "the headset is on") && !std::strstr(said.c_str(), "lists no HDR10"));
    headset::is = false;
    NEED(pick(hdr) == VK_FORMAT_A2B10G10R10_UNORM_PACK32 && dev.hdr);
}

TEST_CASE("the capabilities say where HDR can be had") {
    CHECK(src_has(renderer_text(), "if (dev.hdr || (dev.hdr_sdr_why != hdr_sdr_no_extension && dev.hdr_sdr_why != hdr_sdr_driver)) bits |= LS_CAP_HDR;"));
}
