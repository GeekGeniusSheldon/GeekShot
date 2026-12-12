// The swapchain asks only what the surface supports (four images, capped by its maximum; transfer source and composite
// alpha only when supported), and the Linux start checks the window's surface and size, its diagnostics said once.
#include "check.h"
#include "src_rules.h"

TEST_CASE("create_swapchain within the surface's limits; the Linux start's checks") {
    const std::string src = read_repo_file("gpu/vk/vk_main.cpp");
    const std::string sw = src_block(src, "bool create_swapchain(");
    src_has_all(sw, {"vkGetPhysicalDeviceSurfaceCapabilitiesKHR", "if (result != VK_SUCCESS)", "ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT",
                     "caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT", "ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT",
                     "caps.supportedCompositeAlpha & ci.compositeAlpha", "VK_PRESENT_MODE_FIFO_KHR", "open_window_surface(false)"});
    src_in_order(sw, {"ci.minImageCount = std::max(caps.minImageCount, 4u)", "if (caps.maxImageCount)",
                      "ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount)"});
    const std::string surface = src_block(src, "bool open_window_surface(bool log_failure) {");
    CHECK(src_has(surface, "w->create_surface"));
    for (const char* said : {"SDL_Vulkan_CreateSurface failed", "queue-family present support failed"}) {   // (once, at the start)
        CAPTURE(said);
        const size_t at = surface.find(std::string("logf(\"vk: ") + said);
        REQUIRE(at != std::string::npos);
        CHECK(surface.substr(0, surface.find_last_not_of(" \t\n", at - 1) + 1).rfind("if (log_failure)") ==
              surface.find_last_not_of(" \t\n", at - 1) + 1 - std::string("if (log_failure)").size());
    }
    // (the window's #ifdef _WIN32 ... #else after the headless return: its Linux side)
    const std::string start = src_block(src, "int start(void* hwnd)");
    const size_t win = src_at(start, "#ifdef _WIN32", src_at(start, "if (!hwnd) {"));
    const size_t els = start.find("#else", win);
    src_has_all(start.substr(els, start.find("#endif", win) - els),
                {"open_window_surface(true)", "w->drawable_size", "SDL returned zero drawable size", "swapchain creation failed for drawable"});
}
