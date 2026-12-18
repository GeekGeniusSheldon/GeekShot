# The recorder (vk_recorder.h, vk_work.h) and the Threaded rendering row (tests/README.md).
set(rec_args DEFINES VK_NO_PROTOTYPES RX_REC_TEST_HOOKS INCLUDES "${REPO}/gpu/vk" "${REPO}/gpu/vk/compat" NEEDS vulkan_headers linux
             WARN FLAGS -Wno-unused-function -Wno-missing-field-initializers)
ls_test(recorder_sync OPTIMIZE SOURCES recorder_sync.cpp CUTS rec_loader rec_sync_work rec_sync_recorder rec_sync_xfb_capture ${rec_args} TIMEOUT 300)
ls_test(recorder_fast SOURCES recorder_fast.cpp CUTS rec_loader rec_fast_work rec_fast_recorder ${rec_args} TIMEOUT 120)
ls_test(recorder_own_idle SOURCES recorder_own_idle.cpp CUTS rec_loader rec_own_work rec_own_recorder ${rec_args} TIMEOUT 120)
ls_test(recorder_parts SOURCES recorder_parts.cpp ${rec_args} TIMEOUT 300
        CUTS rec_loader rec_parts_work rec_parts_recorder rec_parts_queue_mutex rec_parts_slot_begin rec_parts_recording_state rec_parts_recording_reuse)
ls_test(recorder_sources OPTIMIZE SOURCES recorder_sources.cpp WARN MUTANTS "a B_DIRECT boundary removed" "an unknown recording marked by note_work()")
ls_test(threaded_rendering SOURCES threaded_rendering.cpp NEEDS linux WARN FLAGS -Wno-unused-function
        CUTS thr_rule thr_usable_cores thr_mode_from_env thr_render_thread_mode thr_hook thr_choice)
ls_test(part_adaptive SOURCES part_adaptive.cpp CUTS padapt_header WARN FLAGS -Wno-unused-but-set-variable)
