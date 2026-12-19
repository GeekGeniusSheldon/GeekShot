# The headset's checks (tests/README.md): its rules and its thread's lifetime (vk_headset.cpp).
ls_test(headset_rules SOURCES headset_rules.cpp CUTS headset_rules FLAGS -Wall -Wextra)
ls_test(headset_close_gpu SOURCES headset_close_gpu.cpp CUTS headset_close_gpu FLAGS -Wall -Wextra -Wno-unused-parameter
        -Wno-missing-field-initializers)
ls_test(headset_start_close SOURCES headset_start_close.cpp NO_DOCTEST CUTS headset_life headset_start_close NEEDS unix
        FLAGS -Wall -Wextra -Wno-unused-parameter)
ls_test(headset_controls SOURCES headset_controls.cpp CUTS headset_controls INCLUDES "${REPO}/gpu/vk" FLAGS -Wall -Wextra)
ls_test(headset_controls_reader SOURCES headset_controls_reader.cpp CUTS headset_controls headset_controls_reader
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-const-variable -Wno-unused-function)
ls_test(headset_queue SOURCES headset_queue.cpp CUTS headset_queue_mutex headset_queue_hold headset_held FLAGS -Wall -Wextra
        -Wno-unused-parameter)
# The fake OpenXR runtime (scripts/fake_headset, docs/dev/reference/fake-headset.md): its rules without a GPU, and a whole
# session on a Vulkan device (LS_GPU=1). Linux's alone, as the runtime is (its Vulkan loader's name, stat's fields); by the
# system's name, which every CMake this file takes has (LINUX comes with 3.25)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  ls_test(fake_headset SOURCES fake_headset.cpp CUTS fake_openxr NEEDS vulkan_headers
          INCLUDES "${REPO}/third_party/openxr/include" LIBS ${CMAKE_DL_LIBS} FLAGS -Wall -Wextra -Wno-missing-field-initializers)
  find_library(LS_VULKAN_LOADER vulkan)
  if(LS_VULKAN_LOADER)
    ls_test(fake_headset_vulkan SOURCES fake_headset_vulkan.cpp NO_DOCTEST CUTS fake_openxr NEEDS vulkan_headers
            INCLUDES "${REPO}/third_party/openxr/include" LIBS ${LS_VULKAN_LOADER} ${CMAKE_DL_LIBS}
            FLAGS -Wall -Wextra -Wno-missing-field-initializers LABELS gpu TIMEOUT 60)
  elseif(LS_STRICT)
    message(SEND_ERROR "renderer/fake_headset_vulkan needs the Vulkan loader (libvulkan), which was not found")
  endif()
endif()
