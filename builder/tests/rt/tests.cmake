# The runtime's checks (tests/README.md): builder/rt's C, as the lifted code calls it.
# (-mcx16 lets clang inline the 128-bit compare-exchange STXP needs, as the build does; an x86-64 flag, AMD64 on Windows)
set(rt_cx16 "")
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  set(rt_cx16 -mcx16)
endif()
ls_test(exclusive_marks SOURCES exclusive_marks.c NO_DOCTEST CUTS rt_exclusive LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:atomic>
        FLAGS -std=c11 -O2 ${rt_cx16} WARN)
