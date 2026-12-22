# The guest profile (tests/README.md; host/guest_profile.c): its counters written from two threads.
ls_test(guest_profile_write SOURCES guest_profile_write.c NO_DOCTEST INCLUDES "${REPO}/host/posix" DEFINES _GNU_SOURCE FLAGS -std=gnu11 WARN NEEDS linux TIMEOUT 120)
# (batch 33-34: the development build's trace and write-watch, their files in the build folder)
ls_test(re_dev SOURCES re_dev.c NO_DOCTEST INCLUDES "${REPO}/host/posix" DEFINES _GNU_SOURCE ARGS "${CMAKE_BINARY_DIR}"
        FLAGS -std=gnu11 -O1 WARN NEEDS linux TIMEOUT 120)
# (issue 4440: a slow stretch's log line, and the PC's readings in it)
ls_test(slow_stretch SOURCES slow_stretch.c NO_DOCTEST INCLUDES "${REPO}/tests/support/a64_stub"
        $<$<NOT:$<PLATFORM_ID:Windows>>:${REPO}/host/posix> FLAGS -std=gnu11 -O1 WARN)
# (batch 35-36: the slow-frame recorder HOS_SLOW_FRAMES, and its samplers' wiring)
ls_test(slow_frames SOURCES slow_frames.cpp slow_frames.c CUTS slow_frames prof_relist INCLUDES "${REPO}/tests/support"
        FLAGS $<$<COMPILE_LANGUAGE:C>:-std=c11>)
# (batch 33-34: the Linux samplers' modules and their walk through bad unwind data; the Windows walks' helpers)
if(LINUX)
  foreach(p late other many)
    add_library(ls_prof_${p} SHARED ${CMAKE_CURRENT_LIST_DIR}/probes.c)
    set_target_properties(ls_prof_${p} PROPERTIES PREFIX "" OUTPUT_NAME ${p} SUFFIX ".so" LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/prof_modules")
  endforeach()
endif()
set(pm "${CMAKE_BINARY_DIR}/prof_modules")
ls_test(prof_modules SOURCES modules.c NO_DOCTEST CUTS prof_modules LIBS dl -pie DEFINES _GNU_SOURCE
        ARGS "${pm}/late.so" "${pm}/other.so" "${pm}/many.so" "${pm}/many" FLAGS -std=gnu11 -O1 -fPIE WARN NEEDS linux)
if(TARGET host.prof_modules)
  add_dependencies(host.prof_modules ls_prof_late ls_prof_other ls_prof_many)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  ls_test(prof_walk_fault SOURCES walk_fault.c NO_DOCTEST CUTS prof_sampling FLAGS -std=gnu11 -O1 -Wall -Werror NEEDS linux TIMEOUT 60)
endif()
# (the Windows walks: their cases a process each, and where the walks run; ported from #1951's test)
ls_test(prof_win_walk SOURCES win_walk.cpp win_walk.c NO_DOCTEST CUTS prof_win_walk INCLUDES "${REPO}/tests/support"
        FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11> $<$<COMPILE_LANGUAGE:C>:-O2> -Wall -Werror -Wno-unused-function NEEDS windows TIMEOUT 600)
# (left-3: HOS_HLE_STATS's counts and reports; their reader is tests/py/test_hle_stats.py)
ls_test(hle_stats SOURCES hle_stats.cpp NO_DOCTEST CUTS hle_macro hle_hostcall hle_nvn_dispatch FLAGS -w TIMEOUT 120)
