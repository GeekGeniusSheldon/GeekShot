# The frame logs' checks (tests/README.md): RX_VK_FRAME_LOG's CSV, the FrameLog capture's clock and sink, the frame trace.
ls_test(frame_log_headless SOURCES frame_log_headless.cpp NO_DOCTEST CUTS framelog_present)
ls_test(framelog_clock SOURCES framelog_clock.cpp CUTS framelog_sample)
ls_test(framelog_sink SOURCES framelog_sink.cpp NO_DOCTEST CUTS framelog_sink NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN TIMEOUT 120)
ls_test(frame_trace_waits SOURCES frame_trace_waits.cpp WARN)
ls_test(log_levels SOURCES log_levels.cpp NO_DOCTEST CUTS log_hos_enum log_line_cap log_host log_vk_enum log_vk INCLUDES "${REPO}/host"
        FLAGS -Wno-format-security DEFINES _CRT_SECURE_NO_WARNINGS WARN)
