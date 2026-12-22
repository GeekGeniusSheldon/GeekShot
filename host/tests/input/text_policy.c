/* The Keyboard row against typed text (#2434): rx_backend.c's queue refuses a key at its event when the row drops the
   keyboard (so no backlog replays on re-enable), while a controller's paste (display.c's clipboard) always arrives. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "c_check.h"
typedef long LONG;
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG cmp) { LONG o = *p; if (o == cmp) *p = v; return o; }
#include "cut/text_enums.inc"
static int row, pad_count_now;   /* (not "mode": keyboard_counts has a local of that name) */
#define HOS_SETTING(field, otherwise) ((void)sizeof #field, (void)(otherwise), row)
static int hos_input_held(void) { return 0; }
volatile int hos_scene_rgba16f;
void hos_display_text_area(void) {}
void hos_display_clipboard(void) {}
void hos_display_paste(void) {}
int hos_popout_focused(void) { return 0; }   /* (host/display.c, posix/display_sdl.c: none) */
#include "cut/text_policy_counts.inc"
int hos_keyboard_counts(int key) { return keyboard_counts(key); }
#include "cut/text_policy_queue.inc"
typedef uint16_t WCHAR;
typedef int HWND;
typedef const void *HANDLE;
enum { CF_UNICODETEXT = 13 };
static const WCHAR clipboard[] = {'1', '9', '2', '0', 'x', '8', '0', '0', 0xD83D, 0xDE00, '\n', 'x', 0};
static int OpenClipboard(HWND w) { (void)w; return 1; }
static HANDLE GetClipboardData(int kind) { (void)kind; return clipboard; }
static const void *GlobalLock(HANDLE h) { return h; }
static void GlobalUnlock(HANDLE h) { (void)h; }
static void CloseClipboard(void) {}
#include "cut/text_policy_clipboard.inc"
static int take(int focus, uint32_t *out) { return host_take_text(focus, out, 512); }
int main(void) {
    uint32_t out[512];
    const int modes[] = {0, 2};   /* (Auto with a pad, Off) */
    CHECK(take(HOS_TEXT_ON, out) == 0);
    for (int k = 0; k < 2; k++) {
        row = modes[k], pad_count_now = 1;
        hos_text_put('9'), hos_text_put(HOS_TEXT_KEY | 27), hos_text_put(HOS_TEXT_KEY | 13);
        CHECK(take(HOS_TEXT_ON, out) == 0);
        row = 1;
        CHECK(take(HOS_TEXT_ON, out) == 0);   /* (no backlog on re-enable) */
        hos_text_put('8'), hos_text_put(HOS_TEXT_KEY | 13);
        CHECK(take(HOS_TEXT_ON, out) == 2 && out[0] == '8' && out[1] == (HOS_TEXT_KEY | 13));
        row = modes[k];
        CHECK(take(HOS_TEXT_PASTE, out) == 0);
        hos_text_put('x'), hos_text_put(HOS_TEXT_KEY | 27);
        hos_text_put_utf8("1920x800\nnot pasted", 1);
        CHECK(take(HOS_TEXT_ON, out) == 8 && out[0] == '1' && out[7] == '0');
        for (int i = 0; i < 80; i++) hos_text_put_utf8("1", 1);   /* (refused keys never queue, even behind a paste) */
        for (int i = 0; i < 80; i++) hos_text_put(HOS_TEXT_KEY | 27);
        CHECK(host_take_text(HOS_TEXT_ON, out, 64) == 64);
        row = 1;
        CHECK(take(HOS_TEXT_ON, out) == 16);
        CHECK(take(HOS_TEXT_ON, out) == 0);
    }
    row = 0, pad_count_now = 0;   /* (Auto without a pad: typing) */
    hos_text_put('7');
    CHECK(take(HOS_TEXT_ON, out) == 1 && out[0] == '7');
    row = 2, pad_count_now = 1;
    hos_text_put('x'), paste_clipboard(1);
    CHECK(take(HOS_TEXT_ON, out) == 9 && out[0] == '1' && out[8] == 0x1F600);
    return LS_DONE();
}
