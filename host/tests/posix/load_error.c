/* host/posix/win32_posix.c LoadLibraryA keeps dlerror()'s text for hos_load_error: a missing file named (error 2), a
   missing symbol named, and nothing left over after a good load. argv[1]: the folder of needs.so and good.so. */
#include <windows.h>
#include <string.h>
#include "c_check.h"
static const char *load(const char *dir, const char *name, int *ok, unsigned long *err) {
    static char path[4096];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    HMODULE m = LoadLibraryA(path);
    *ok = m != NULL, *err = m ? 0ul : (unsigned long)GetLastError();
    return hos_load_error();
}
int main(int argc, char **argv) {
    int ok;
    unsigned long err;
    if (argc != 2) return 2;
    const char *why = load(argv[1], "absent_vk.dll", &ok, &err);
    CHECK(!ok && err == 2 && strstr(why, "absent_vk.so"));
    why = load(argv[1], "needs.dll", &ok, &err);   /* (as a longshot_vk.so from another build) */
    CHECK(!ok && strstr(why, "mkwvk_from_another_build"));
    why = load(argv[1], "good.dll", &ok, &err);
    CHECK(ok && !*why);
    return LS_DONE();
}
