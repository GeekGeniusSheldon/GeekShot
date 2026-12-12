// The swapchain takes an sRGB UNORM surface format, not the last UNORM one listed: RADV on Wayland lists them again in
// PASS_THROUGH_EXT, which showed the picture grey on an HDR desktop (Hyprland).
#include "check.h"
#include "src_rules.h"

TEST_CASE("the surface format choice asks for SRGB_NONLINEAR and does not stop at the first match") {
    const std::string src = read_repo_file("gpu/vk/vk_main.cpp");
    const size_t a = src_at(src, "vkGetPhysicalDeviceSurfaceFormatsKHR(dev.physical, dev.surface, &n, formats.data());");
    const std::string loop = src.substr(a, src_at(src, "vkGetPhysicalDeviceSurfacePresentModesKHR", a) - a);
    src_has_all(loop, {"VK_FORMAT_B8G8R8A8_UNORM", "VK_COLOR_SPACE_SRGB_NONLINEAR_KHR"});
    src_lacks(loop, {"break;"});
}
