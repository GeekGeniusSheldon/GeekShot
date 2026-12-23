# The renderer's upscale shaders (tests/README.md).
ls_test(fixed_share_upscale SOURCES fixed_share_upscale.cpp NEEDS glslang spirv_val)
ls_test(fsr3_drs_resize SOURCES fsr3_drs_resize.cpp CUTS fsr3_drs_pipeline fsr3_drs_image fsr3_drs_constants fsr3_drs_spd_constants
        fsr3_drs_resource fsr3_drs_state fsr3_drs_prepare fsr3_drs_upscale NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers WARN)
ls_test(drs SOURCES drs.cpp WARN)
ls_test(fsr3_math SOURCES fsr3_math.cpp WARN)
ls_test(fsr3_release_frees SOURCES fsr3_release_frees.cpp CUTS fsr3_drs_pipeline fsr3_drs_image fsr3_drs_state fsr3_release_helpers
        fsr3_release_fn NEEDS vulkan_headers FLAGS -Wno-unused-function WARN)
ls_test(fsr3_image_retirement SOURCES fsr_image_retirement.cpp NO_DOCTEST
        CUTS fsr_ret_replay dsv_submit fsr_ret_finish fsr3_drs_image fsr3_ret_backend
        INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers unix FLAGS -Wno-missing-field-initializers WARN)
ls_test(fsr3fi_image_retirement SOURCES fsr_image_retirement.cpp NO_DOCTEST DEFINES FI
        CUTS fsr_ret_replay dsv_submit fsr_ret_finish fsr3fi_drs_image fsr3fi_ret_backend
        INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers unix FLAGS -Wno-missing-field-initializers WARN)
set(fsr_uo_cuts dsv_sim_turf_sample dsv_recording_res dw_buffer_ref fsr_uo_uniform_upload fsr_uo_stream dsv_begin fsr_uo_recording_wait
    fsr_uo_slot_begin fsr_uo_begin_recording)
set(fsr_uo_flags FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" "SHELL:-include \"${REPO}/gpu/vk/flat_map.h\""
    -Wno-missing-field-initializers -Wno-unused-variable)
ls_test(fsr3_uniform_ownership SOURCES fsr_uniform_ownership.cpp NO_DOCTEST
        CUTS ${fsr_uo_cuts} fsr3_uo_types fsr3_drs_image fsr3_uo_layout fsr3_uo_admission fsr3_uo_reserve fsr3_uo_upload fsr3_uo_cbs
        INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers unix ${fsr_uo_flags} WARN TIMEOUT 300)
ls_test(fsr3fi_uniform_ownership SOURCES fsr_uniform_ownership.cpp NO_DOCTEST DEFINES FI
        CUTS ${fsr_uo_cuts} fsr3fi_uo_types fsr3fi_uo_layout fsr3fi_uo_admission fsr3fi_uo_reserve fsr3fi_uo_upload
        INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers unix ${fsr_uo_flags} WARN TIMEOUT 300)
# The movie upscale: its policy at the dispatch, and its start-up dispatch under the queue's lock (#2913)
ls_test(movie_upscale_policy SOURCES movie_upscale_policy.cpp CUTS movie_upscale_call movie_upscale_slow WARN)
ls_test(movie_prewarm_lock SOURCES movie_prewarm_lock.cpp CUTS movie_queue_mutex movie_prewarm_dispatch NEEDS vulkan_headers
        FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter WARN)
