# The mesh fallback's checks (tests/README.md): its buffers, lanes, size limits, batches (RX_VK_FALLBACK_OVERLAP), the
# programs given at the start, and the depth-only draws' hold.
ls_test(fallback_buffer_cleanup SOURCES fallback_buffer_cleanup.cpp NO_DOCTEST CUTS fallback_buffers INCLUDES "${REPO}/gpu/vk"
        FLAGS -O0 WARN)
ls_test(fallback_lanes SOURCES fallback_lanes.cpp WARN)
ls_test(fallback_size_policy SOURCES fallback_size_policy.cpp WARN)
ls_test(fallback_loaded SOURCES fallback_loaded.cpp WARN)
ls_test(fallback_overlap SOURCES fallback_overlap.cpp WARN)
ls_test(fallback_depth_hold SOURCES fallback_depth_hold.cpp CUTS fallback_hold FLAGS -Wno-unused-function)
ls_test(fallback_capacity SOURCES fallback_capacity.cpp NO_DOCTEST CUTS fallback_capacity_buffers LIBS ls_recompiler_ir
        INCLUDES "${REPO}/gpu/vk" NEEDS spirv_headers)
