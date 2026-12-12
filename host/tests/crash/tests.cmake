# The crash record (tests/README.md): the game's half run by the builder's crash example, and the exits' rules.
ls_test(crash_record OPTIMIZE SOURCES record.cpp record_child.c "${REPO}/host/hos_report_run.c" NO_DOCTEST INCLUDES "${REPO}/host"
        FLAGS -fno-omit-frame-pointer $<$<COMPILE_LANGUAGE:C>:-std=gnu11> DEFINES _GNU_SOURCE NEEDS linux LABELS slow TIMEOUT 1800)
# (batch 33-34: one random report id per process)
ls_test(report_run SOURCES report_run.cpp "${REPO}/host/hos_report_run.c" NO_DOCTEST
        LIBS $<$<PLATFORM_ID:Windows>:advapi32> FLAGS $<$<COMPILE_LANGUAGE:C>:-std=c11> WARN)
