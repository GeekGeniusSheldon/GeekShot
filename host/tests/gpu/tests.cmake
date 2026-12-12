# The host's GPU side (tests/README.md): the game's memory pools as the renderer is told of them.
ls_test(gpu_pools SOURCES gpu_pools.cpp gpu_pools.c NO_DOCTEST CUTS nvdrv_gpu_space nvdrv_nvn_pool nvdrv_pool_finalize
        FLAGS -O1 -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter WARN TIMEOUT 120)
