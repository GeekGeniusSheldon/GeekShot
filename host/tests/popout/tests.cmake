# The pop-out windows (tests/README.md): their picture's hand-off, the paint message and the DIB, and their keys.
set(pop_c NO_DOCTEST FLAGS -std=gnu11 -Wno-unused-function WARN)
ls_test(popout_handoff_win SOURCES handoff.c CUTS popout_take_win ${pop_c})
ls_test(popout_handoff_sdl SOURCES handoff.c CUTS popout_take_sdl DEFINES LINUX=1 ${pop_c})
ls_test(popout_show SOURCES show.c CUTS popout_show ${pop_c})
ls_test(popout_input_win SOURCES input_win.c CUTS popout_vk popout_win_pop popout_win_drain popout_win_keydown ${pop_c})
ls_test(popout_input_sdl SOURCES input_sdl.c CUTS popout_vk popout_sdl_top popout_sdl_pop popout_sdl_drain popout_sdl_keys
        popout_sdl_decoder popout_sdl_event ${pop_c})
ls_test(popout_input_ui SOURCES input_ui.cpp CUTS popout_vk popout_ui FLAGS -Wno-unused-function WARN)
