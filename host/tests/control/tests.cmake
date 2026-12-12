# The control bridge (tests/README.md): host/control.c against a fake game over its real transport, each case and
# HOS_CONTROL_MEM level a run of its own; the menu_key names; the native picture at the present dispatch.
set(ctl_flags -std=c11 -g -Wno-missing-field-initializers $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>)
set(ctl_libs $<IF:$<PLATFORM_ID:Windows>,advapi32,m>)
foreach(run "cases;" "quit;quit" "relaunch;relaunch" "level;level" "mem;mem" "mem_ro;mem;HOS_CONTROL_MEM=ro"
            "mem_rw;mem;HOS_CONTROL_MEM=rw" "mem_bogus;mem;HOS_CONTROL_MEM=bogus")
  list(GET run 0 n)
  list(GET run 1 arg)
  list(LENGTH run len)
  set(env "")
  if(len GREATER 2)
    list(GET run 2 env)
  endif()
  ls_test(control_${n} SOURCES control_test.c "${REPO}/host/control.c" NO_DOCTEST ARGS - ${arg} ENV ${env} LIBS ${ctl_libs}
          DEFINES _GNU_SOURCE _CRT_SECURE_NO_WARNINGS HOS_CONTROL_NO_GAME INCLUDES "${REPO}/host" FLAGS ${ctl_flags} WARN
          TIMEOUT 180)
endforeach()
ls_test(control_handed SOURCES control_test.c "${REPO}/host/control.c" NO_DOCTEST ARGS - handed LIBS m NEEDS unix
        DEFINES _GNU_SOURCE HOS_CONTROL_NO_GAME INCLUDES "${REPO}/host" FLAGS ${ctl_flags} WARN TIMEOUT 180)
ls_test(control_menu_key SOURCES menu_key.c NO_DOCTEST FLAGS -std=c11 WARN)
ls_test(control_picture SOURCES picture.c NO_DOCTEST CUTS control_picture INCLUDES "${REPO}/host" FLAGS -std=c11 WARN)
