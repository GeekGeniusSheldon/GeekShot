# Pause in background (tests/README.md; host/background_pause.c): its decisions, a close while held, and its wiring.
ls_test(pause_decide SOURCES decide.c NO_DOCTEST CUTS pause_decide pause_movie_now FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(pause_close SOURCES close.c NO_DOCTEST CUTS pause_hold pause_rx_close FLAGS -std=c11 -Wno-unused-function WARN)
