// A key the keyboard row refuses stays refused (#1563): judged at the window's key event (host/display.c WM_KEYDOWN,
// nn_hid.c keyboard_counts, cut), so a pad hot-plugged before the present neither loses an allowed press nor replays a
// refused one (Deck B: a confirm plus Steam's Escape); a held arrow repeats only if its press was taken (vk_ui_keys.h).
#include "check.h"
#include <cstdint>
#include "gpu/vk/vk_ui_keys.h"
using LONG = int;
using WPARAM = uintptr_t;
using LPARAM = intptr_t;
enum { VK_INSERT = 45, VK_UP = 38, VK_ESCAPE = 27, VK_F1 = 112, VK_RETURN = 13, VK_TAB = 9 };
static LONG pad_count_now;
static int row_mode, pending_key;
#define HOS_SETTING(field, otherwise) ((void)sizeof #field, (void)(otherwise), row_mode)
static int hos_input_held() { return 0; }
#include "cut/kmo_policy.inc"
static int hos_keyboard_counts(int vk) { return keyboard_counts(vk); }
static void hos_vk_note_key_press(unsigned key) { pending_key = (int)key; }
static void hos_keyboard_note_dropped() {}
static void win_keydown(int key) {
    const WPARAM wp = (WPARAM)key;
    const LPARAM lp = 0;
#include "cut/kmo_record.inc"
}
static int take() { const int key = pending_key; pending_key = 0; return key; }

TEST_CASE("the row is judged at the key's event") {
    for (int key : {VK_ESCAPE, VK_RETURN, VK_TAB, VK_UP}) {
        CAPTURE(key);
        row_mode = 0, pad_count_now = 1, win_keydown(key), pad_count_now = 0;
        CHECK(take() == 0);     // (Auto refused it beside a pad: not delivered once the pad went away)
        row_mode = 1, pad_count_now = 1, win_keydown(key), row_mode = 0;
        CHECK(take() == key);   // (a pad arriving before the present loses no allowed press)
        row_mode = 2, pad_count_now = 1, win_keydown(key), row_mode = 0, pad_count_now = 0;
        CHECK(take() == 0);     // (Off refused it: not replayed)
        win_keydown(key);
        CHECK(take() == key);   // (Auto without a pad)
    }
    row_mode = 2, pad_count_now = 1;
    for (int key : {VK_F1, VK_INSERT}) {
        win_keydown(key);
        CHECK(take() == key);   // (ways out recorded either way)
    }
}

TEST_CASE("only a taken press repeats") {
    mkwvk::ui_keys::HeldRepeats refused, accepted;
    const int64_t t = 1000000000LL;
    row_mode = 0, pad_count_now = 1, win_keydown(VK_UP);
    CHECK(!refused.tick(take() == VK_UP, true, t));
    pad_count_now = 0;
    for (int64_t later : {400000000LL, 1200000000LL}) CHECK(!refused.tick(take() == VK_UP, true, t + later));
    row_mode = 1, pad_count_now = 1, win_keydown(VK_UP);
    CHECK(!accepted.tick(take() == VK_UP, true, t));
    CHECK(!accepted.tick(false, true, t + 300000000LL));   // (no repeat before 0.35 s)
    CHECK(accepted.tick(false, true, t + 400000000LL));
    CHECK(!accepted.tick(false, false, t + 500000000LL));
    CHECK(!accepted.tick(false, true, t + 900000000LL));   // (down again without a press)
}
