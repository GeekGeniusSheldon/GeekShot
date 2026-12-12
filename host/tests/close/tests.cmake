# Closing the game (tests/README.md): what a close waits for.
ls_test(close_waits_for_save SOURCES close_waits.cpp CUTS close_fs_writes FLAGS -O1)
# (batch 35-36: Windows' stop requests and watchdog over stand-ins; the end of a run's order)
ls_test(windows_stop SOURCES windows_stop.c NO_DOCTEST INCLUDES "${CMAKE_CURRENT_LIST_DIR}/stop_stub" FLAGS -std=c11 -O0 WARN TIMEOUT 30)
ls_test(close_chain SOURCES close_chain.c NO_DOCTEST CUTS close_chain close_quit FLAGS -std=c11 -O0 WARN)
