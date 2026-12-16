# The presentation code's checks (tests/README.md): latency (Anti-Lag 2), the present paths.
ls_test(antilag SOURCES antilag.cpp CUTS present_antilag_menu present_antilag_struct present_antilag NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(output_trial SOURCES output_trial.cpp CUTS output_trial output_trial_probe FLAGS -Wno-unused-function WARN)
ls_test(hdr_sdr_why SOURCES hdr_sdr_why.cpp CUTS hdr_sdr_enum hdr_sdr_pick DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(hdr_system_on SOURCES hdr_system_on.cpp NO_DOCTEST CUTS hdr_system_on LIBS user32 NEEDS windows WARN)
# (batch 17-18: the present pacer and present ahead, ...)
ls_test(present_pace SOURCES present_pace.cpp WARN)
ls_test(present_ahead SOURCES present_ahead.cpp CUTS present_ahead_wanted WARN)
ls_test(present_geometry SOURCES present_geometry.cpp CUTS present_geometry DEFINES LOG=0 WARN)
ls_test(present_geometry_log0 SOURCES present_geometry.cpp CUTS present_geometry DEFINES LOG=0 ENV RX_VK_PRESENT_LOG=0 WARN)
ls_test(present_geometry_log1 SOURCES present_geometry.cpp CUTS present_geometry DEFINES LOG=1 ENV RX_VK_PRESENT_LOG=1 WARN)
ls_test(present_source_crop SOURCES present_source_crop.cpp CUTS present_crop_state present_crop_blits present_crop_framegen
        NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-missing-field-initializers WARN)
ls_test(present_depth SOURCES present_depth.cpp WARN)
ls_test(present_device_loss OPTIMIZE SOURCES present_device_loss.cpp WARN)
ls_test(present_thread SOURCES present_thread.cpp)
ls_test(present_queue_default SOURCES present_queue_default.cpp CUTS present_queue_choice NEEDS vulkan_headers WARN)
# (left-1: RX_VK_PRESENT_PROBE's copy timestamps and its resources' retirement, on a made-up GPU)
ls_test(present_probe SOURCES present_probe.cpp NO_DOCTEST CUTS present_probe present_probe_stamp NEEDS vulkan_headers
        FLAGS -O1 -Wno-unused-parameter -Wno-unused-function -Wall -Wextra TIMEOUT 300)
ls_test(present_probe_retirement SOURCES present_probe_retirement.cpp NO_DOCTEST
        CUTS present_probe present_probe_retire present_probe_retire_ordinary present_probe_retire_streamline
        NEEDS vulkan_headers FLAGS -O1 -Wno-unused-parameter -Wno-unused-function TIMEOUT 300)
# (left-1: the acquire's held image (#1376, #1482, #2727) and acquire ahead (#1458, #3464), both _WIN32 sides in one program)
ls_test(present_image_free SOURCES present_image_free.cpp CUTS free_acquire free_submit free_helpers
        FLAGS -O1 -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(present_copy_refused SOURCES present_copy_refused.cpp CUTS copy_wait free_acquire free_submit copy_after free_helpers
        INCLUDES "${REPO}/gpu/vk"
        FLAGS -O1 -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(present_held_image SOURCES present_held_image.cpp CUTS held_acquire free_submit held_helpers
        FLAGS -O1 -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(present_acquire_ahead SOURCES present_acquire_ahead.cpp NO_DOCTEST
        CUTS aa_acquire free_submit aa_tail aa_helpers aa_ahead aa_presenter aa_loop_head aa_loop_end
        FLAGS -O1 -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN TIMEOUT 300)
ls_test(present_gate_hidden SOURCES present_gate_hidden.cpp NO_DOCTEST CUTS gate_hidden_gate gate_hidden_presenter gate_hidden_loop
        INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers FLAGS -O1 -Wall -Wextra -Wno-unused-function -Wno-unused-variable)
ls_test(present_semaphores SOURCES present_semaphores.cpp CUTS sem_reflex_reset sem_retire sem_loss sem_tail sem_close sem_start_guard
        sem_commit sem_acquire_loss sem_present_loss sem_begin sem_signal sem_wait
        FLAGS -O1 "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -w TIMEOUT 120)
# (batch 22: the surface format by its colour space)
ls_test(swapchain_colorspace SOURCES swapchain_colorspace.cpp)
# (batch 25-26: the swapchain within the surface's limits; the start's caps retry, #2348)
ls_test(swapchain_compat SOURCES swapchain_compat.cpp)
ls_test(startup_surface_retry SOURCES startup_surface_retry.cpp CUTS startup_surface_caps startup_swapchain startup_win32
        FLAGS -Wno-unused-parameter -Wno-unused-variable WARN)
# (batch 27-28)
set(vsync_cuts CUTS vsync_dlss fg_capped vsync_framegen_now vsync_swapchain_lines vsync_row_menu vsync_choice)
ls_test(vsync_row SOURCES vsync_row.cpp ${vsync_cuts} DEFINES LONGSHOT_TEST_WINDOWS=0 WARN)
ls_test(vsync_row_win SOURCES vsync_row.cpp ${vsync_cuts} DEFINES LONGSHOT_TEST_WINDOWS=1 WARN)
# The device checks (LS_GPU=1): present_image's aspect fit and blits read back offscreen (it links the Vulkan loader)
find_library(LS_VULKAN_LOADER vulkan)
if(LS_VULKAN_LOADER)
ls_test(present_aspect_vulkan SOURCES present_aspect_vulkan.cpp NO_DOCTEST CUTS present_vk_helpers present_vk_present
        NEEDS vulkan_headers unix INCLUDES "${REPO}/gpu/vk" LIBS ${LS_VULKAN_LOADER} FLAGS -O2 -Wno-missing-field-initializers -Wno-missing-braces
        WARN LABELS gpu TIMEOUT 60)
elseif(LS_STRICT AND UNIX)
  message(SEND_ERROR "renderer/present_aspect_vulkan needs the Vulkan loader (libvulkan), which was not found")
endif()
