# The late pages' checks (tests/README.md): a capture's pages written back after it, their fix, stamps, and reads.
set(late_flags -Wno-unused-function -Wno-unused-variable)
ls_test(late_by_part SOURCES late_by_part.cpp NO_DOCTEST CUTS late_parts late_wbpages late_wbnote late_capture late_bypart late_at_replay
        FLAGS ${late_flags} DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(late_fix_build SOURCES late_fix_build.cpp NO_DOCTEST CUTS late_wbpages late_wbnote late_fix_section late_capture late_fix_build_fn
        late_bypart late_emit_fill late_shadows_freed late_cpu_read late_forget late_rec_part FLAGS ${late_flags} DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(late_stamps_reclaim OPTIMIZE SOURCES late_stamps_reclaim.cpp NO_DOCTEST CUTS late_mrv late_decls late_head late_drop late_make late_ahead_on
        late_around late_stamps FLAGS ${late_flags} DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 240)
ls_test(late_stamps_ahead SOURCES late_stamps_ahead.cpp NO_DOCTEST CUTS late_ahead_on late_around FLAGS ${late_flags} WARN)
ls_test(late_replay SOURCES late_replay.cpp NO_DOCTEST FLAGS ${late_flags} WARN)
ls_test(late_defer SOURCES late_defer.cpp NO_DOCTEST CUTS late_rangewalk late_capture late_defer_section FLAGS ${late_flags} WARN)
ls_test(late_fix_shaders SOURCES late_fix_shaders.cpp)
