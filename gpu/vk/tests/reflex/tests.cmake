# NVIDIA Reflex's checks (tests/README.md): its mode with frame generation, its consumers across swapchain changes.
ls_test(reflex_fg_mode SOURCES reflex_fg_mode.cpp CUTS reflex_mode WARN)
ls_test(reflex_swapchain_lifetime SOURCES reflex_swapchain_lifetime.cpp CUTS reflex_consumers FLAGS -O1
        INCLUDES "${REPO}/gpu/vk/compat" "${REPO}/gpu/vk")
