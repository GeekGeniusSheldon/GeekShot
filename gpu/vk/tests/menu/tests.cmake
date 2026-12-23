# The Insert menu's checks (tests/README.md): the Bug report.
ls_test(bug_report SOURCES bug_report.cpp "${REPO}/gpu/vk/vk_bug_report.cpp" INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS
        WARN TIMEOUT 60)
ls_test(fps_overlay_order SOURCES fps_overlay_order.cpp CUTS menu_record_overlays WARN)
# (game_font: the menu font reader with the vendored zstd decoder, its C files built quietly)
set(game_font_zstd "")
foreach(f common/debug.c common/entropy_common.c common/error_private.c common/fse_decompress.c common/xxhash.c
          common/zstd_common.c decompress/huf_decompress.c decompress/zstd_ddict.c decompress/zstd_decompress.c
          decompress/zstd_decompress_block.c)
  list(APPEND game_font_zstd "${REPO}/third_party/zstd/lib/${f}")
endforeach()
set_source_files_properties(${game_font_zstd} PROPERTIES COMPILE_OPTIONS "-w")
ls_test(game_font SOURCES game_font.cpp ${game_font_zstd} INCLUDES "${REPO}/third_party/zstd/lib"
        DEFINES ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0 ZSTD_MULTITHREAD=0 _CRT_SECURE_NO_WARNINGS FLAGS -O1)
# (batch 12: the upscaler and Quality preset hooks by behaviour, #2434)
ls_test(menu_hooks SOURCES menu_hooks/menu_hooks_test.cpp "${REPO}/gpu/vk/settings/preset.cpp" NO_DOCTEST
        INCLUDES "${CMAKE_CURRENT_LIST_DIR}/menu_hooks" "${REPO}/gpu/vk" DEFINES VK_NO_PROTOTYPES NEEDS vulkan_headers
        FLAGS -O0 -Wno-unused-function -Wno-missing-field-initializers WARN)
ls_test(menu_env_on SOURCES menu_env_on.cpp NO_DOCTEST CUTS menu_env_on DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(menu_stepped_sliders SOURCES menu_stepped_sliders.cpp WARN)
ls_test(menu_keys SOURCES menu_keys.cpp NO_DOCTEST WARN)
ls_test(pad_ways SOURCES pad_ways.cpp WARN)
# (batch 15-16: the painter's image tints at SDR and HDR)
ls_test(paint_image_colour SOURCES paint_image_colour.cpp CUTS paint_srgb paint_types paint_list_head paint_list paint_colours paint_stage
        FLAGS -O1 WARN)
ls_test(ui_keys SOURCES ui_keys.cpp CUTS ui_take_keys ui_repeat_keys FLAGS -Wno-unused-function)
ls_test(ui_record SOURCES ui_record.cpp CUTS uir_offscreen uir_record uiv_paint uiv_capture uiv_pause NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-parameter -Wno-missing-field-initializers WARN)
ls_test(ui_texture_upload SOURCES ui_texture_upload.cpp CUTS uit_ring uit_texture uit_state uit_uploader uit_pause uit_fixture uit_choose uit_vertices
        NO_DOCTEST NEEDS vulkan_headers FLAGS -O1 -Wno-missing-field-initializers WARN)
# (batch 35-36: UI's drawer: ui_draw.h's C twins, the draw's, cursor's and pop-outs' wiring)
ls_test(ui_renderer SOURCES ui_renderer.cpp ui_draw_c.c ui_on_top.c ui_pop_size.c CUTS ui_sdl_on_top ui_pop_top ui_pop_size
        FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -Wno-unused-function)
ls_test(ui_round_fill SOURCES ui_round_fill.cpp CUTS ui_round_fill paint_types paint_list_head paint_list paint_convex
        mask_paint mask_geometry mask_quad paint_append ui_runs INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(pause_replay SOURCES pause_replay.cpp CUTS paint_types uit_fixture pause_record pause_insert pause_present
        pause_admission pause_route NEEDS vulkan_headers FLAGS -Wno-missing-field-initializers WARN)
