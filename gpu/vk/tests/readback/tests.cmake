# The CPU's read-backs of GPU results (tests/README.md): invalidate's waits (vk_replay.cpp) and the texture read-back's
# timeouts (vk_texture.cpp).
ls_test(readback_texture SOURCES readback_texture.cpp NEEDS vulkan_headers FLAGS -O1
        CUTS rb_dead rb_state rb_flush rb_flush_textures rb_gone rb_destroy_later rb_dead_loop rb_evict_struct rb_evict_tail)
ls_test(readback_part SOURCES readback_part.cpp NO_DOCTEST INCLUDES "${REPO}/gpu/vk" NEEDS vulkan_headers unix FLAGS -O1
        CUTS quick_wb rb_map_recording rb_waits rb_wait_value rb_choice rb_counters rb_look rb_settle)
# (left-1: RX_VK_READBACK_EARLY, a program per part (readback_early.cpp's RE_*); the pages' notes by the switch and mirrors)
set(re_flags INCLUDES "${REPO}/gpu/vk" FLAGS -O1 -Wno-unused-function -Wno-unused-variable WARN)
ls_test(readback_early_on SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_MEMORY CUTS re_pages re_rec_part re_writers ARGS on
        ENV RX_VK_READBACK_EARLY=1 ${re_flags})
ls_test(readback_early_off SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_MEMORY CUTS re_pages re_rec_part re_writers ARGS off
        ENV RX_VK_READBACK_EARLY=0 ${re_flags})
ls_test(readback_early_unset SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_MEMORY CUTS re_pages re_rec_part re_writers ARGS on ${re_flags})
ls_test(readback_early_mirrors SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_MEMORY CUTS re_pages re_rec_part re_writers ARGS off
        ENV TEST_EARLY_MIRRORS=1 ${re_flags})
ls_test(readback_early_mirrors_on SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_MEMORY CUTS re_pages re_rec_part re_writers ARGS on
        ENV RX_VK_READBACK_EARLY=1 TEST_EARLY_MIRRORS=1 ${re_flags})
ls_test(readback_early_choice SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_CHOICE CUTS re_early ${re_flags})
ls_test(readback_early_diag SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_DIAGNOSTIC CUTS re_diag_target re_diag_finish ${re_flags})
ls_test(readback_early_recorded SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_RECORDED CUTS re_rec_open re_rec_close ${re_flags})
ls_test(readback_early_probe SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_PROBE CUTS re_probe ${re_flags})
ls_test(readback_early_check SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_CHECK CUTS re_ec_compare re_ec_struct re_ec_cpu_pages ${re_flags})
ls_test(readback_early_span SOURCES readback_early.cpp NO_DOCTEST DEFINES RE_SPAN CUTS re_spans re_burst_end ${re_flags})
ls_test(readback_early_wiring SOURCES readback_early_wiring.cpp WARN)
