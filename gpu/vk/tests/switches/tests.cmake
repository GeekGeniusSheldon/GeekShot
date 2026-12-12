# The switches' checks (tests/README.md): env_on's one rule in C and C++, and how the sources read switches.
ls_test(env_on OPTIMIZE SOURCES env_on.cpp env_on_c.c INCLUDES "${REPO}/gpu/vk/compat" DEFINES _CRT_SECURE_NO_WARNINGS WARN)
