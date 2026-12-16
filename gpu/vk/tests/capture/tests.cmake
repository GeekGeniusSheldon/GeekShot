# The screenshot and capture checks (tests/README.md): the capture's setup and sizes, its reads, its pages' pools and
# spares, its copies.
ls_test(capture_resources SOURCES capture_resources.cpp CUTS capture_setup_fns capture_made_recording NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(capture_dimensions SOURCES capture_dimensions.cpp CUTS capture_dims_setup capture_dims_gate capture_present_tail capture_png
        NO_DOCTEST NEEDS vulkan_headers FLAGS -Wno-missing-field-initializers WARN)
ls_test(capture_readback_visibility SOURCES capture_readback_visibility.cpp CUTS capture_shot_pixels capture_take
        capture_made_read capture_framelog_collect capture_fence capture_host_barrier capture_normal_copy capture_made_copy
        capture_log_copy NO_DOCTEST NEEDS vulkan_headers WARN)
ls_test(capture_slot_ownership SOURCES capture_slot_ownership.cpp CUTS capture_pending_shot capture_shot_pixels capture_take
        capture_consume capture_protect capture_normal_copy_line capture_rearm WARN)
ls_test(capture_cap_free_async SOURCES cap_free_async.cpp CUTS cap_free_async_on cap_free_queue cap_free_trim NO_DOCTEST WARN)
ls_test(capture_copy_helpers SOURCES capture_copy_helpers.cpp CUTS copy_pair copy_part_struct copy_part_fn copy_helpers_struct
        copy_helpers_rest NO_DOCTEST FLAGS -O2 WARN)
ls_test(capture_copy_nt SOURCES capture_copy_nt.cpp CUTS copy_nt FLAGS -O2 WARN)
ls_test(capture_copy_nt_avx2 SOURCES capture_copy_nt.cpp CUTS copy_nt FLAGS -O2 -mavx2 WARN)
ls_test(capture_copy_runs SOURCES capture_copy_runs.cpp CUTS append_capture_copy FLAGS -O2 WARN)
ls_test(capture_buffers_ready SOURCES capture_buffers_ready.cpp CUTS cap_arena_pressure cap_free_queue cap_spares NO_DOCTEST
        INCLUDES WARN)
ls_test(capture_spare_admission SOURCES capture_spare_admission.cpp CUTS cap_spares WARN)
ls_test(capture_spare_reuse SOURCES capture_spare_reuse.cpp CUTS cap_size_get WARN)
ls_test(capture_prewarm_worker SOURCES capture_prewarm_worker.cpp CUTS cap_prewarm WARN)
ls_test(capture_pool_refresh SOURCES capture_pool_refresh.cpp CUTS refresh_pool_ranges NO_DOCTEST FLAGS -O2)
ls_test(capture_read_once SOURCES capture_read_once.cpp CUTS submitted_reads)
ls_test(capture_wait_log SOURCES capture_wait_log.cpp)
