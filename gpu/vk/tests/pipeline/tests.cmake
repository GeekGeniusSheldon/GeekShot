# The pipeline code's checks (tests/README.md): building the renderer's own pipelines and waiting for the start's builds.
ls_test(bounded_wait SOURCES bounded_wait.cpp WARN)
ls_test(builtin_compute SOURCES builtin_compute.cpp CUTS pipe_builtin_compute pipe_texture_compute NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers -Wno-unused-parameter WARN)
ls_test(fallback_pipeline_state SOURCES fallback_pipeline_state.cpp CUTS pstate_targets pstate_build pstate_bound_parts
        pstate_cmd_bound pstate_kept_vertex pstate_bind_pipeline pstate_bind_vertices NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-missing-field-initializers WARN)
ls_test(pipeline_cold_cache_check SOURCES cold_cache_check.cpp CUTS notes_lost_by_driver cold_check_cache
        FLAGS -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter WARN)
# The drivers' own shader caches as the environment chooses them; the programs the driver faulted on kept out of it
ls_test(driver_cache_env SOURCES driver_cache_env.cpp NO_DOCTEST WARN)
ls_test(driver_cache_env_source SOURCES driver_cache_env_source.cpp)
ls_test(driver_faults SOURCES driver_faults.cpp WARN)
# The pipeline notes and module identifiers kept between runs: their packed records, layout stamp, one walk a start
ls_test(note_pack SOURCES note_pack.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(notes_format SOURCES notes_format.cpp)
ls_test(note_refs_once SOURCES note_refs_once.cpp CUTS note_refs_types note_refs_targets note_refs_walk note_refs_start
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-unused-function -Wno-unused-variable WARN)
ls_test(module_ids SOURCES module_ids.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN)
# (batch 11: Intel's Windows compiler gate, its rows, the guards around the compiler and the quick compute builds)
ls_test(intel_gate SOURCES intel_gate.cpp NO_DOCTEST CUTS intel_gate intel_rows intel_cached FLAGS -Wno-unused-function)
ls_test(gpl_libraries SOURCES gpl_libraries.cpp CUTS gpl_cold FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wall -Wextra)
ls_test(gpl_libraries_off SOURCES gpl_libraries.cpp CUTS gpl_cold_off DEFINES GPL_OFF
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wall -Wextra)
ls_test(jobs SOURCES jobs.cpp NO_DOCTEST CUTS jobs_queue jobs_recover_mesh jobs_recover_translate jobs_recover_graphics
        jobs_recover_fallback jobs_recover_fallback_late jobs_recover_compute FLAGS -Wno-unused-function -Wno-unused-parameter
        TIMEOUT 120)
ls_test(fault_guard_linux SOURCES fault_guard_linux.cpp NO_DOCTEST CUTS fault_guard_linux NEEDS linux)
ls_test(load_default SOURCES load_default.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(load_wait_pressure SOURCES load_wait_pressure.cpp NO_DOCTEST CUTS load_wait_note DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(masked_clear_failure OPTIMIZE SOURCES masked_clear_failure.cpp)
ls_test(load_marker_small_ram SOURCES load_marker_small_ram.cpp NO_DOCTEST CUTS load_marker_decide INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function DEFINES _CRT_SECURE_NO_WARNINGS WARN)
# (batch 15-16: the pipeline cache's file, header, fetch lock, stamps, saves and loads; the start's preparation)
ls_test(pcache_header_read SOURCES pcache_header_read.cpp CUTS pcache_file_read NEEDS vulkan_headers DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(pcache_fetch_lock SOURCES pcache_fetch_lock.cpp NO_DOCTEST CUTS pcache_fetch_lock pcache_own_save FLAGS -O1 TIMEOUT 120)
ls_test(pcache_load SOURCES pcache_load.cpp NO_DOCTEST CUTS pcache_ram_total_mb pcache_load_off INCLUDES "${REPO}/gpu/vk"
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 120)
ls_test(pipelines_outlive_cache_format SOURCES pipelines_outlive_cache_format.cpp NO_DOCTEST
        CUTS outlive_format outlive_progcache outlive_notes outlive_open outlive_note_key INCLUDES "${REPO}/gpu/vk"
        DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -Wno-unused-function WARN TIMEOUT 120)
ls_test(pcache_stamp SOURCES pcache_stamp.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(pipeline_cache_file SOURCES pipeline_cache_file.cpp CUTS pcf_header FLAGS -O2 WARN)
ls_test(pipeline_cache_io_fault SOURCES pipeline_cache_io_fault.cpp INCLUDES "${REPO}/gpu/vk" FLAGS -O2 WARN)
ls_test(pipeline_cache_save SOURCES pipeline_cache_save.cpp NO_DOCTEST CUTS pcache_save_claim INCLUDES "${REPO}/gpu/vk"
        DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -O1 WARN TIMEOUT 180)
ls_test(pipeline_play_cache SOURCES pipeline_play_cache.cpp NO_DOCTEST CUTS play_fetch_lock play_cache pcache_save play_init play_saved_now
        INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -O1 WARN TIMEOUT 300)
ls_test(pipeline_share OPTIMIZE SOURCES pipeline_share.cpp WARN)
ls_test(pipeline_key_values SOURCES pipeline_key_values.cpp CUTS key_targets key_draw NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(pipeline_state_counts SOURCES pipeline_state_counts.cpp CUTS state_counts_targets_ok state_recs state_list_read DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -Wno-unused-function -Wno-unused-parameter WARN)
ls_test(pipelines_drawn SOURCES pipelines_drawn.cpp NO_DOCTEST CUTS drawn_record DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -O1 WARN TIMEOUT 120)
ls_test(pipeline_state_portable SOURCES pipeline_state_portable.cpp CUTS portable_astc portable_r5g5 portable_formats portable_scene_view
        portable_texture portable_answers portable_generated portable_shaders key_targets portable_types portable_topology state_targets_ok
        state_recs portable_states state_list_read NEEDS vulkan_headers DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -Wno-unused-function WARN)
# (batch 17-18: quick pipelines for draws whose full build is not done)
ls_test(quick_pipelines SOURCES quick_pipelines.cpp NO_DOCTEST CUTS quick_pipe_entry quick_pipe_code WARN)
ls_test(pipeline_state_computes SOURCES pipeline_state_computes.cpp CUTS state_targets_ok computes_read state_recs computes_hash
        state_list_read computes_lists computes_mix computes_plan_struct computes_plan computes_record computes_arm_helpers computes_arm
        DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(pipeline_notes_open SOURCES pipeline_notes_open.cpp WARN)
ls_test(precompile_pipeline_cleanup SOURCES precompile_pipeline_cleanup.cpp NO_DOCTEST CUTS precompile_pipe_entry precompile_graphics FLAGS -O1 WARN TIMEOUT 120)
ls_test(precompile_save SOURCES precompile_save.cpp WARN)
ls_test(precompile_compute_guard SOURCES precompile_compute_guard.cpp NO_DOCTEST CUTS guard_wrapper computes_arm_helpers guard_arm NEEDS windows
        FLAGS -fms-extensions TIMEOUT 60)
ls_test(precompile_warm_computes SOURCES precompile_warm_computes.cpp CUTS computes_mix computes_plan_struct warm_coverage warm_built warm_pick
        mesh_uses_fallback warm_fallback_keys warm_fallback_stage
        FLAGS -Wno-unused-function WARN)
ls_test(predict_sources SOURCES predict_sources.cpp WARN)
ls_test(predict_types SOURCES predict_types.cpp CUTS predict_locations predict_types_fit predict_seen FLAGS -O1 WARN)
# (batch 22: the state lists' programs given back to the program cache once noted)
ls_test(state_list_give_back SOURCES state_list_give_back.cpp "${REPO}/third_party/zbic/zstd.c" NO_DOCTEST
        CUTS seed_types give_back_given give_back_disk_record give_back_reader give_back_answers give_back_cache give_back_decision
        INCLUDES "${REPO}/gpu/vk" "${REPO}/third_party/zbic" DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 120)
ls_test(state_list_part_record SOURCES state_list_part_record.cpp CUTS part_record_recs part_record_open INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable WARN)
ls_test(state_list_plain SOURCES state_list_plain.cpp)
ls_test(prepared_draw_variants SOURCES prepared_draw_variants.cpp CUTS prepared_draw_notes prepared_create_keys WARN)
# (batch 25-26: the undrawn pipelines let go; RX_VK_PIPE_FAST's L1 cache and key)
ls_test(undrawn_pipelines SOURCES undrawn_pipelines.cpp NO_DOCTEST CUTS undrawn_release FLAGS -O1 WARN)
ls_test(pipe_fast SOURCES pipe_fast.cpp CUTS pipe_fast_nvn_types pipe_fast_key pipe_fast_header NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" FLAGS -O2 -Wno-missing-field-initializers -Wno-unused-parameter -Wno-unused-variable
        -Wno-unused-but-set-variable WARN)
# (left-2: the save-load warm cache's pipeline lookup, play-cache start and index, the load marker's guard)
ls_test(saveload_warm_cache SOURCES saveload_warm_cache.cpp CUTS warm_graphics_pipeline warm_pipeline_cache_play warm_load_wait_note
        warm_programs_frames_note warm_programs_index INCLUDES "${REPO}/gpu/vk" WARN)
# (batch 27-28)
ls_test(warm_bounded SOURCES warm_bounded.cpp DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 120)
ls_test(warm_saves SOURCES warm_saves.cpp CUTS warm_save_due WARN)
