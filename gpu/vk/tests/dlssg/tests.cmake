# DLSS Frame Generation through NVIDIA Streamline (vk_dlssg.cpp, vk_dlssg_layer.cpp) and NGX's HUD-less inputs (#1075)
# (tests/README.md). No GPU, game or NVIDIA SDK.
# The rules, run on made-up presents: when Streamline starts and restarts, the hold, the law reader, the screen's VRR range

ls_test(dlssg_rules SOURCES dlssg_rules.cpp NO_DOCTEST WARN)
foreach(t dlssg_pace dlssg_law edid_vrr)
  ls_test(${t} SOURCES ${t}.cpp NO_DOCTEST WARN)
endforeach()
# Their place in the source, in scope and order
ls_test(dlssg_source OPTIMIZE SOURCES dlssg_source.cpp)
# vk_dlssg.cpp's and vk_replay.cpp's code over stand-ins
ls_test(dlssg_hold SOURCES dlssg_hold.cpp CUTS hold_decls hold_scope hold_take hold_hold hold_render_at hold_render_wait hold_game
        WARN)
ls_test(dlssg_frame_limit SOURCES dlssg_frame_limit.cpp CUTS frame_limit_us WARN)
ls_test(dlssg_sl_log SOURCES dlssg_sl_log.cpp NO_DOCTEST CUTS sl_log WARN)
ls_test(dlssg_folders SOURCES dlssg_folders.cpp CUTS dlssg_folder_check dlssg_folder_load WARN)
ls_test(dlssg_shutdown SOURCES dlssg_shutdown.cpp NO_DOCTEST CUTS dlssg_marker_enum temporal_chain fsr3_choice dlssg_state_struct
        dlssg_state dlssg_loaded_active dlssg_exit INCLUDES "${REPO}/gpu/vk" WARN TIMEOUT 300)
ls_test(dlssg_hudless SOURCES dlssg_hudless.cpp NO_DOCTEST CUTS hl_fg_skip hl_dlss_fg_hud hl_dlss_state hl_dlss_frames hl_fg_structs
        hl_fg_gate hl_fg_hud_state hl_fg_hud hl_fg_record NEEDS vulkan_headers INCLUDES "${REPO}/gpu/vk"
        DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -Wno-missing-field-initializers -Wno-unused-function -Wno-unused-parameter
        -Wno-unused-variable -Wno-unused-but-set-variable WARN TIMEOUT 300)
# The HUD's shaders compiled as C++
ls_test(dlssg_hud_ui SOURCES dlssg_hud_ui.cpp CUTS hud_ui_unpack_layer hud_ui_hud_ui hud_ui_pack_layer FLAGS -Wno-unused-function WARN)
ls_test(dlssg_hudless_pq SOURCES dlssg_hudless_pq.cpp CUTS hudless_pq_pq1 hudless_pq_rec2020 hudless_pq_encode
        FLAGS -Wno-unused-function WARN)
# A fatal end under Streamline keeps its exit code (Windows: a stand-in plugin whose detach crashes)
if(WIN32)
  add_library(ls_dlssg_fatal_plugin SHARED "${CMAKE_CURRENT_LIST_DIR}/dlssg_fatal_plugin.cpp")
  ls_test(dlssg_fatal_end SOURCES dlssg_fatal_end.cpp NO_DOCTEST CUTS replay_fatal NEEDS windows
          DEFINES "LS_FATAL_PLUGIN=\"$<TARGET_FILE:ls_dlssg_fatal_plugin>\"")
  add_dependencies(renderer.dlssg_fatal_end ls_dlssg_fatal_plugin)
endif()
