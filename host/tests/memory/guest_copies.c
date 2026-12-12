/* The memcpy, memmove and memset hooks (host/nn_libc.c as it is) leave a range past the guest window to the game's own
   copy, never done by the host: a small window with a guarded page after it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "hos.h"
uint8_t *window;
#include "cut/guest_copies_libc.inc"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    window = mmap(NULL, WINDOW + 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(window != MAP_FAILED);
    uint8_t *after = window + WINDOW;
    memset(after, 0xAB, 0x1000);
    Ctx c = {{0}};
    /* inside the window: the host copies */
    memcpy(window + 0x100, "guest", 6);
    c.x[0] = 0x200, c.x[1] = 0x100, c.x[2] = 6;
    CHECK(entry_sym_memcpy(&c) == 1 && !memcmp(window + 0x200, "guest", 6));
    c.x[0] = 0x300, c.x[1] = 0x41, c.x[2] = 16;
    CHECK(entry_sym_memset(&c) == 1 && window[0x30f] == 0x41);
    /* running past the window's end: the game's own copy, the page after untouched */
    c.x[0] = WINDOW - 8, c.x[1] = 0, c.x[2] = 64;
    CHECK(entry_sym_memset(&c) == 0);
    c.x[0] = WINDOW - 8, c.x[1] = 0x100, c.x[2] = 64;
    CHECK(entry_sym_memcpy(&c) == 0);
    c.x[0] = WINDOW - 8, c.x[1] = 0x100, c.x[2] = 64;
    CHECK(entry_sym_memmove(&c) == 0);
    /* a source past the window, or an address that wraps */
    c.x[0] = 0x100, c.x[1] = WINDOW + 0x10, c.x[2] = 8;
    CHECK(entry_sym_memcpy(&c) == 0);
    c.x[0] = ~0ull - 4, c.x[1] = 0, c.x[2] = 16;
    CHECK(entry_sym_memset(&c) == 0);
    for (int i = 0; i < 0x1000; i++) CHECK(after[i] == 0xAB);
    puts("ok");
    return 0;
}