# (batch 17-18: the reactive mask's policy, its wiring, and its shader's SPIR-V header)
ls_test(reactive_mask SOURCES reactive_mask.cpp WARN)
ls_test(reactive_mask_spv SOURCES reactive_mask.cpp DEFINES SPV NEEDS glslang)
# The MAKO Scaler (mako_scale.comp): upstream's maths for 0..1, bounded and scale-true in HDR; SPV: both formats compile
ls_test(mako SOURCES mako.cpp CUTS mako_fns mako_upstream FLAGS -O1 -Wall -Wextra -Wno-unused-function)
ls_test(mako_spv SOURCES mako.cpp DEFINES SPV NEEDS glslang)
# (batch 19-20: the RGBA16F scene's gates, engines, frame generation's camera and colour, the typed shaders; Off's stretch)
ls_test(rgba16f_scene SOURCES rgba16f_scene.cpp "${REPO}/gpu/vk/fsr4_models.cpp" INCLUDES "${REPO}/gpu/vk" DEFINES FSR4_MODELS_TEST
        CUTS rs_gates rs_fsr3_engine rs_camera rs_independent rs_fi_colour rs_fi_reset rs_fi_accepted rs_switch FLAGS -O2 TIMEOUT 120)
ls_test(rgba16f_scene_off SOURCES rgba16f_scene_off.cpp CUTS rs_off FLAGS -O1 -Wno-unused-function WARN)
# (batch 23-24: the gameplay TAAU stand-in: its keys and guards, one process a configuration; its typed dispatch)
ls_test(taau_stand_in SOURCES taau_stand_in.cpp CUTS taau_stand_in_fns NO_DOCTEST
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" WARN)
ls_test(taau_typed_dispatch SOURCES taau_typed_dispatch.cpp CUTS taau_typed_upscale NEEDS vulkan_headers FLAGS -O2)
ls_test(temporal_history SOURCES temporal_history.cpp CUTS th_chain_decision th_fsr_decision th_chain_sink th_fsr_sink th_dlss_sink
        th_fsr4_sink th_xess_sink FLAGS -O2 WARN)
ls_test(temporal_jitter SOURCES temporal_jitter.cpp CUTS tj_publish tj_reader tj_fsr tj_callback tj_host NO_DOCTEST
        FLAGS -O2 -Wno-missing-field-initializers WARN)
# (batch 25-26: the generic fallback, the window scaler, the mip LOD bias, the rows and the upscaler's checkpoints)
ls_test(upscale_fallback SOURCES upscale_fallback.cpp NO_DOCTEST CUTS upfb_rejected upfb_stub upfb_stub_key upfb_stub_if upfb_stub_finish
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wno-unused-function -Wno-unused-variable)
ls_test(upscale_independent SOURCES upscale_independent.cpp NO_DOCTEST CUTS upind_drop_pipe upind_scale_state upind_wide_sides
        upind_scale INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" WARN)
ls_test(upscale_stub_known SOURCES upscale_stub_known.cpp CUTS upsk_gameplay upsk_rejected NO_DOCTEST
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wno-unused-function -Wno-unused-parameter
        -Wno-unused-variable)
ls_test(upscale_lod_bias SOURCES upscale_lod_bias.cpp WARN)
ls_test(upscaler_rows SOURCES upscaler_rows.cpp)
ls_test(upscaler_rows_values SOURCES upscaler_rows_values.cpp NO_DOCTEST WARN)
ls_test(sharpen OPTIMIZE SOURCES sharpen.cpp NO_DOCTEST CUTS sharpen_fns sharpen_make FLAGS -Wall -Wextra -Wno-unused-function
        -Wno-unused-const-variable)
ls_test(sharpen_glsl SOURCES sharpen_spirv.cpp NEEDS glslang)
# (batch 27-28)
ls_test(xess_rules OPTIMIZE SOURCES xess_rules.cpp WARN)
# A made frame's image refused by the device (FSR 3.1 frame generation): the wait, the kept history, release
ls_test(fsr3fi_made_failure SOURCES fsr3fi_made_failure.cpp
        CUTS fsr3fi_mf_image fsr3fi_mf_state fsr3fi_mf_fns fsr3fi_mf_clamp NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers -Wno-unused-function WARN)

# Game's own upscaling path, and what the menu's hint reports of it (the key file and save/load paths of vk_shader.cpp, cut)
ls_test(game_upscale_policy SOURCES game_upscale_policy.cpp CUTS game_upscale_key_file game_upscale_translate_save game_upscale_seed_commit game_upscale_note_loaded WARN)
