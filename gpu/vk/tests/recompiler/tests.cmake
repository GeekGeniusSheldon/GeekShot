# The shader recompiler's checks (tests/README.md).
set(eden_inc "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat")
ls_test(lower SOURCES lower.cpp NO_DOCTEST INCLUDES ${eden_inc} FLAGS -Wno-everything ARGS "${CMAKE_BINARY_DIR}")
ls_test(regmap_marker SOURCES regmap_marker.cpp NO_DOCTEST INCLUDES ${eden_inc} FLAGS -Wno-everything)
ls_test(ldsm_address SOURCES ldsm_address.cpp NO_DOCTEST INCLUDES ${eden_inc} FLAGS -Wno-everything)
ls_test(depth_sample_types SOURCES depth_sample_types.cpp LIBS ls_recompiler NEEDS spirv_headers spirv_val
        MUTANTS "not a depth sample")
set(eden_sirit_inc "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat")
ls_test(default_point_size SOURCES default_point_size.cpp CUTS eden_set_fixed_point_size vk_vertex_point_size_setup
        LIBS ls_sirit NEEDS spirv_headers spirv_val)
ls_test(draw_parameters SOURCES draw_parameters.cpp CUTS eden_draw_parameters LIBS ls_sirit NEEDS spirv_headers spirv_val)
ls_test(coop_spirv SOURCES coop_spirv.cpp CUTS coop_test_shader eden_coop_setup LIBS ls_sirit NEEDS spirv_headers spirv_val)
ls_test(cas_loop_ceiling SOURCES cas_loop_ceiling.cpp CUTS cas_loop_max_tries)
ls_test(float_add_subgroup SOURCES float_add_subgroup.cpp CUTS fadd_cas fadd_storage fadd_atomic LIBS ls_sirit
        INCLUDES ${eden_sirit_inc} NEEDS spirv_headers spirv_val)
ls_test(guest_page_fast32 SOURCES guest_page_fast32.cpp CUTS gp_constants gp_psb_load gp_lookups gp_word_load gp_page_load LIBS ls_sirit
        INCLUDES "${REPO}/gpu/vk/eden/shader_recompiler/backend/spirv" "${REPO}/gpu/vk" NEEDS spirv_headers spirv_val unix
        FLAGS -O2 TIMEOUT 300)
# The Ampere -> Maxwell lowering (header only: lower_to_maxwell.h), one check per instruction form
foreach(t atomg_cas cs2r_depbar end_at_closing_branch immediate_not_register imnmx_wide_immediate isberd_output
          ldg_uniform_order lds_after_sts lea_hi_constant mufu_uniform_modifiers r2ur_one_register suld_1d tld_ms)
  ls_test(lower_${t} SOURCES lower_${t}.cpp INCLUDES ${eden_inc} FLAGS -w)
endforeach()
# Source-text checks: an order, a count or a function's scope a wiring.toml rule cannot say
foreach(t mesh_fallback mesh_stage_buffer_zero rt_mesh_fit)
  ls_test(${t} SOURCES ${t}.cpp)
endforeach()
ls_test(mesh_point_topology SOURCES mesh_point_topology.cpp CUTS mesh_registers_topology mesh_info_corners)
ls_test(mesh_fallback_shared_warp SOURCES mesh_fallback_shared_warp.cpp CUTS shared_warp_wanted)
# Cuts of the back end built against Sirit
ls_test(mesh_fallback_strict_fmul SOURCES mesh_fallback_strict_fmul.cpp CUTS strict_fmul LIBS ls_sirit NEEDS spirv_headers)
ls_test(mesh_first_types SOURCES mesh_first_types.cpp CUTS mesh_first_setup LIBS ls_sirit NEEDS spirv_headers)
ls_test(mesh_unreachable_outputs SOURCES mesh_unreachable_outputs.cpp CUTS mesh_unreachable_case mesh_patch_instructions
        LIBS ls_sirit NEEDS spirv_headers spirv_val)
ls_test(native_float_atomic_add SOURCES native_float_atomic_add.cpp CUTS fadd_cas fadd_storage fadd_atomic LIBS ls_sirit
        INCLUDES ${eden_sirit_inc} NEEDS spirv_headers spirv_val)
ls_test(native_fadd_wanted SOURCES native_fadd_wanted.cpp CUTS native_fadd_wanted INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers WARN)
# The real texture pass and back end
ls_test(image_arrays SOURCES image_arrays.cpp LIBS ls_recompiler NEEDS spirv_headers spirv_val linux)
ls_test(mesh_fallback_layout SOURCES mesh_fallback_layout.cpp LIBS ls_recompiler INCLUDES "${REPO}/gpu/vk"
        NEEDS spirv_headers spirv_val linux DEFINES NDEBUG TIMEOUT 300)
ls_test(mesh_fallback_layout_model SOURCES mesh_fallback_layout_model.cpp NO_DOCTEST LIBS ls_recompiler_ir
        INCLUDES "${REPO}/gpu/vk" NEEDS spirv_headers DEFINES NDEBUG FLAGS -O2)
