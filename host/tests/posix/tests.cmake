# The host's POSIX layer (tests/README.md; host/posix/win32_posix.c): why a library did not load.
if(LINUX)
add_library(ls_load_needs SHARED ${CMAKE_CURRENT_LIST_DIR}/needs.c)
add_library(ls_load_good SHARED ${CMAKE_CURRENT_LIST_DIR}/good.c)
foreach(l needs good)
  set_target_properties(ls_load_${l} PROPERTIES PREFIX "" OUTPUT_NAME ${l} SUFFIX ".so" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/load_error")
endforeach()
endif()
ls_test(load_error SOURCES load_error.c "${REPO}/host/posix/win32_posix.c" NO_DOCTEST INCLUDES "${REPO}/host/posix"
        LIBS dl DEFINES _GNU_SOURCE FLAGS -std=gnu11 -w ARGS "${CMAKE_BINARY_DIR}/load_error" NEEDS linux)
if(TARGET host.load_error)
  add_dependencies(host.load_error ls_load_needs ls_load_good)
endif()
# (batch 40: the futexes under condition variables and guest atomics)
ls_test(posix_cv_wake SOURCES cv_wake.c NO_DOCTEST CUTS posix_cv_wake INCLUDES "${REPO}/host/posix" FLAGS -std=gnu11 -O2
        NEEDS linux TIMEOUT 30)
# (the exit's hooks: the log's queue and the present trace's rows, before _exit)
ls_test(posix_exit_hooks SOURCES exit_hooks.c "${REPO}/host/posix/win32_posix.c" NO_DOCTEST INCLUDES "${REPO}/host/posix"
        LIBS dl DEFINES _GNU_SOURCE FLAGS -std=gnu11 -w NEEDS linux)
# (the SRW lock's futex word: exclusion, sharing, no starved writer, condition variables over it)
ls_test(posix_srw SOURCES srw.c NO_DOCTEST CUTS posix_srw INCLUDES "${REPO}/host/posix" FLAGS -std=gnu11 -O2
        MUTANTS "a reader the lock does not hold off"
        NEEDS linux TIMEOUT 60)
# (SetThreadAffinityMask: a set skipped only to the mask it asked the kernel for last)
ls_test(posix_affinity SOURCES affinity.c "${REPO}/host/posix/win32_posix.c" NO_DOCTEST INCLUDES "${REPO}/host/posix"
        LIBS dl DEFINES _GNU_SOURCE FLAGS -std=gnu11 -w NEEDS linux)
