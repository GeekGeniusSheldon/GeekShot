# The host's output preview (tests/README.md): the native window it swaps in, and the way back.
ls_test(output_rollback SOURCES output_rollback.c NO_DOCTEST CUTS output_rollback output_rollback_tag INCLUDES "${REPO}/gpu/render"
        FLAGS -std=gnu11 -Wall -Werror -Wno-unused-function -Wno-unused-variable)
ls_test(output_queue SOURCES output_queue.cpp CUTS output_queue_received output_queue_record WARN)
# (batch 21: the window procedure on Win32 mocks: the screen saver, focus, close)
ls_test(screensaver SOURCES screensaver.c NO_DOCTEST CUTS display_wndproc DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -std=c11 -O0 -include "${REPO}/gpu/vk/compat/longshot_env.h" WARN)
# (batch 27-28)
ls_test(display_startup SOURCES display_startup.c NO_DOCTEST CUTS display_start display_create_window FLAGS -std=c11 -O0 -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unknown-warning-option -Wno-unused-but-set-global WARN)
# (batch 33-34: the picture the renderer is told, host/hos_wide_size.h)
# (batch 35-36: the start-up view reaches the game side while the renderer starts, #2434)
ls_test(startup_view SOURCES startup_view.c NO_DOCTEST CUTS startup_view FLAGS -std=gnu11 -w)
# (host/hos_wide_size.h's functions are game/crates/wide-size's C ABI: the crate built as the game's Rust is, linked as
# a library, as host/tests/audio/tests.cmake builds hos-audio-dsp. On Windows for x86_64-pc-windows-gnullvm, which
# llvm-mingw's clang links. Without cargo the check fails under --strict: nothing would be checked)
find_program(LS_CARGO cargo)
if(NOT LS_CARGO)
  if(LS_STRICT)
    message(SEND_ERROR "host/output/output_resolution needs cargo, which was not found")
  endif()
elseif(NOT TARGET ls_wide_size)
  set(wide_size_dir "${CMAKE_BINARY_DIR}/cargo-wide-size")
  if(WIN32)
    set(wide_size_target --target x86_64-pc-windows-gnullvm)
    set(wide_size_lib "${wide_size_dir}/x86_64-pc-windows-gnullvm/game/libwide_size.a")
  else()
    set(wide_size_target "")
    set(wide_size_lib "${wide_size_dir}/game/libwide_size.a")
  endif()
  file(GLOB_RECURSE wide_size_srcs CONFIGURE_DEPENDS "${REPO}/game/crates/wide-size/*")
  add_custom_command(OUTPUT "${wide_size_lib}"
                     COMMAND "${LS_CARGO}" rustc --locked -p wide-size --lib --profile game --crate-type staticlib
                             ${wide_size_target} --target-dir "${wide_size_dir}"
                     WORKING_DIRECTORY "${REPO}" DEPENDS ${wide_size_srcs} "${REPO}/Cargo.lock" USES_TERMINAL
                     COMMENT "game/crates/wide-size as the game's Rust (for host/output/output_resolution)")
  add_custom_target(ls_wide_size_build DEPENDS "${wide_size_lib}")
  add_library(ls_wide_size INTERFACE)
  if(WIN32)
    target_link_libraries(ls_wide_size INTERFACE "${wide_size_lib}" ntdll userenv ws2_32 bcrypt)
  else()
    target_link_libraries(ls_wide_size INTERFACE "${wide_size_lib}" pthread dl m)
  endif()
  add_dependencies(ls_wide_size ls_wide_size_build)
endif()
if(TARGET ls_wide_size)
  ls_test(output_resolution SOURCES resolution.cpp NO_DOCTEST CUTS output_resolution LIBS ls_wide_size
          FLAGS -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unused-function TIMEOUT 120)
endif()
