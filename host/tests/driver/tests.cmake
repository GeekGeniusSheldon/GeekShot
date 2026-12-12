# The drivers' environment the Linux main sets before Vulkan loads (tests/README.md).
ls_test(driver_env SOURCES driver_env.cpp CUTS driver_env WARN NEEDS linux)
# (batch 35-36: Steam's Fossilize and NVIDIA cache overrides on Windows: the classification everywhere, the choice on Windows)
ls_test(win_steam_shader_env SOURCES steam_shader_env.cpp NO_DOCTEST CUTS win_steam_env DEFINES _CRT_SECURE_NO_WARNINGS)
