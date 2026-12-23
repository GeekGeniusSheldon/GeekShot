# The draw path's checks (tests/README.md): driver banks, bindings.
ls_test(dummy_views SOURCES dummy_views.cpp NO_DOCTEST CUTS draw_dummy_depth_guard draw_dummy_family_struct draw_dummies
        draw_ordinary_descriptor draw_table_descriptor NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter WARN)
# The bindings kept, the readiness decision, the statistics' keys, the stream's visibility
ls_test(draw_binds SOURCES draw_binds.cpp NEEDS vulkan_headers WARN)
ls_test(draw_side_effects SOURCES draw_side_effects.cpp NO_DOCTEST CUTS draw_writes_memory draw_readiness
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-unused-variable TIMEOUT 300)
ls_test(draw_stats_codes SOURCES draw_stats_codes.cpp CUTS stats_meta stats_query stats_code_keys WARN)
ls_test(draw_stream_visibility SOURCES draw_stream_visibility.cpp NO_DOCTEST CUTS dsv_sim_turf_sample dsv_recording_res
        dsv_stream dsv_flush dsv_begin dsv_submit NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-missing-field-initializers WARN TIMEOUT 300)
# (batch 11: the jitter tie bias: the rule and tie_bias_wanted; dynamic_state's bias over draws and frames)
ls_test(jitter_tie_bias SOURCES jitter_tie_bias.cpp NO_DOCTEST CUTS tie_fns NEEDS vulkan_headers FLAGS -Wno-unused-parameter WARN)
ls_test(jitter_tie_bias_replay SOURCES jitter_tie_bias.cpp NO_DOCTEST CUTS tie_camera tie_camera_fsr3 tie_fns_replay tie_dyn_types
        tie_state_head tie_state_tail DEFINES TIE_REPLAY NEEDS vulkan_headers
        FLAGS -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function WARN)
ls_test(sun_jitter_bias SOURCES sun_jitter_bias.cpp NO_DOCTEST CUTS sun_fns tie_dyn_types sun_state_head sun_gen_hit sun_state_tail
        NEEDS vulkan_headers FLAGS -Wno-unused-variable -Wno-unused-parameter -Wno-unused-function WARN)
ls_test(mask_history_retire SOURCES mask_history_retire.cpp CUTS mask_retire)
ls_test(mesh_args_cleanup SOURCES mesh_args_cleanup.cpp NO_DOCTEST CUTS mesh_args FLAGS -O0 WARN)
ls_test(history_guard SOURCES history_guard.cpp CUTS history_guard FLAGS -Wall -Wextra)
# (batch 15-16: the pass start's and the game's barriers, vk_work.h's counts; the pass hazard; the last picks' textures)
ls_test(pass_barrier SOURCES pass_barrier.cpp NO_DOCTEST CUTS pb_work pb_macros pb_barriers NEEDS vulkan_headers
        MUTANTS "the counts shared between threads" FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter -Wno-unused-function
        WARN TIMEOUT 120)
ls_test(pass_hazard SOURCES pass_hazard.cpp NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" WARN)
# (batch 19-20: a recording's streams and descriptor pools under failed allocations)
ls_test(recording_admission SOURCES recording_admission.cpp NO_DOCTEST NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -O1
        CUTS dsv_sim_turf_sample ra_recording_res ra_pool dsv_stream ra_bank_cache dsv_begin ra_bank_branch ra_descriptors)
# (batch 21: the same program, pipeline and dynamic state kept)
ls_test(same_draw SOURCES same_draw.cpp CUTS same_prog NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" WARN)
# (batch 25-26: vertex streams; RX_VK_CMD_FAST; RX_VK_DRAW_OVERHEAD_LEAN)
ls_test(vertex_bind SOURCES vertex_bind.cpp NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(cmd_fast SOURCES cmd_fast.cpp CUTS cmdfast_tpl cmdfast_push cmdfast_pass cmdfast_hazards NEEDS vulkan_headers
        DEFINES VK_NO_PROTOTYPES FLAGS -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter
        -Wno-missing-field-initializers -Wno-unknown-warning-option -Wno-unused-but-set-global WARN)
ls_test(draw_overhead_lean SOURCES draw_overhead_lean.cpp CUTS dol_header dol_pushed dol_words dol_push_words dol_bind
        NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -O2 -Wno-missing-field-initializers -Wno-unused-parameter
        -Wno-unused-but-set-variable -Wno-unused-function WARN)
ls_test(draw_pass_step SOURCES draw_pass_step.cpp CUTS draw_pass_keeps draw_pass_step NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(prog_memo_dyn_fast SOURCES prog_memo_dyn_fast.cpp CUTS pm_memo_body NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-missing-field-initializers -Wno-unused-function -Wno-unused-parameter WARN)
# (batch 23-24: the table tracker's limit; the file's thread_locals light)
ls_test(tls_objects OPTIMIZE SOURCES tls_objects.cpp)
ls_test(uint8_quads SOURCES uint8_quads.cpp CUTS uint8_quads u8_restart FLAGS -Wno-unused-variable)
# (RX_VK_CLEAR_LOAD_OP: full-rect clears wait for their pass and go out as its LOAD_OP_CLEAR)
ls_test(clear_load_op SOURCES clear_load_op.cpp CUTS clo_pending clo_pass_open clo_match clo_begin clo_pending_clears
        clo_after_draws clo_hazards clo_color clo_depth clo_end clo_flush clo_depth_loop clo_reader NEEDS vulkan_headers
        DEFINES VK_NO_PROTOTYPES FLAGS -Wno-unused-function -Wno-missing-field-initializers WARN)

foreach(mode IN ITEMS rebase bind)
  if(mode STREQUAL "bind")
    set(rebase_value 0)
  else()
    set(rebase_value 1)
  endif()
  ls_test(u8_draw_${mode} SOURCES u8_draw.cpp NO_DOCTEST CUTS u8_tail u8_helpers u8_count_zero ARGS ${mode} ENV RX_VK_INDEX_REBASE=${rebase_value}
          FLAGS -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter -Wno-unused-but-set-variable)
endforeach()
ls_test(u8_notes SOURCES u8_notes.cpp NO_DOCTEST CUTS u8_notes)
ls_test(u8_gpu_write SOURCES u8_gpu_write.cpp NO_DOCTEST CUTS u8_gpu_write)
ls_test(u8_live SOURCES u8_live.cpp NO_DOCTEST CUTS u8_live INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable)
ls_test(vrs_gameplay SOURCES vrs_gameplay.cpp CUTS vrs_state_struct vrs_gameplay_active vrs_note_upscale vrs_retired_and_memwrite vrs_adaptive_image_struct vrs_overlay_mask NEEDS vulkan_headers
        INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-unused-parameter -Wno-unused-variable WARN)
ls_test(vrs_adaptive SOURCES vrs_adaptive.cpp CUTS vrs_mask_math INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable WARN)
