/* host/hos_sdl.c pad_endpoint_by_name (#3003): off Windows a DualSense's sound card is the one its vibration holds, else
   the one four-channel DualSense card, else none. */
#include <string.h>
#include "c_check.h"
#define HOS_OUTPUT_ID_CAP 64
#define HOS_OUTPUT_NAME_CAP 128
typedef struct { const char *name; int channels; } Out;
static Out outs[4];
static int count, held = -1, endpoint_guessed;
int rh_usb_token_of(const void *pad) { (void)pad; return held; }
static int hos_sdl_output_count(void) { return count; }
static int hos_sdl_output_info(int i, char *id, int idn, char *name, int namen) {
    snprintf(id, (size_t)idn, "%d", i), snprintf(name, (size_t)namen, "%s", outs[i].name);
    return 1;
}
static int hos_sdl_output_channels(int i) { return outs[i].channels; }
static int hos_sdl_output_resolve(const char *id) { return 100 + id[0] - '0'; }
#include "cut/sdl_pad_endpoint_by_name.inc"

int main(void) {
    int pad = 0;
    outs[0] = (Out){"Speakers", 2}, count = 1;
    CHECK(pad_endpoint_by_name(&pad) == -1);
    outs[1] = (Out){"Wireless Controller", 2}, count = 2;   /* (a DualShock 4's: two channels) */
    CHECK(pad_endpoint_by_name(&pad) == -1);
    outs[2] = (Out){"DualSense wireless controller (PS5) Analog Surround 4.0", 4}, count = 3;
    CHECK(pad_endpoint_by_name(&pad) == 102 && !endpoint_guessed);
    CHECK(pad_endpoint_by_name(NULL) == -1);
    outs[3] = (Out){"Wireless Controller", 4}, count = 4;   /* (a second: the name cannot say which) */
    CHECK(pad_endpoint_by_name(&pad) == -1);
    held = 103;
    CHECK(pad_endpoint_by_name(&pad) == 103 && endpoint_guessed);
    return LS_DONE();
}
