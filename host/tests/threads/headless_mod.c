/* headless_cpus.c's renderer module stand-in: its own copy of win32_posix.c (as longshot_vk.so, -Bsymbolic) asked for
   the process's mask. */
#include <windows.h>
/* (the renderer module's question: its own copy's process mask) */
__attribute__((visibility("default"))) unsigned long long module_mask(void) {
    DWORD_PTR proc = 0, sys = 0;
    return GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) ? (unsigned long long)proc : 0;
}
