# HD rumble for Switch controllers (tests/README.md): the encoding, the cadence and the fallback, and their wiring.
ls_test(hd_rumble_encode SOURCES encode.c NO_DOCTEST INCLUDES "${REPO}/host" LIBS m FLAGS -std=c11 WARN)
ls_test(hd_rumble_poll SOURCES poll.c NO_DOCTEST CUTS rumble_pads rumble_hd INCLUDES "${REPO}/host" LIBS m DEFINES _POSIX_C_SOURCE=200809L
        FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(hd_rumble_switch_poll SOURCES switch_poll.c NO_DOCTEST CUTS rumble_pads rumble_switch_poll INCLUDES "${REPO}/host" LIBS m
        FLAGS -std=c11 WARN)
# (batch 33-34: the motors by frequency and the menu's strength; the Vibration strength row)
ls_test(rumble_mapping SOURCES mapping.c NO_DOCTEST CUTS rumble_map rumble_strength LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m>
        FLAGS -std=c11 -Wno-unused-function WARN)
# (batch 35-36: the Vibration rows and their host wiring; the game's vibration permission; host/vibration.h's pick)
ls_test(vibration_permission SOURCES vibration_permission.c NO_DOCTEST CUTS vibration_permission LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m>
        FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(vibration_pick SOURCES vibration_pick.c NO_DOCTEST FLAGS -std=c11 WARN)
# (batch 40: a held rumble sent again before SDL's effect ends)
ls_test(rumble_refresh SOURCES refresh.c NO_DOCTEST CUTS rumble_due FLAGS -std=c11 WARN)
