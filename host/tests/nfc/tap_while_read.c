/* Tap tag (hos_nfc_tap, host/nn_nfp.c, cut) while the game has found or is reading a tag: on the console the first figure
   is lifted off the reader before another goes on, so the game is told its tag is gone (the state "removed") and finds the
   new one when it looks again (StopDetection and StartDetection, cut: the new tag stays on the reader through them,
   however many times the game stops first; so does one tapped before the game asks). It was given the new tag's bytes and
   application area in the middle of its read instead, the state left at found or mounted: its tag info of one figure and
   its model of the other, and its Flush written into the other's area file. The same figure's tag (its UID and model,
   whatever its other bytes; another UID or another model is another figure's) changes nothing, its area perhaps set and
   not yet flushed kept; a file that is no tag's leaves the tag held as it was, read or not (the one held after a swap
   too). A tap while the game looks for a tag, or asks for none, taking a tag off, and StopDetection after a read, as
   before. Made-up tags, no dumps. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct { uint64_t x[8]; } Ctx;
#define HLE(name) static void name(Ctx *c)
#define RET(v) (c->x[0] = (uint64_t)(v))
#define TAG_SIZE 540
enum { ST_INIT = 0, ST_SEARCHING = 1, ST_FOUND = 2, ST_REMOVED = 3, ST_MOUNTED = 4, ST_UNAVAILABLE = 5 };
typedef struct { char name[128]; char path[600]; } NfcFile;
static int nfc_lk, locked, nfc_n = 8, tag_held, dev_state, area_open, area_loads;
static NfcFile nfc_files[8] = {{"A", "a.bin"},       {"B", "b.bin"},
                               {"A again", "a2.bin"}, {"A, 532 bytes", "c.bin"},
                               {"Z", "z.bin"},        {"D: A's model, another UID", "d.bin"},
                               {"E: A's UID, another model", "e.bin"},
                               {"F: A's model, its UID's second part another", "f.bin"}};
static uint8_t tag[TAG_SIZE], area_of;   /* (area_of: the first UID byte of the tag whose area was last loaded) */
static char tag_name[128];
static void AcquireSRWLockExclusive(int *lock) { (void)lock; locked++; }
static void ReleaseSRWLockExclusive(int *lock) { (void)lock; locked--; }
static void hos_log(const char *fmt, ...) { (void)fmt; }
/* (a.bin and a2.bin: one figure's bytes; c.bin the same figure's UID and model, its last pages not there (zeros); b.bin
   another figure; d.bin A's model with another UID, e.bin A's UID with another model, f.bin A's but for the UID's second
   part (bytes 4-7); z.bin no tag's: as load_tag does, the output cleared before it is refused) */
static void figure(uint8_t out[TAG_SIZE], uint8_t uid0, uint8_t model0) {
    memset(out, 0x11, TAG_SIZE);
    out[0] = uid0;
    out[0x0c] = 0xf1, out[0x0d] = 0x10, out[0x0e] = 0xff, out[0x0f] = 0xee;
    out[0x54] = model0, out[0x5b] = 0x02;
}
static int load_tag(const char *path, uint8_t out[TAG_SIZE]) {
    memset(out, 0, TAG_SIZE);
    if (path[0] == 'z') return 0;
    figure(out, path[0] == 'b' ? 0xb0 : path[0] == 'd' ? 0xd0 : 0xa0, path[0] == 'b' ? 0xb0 : path[0] == 'e' ? 0xe0 : 0xa0);
    if (path[0] == 'c') memset(out + 532, 0, TAG_SIZE - 532);
    if (path[0] == 'f') out[5] = 0xf5;
    return 1;
}
static void area_load(void) { area_loads++, area_of = tag[0], area_open = 0; }
#include "cut/nfc_tap.inc"
#include "cut/nfc_detection.inc"

