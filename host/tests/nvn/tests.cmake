# The host's NVN layer (tests/README.md): what a submission replays, and the programs a recording keeps.
set(nvn_flags -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable "$<$<COMPILE_LANGUAGE:C>:-std=gnu11>"
    "$<$<COMPILE_LANGUAGE:C>:-fno-strict-aliasing>")
set(nvn_inc "${REPO}/gpu/render" "${REPO}/gpu/vk/compat")
if(NOT WIN32)
  list(APPEND nvn_inc "${REPO}/host/posix")   # (its windows.h)
endif()
ls_test(submit_own SOURCES submit_own.cpp submit_own_replay.cpp submit_own_host.c NO_DOCTEST
        CUTS nvn_own_types nvn_own_host nvn_own_replay_head nvn_own_replay_cases INCLUDES ${nvn_inc} FLAGS ${nvn_flags})
ls_test(program_keep SOURCES program_keep.cpp keep_replay.cpp keep_host.c NO_DOCTEST
        CUTS nvn_keep_types nvn_keep_host nvn_keep_posix nvn_keep_head nvn_keep_kept nvn_keep_lower nvn_keep_codes nvn_keep_released
        nvn_keep_bank nvn_keep_payload nvn_keep_do_released nvn_keep_locked nvn_keep_program INCLUDES ${nvn_inc}
        FLAGS ${nvn_flags} -Wall -Wextra)
# (batch 22: the scene's targets in RGBA16F under PsychoV35, and their wiring)
ls_test(scene_format_rgba16f SOURCES scene_format_rgba16f.c "${REPO}/host/nvn_layout.c" NO_DOCTEST CUTS scene_made_desc
        INCLUDES "${REPO}/host" FLAGS -std=c11 WARN)
# (batch 23-24: a texture's storage size covers the game's widths and level counts)
ls_test(nvn_layout_sizes SOURCES nvn_layout_sizes.c "${REPO}/host/nvn_layout.c" NO_DOCTEST FLAGS -std=gnu11 -O1 -Wall)
# (batch 31-32: the array binds check their count and whole span before a read)
ls_test(bind_span SOURCES bind_span.cpp bind_span.c NO_DOCTEST CUTS bs_range bs_types bs_nvn INCLUDES ${nvn_inc}
        FLAGS ${nvn_flags} $<$<COMPILE_LANGUAGE:C>:-O2> NEEDS unix TIMEOUT 300)
ls_test(buffer_map SOURCES buffer_map.c NO_DOCTEST CUTS nvn_buffer_map FLAGS -std=c11 -O2 -fno-strict-aliasing)
ls_test(buffer_map_zero_size SOURCES buffer_map.c NO_DOCTEST CUTS nvn_buffer_map FLAGS -std=c11 -O2 -fno-strict-aliasing ARGS zero-size)
ls_test(sync_log SOURCES sync_log.c NO_DOCTEST CUTS nvn_sync_log INCLUDES ${nvn_inc} FLAGS ${nvn_flags})
ls_test(null_pool SOURCES null_pool.c NO_DOCTEST CUTS nvn_null_pool FLAGS -std=c11 -O2 -fno-strict-aliasing)
ls_test(device_modes SOURCES device_modes.c NO_DOCTEST CUTS nvn_device_modes FLAGS -std=gnu11 -Wno-unused-function -Wno-unused-parameter WARN)
ls_test(tex_builder_guard SOURCES tex_builder_guard.c NO_DOCTEST CUTS nvn_tex_builder FLAGS -std=c11 -O2 -fno-strict-aliasing)
ls_test(texture_handle SOURCES texture_handle.c NO_DOCTEST CUTS nvn_texture_handle FLAGS -std=c11 -O2)
ls_test(host_tables SOURCES host_tables.c NO_DOCTEST CUTS bs_range nvn_host_tables INCLUDES "${REPO}/gpu/render" FLAGS -std=gnu11 -fno-strict-aliasing)
ls_test(watch_tex SOURCES watch_tex.cpp watch_tex.c NO_DOCTEST CUTS wt_watch wt_fibers INCLUDES ${nvn_inc}
        FLAGS ${nvn_flags} $<$<COMPILE_LANGUAGE:C>:-O2> NEEDS unix TIMEOUT 300)
# (batch 33-34: EndRecording's log line with the lock and the core let go; a run each: core held or not, line or sweep)
foreach(run "1;0" "0;0" "1;1" "0;1")
  string(REPLACE ";" "_" n "${run}")
  ls_test(rec_log_handoff_${n} SOURCES rec_log_handoff.c NO_DOCTEST CUTS nvn_rec_publish ARGS ${run}
          FLAGS -std=gnu11 -Wno-unused-function -Wno-unused-variable)
endforeach()
# (batch 33-34: a ramped shadow map's slot, host/shadow_slot.h, and its wiring)
ls_test(shadow_slot SOURCES shadow_slot.c NO_DOCTEST FLAGS -std=c11 -O2 WARN)
# (a texture initialised over its own storage: nothing written, nothing marked)
ls_test(gpu_write_in_place SOURCES gpu_write_in_place.c NO_DOCTEST CUTS nvn_gpu_write nvn_storage_moving FLAGS -std=gnu11 -O2 WARN)
