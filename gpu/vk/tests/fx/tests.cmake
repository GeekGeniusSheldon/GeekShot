# The script mods' screen effects in the renderer (tests/README.md; docs/modding/gfx.md).
ls_test(fx_template SOURCES fx_template.cpp fx_spirv_c.c)
ls_test(fx_template_glsl SOURCES fx_template.cpp fx_spirv_c.c DEFINES FX_GLSL NEEDS glslang)
ls_test(fx_list SOURCES fx_list.cpp INCLUDES "${REPO}/gpu/vk")
ls_test(fx_headers SOURCES fx_headers.cpp NEEDS glslang)
ls_test(crt_raster SOURCES crt_raster.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(fx_depth SOURCES fx_depth.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(fx_rgb9e5 SOURCES fx_rgb9e5.cpp CUTS fx_e5_effects fx_e5_texture fx_e5_load fx_e5_store FLAGS -Wall -Wextra)
ls_test(fx_rgb9e5_swap SOURCES fx_rgb9e5.cpp DEFINES FX_SWAP CUTS fx_e5_effects fx_e5_texture fx_e5_load fx_e5_store FLAGS -Wall -Wextra)
ls_test(fx_output_nits SOURCES fx_output_nits.cpp
        CUTS fx_nits_pipelines fx_nits_stage fx_nits_stage_format fx_nits_pass_format FLAGS -Wall -Wextra)
# (batch 19-20: ReShade's preset list changed while the game runs; the real fx_packs.cpp and fx_files.cpp over a stand-in host)
ls_test(reshade_hot_reload SOURCES reshade_hot_reload.cpp "${REPO}/gpu/vk/reshade/fx_packs.cpp" "${REPO}/gpu/vk/reshade/fx_files.cpp"
        INCLUDES "${CMAKE_CURRENT_LIST_DIR}/reshade_stand_in" "${REPO}/gpu/vk/reshade"
        CUTS rh_game_structs rh_request rh_prepared rh_state rh_runtime_fns rh_select rh_settings FLAGS -O1 -Wno-deprecated-declarations)
