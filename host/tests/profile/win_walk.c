/* host/mkw_glue.c's stack-walk helpers compile on their own for Windows (issue 383). */
#include <stdint.h>
#include <windows.h>
#include "cut/prof_win_walk.inc"
int walk(CONTEXT *c) { return unwind_step(c, own_stack()) + unwind_step(c, thread_stack(GetCurrentThread())); }
int main(void) { return 0; }
