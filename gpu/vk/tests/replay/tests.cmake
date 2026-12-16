# The replay's checks (tests/README.md): recording, submission.
ls_test(async_upload_chunks SOURCES async_upload_chunks.cpp CUTS replay_flush_upload NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(early_split_before_draw SOURCES early_split_before_draw.cpp NO_DOCTEST
        CUTS replay_split_counters replay_split_parts replay_split_loop_before replay_split_loop_after INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter WARN TIMEOUT 120)
ls_test(flash_sampling SOURCES flash_sampling.cpp CUTS flash_sampling flash_detector flash_decision FLAGS -O1 -w TIMEOUT 60)
ls_test(flat_map SOURCES flat_map.cpp CUTS flat_texture_view_of INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wall -Wno-unused-variable -Wno-unused-function TIMEOUT 120)
ls_test(frame_wait_bounds SOURCES frame_wait_bounds.cpp NO_DOCTEST CUTS replay_frame_wait FLAGS -O0 DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(frame_overlap SOURCES frame_overlap.cpp WARN)
# (batch 11: inline GPU writes in stream order; invalidate_quick and its marks)
ls_test(inline_write_order SOURCES inline_write_order.cpp CUTS inline_work_note inline_work_wrappers inline_full_barrier inline_write
        NEEDS vulkan_headers FLAGS -O2 -Wno-missing-field-initializers)
ls_test(invalidate_quick OPTIMIZE SOURCES invalidate_quick.cpp NO_DOCTEST CUTS quick_wb quick_vw quick_decide DEFINES _CRT_SECURE_NO_WARNINGS
        WARN)
ls_test(gpu_hang_watch OPTIMIZE SOURCES gpu_hang_watch.cpp CUTS gpu_hang_watch NO_DOCTEST NEEDS unix LABELS alone TIMEOUT 120)
ls_test(gpu_wait_stats SOURCES gpu_wait_stats.cpp CUTS gpu_wait_macros INCLUDES "${REPO}/gpu/vk" FLAGS -O2 WARN)
# RX_VK_OCC_LIST: a stopped queue's occlusion reports from a list made at the submit; its lists' growth refused
ls_test(occ_report_list SOURCES occ_report_list.cpp NO_DOCTEST CUTS occ_payload occ_event occ_ahead occ_bh occ_queues occ_run_head
        occ_run_stop occ_submit occ_submit_async occ_job_submit DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -O2 -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(occ_report_list_refused SOURCES occ_report_list.cpp NO_DOCTEST CUTS occ_payload occ_event occ_ahead_refused occ_bh_plain occ_queues
        occ_run_head occ_run_stop_plain occ_submit occ_submit_async occ_job_submit DEFINES OCC_REFUSED _CRT_SECURE_NO_WARNINGS
        FLAGS -O2 -Wno-unused-parameter -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(hold_gpu SOURCES hold_gpu.cpp WARN)
ls_test(replay_copies SOURCES replay_copies.cpp CUTS occ_payload FLAGS -O1 WARN)
# (batch 19-20: the replay's own writes of guest memory in command order)
ls_test(replay_write_order SOURCES replay_write_order.cpp NEEDS vulkan_headers FLAGS -O1 -Wno-missing-field-initializers
        CUTS dw_buffer_ref memory_guest_pool wo_pool_piece inline_write wo_fill occ_payload wo_clear)
# (batch 17-18: RX_VK_READBACK_LATE's rules)
ls_test(readback_late SOURCES readback_late.cpp NO_DOCTEST CUTS readback_late_wanted WARN)
# (batch 15-16: RX_VK_PART_PLAN's walk)
ls_test(part_plan SOURCES part_plan.cpp CUTS part_max_parts part_occ_run part_occ_report part_payload part_occ_struct part_walk
        INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wall -Wno-unused-function -Wno-unused-variable TIMEOUT 300)
# (batch 21-22: the same binding kept, a split submission's uniform updates and plain-draw ends, Skip Upscaler Wait, slow
# frames logged, the status line)
ls_test(same_bind SOURCES same_bind.cpp CUTS same_bind WARN)
ls_test(split_ub_flush SOURCES split_ub_flush.cpp CUTS split_ub_decision NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk")
ls_test(skip_tail_wait SOURCES skip_tail_wait.cpp NO_DOCTEST CUTS skip_tail_before_draw skip_tail_note skip_tail_on skip_tail_wait
        FLAGS -O1 -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter WARN)
ls_test(batch_inflight SOURCES batch_inflight.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(slow_frame_limit SOURCES slow_frame_limit.cpp NO_DOCTEST CUTS slow_frame_log WARN)
ls_test(status_line SOURCES status_line.cpp WARN)
# (batch 25-26: a submission in parts maps to its last part, #997; real occlusion counts and their switch)
ls_test(value_rec_last_part SOURCES value_rec_last_part.cpp CUTS value_rec_map WARN)
# (the render thread's fences per queue: RX_VK_ASYNC_QUEUE_FENCES)
ls_test(queue_fences SOURCES queue_fences.cpp CUTS value_rec_map async_wait_whole async_queue_flush_for async_wait_rec_seq async_fence_wait async_fence_q WARN)
ls_test(occlusion_ring SOURCES occlusion_ring.cpp CUTS occ_ring occ_guard occ_batch
        FLAGS -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable WARN)
ls_test(occlusion_switch SOURCES occlusion_switch.cpp NO_DOCTEST CUTS occ_gate occ_switch
        FLAGS -Wno-unused-parameter -Wno-unused-function -Wno-unused-variable WARN)
# (left-2: a submit refused for want of memory made again, #1879; -3 after a GPU reset a lost device)
ls_test(submit_retry SOURCES submit_retry.cpp NO_DOCTEST CUTS submit_or_retry WARN
        FLAGS -Wno-missing-field-initializers -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable)
ls_test(timeline_modes SOURCES timeline_modes.cpp CUTS tm_do_submit tm_direct_present tm_ordered_submit tm_ordered_present tm_enqueue FLAGS -O2)
# (left-2: the replay bench's self-test; the bench itself is run by hand, scripts/replay_bench.py)
ls_test(replay_bench SOURCES replay_bench_selftest.cpp "${REPO}/host/nvn_layout.c" CUTS replay_bench_tool vkx_lists NO_DOCTEST
        ARGS --selftest NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" LIBS ${CMAKE_DL_LIBS} TIMEOUT 120
        FLAGS -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter)
# (batch 23-24: RX_VK_SYNC_WATCH_EVENT's watch, one process a case, and its switch's read)
ls_test(sync_watch_event SOURCES sync_watch_event.cpp CUTS swe_kick swe_fns swe_signal NO_DOCTEST INCLUDES "${REPO}/gpu/vk"
        FLAGS -O1 -fwrapv -Wno-unused-function WARN TIMEOUT 300)
ls_test(sync_watch_switch SOURCES sync_watch_switch.cpp CUTS swe_switch NO_DOCTEST)
ls_test(queue_hold_watch SOURCES queue_hold_watch.cpp CUTS qhw_queue_mutex qhw_watch FLAGS -Wall -Wextra -Wno-unused-parameter
        -Wno-unused-function)
