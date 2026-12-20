# NVIDIA DLSS's checks (tests/README.md): its rules and math, the feature's making, DLSS FG and DLSS 5 (NR), each with no
# GPU, NGX or game.
ls_test(dlss_math SOURCES dlss_math.cpp WARN)
ls_test(dlss_math_c SOURCES dlss_math_c.c NO_DOCTEST WARN)
ls_test(dlss_actor SOURCES actor.cpp WARN)
ls_test(dlss_shader_headers SOURCES shader_headers.cpp NEEDS glslang)
ls_test(dlss_checks SOURCES dlss_checks.cpp WARN)
ls_test(dlss_feature_size SOURCES feature_size.cpp CUTS dlss_prepare dlss_async_evaluate dlss_release dlss_retry INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(dlss_native_transition SOURCES native_transition.cpp CUTS dlss_reuse temporal_dispatch WARN)
ls_test(dlss_game_aa SOURCES game_aa.cpp CUTS dlss_game_aa_left_out NO_DOCTEST)
ls_test(dlss_drawing SOURCES dlss_drawing.cpp CUTS dlss_drew)
ls_test(dlss_pre_bloom SOURCES pre_bloom.cpp WARN)
ls_test(dlss_prewarm SOURCES prewarm.cpp WARN)
ls_test(dlss_why SOURCES why.cpp CUTS dlss_why_enum dlss_ngx_init INCLUDES "${REPO}/gpu/vk" FLAGS -w)
# (#1449, the motion capture: a scrolled texture's step and push constants; the vertex stage's patch that captures its
# UVs; a flow-map water's phase step and push constants)
ls_test(dlss_capture_scroll SOURCES capture_scroll.cpp CUTS capture_scroll capture_scroll_step capture_scroll_push WARN)
ls_test(dlss_capture_xfb_patch SOURCES capture_xfb_patch.cpp CUTS capture_xfb_patch WARN)
ls_test(dlss_capture_flow SOURCES capture_flow.cpp CUTS capture_flow_phase_step capture_flow_push capture_flow_light_ready capture_taken_already capture_stale capture_corners capture_stages_unfit capture_device_fit WARN)
# (#1449, the simulated turf's motion: where a blade's corners are, run from the shader's own text; its push constants;
# which of a frame's draws are taken; the switch)
ls_test(dlss_turf SOURCES turf.cpp INCLUDES "${REPO}/gpu/vk" WARN)
# (#1449, the mesh capture: the arena's layout, the runs' parameters, the upscale's push constants)
ls_test(dlss_meshcap SOURCES meshcap.cpp INCLUDES "${REPO}/gpu/vk" WARN)
# DLSS Frame Generation (NGX)
ls_test(dlss_fg_exit SOURCES fg_exit.cpp CUTS fg_image fg_hint fg_struct fg_fgs fg_release fg_frames fg_idle fg_let_go fg_close
        fg_exit_temporal temporal_idle_start FLAGS -Wno-unused-parameter -Wno-unused-function WARN)
ls_test(dlss_fg_requirements_log SOURCES fg_requirements_log.cpp CUTS dlss_ngx_log dlss_fg_device_extensions FLAGS -w)
# DLSS 5 (NR)
ls_test(dlss_nr_settings SOURCES nr_settings.cpp WARN)
ls_test(dlss_nr_model SOURCES nr_model.cpp WARN)
ls_test(dlss_nr_actions SOURCES nr_actions.cpp CUTS nr_actions temporal_idle_start WARN)
ls_test(dlss_nr_lifecycle SOURCES nr_lifecycle.cpp CUTS nr_policy FLAGS -Wno-unused-parameter WARN)
ls_test(dlss_nr_runtime SOURCES nr_runtime.cpp CUTS dlss_runtime_dirs dlss_nr_runtime WARN)
ls_test(dlss_nr_fp16_files SOURCES nr_fp16_files.cpp CUTS dlss_runtime_dirs dlss_nr_fp16_runtime NEEDS windows WARN)
ls_test(dlss_nr_chain SOURCES nr_chain.cpp CUTS dlss_nr_chain)
ls_test(dlss_nr_composite_target SOURCES nr_composite_target.cpp CUTS nr_composite FLAGS -Wno-unused-function WARN)
ls_test(dlss_nr_composite_sampling SOURCES nr_composite_sampling.cpp CUTS nr_composite_sample_low nr_composite_debug
        FLAGS -Wno-unused-function WARN)
ls_test(dlss_nr_composite_blend SOURCES nr_composite_blend.cpp CUTS nr_composite_oklab nr_composite_compose
        FLAGS -Wno-unused-function WARN)
ls_test(dlss_nr_exit SOURCES nr_exit.cpp CUTS fg_exit_temporal temporal_idle_holding nr_exit_drop nr_exit_idle nr_exit_chain
        nr_close FLAGS -Wno-unused-parameter -Wno-unused-function WARN)
# (DLSS 5's forwarder, a library of its own as the builder links it: -O2, C, named for the model's check)
add_library(ls_dlss_nr_forwarder SHARED "${REPO}/gpu/vk/dlss_nr_forwarder.c")
set_target_properties(ls_dlss_nr_forwarder PROPERTIES PREFIX "" OUTPUT_NAME "longshot_nvngx.dll_nr.dll"
                      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
target_compile_options(ls_dlss_nr_forwarder PRIVATE -x c -O2 -g0 -Wall -Wextra -Werror)
set_property(GLOBAL APPEND PROPERTY LS_TARGETS_renderer ls_dlss_nr_forwarder)
ls_test(dlss_nr_forwarder_calls SOURCES nr_forwarder_calls.cpp FLAGS -O2 LIBS ${CMAKE_DL_LIBS}
        DEFINES "NR_FORWARDER=\"$<TARGET_FILE:ls_dlss_nr_forwarder>\"" WARN)
ls_test(dlss_nr_back_ends SOURCES nr_back_ends.cpp CUTS nr_direct nr_back_ends NEEDS windows
        DEFINES "NR_FORWARDER=\"$<TARGET_FILE:ls_dlss_nr_forwarder>\"" FLAGS -Wno-unused-function -Wno-unused-const-variable WARN)
ls_test(dlss_nr_forwarder_names SOURCES nr_forwarder_names.cpp)
ls_test(nr_metrics SOURCES nr_metrics.cpp CUTS nr_metrics_types nr_metrics_timer nr_metrics_span nr_metrics_fns nr_metrics_account
        WARN)
ls_test(hidden_mesh SOURCES hidden_mesh.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(hidden_mesh_skin SOURCES hidden_mesh_skin.cpp CUTS hm_skinned_draw hm_draw_args hm_skin_check hm_lean_gates hm_draw_part
        INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wall -Wextra)
# (batch 21: DLSS's runtimes in the player's own folder, confined or not)
ls_test(dlss_sandbox_user_folder SOURCES sandbox_user_folder.cpp CUTS dlss_runtime_dirs dlssg_runtime_folders)
# (batch 40: DLSS 5's activation policy, dlss_nr_support.h)
ls_test(dlss_nr_support SOURCES nr_support.cpp WARN)
