# The code warmer (tests/README.md): host/code_warm.c's choice of the game's code to keep in memory, its Linux pass.
ls_test(code_warm_choose SOURCES choose.c NO_DOCTEST FLAGS -std=c11 WARN)
ls_test(code_warm_pass SOURCES pass.c NO_DOCTEST FLAGS -std=c11 NEEDS linux WARN)
ls_test(code_warm_btrfs SOURCES btrfs.c NO_DOCTEST FLAGS -std=c11 NEEDS linux WARN)
