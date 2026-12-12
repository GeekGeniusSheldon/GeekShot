# The host's SDL layer (tests/README.md; host/hos_sdl.c, host/posix/display_sdl.c) over stand-in SDL calls.
set(sdl_c NO_DOCTEST FLAGS -std=gnu11 -Wno-unused-function WARN)
ls_test(sdl_monitor_names SOURCES monitor_names.c CUTS sdl_monitor_list ${sdl_c})
ls_test(sdl_desktop_size SOURCES desktop_size.c CUTS sdl_desktop_size ${sdl_c})
ls_test(sdl_pad_endpoint SOURCES pad_endpoint.c CUTS sdl_pad_endpoint_by_name ${sdl_c})
ls_test(sdl_init_once SOURCES init_once.c CUTS sdl_init_once ${sdl_c})
ls_test(sdl_mouse_buttons SOURCES mouse_buttons.c CUTS sdl_vk sdl_keys_update ${sdl_c})
ls_test(sdl_pad_diag SOURCES pad_diag.c CUTS sdl_diag_h sdl_diag_state sdl_diag_c sdl_diag_pad sdl_diag_connect sdl_diag_disconnect
        sdl_diag_open_fail ${sdl_c})
