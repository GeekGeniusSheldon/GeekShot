/* guest_path_ok as Windows builds it (host/nn_fs.c) refuses device names: COM1, COM\u00b9, "NUL .txt", CLOCK$ ... */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#define _strnicmp strncasecmp
#define _WIN32 1   /* (its Windows side) */
#include "cut/fs_guest_path_win.inc"
#undef _WIN32

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    CHECK(guest_path_ok("slot_00/progress.sav") && guest_path_ok("console/a.bin") && guest_path_ok("COMX") && guest_path_ok("nullx"));
    CHECK(!guest_path_ok("CON") && !guest_path_ok("a/nul.txt") && !guest_path_ok("Com1") && !guest_path_ok("lpt9.log"));
    CHECK(!guest_path_ok("COM\xc2\xb9") && !guest_path_ok("lpt\xc2\xb3.x") && guest_path_ok("COM\xc2\xb4"));
    CHECK(!guest_path_ok("NUL .txt") && !guest_path_ok("a/aux  .b") && !guest_path_ok("CLOCK$") && !guest_path_ok("conin$"));
    CHECK(!guest_path_ok("a.") && !guest_path_ok("a ") && guest_path_ok("NUL x"));
    puts("ok");
    return 0;
}
