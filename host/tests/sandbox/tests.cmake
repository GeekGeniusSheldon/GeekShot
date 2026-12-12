# The process sandbox (tests/README.md; docs/dev/reference/sandbox.md): the game's side of it on Linux and Windows, with no
# kernel and no Windows, and what the sources say of the builder's part (whose rules are build-core's own tests).
ls_test(sandbox_linux_plan SOURCES linux_plan.c NO_DOCTEST INCLUDES "${REPO}/host" FLAGS -std=gnu11 -O1 WARN)
ls_test(sandbox_linux_apply SOURCES linux_apply.cpp apply_c.c "${REPO}/host/sandbox_linux.c" NO_DOCTEST
        INCLUDES "${REPO}/host/posix" "${REPO}/host" DEFINES HOS_SANDBOX_TEST _GNU_SOURCE FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -O1
        NEEDS linux TIMEOUT 120)
ls_test(sandbox_linux_text SOURCES linux_text.cpp)
ls_test(sandbox_win_plan SOURCES win_plan.c NO_DOCTEST INCLUDES "${REPO}/host" DEFINES _GNU_SOURCE FLAGS -std=gnu11 -O1 WARN)
ls_test(sandbox_windows_text SOURCES windows_text.cpp)
ls_test(sandbox_test_mode_start SOURCES test_mode_start.c NO_DOCTEST CUTS sandbox_windows_start FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(sandbox_folders_text SOURCES folders_text.cpp)