# The software matrix multiplies (mma_software.h, vk_coopmat.cpp's self-test)
ls_test(mma_software_model SOURCES mma_software_model.cpp CUTS mma_test_lanes mma_test_input mma_words_compare)
ls_test(mma_software_switch SOURCES mma_software_switch.cpp CUTS mma_switches)
# (a spirv-val older than SPIRV-Tools 2025.4 can't validate OpFDot2MixAcc32VALVE: the check says NOTE: and validates the
# dot products as FMA pairs; everything else is still checked)
ls_test(mma_software_spirv SOURCES mma_software_spirv.cpp CUTS mma_test_shaders mma_define_function LIBS ls_sirit
        INCLUDES ${eden_sirit_inc} NEEDS spirv_headers spirv_val TIMEOUT 300)
# (the mods' CURVE program hooks' pass on synthetic IR, interpreted; its wiring in vk_shader.cpp is the renderer's)
ls_test(curve_pass SOURCES curve_pass.cpp LIBS ls_recompiler_ir NEEDS spirv_headers)
# Texture handles and the storage buffer pass's base search, cut over stand-in IRs (texture_pass.cpp, the global memory pass)
ls_test(shifted_texture_handle SOURCES shifted_texture_handle.cpp CUTS sth_handle_structs sth_texture_descriptor
        sth_texture_buffer_descriptor sth_get_handle_cached sth_get_handle sth_descriptor_handle sth_handle_of
        sth_decoder_declaration sth_decoder_shift sth_track sth_texture_descriptor_add sth_buffer_descriptor_add FLAGS -w)
ls_test(storage_buffer_track SOURCES storage_buffer_track.cpp CUTS sbt_bfs sbt_storage_buffer_addr sbt_bias sbt_meets_bias
        sbt_track INCLUDES "${REPO}/gpu/compat" FLAGS -w)
# The real texture pass and back end on synthetic IR
ls_test(texture_phi_dominance SOURCES texture_phi_dominance.cpp LIBS ls_recompiler NEEDS spirv_headers spirv_val)
ls_test(unsigned_image_types SOURCES unsigned_image_types.cpp LIBS ls_recompiler NEEDS spirv_headers spirv_val)
# Sirit, and back end pieces built against it
ls_test(sirit_sparse_read SOURCES sirit_sparse_read.cpp LIBS ls_sirit NEEDS spirv_headers)
ls_test(spirv_struct_identity SOURCES spirv_struct_identity.cpp LIBS ls_sirit NEEDS spirv_headers spirv_val)
ls_test(vendor_translation SOURCES vendor_translation.cpp CUTS vt_is_nan vt_fetch_in_bounds vt_gather_offset LIBS ls_sirit
        NEEDS spirv_headers spirv_val)
# The 16x16x16 cooperative matrix multiply (mma_layout.h mma_wmma16): wired and its tiles' maths; valid SPIR-V; the planner
ls_test(wmma16 SOURCES wmma16.cpp)
ls_test(wmma16_spirv_val SOURCES wmma16_spirv_val.cpp CUTS wmma16_functions LIBS ls_sirit INCLUDES "${REPO}/gpu/vk/eden"
        NEEDS spirv_headers spirv_val)
ls_test(wmma16_zero_c_kchain SOURCES wmma16_zero_c_kchain.cpp CUTS wmma16_functions LIBS ls_sirit INCLUDES "${REPO}/gpu/vk/eden"
        NEEDS spirv_headers)
# The SPIR-V fixtures (spirv_fixture.h): their own cases, then spirv-val on every module they emit
ls_test(native_suatom OPTIMIZE SOURCES native_suatom.cpp LIBS ls_recompiler_maxwell DEFINES NDEBUG NEEDS spirv_headers spirv_val linux)
ls_test(f2i_immediate SOURCES f2i_immediate.cpp LIBS ls_recompiler_maxwell DEFINES NDEBUG NEEDS spirv_headers spirv_val linux)
ls_test(global_load_16 SOURCES global_load_16.cpp LIBS ls_recompiler DEFINES NDEBUG NEEDS spirv_headers spirv_val linux)
ls_test(global_load_16_cas SOURCES global_load_16.cpp LIBS ls_recompiler DEFINES NDEBUG LS_CAS_LOOPS ENV RX_VK_FOLLOW_STORES=1
        NEEDS spirv_headers spirv_val linux)
# The mesh fallback's attribute pool in the records buffer, and the global loads through the guest page table
ls_test(mesh_fallback_global_attrs SOURCES mesh_fallback_global_attrs.cpp CUTS mesh_pages_wanted)
ls_test(mesh_fallback_pages SOURCES mesh_fallback_pages.cpp CUTS mesh_pages_wanted table_loads_wanted define_load_inline)
# (batch 11: the Lens of Truth eye pass; DEPBAR's and the renaming markers' lowering)
ls_test(lens_eye SOURCES lens_eye.cpp NO_DOCTEST LIBS ls_recompiler_ir NEEDS spirv_headers)
ls_test(lower_depbar SOURCES lower_depbar.cpp NO_DOCTEST INCLUDES ${eden_inc} FLAGS -Wno-everything)
ls_test(lower_register_markers SOURCES lower_register_markers.cpp NO_DOCTEST INCLUDES ${eden_inc} FLAGS -Wno-everything)
ls_test(water_volume SOURCES water_volume.cpp CUTS water_volume_setup LIBS ls_recompiler_ir NEEDS spirv_headers)
