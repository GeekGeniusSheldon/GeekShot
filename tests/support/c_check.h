/* CHECK for a NO_DOCTEST C check: a failed condition is printed with its line, and LS_DONE() is main's exit status. */
#pragma once
#include <stdio.h>
static int ls_failed;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ls_failed = 1; } } while (0)
#define LS_DONE() (ls_failed ? 1 : (puts("ok"), 0))
