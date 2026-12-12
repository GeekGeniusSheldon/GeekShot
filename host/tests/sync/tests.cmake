# The guest's sync objects (tests/README.md; host/nn_os_sync.c): condition variable hand-offs, signals, events, bury.
set(sync_flags -Wno-unused-function -Wno-unused-value)
ls_test(cv_handoff_threads SOURCES cv_handoff.cpp cv_handoff.c NO_DOCTEST CUTS cvh_struct cvh_tomb cvh_funcs cvh_hle cvh_signal
        cvh_wait cvh_timed cvh_hostlock INCLUDES "${REPO}/gpu/vk/compat" FLAGS ${sync_flags} $<$<COMPILE_LANGUAGE:C>:-std=c11>
        WARN NEEDS unix TIMEOUT 600)
ls_test(cv_bury SOURCES bury.c NO_DOCTEST CUTS cvh_struct cvh_graves cvh_bury INCLUDES "${REPO}/gpu/vk/compat"
        FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(cv_signal_early SOURCES cv_signal.cpp cv_signal_early.c NO_DOCTEST CUTS cve_funcs cve_signal DEFINES CV_RACE=0
        INCLUDES "${REPO}/gpu/vk/compat" FLAGS -Wno-unused-function $<$<COMPILE_LANGUAGE:C>:-std=c11> WARN NEEDS unix)
ls_test(cv_signal_race SOURCES cv_signal.cpp cv_signal_race.c NO_DOCTEST CUTS cvr_funcs cvr_signal cvr_wait cvr_timed DEFINES CV_RACE=1
        INCLUDES "${REPO}/gpu/vk/compat" FLAGS -Wno-unused-function $<$<COMPILE_LANGUAGE:C>:-std=c11> WARN NEEDS unix
        TIMEOUT 300)
ls_test(event_handoff SOURCES event_handoff.cpp CUTS event_handoff FLAGS -std=c++17 NEEDS unix TIMEOUT 30)
# (batch 31-32: WaitAny woken only for watched addresses; nothing under mw_lock waits for a core)
ls_test(multiwait_wake OPTIMIZE SOURCES multiwait_wake.cpp NO_DOCTEST CUTS mw_holder_enum mw_functions
        FLAGS -w "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" TIMEOUT 120)
# (batch 31-32: the sync objects' lookup cache)
ls_test(obj_cache SOURCES obj_cache.cpp obj_cache.c NO_DOCTEST CUTS oc_table oc_cache oc_real
        FLAGS $<$<COMPILE_LANGUAGE:C>:-O2> $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -w -fsanitize=address,undefined
        LIBS -fsanitize=address,undefined NEEDS unix TIMEOUT 600)
ls_test(obj_table SOURCES obj_table.cpp obj_table.c NO_DOCTEST CUTS oc_table oc_cache oc_real
        FLAGS $<$<COMPILE_LANGUAGE:C>:-O2> $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -w -fsanitize=address,undefined
        LIBS -fsanitize=address,undefined NEEDS unix TIMEOUT 600)
ls_test(obj_guest_id SOURCES obj_guest_id.cpp obj_guest_id.c NO_DOCTEST CUTS gi_table gi_cache gi_real gi_word gi_hle
        FLAGS $<$<COMPILE_LANGUAGE:C>:-O2> $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -w -fsanitize=address,undefined
        LIBS -fsanitize=address,undefined NEEDS unix TIMEOUT 900)
# (batch 33-34: Broadcast and the semaphore acquires on the HLE's objects, HOS_NO_HANDOFF unset, 1, 0; wait_until)
foreach(run "default;1" "off;0;HOS_NO_HANDOFF=1" "on;1;HOS_NO_HANDOFF=0")
  list(GET run 0 n)
  list(GET run 1 want)
  set(env LS_UNUSED=1)
  list(LENGTH run len)
  if(len GREATER 2)
    list(GET run 2 env)
  endif()
  ls_test(siblings_${n} SOURCES siblings.c NO_DOCTEST CUTS siblings_funcs INCLUDES "${REPO}/gpu/vk/compat" ARGS ${want} ENV ${env}
          FLAGS -std=c11 -Wno-unused-function WARN)
endforeach()
ls_test(siblings_wait SOURCES siblings_wait.c NO_DOCTEST CUTS siblings_wait FLAGS -std=c11 -fwrapv -Wno-unused-function WARN)
ls_test(wake_lat_name SOURCES wake_lat_name.c NO_DOCTEST CUTS wake_lat_note FLAGS -std=c11 -Wall -Werror=implicit-function-declaration)
# (HOS_NATIVE_SYNC_FAST's bridge: nn_os_sync.c whole, linked with game/crates/hos-sync built as the game's Rust is.
# Windows only: it compiles nn_os_sync.c against Win32's locks and threads, and the crate for x86_64-pc-windows-gnullvm,
# which llvm-mingw's clang links. Without cargo the check fails under --strict: nothing would be checked)
if(WIN32)
  find_program(LS_CARGO cargo)
  if(NOT LS_CARGO)
    if(LS_STRICT)
      message(SEND_ERROR "host/sync/native_sync_bridge needs cargo, which was not found")
    endif()
  elseif(NOT TARGET ls_hos_sync)
    set(hos_sync_dir "${CMAKE_BINARY_DIR}/cargo-hos-sync")
    set(hos_sync_lib "${hos_sync_dir}/x86_64-pc-windows-gnullvm/game/libhos_sync.a")
    file(GLOB_RECURSE hos_sync_srcs CONFIGURE_DEPENDS "${REPO}/game/crates/hos-sync/*" "${REPO}/game/crates/host-sys/*")
    add_custom_command(OUTPUT "${hos_sync_lib}"
                       COMMAND "${LS_CARGO}" rustc --locked -p hos-sync --lib --profile game --crate-type staticlib
                               --target x86_64-pc-windows-gnullvm --target-dir "${hos_sync_dir}"
                       WORKING_DIRECTORY "${REPO}" DEPENDS ${hos_sync_srcs} "${REPO}/Cargo.lock" USES_TERMINAL
                       COMMENT "game/crates/hos-sync as the game's Rust (for host/sync/native_sync_bridge)")
    add_custom_target(ls_hos_sync_build DEPENDS "${hos_sync_lib}")
    add_library(ls_hos_sync INTERFACE)
    target_link_libraries(ls_hos_sync INTERFACE "${hos_sync_lib}" ntdll userenv ws2_32 bcrypt)
    add_dependencies(ls_hos_sync ls_hos_sync_build)
  endif()
  if(TARGET ls_hos_sync)
    set(nsb_flags $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -O1 -Wall -Wextra -Wno-unused-function)
    ls_test(native_sync_bridge SOURCES native_sync_bridge.cpp native_sync_bridge.c NO_DOCTEST
            CUTS nsb_sync nsb_native nsb_native_hle LIBS ls_hos_sync INCLUDES "${REPO}/host" "${REPO}/builder/rt"
            FLAGS ${nsb_flags} NEEDS windows TIMEOUT 900)
    ls_test(native_sync_bridge_none SOURCES native_sync_bridge.cpp native_sync_bridge.c NO_DOCTEST
            CUTS nsb_sync_none nsb_native_none nsb_native_hle_none LIBS ls_hos_sync DEFINES NSB_NOT_BUILT
            INCLUDES "${REPO}/host" "${REPO}/builder/rt" FLAGS ${nsb_flags} NEEDS windows TIMEOUT 300)
  endif()
endif()
# (HOS_NATIVE_SYNC_FAST's routing: nn_os_sync_native.h names exactly the nn::os functions of the five native kinds)
ls_test(native_sync_routes SOURCES native_sync_routes.cpp)
