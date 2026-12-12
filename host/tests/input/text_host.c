/* rx_backend.c host_take_text and its queue (cut): typed text from the window to the Insert menu's field, in order. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef long LONG;
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static int locked;
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; CHECK(!locked); locked = 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; CHECK(locked); locked = 0; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG cmp) { LONG o = *p; if (o == cmp) *p = v; return o; }
#include "cut/text_enums.inc"
static int pastes;
void hos_display_paste(void) { pastes++; }
int hos_keyboard_counts(int key) { (void)key; return 1; }   /* (host/rx_backend.c's drain asks the keyboard policy: here it always counts) */
#include "cut/text_host.inc"
char *const composition_not_cut = text_compose;
static int take(int focus, uint32_t *out) { return host_take_text(focus, out, 512); }
int main(void) {
    uint32_t out[512];
    hos_text_put('a');   /* (no field has the keyboard: dropped) */
    CHECK(!hos_text_focus() && take(HOS_TEXT_OFF, out) == 0);
    CHECK(take(HOS_TEXT_ON, out) == 0 && hos_text_focus());
    hos_text_put('h'), hos_text_put('i'), hos_text_put(HOS_TEXT_KEY | 8);
    CHECK(take(HOS_TEXT_ON, out) == 3 && out[0] == 'h' && out[1] == 'i' && out[2] == (HOS_TEXT_KEY | 8));
    CHECK(take(HOS_TEXT_ON, out) == 0);
    /* (UTF-8, as SDL's text input gives it: each character's code point, whatever its length) */
    hos_text_put_utf8("a\xC3\xA9\xE4\xB8\xAD\xF0\x9F\x98\x80z", 0);
    CHECK(take(HOS_TEXT_ON, out) == 5 && out[0] == 'a' && out[1] == 0xE9 && out[2] == 0x4E2D && out[3] == 0x1F600 && out[4] == 'z');
    /* (a broken sequence left out, the byte that broke it read as a character of its own) */
    hos_text_put_utf8("\xC3(\xE4\xB8x\x80\xFFq", 0);
    CHECK(take(HOS_TEXT_ON, out) == 3 && out[0] == '(' && out[1] == 'x' && out[2] == 'q');
    /* (a paste: its first line alone; a typed line break is a character, which the menu leaves out) */
    hos_text_put_utf8("abc\r\ndef", 1);
    CHECK(take(HOS_TEXT_ON, out) == 3 && out[2] == 'c');
    hos_text_put_utf8("one\ntwo", 0);
    CHECK(take(HOS_TEXT_ON, out) == 7 && out[3] == '\n');
    hos_text_put_utf8(NULL, 1);
    CHECK(take(HOS_TEXT_ON, out) == 0);
    /* (taken in order a few at a time) */
    for (uint32_t c = 0; c < 10; c++) hos_text_put('0' + c);
    CHECK(host_take_text(HOS_TEXT_ON, out, 4) == 4 && out[3] == '3' && host_take_text(HOS_TEXT_ON, out, 64) == 6 && out[0] == '4');
    /* (the queue holds TEXT_QUEUE, the rest dropped) */
    for (int i = 0; i < TEXT_QUEUE + 50; i++) hos_text_put('x');
    CHECK(take(HOS_TEXT_ON, out) == TEXT_QUEUE);
    /* (Paste asks the window for the clipboard; the field losing the keyboard drops what was typed) */
    CHECK(take(HOS_TEXT_PASTE, out) == 0 && pastes == 1 && hos_text_focus());
    hos_text_put('q');
    CHECK(take(HOS_TEXT_OFF, out) == 0 && !hos_text_focus());
    hos_text_put('r');
    CHECK(take(HOS_TEXT_ON, out) == 0 && !locked);
    return 0;
}
