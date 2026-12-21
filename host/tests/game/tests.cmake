# The host's side of the game (tests/README.md): calls into it, its module, its start, its language and its arguments.
ls_test(game_call SOURCES game_call.c game_call_unit.c NO_DOCTEST CUTS gc_call gc_own gc_vcore
        INCLUDES "${CMAKE_CURRENT_LIST_DIR}/stub" "${REPO}/host" FLAGS -std=c11 -g WARN)
ls_test(game_image_arg SOURCES image_arg.cpp CUTS game_image_arg INCLUDES "${REPO}/host")
ls_test(game_module SOURCES module.cpp module_fixture.c "${REPO}/host/game_module.c" NO_DOCTEST LIBS dl
        INCLUDES "${REPO}/host/posix" "${REPO}/host" "${REPO}/builder/rt" "${REPO}/third_party/opus/include"
        DEFINES _GNU_SOURCE A64_RUNTIME "LS_CC=\"${CMAKE_C_COMPILER}\"" FLAGS -mcx16 $<$<COMPILE_LANGUAGE:C>:-std=gnu11> NEEDS linux)
ls_test(game_start SOURCES start.cpp)
ls_test(game_language SOURCES lang.cpp lang_host.c NO_DOCTEST CUTS lang_ini_text lang_desired DEFINES MENU=0
        FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -Wno-unused-function NEEDS unix)
ls_test(game_language_menu SOURCES lang.cpp lang_menu.cpp NO_DOCTEST CUTS lang_menu DEFINES MENU=1 FLAGS -std=c++20 NEEDS unix)
ls_test(mod_slots SOURCES mod_slots.c NO_DOCTEST FLAGS -std=c11 WARN)
