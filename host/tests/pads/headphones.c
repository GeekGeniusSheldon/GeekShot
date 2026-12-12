/* A DualSense's jack reader (host/hos_sdl.c hos_sdl_pad_headphones) lives for its pad's open life: SDL may hand the same
   address to the next pad, which must not inherit the old handle, failure or status. The builder's pads ask the builder. */
#include <stdint.h>
#include <string.h>
#include "c_check.h"
static void hos_log(const char *format, ...) { (void)format; }
static int opens, open_fails, closes, pad_closes, plugged = -1, handle, remote, builder_asks;
static int read_timeout(void *dev, unsigned char *report, size_t size, int ms) {
    (void)ms, (void)size;
    CHECK(dev == &handle);
    if (plugged < 0) return 0;   /* (nothing queued) */
    memset(report, 0, 80);
    report[0] = 0x01, report[54] = (unsigned char)plugged;
    plugged = -1;
    return 64;
}
static void open_path(void) {}
static void hid_close(void) {}
static void pad_close(void *pad) { (void)pad; pad_closes++; }
static struct { void *HidReadTimeout, *HidOpenPath, *HidClose, *PadClose; } f = {
    (void *)read_timeout, (void *)open_path, (void *)hid_close, (void *)pad_close};
#define CALL(type, fn) ((type)f.fn)
int game_builder_pads_remote(void) { return remote; }
int game_builder_pad_headphones(void *pad) { (void)pad; builder_asks++; return 1; }
void game_builder_pad_close(void *pad) { (void)pad; }
static const char *hos_sdl_pad_path(void *pad) { (void)pad; return "pad path"; }
static void *hos_sdl_hid_open(const char *path) {
    CHECK(!strcmp(path, "pad path"));
    opens++;
    return open_fails ? NULL : &handle;
}
static void hos_sdl_hid_close(void *hid) { CHECK(hid == &handle); closes++; }
static void pad_headphones_forget(void *pad);
#include "cut/pads_headphones.inc"

int main(void) {
    int sdl_pad, other;
    void *pad = &sdl_pad;
    open_fails = 1;
    CHECK(hos_sdl_pad_headphones(pad) == -1 && opens == 1);
    CHECK(hos_sdl_pad_headphones(pad) == -1 && opens == 1);   /* (a failed open is not tried again for that pad) */
    hos_sdl_pad_close(pad);
    CHECK(pad_closes == 1);
    open_fails = 0, plugged = 1;   /* reconnected at the same address: its own open */
    CHECK(hos_sdl_pad_headphones(pad) == 1 && opens == 2);
    CHECK(hos_sdl_pad_headphones(pad) == 1 && opens == 2);   /* (nothing new: the last status) */
    hos_sdl_pad_close(pad);
    CHECK(closes == 1 && pad_closes == 2);
    CHECK(hos_sdl_pad_headphones(pad) == -1 && opens == 3);   /* not the old pad's 1 */
    plugged = 0;
    CHECK(hos_sdl_pad_headphones(pad) == 0);
    hos_sdl_pad_close(&other);   /* (another pad closed: this one's reader stays) */
    CHECK(closes == 1 && hos_sdl_pad_headphones(pad) == 0 && opens == 3);
    remote = 1;
    CHECK(hos_sdl_pad_headphones(pad) == 1 && builder_asks == 1 && opens == 3);
    CHECK(hos_sdl_pad_headphones(NULL) == -1 && builder_asks == 1);
    return LS_DONE();
}