static int fails;
static void expect(int ok, const char *what) {
    if (!ok) printf("FAIL %s\n", what), fails++;
}
static int is_a(void) {
    uint8_t a[TAG_SIZE];
    figure(a, 0xa0, 0xa0);
    return !memcmp(tag, a, TAG_SIZE);
}
static void detection(int start) {
    Ctx c = {{0}};
    if (start) _ZN2nn3nfp14StartDetectionERKNS0_12DeviceHandleE(&c);
    else _ZN2nn3nfp13StopDetectionERKNS0_12DeviceHandleE(&c);
}
/* Figure A held and the game at `state` with it, its area open; then `index` tapped, what it returns */
static int after(int state, int index) {
    tag_held = 0, dev_state = ST_SEARCHING, area_open = 0;
    expect(hos_nfc_tap(0) == 1 && dev_state == ST_FOUND && is_a(), "A tapped while the game looks: found");
    dev_state = state, area_open = state == ST_MOUNTED, area_loads = 0;
    const int r = hos_nfc_tap(index);
    expect(locked == 0, "the lock let go");
    return r;
}
int main(void) {
    for (int state = ST_FOUND; state <= ST_MOUNTED; state += ST_MOUNTED - ST_FOUND) {
        const char *at = state == ST_FOUND ? "found" : "mounted";
        char what[200];
        expect(after(state, 1) == 1, "B tapped");
        snprintf(what, sizeof what, "B tapped while A is %s: A is taken off (removed), the game reads nothing more of it", at);
        expect(dev_state == ST_REMOVED && area_open == 0, what);
        snprintf(what, sizeof what, "B tapped while A is %s: B held for the game's next look, with its own area", at);
        expect(tag_held && tag[0] == 0xb0 && !strcmp(tag_name, "B") && area_loads == 1 && area_of == 0xb0, what);
        detection(0);
        detection(1);
        snprintf(what, sizeof what, "B tapped while A is %s: the game stops and looks again, and finds B", at);
        expect(dev_state == ST_FOUND && tag_held && tag[0] == 0xb0, what);

        after(state, 1);
        detection(0);
        detection(0);
        detection(1);
        snprintf(what, sizeof what, "B tapped while A is %s: the game stops twice, looks again, and finds B", at);
        expect(dev_state == ST_FOUND && tag_held && tag[0] == 0xb0, what);

        for (int index = 5; index <= 7; index++) {
            expect(after(state, index) == 1, "another figure tapped");
            snprintf(what, sizeof what, "%s tapped while A is %s: another figure's tag, A taken off, it held with its area",
                     nfc_files[index].name, at);
            expect(dev_state == ST_REMOVED && area_open == 0 && tag_held && !is_a() && area_loads == 1 &&
                       !strcmp(tag_name, nfc_files[index].name), what);
        }

        for (int index = 2; index <= 3; index++) {
            expect(after(state, index) == 1, "A's figure tapped again");
            snprintf(what, sizeof what, "%s tapped while A is %s: nothing changes, the tag as it was, its area kept",
                     nfc_files[index].name, at);
            expect(dev_state == state && area_open == (state == ST_MOUNTED) && area_loads == 0 && is_a() &&
                       !strcmp(tag_name, "A"), what);
        }

        expect(after(state, 4) == 0, "a file that is no tag's refused");
        snprintf(what, sizeof what, "a file that is no tag's tapped while A is %s: A read on as it was", at);
        expect(dev_state == state && area_open == (state == ST_MOUNTED) && area_loads == 0 && tag_held && is_a(), what);

        after(state, 1);
        expect(hos_nfc_tap(4) == 0, "a file that is no tag's refused");
        detection(0);
        detection(1);
        snprintf(what, sizeof what, "B tapped while A is %s, then a file that is no tag's: the game looks again and finds B", at);
        expect(dev_state == ST_FOUND && tag_held && tag[0] == 0xb0 && tag[0x54] == 0xb0 && !strcmp(tag_name, "B"), what);
    }
    /* (as before) */
    tag_held = 0, dev_state = ST_INIT, area_loads = 0;
    expect(hos_nfc_tap(1) == 1 && dev_state == ST_INIT && tag_held && tag[0] == 0xb0 && area_loads == 1,
           "B tapped while the game asks for no tag: held, the state as it was");
    expect(hos_nfc_tap(4) == 0 && tag_held && tag[0] == 0xb0 && !strcmp(tag_name, "B"),
           "a file that is no tag's tapped while B waits for the game: B held as it was");
    detection(0);
    detection(1);
    expect(dev_state == ST_FOUND && tag_held && tag[0] == 0xb0,
           "B tapped before the game asks, the game stops then looks: B found");
    dev_state = ST_REMOVED, area_loads = 0;
    expect(hos_nfc_tap(0) == 1 && dev_state == ST_REMOVED && is_a() && area_loads == 1,
           "A tapped after a removal: held, still removed until the game looks again");
    after(ST_MOUNTED, -1);
    expect(dev_state == ST_REMOVED && !tag_held, "the tag taken off while mounted: removed");
    detection(0);
    expect(dev_state == ST_INIT && !tag_held, "the game stops after the tag was taken off: none held");
    after(ST_MOUNTED, 2);
    detection(0);
    expect(dev_state == ST_INIT && !tag_held && !area_open, "the game stops after its read: the tag taken off with it");
    detection(1);
    expect(dev_state == ST_SEARCHING, "the game looks again: nothing there until a tag is tapped");
    return fails != 0;
}
