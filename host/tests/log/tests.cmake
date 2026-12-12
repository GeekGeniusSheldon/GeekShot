# The host's log writer (tests/README.md): batched writes, ways out, crash reports, the last flush, ExitProcess.
ls_test(log_batch SOURCES log_batch.cpp log_batch.c "${REPO}/host/posix/win32_posix.c" NO_DOCTEST CUTS log_wait log_block
        INCLUDES "${REPO}/host/posix" DEFINES LOG_CRASH=1 LOG_CLOSE=1 LOG_CRASH_INIT=1 LOG_CRASH_END=1 LIBS dl
        NEEDS linux TIMEOUT 300)
