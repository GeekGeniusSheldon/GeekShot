# The FPS counter's and the frame rate cap's checks (tests/README.md).
ls_test(fps_stats SOURCES fps_stats.cpp WARN)
ls_test(mfg_unlocker SOURCES mfg_unlocker.cpp FLAGS -O1 WARN)
ls_test(fps_take SOURCES fps_take.cpp CUTS fps_take WARN)
