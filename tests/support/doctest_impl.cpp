// doctest itself without its main, compiled once for the NO_DOCTEST checks that run doctest from a main of their own
// (self_run.h's LS_SELF_MAIN): each of them links it instead of compiling doctest again (tests/README.md)
#define DOCTEST_CONFIG_IMPLEMENT
#include "doctest.h"
