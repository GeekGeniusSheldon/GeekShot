/* env_on's rule (gpu/vk/compat/longshot_env.h) compiled as C, for env_on.cpp to check against the same table as C++. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "longshot_env.h"

int env_on_as_c(const char *name) { return env_on(name) ? 1 : 0; }
int env_on_or_as_c(const char *name, int def) { return env_on_or(name, def) ? 1 : 0; }
long env_int_as_c(const char *name, long def) { return (long)env_int(name, def); }
