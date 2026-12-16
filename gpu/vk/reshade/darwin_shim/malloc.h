// (longshot, macOS) On the include path of ReShade's FX compiler units only (build-compile plan.rs, macOS only): macOS has
// no <malloc.h>, and effect_symbol_table.cpp takes alloca from it. alloca is <alloca.h>'s on macOS.
#pragma once
#include <alloca.h>
#include <stdlib.h>
