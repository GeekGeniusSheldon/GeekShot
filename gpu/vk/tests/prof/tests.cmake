# The replay's phase timers (tests/README.md): the clock, and one draw in eight timed (RX_VK_PROF_ALL=1: all).
ls_test(prof_clock SOURCES prof_clock.cpp CUTS prof_clock WARN)
ls_test(prof_sampling SOURCES prof_sampling.cpp CUTS prof_scopes DEFINES ALL=0 FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" WARN)
ls_test(prof_sampling_all SOURCES prof_sampling.cpp CUTS prof_scopes DEFINES ALL=1
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" ENV RX_VK_PROF_ALL=1 WARN)
# (batch 23-24: the profiler's and recorder's TLS across translation units, natively and with ThinLTO)
set(tls_src thinlto/main.cpp thinlto/a.cpp thinlto/b.cpp)
set(tls_inc "${CMAKE_CURRENT_LIST_DIR}/thinlto" "${REPO}/gpu/vk" "${REPO}/gpu/vk/compat")
ls_test(thinlto_tls SOURCES ${tls_src} CUTS tls_rec_includes tls_rec_core tls_prof_scopes NO_DOCTEST INCLUDES ${tls_inc} FLAGS -O2)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  ls_test(thinlto_tls_thin SOURCES ${tls_src} CUTS tls_rec_includes tls_rec_core tls_prof_scopes NO_DOCTEST INCLUDES ${tls_inc}
          FLAGS -O2 -flto=thin)
  if(TARGET renderer.thinlto_tls_thin)
    target_link_options(renderer.thinlto_tls_thin PRIVATE -flto=thin -fuse-ld=lld)
  endif()
endif()
