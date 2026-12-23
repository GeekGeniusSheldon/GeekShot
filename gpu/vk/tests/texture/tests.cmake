# The texture code's checks (tests/README.md): ASTC decode and re-encode, BC scratches and copies, image creation.
set(texdecode_astc "${REPO}/gpu/vk/texdecode/astc.cpp")
ls_test(view_3d_flags SOURCES view_3d_flags.cpp CUTS tex_3d_view_flags WARN)
ls_test(astc_bc_policy SOURCES astc_bc_policy.cpp WARN)
ls_test(astc_opaque SOURCES astc_opaque.cpp ${texdecode_astc} INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(astc_cpu_860m SOURCES astc_cpu_860m.cpp CUTS policy_astc_on_cpu WARN)
ls_test(astc_cpu_call SOURCES astc_cpu_call.cpp ${texdecode_astc} CUTS tex_astc_nvn_srgb tex_astc_cpu_call
        INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(astc_error_log SOURCES astc_error_log.cpp CUTS tex_astc_error_log WARN)
ls_test(astc_kinds_file SOURCES astc_kinds_file.cpp WARN)
ls_test(astc_reuse SOURCES astc_reuse.cpp FLAGS -O1 WARN)
ls_test(tex_move SOURCES tex_move.cpp WARN)
ls_test(tex_move_renderer SOURCES tex_move_renderer.cpp CUTS tm_memory tm_written tm_texture tm_replay INCLUDES "${REPO}/gpu/vk" FLAGS -O1)
ls_test(astc_decoder_gpu SOURCES astc_decoder_gpu.cpp ${texdecode_astc} "${REPO}/gpu/vk/texdecode/block_linear.cpp" NO_DOCTEST
        NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" FLAGS -O2 -Wno-missing-field-initializers WARN
        ARGS "${CMAKE_CURRENT_LIST_DIR}/texdecode_astc_vectors.vec" --cpu-only TIMEOUT 120)
if(UNIX)
  if(TARGET renderer.astc_decoder_gpu)
    target_link_libraries(renderer.astc_decoder_gpu PRIVATE ${CMAKE_DL_LIBS})
  endif()
endif()
ls_test(astc_upload_chunking SOURCES astc_upload_chunking.cpp NO_DOCTEST NEEDS vulkan_headers
        CUTS tex_staging_struct tex_astc_push tex_bc_push tex_upload_state tex_upload_hooks tex_chunk_helpers tex_bc_layers
             tex_bc_encode tex_level_geo_struct tex_level_geo tex_overlaps tex_astc_nvn_srgb_chunk tex_upload_astc_gpu
        FLAGS -Wno-missing-field-initializers WARN TIMEOUT 120)
ls_test(bc_layers SOURCES bc_layers.cpp NO_DOCTEST CUTS tex_bc_layers WARN)
ls_test(bc_scratch_batches SOURCES bc_scratch_batches.cpp CUTS tex_copy_into_bc tex_upload_run WARN)
ls_test(bc_small_scratch SOURCES bc_small_scratch.cpp NO_DOCTEST CUTS tex_bc_small_layers WARN)
ls_test(bc_copy_layer_pitch SOURCES bc_copy_layer_pitch.cpp CUTS tex_bc_push tex_bc_encode_into NEEDS vulkan_headers
        FLAGS -Wno-missing-field-initializers -Wno-unused-parameter WARN)
ls_test(bc_storage_views SOURCES bc_storage_views.cpp CUTS tex_bc_view_flags tex_bc_view_helpers NEEDS windows vulkan_headers
        LABELS gpu)
ls_test(evict_reason SOURCES evict_reason.cpp WARN)
ls_test(evict_retire SOURCES evict_retire.cpp WARN)
# (batch 04: block-compressed textures over render targets' storage, cube compatibility)
ls_test(compressed_over_rt SOURCES compressed_over_rt.cpp CUTS tex_compressed_decision FLAGS -Wno-unused-function WARN)
ls_test(gpu_owned_since SOURCES gpu_owned_since.cpp CUTS tex_gpu_owned_since WARN)
ls_test(cube_compat SOURCES cube_compat.cpp WARN)
ls_test(dead_targets_sweep SOURCES dead_targets_sweep.cpp FLAGS -O2)
# Textures the GPU drew: written back into guest memory (drawn_writeback.h), their page map in a virtual pool
ls_test(drawn_writeback SOURCES drawn_writeback.cpp NO_DOCTEST WARN)
ls_test(drawn_page_map OPTIMIZE SOURCES drawn_page_map.cpp NO_DOCTEST CUTS dpm_mix dpm_dirty dpm_declaration dpm_written dpm_released
        dpm_seed dpm_since dpm_check dpm_live INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS WARN)
# A texture the GPU only cleared (the font cache): the CPU's pages survive a failed upload
ls_test(cleared_upload_retry SOURCES cleared_upload_retry.cpp CUTS cleared_touch INCLUDES "${REPO}/gpu/vk" WARN)
# (batch 11: how long an unused texture the GPU drew is kept)
ls_test(keep_rendered SOURCES keep_rendered.cpp WARN)
ls_test(guest_holes SOURCES guest_holes.cpp WARN)
ls_test(upload_all_zero SOURCES upload_all_zero.cpp NO_DOCTEST CUTS upload_all_zero INCLUDES "${REPO}/gpu/vk" LIBS -rdynamic dl
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wno-unused-parameter -Wno-unused-function NEEDS linux WARN)
ls_test(image_view_retry SOURCES image_view_retry.cpp NO_DOCTEST CUTS view_retry_texture view_retry_unswizzle NEEDS vulkan_headers unix
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wno-missing-field-initializers WARN TIMEOUT 300)
ls_test(astc_texture_count SOURCES astc_texture_count.cpp CUTS astc_count_units astc_count_estimate astc_count_create FLAGS -O0 -Wno-unused-parameter -Wno-unused-variable)
ls_test(low_vram_texture_mips SOURCES low_vram_texture_mips.cpp NO_DOCTEST CUTS tex_mip_trim tex_mip_policy tex_mip_helpers
        tex_memory_tier NEEDS vulkan_headers FLAGS -O2 TIMEOUT 120)
# (batch 19-20: a registration kept from before the renderer started is read from the host's copy, issue 1117)
ls_test(registration_host_copies SOURCES registration_host_copies.cpp CUTS rhc_hos_defs rhc_native_defs rhc_gpu_guest rhc_descriptor_ok
        FLAGS -O1 WARN)
# (batch 21-22: SIEVE eviction and size classes; the staging arenas kept through a load's burst, and made small when 16 MB fails)
ls_test(sieve_and_size_class SOURCES sieve_and_size_class.cpp WARN)
ls_test(staging_burst SOURCES staging_burst.cpp NO_DOCTEST CUTS burst_arenas burst_staging burst_give_back NEEDS vulkan_headers
        FLAGS -O1 -Wno-missing-field-initializers WARN)
# (batch 23-24: texdecode's ASTC decoder against astcenc, the block-linear swizzle)
ls_test(texdecode SOURCES texdecode.cpp ${texdecode_astc} "${REPO}/gpu/vk/texdecode/block_linear.cpp" INCLUDES "${REPO}/gpu/vk"
        FLAGS -O2 WARN TIMEOUT 300)
ls_test(tex_btree_get_fast SOURCES tex_btree_get_fast.cpp CUTS tex_btree_header INCLUDES "${REPO}/gpu/vk"
        FLAGS -O2 -Wno-unused-variable -Wno-unused-but-set-variable WARN TIMEOUT 120)
ls_test(texture_tile_upload SOURCES texture_tile_upload.cpp "${REPO}/gpu/vk/texdecode/block_linear.cpp" CUTS tex_unswizzle_upload
        INCLUDES "${REPO}/gpu/vk" FLAGS -O2 WARN)
ls_test(texture_budget SOURCES texture_budget.cpp WARN)
ls_test(texture_ahead SOURCES texture_ahead.cpp WARN)
ls_test(kinds_ahead SOURCES kinds_ahead.cpp WARN)
ls_test(texture_stream_queue SOURCES texture_stream_queue.cpp WARN)
ls_test(texture_pack SOURCES texture_pack.cpp FLAGS -O1 WARN)
ls_test(texture_pack_lifetime SOURCES texture_pack_lifetime.cpp CUTS tp_lifetime tp_swap INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wno-unused-function WARN)
ls_test(texture_staging_publication SOURCES texture_staging_publication.cpp CUTS tsp_staging tsp_flush tsp_astc_gather tsp_cpu_slice
        NO_DOCTEST NEEDS vulkan_headers FLAGS -O1 -Wno-missing-field-initializers)
ls_test(texel_buffer_ownership SOURCES texel_buffer_ownership.cpp CUTS tbo_dead_import tbo_span_piece tbo_span_ref tbo_span_layout tbo_state tbo_texture_fns tbo_memory_fns tbo_texel tbo_view tbo_reapers NO_DOCTEST
        NEEDS vulkan_headers LIBS ls_recompiler_ir INCLUDES "${REPO}/gpu/vk" $<$<NOT:$<PLATFORM_ID:Windows>>:${REPO}/host/posix>
        FLAGS -O1 "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" -Wno-missing-field-initializers WARN)   # (texel_codec.h: the recompiler's headers)
ls_test(texture_size_ok SOURCES texture_size_ok.cpp CUTS tex_size_ok WARN)
# (batch 27-28)
ls_test(vram_compact SOURCES vram_compact.cpp WARN)
ls_test(clear_mip SOURCES clear_mip.cpp CUTS tex_view_levels tex_copy_block_attachment xfer_sub xfer_clear NEEDS vulkan_headers FLAGS -O1 -Wno-missing-field-initializers)
ls_test(copy_span SOURCES copy_span.cpp CUTS xfer_sub xfer_copy_layout NEEDS vulkan_headers FLAGS -O1 WARN)
ls_test(wrote_regions OPTIMIZE SOURCES wrote_regions.cpp NO_DOCTEST WARN)
ls_test(widen_alpha SOURCES widen_alpha.cpp CUTS tex_widen NEEDS vulkan_headers FLAGS -O1 WARN)
# (batch 35-36: the renderer's CPU texture decoder for the game side's upscale recipes)
ls_test(texture_decode SOURCES texture_decode.cpp "${REPO}/gpu/vk/texture_decode.cpp" "${REPO}/gpu/vk/texdecode/block_linear.cpp" ${texdecode_astc}
        INCLUDES "${REPO}/gpu/vk" "${REPO}/host/posix" NO_DOCTEST FLAGS -std=c++20 -O1 WARN)
# (batch 37: block-compressed sizes padded to halve evenly)
ls_test(bc_levels SOURCES bc_levels.cpp WARN)
# The device checks (LS_GPU=1): the copy layout and the ASTC decoder on a GPU
ls_test(copy_span_gpu SOURCES copy_span_gpu.cpp NO_DOCTEST CUTS xfer_sub xfer_copy_layout NEEDS vulkan_headers LIBS ${CMAKE_DL_LIBS}
        FLAGS -O1 -Wno-missing-field-initializers WARN LABELS gpu TIMEOUT 20)
ls_test(astc_decoder_gpu_device SOURCES astc_decoder_gpu.cpp ${texdecode_astc} "${REPO}/gpu/vk/texdecode/block_linear.cpp" NO_DOCTEST
        NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk" LIBS ${CMAKE_DL_LIBS} FLAGS -O2 -Wno-missing-field-initializers WARN
        ARGS "${CMAKE_CURRENT_LIST_DIR}/texdecode_astc_vectors.vec" --gpu LABELS gpu TIMEOUT 300)
ls_test(gpu_upload_rows SOURCES gpu_upload_rows.cpp CUTS gpu_upload_rows gpu_upload_limit WARN)
