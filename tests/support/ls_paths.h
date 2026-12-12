/* Where a check finds the checkout, its build folder and the shader tools, read from the environment as it runs (ctest's
   ENVIRONMENT and tests/test.py set them), never compiled in: a compile line naming the checkout's absolute path would
   keep ccache from hitting in a checkout at another path (CI's runners). C and C++. */
#pragma once
#include <stdio.h>
#include <stdlib.h>

static inline const char *ls_path_env(const char *name, int required) {
    const char *v = getenv(name);
    if (v && *v) return v;
    if (required) {
        fprintf(stderr, "%s is not set: run the check through ctest or tests/test.py\n", name);
        exit(2);
    }
    return "";
}
/* the checkout's root and the build folder (both required); spirv-val and glslangValidator ("" when not found) */
#define LS_REPO ls_path_env("LS_REPO", 1)
#define LS_BUILD ls_path_env("LS_BUILD", 1)
#define LS_SPIRV_VAL ls_path_env("LS_SPIRV_VAL", 0)
#define LS_GLSLANG ls_path_env("LS_GLSLANG", 0)
