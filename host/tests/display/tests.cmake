# The game's window (tests/README.md): the cursor, the pointer, fullscreen, a failed start; their text rules.
ls_test(cursor_hidden_in_play SOURCES cursor_play.c NO_DOCTEST CUTS cursor_play cursor_timer FLAGS -std=c11 WARN)
ls_test(cursor_hidden_linux SOURCES cursor_linux.c NO_DOCTEST CUTS cursor_linux cursor_linux_capture LIBS m FLAGS -std=c11 WARN)
ls_test(display_pointer OPTIMIZE SOURCES pointer.cpp NO_DOCTEST CUTS dp_win dp_sdl dp_move dp_wheel dp_buttons dp_left dp_sdl_down dp_sdl_up
        dp_sdl_wheel dp_sdl_motion dp_sdl_focus dp_tell_hits dp_sdl_adapter INCLUDES "${REPO}/host/posix"
        FLAGS -std=c++20 -Wno-missing-field-initializers WARN NEEDS unix TIMEOUT 60)
ls_test(display_startup_failure SOURCES startup_failure.cpp NO_DOCTEST CUTS ds_display ds_loop ds_main
        FLAGS -std=c++20 -O0 "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" "SHELL:-include \"${REPO}/host/hos_video_order.h\""
        DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 120)
foreach(n policy:fsm_common startup:fsm_common windows:fsm_common,fsm_windows sdl:fsm_sdl request:fsm_request)
  string(REGEX REPLACE "[:,]" ";" n "${n}")
  list(POP_FRONT n name)
  ls_test(fullscreen_${name} SOURCES fullscreen_${name}.c NO_DOCTEST CUTS ${n} INCLUDES "${REPO}/host" FLAGS -std=c11 -Wall -Wextra)
endforeach()
ls_test(game_menu_mouse_buttons SOURCES game_menu_mouse.c NO_DOCTEST CUTS gm_mouse FLAGS -std=c11 WARN)
ls_test(headless_sigterm SOURCES headless_sigterm.cpp headless_sigterm.c NO_DOCTEST CUTS sdl_load_init INCLUDES "${REPO}/gpu/vk/compat"
        FLAGS -Wno-unused-function $<$<COMPILE_LANGUAGE:C>:-std=c11> WARN NEEDS unix)
# (batch 31-32: the menu's clicks are the UI's; Restart now goes through the builder)
ls_test(monitor_names SOURCES monitor_names.c NO_DOCTEST CUTS monitor_names FLAGS -std=c11 -Wno-unused-function WARN)
# (batch 31-32: no GPU: the game ends at once, and says why)
ls_test(no_gpu_display SOURCES no_gpu_display.c NO_DOCTEST CUTS ng_renderer_main ng_windows_start
        DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -std=gnu11 -Wno-unused-function WARN)
ls_test(no_gpu_probe SOURCES no_gpu_probe.cpp CUTS ng_pick_device DEFINES _CRT_SECURE_NO_WARNINGS NEEDS unix)
# (batch 35-36: the SDL video driver order, X11 first for a Steam start on a Steam Deck)
ls_test(video_order SOURCES video_order.c NO_DOCTEST INCLUDES "${REPO}/host" FLAGS -std=c11 WARN)
ls_test(wayland_libdecor_hint SOURCES wayland_libdecor.cpp NO_DOCTEST CUTS display_init DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -std=c++20 -Wno-unused-function "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" "SHELL:-include \"${REPO}/host/hos_video_order.h\""
        NEEDS linux)
# (batch 40: Restart now hands the foreground only to an accepting builder while the game is in front)
ls_test(restart_foreground SOURCES restart_foreground.c NO_DOCTEST CUTS restart_foreground FLAGS -std=c11 WARN)
