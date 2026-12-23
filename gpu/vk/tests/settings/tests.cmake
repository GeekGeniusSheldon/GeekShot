# The renderer's settings checks (tests/README.md): the Quality preset Auto (this PC).
ls_test(auto_settings SOURCES auto_settings.cpp WARN)
ls_test(auto_handheld SOURCES auto_handheld.cpp CUTS settings_handheld WARN)
ls_test(settings_before_start SOURCES settings_before_start.cpp CUTS init_body_head INCLUDES "${REPO}/gpu/vk")
ls_test(upscaler_round_trip SOURCES upscaler_round_trip.cpp)
# (batch 40: the Fog page's environment-fog edits over a sparse guest window)
ls_test(fog_settings SOURCES fog_settings.cpp INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS LIBS ${CMAKE_DL_LIBS} WARN)
ls_test(ui_output_abi SOURCES ui_output_abi.cpp CUTS load_vulkan init_body_version INCLUDES "${REPO}/gpu/vk")
