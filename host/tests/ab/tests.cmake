# The host's A/B within one run (tests/README.md; host/hos_ab.c, HOS_AB).
ls_test(hos_ab SOURCES hos_ab.cpp hos_ab.c NO_DOCTEST CUTS hos_ab_decls hos_ab_collect_wide hos_ab_c
        INCLUDES "${CMAKE_CURRENT_LIST_DIR}/stub" "${REPO}/gpu/vk/compat" NEEDS unix
        FLAGS -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable WARN TIMEOUT 120)
