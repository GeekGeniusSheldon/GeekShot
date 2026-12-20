/* The ocarina note layer (host/nn_hid.c): during the game's button note wait a bound note row drives hos_oc_note_bits and
   its keys and pad inputs press nothing else, and a row's column replaces its Switch button's in that column alone;
   unbound rows, the microphone wait and no wait change nothing; the wait gone stale gives the keys back; a row on a way
   of the right stick plays its note there and takes the stick from the camera while the ocarina waits. */
#define _CRT_SECURE_NO_WARNINGS
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "gpu/vk/vk_api.h"
#include "host/hold_toggle.h"
typedef long LONG;
typedef unsigned long DWORD;
#define VK_LBUTTON 0x01
#define VK_RBUTTON 0x02
#define VK_MBUTTON 0x04
#define VK_XBUTTON1 0x05
#define VK_XBUTTON2 0x06
#define VK_TAB 0x09
#define VK_RETURN 0x0D
#define VK_SHIFT 0x10
#define VK_CONTROL 0x11
#define VK_MENU 0x12
#define VK_CAPITAL 0x14
#define VK_SPACE 0x20
#define VK_LEFT 0x25
#define VK_UP 0x26
#define VK_RIGHT 0x27
#define VK_DOWN 0x28
#define VK_NUMPAD0 0x60
#define VK_NUMPAD2 0x62
#define VK_NUMPAD4 0x64
#define VK_NUMPAD6 0x66
#define VK_NUMPAD8 0x68
#define MAX_PATH 260
static LONG InterlockedExchange(volatile LONG *p, LONG v) { LONG o = *p; *p = v; return o; }
typedef int SRWLOCK;   /* (host/nn_hid.c guards the pad table with these since #1990) */
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockExclusive(SRWLOCK *p) { (void)p; }
static void AcquireSRWLockShared(SRWLOCK *p) { (void)p; }
static void ReleaseSRWLockShared(SRWLOCK *p) { (void)p; }
static LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG c) { LONG o = *p; if (o == c) *p = v; return o; }
static void Sleep(int ms) { (void)ms; }
static void hos_log(const char *f, ...) { (void)f; }
static int64_t oc_now = 0;
static int64_t hos_now_ns(void) { return oc_now; }
static const char *ini_dir;
#ifdef _WIN32
#define EXE_SEP "\\"
#else
#define EXE_SEP "/"
#endif
static DWORD GetModuleFileNameA(void *m, char *b, DWORD n) { (void)m; return (DWORD)snprintf(b, n, "%s" EXE_SEP "longshot.exe", ini_dir); }
#define hos_game_path_a(b,n) GetModuleFileNameA(0,b,n)
static const char *hos_options_file(void) {   /* (host/options_path.c: here, beside the exe) */
    static char p[600];
    DWORD n = GetModuleFileNameA(0, p, 560);
    while (n && p[n - 1] != 92 && p[n - 1] != 47) n--;
    snprintf(p + n, sizeof p - n, "longshot_options.ini");
    return p;
}
#include "host/tests/game_options_stub.h"
#include "host/tests/game_binds_stub.h"
static int held[256];
static int key(int vk) { return held[vk & 255]; }
static int oc_menu, oc_front = 1;   /* (oc_pad_word shares read_input's gates: the Insert menu, the pads held after it, the window) */
int rx_option(int id, int otherwise) { return id == 1 ? oc_menu : otherwise; }
/* (the game's settings by field, as the host reads them: the Invert camera rows, which the right stick's ways undo) */
static int oc_invert_x, oc_invert_y;
static int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "invert_camera_x") ? oc_invert_x : !strcmp(field, "invert_camera_y") ? oc_invert_y : otherwise;
}
/* (host/game_settings.h's reader: a field of the game's snapshot, game/settings_abi.h, or the compile stops) */
#define HOS_SETTING(field, otherwise) ((void)sizeof(((const LsSettings *)0)->field), setting_value(#field, (otherwise)))
static int hos_input_held(void) { return oc_menu; }   /* (host/game_settings.h: the Insert menu holds the input) */
static int game_in_front(void) { return oc_front; }
static int oc_behind;   /* (the pads count behind other windows: the Controller in background row, or the VR controllers) */
#define PADS_IN_BACKGROUND_SETTING 0
static int pads_in_background(const char *env, int menu) { (void)env, (void)menu; return oc_behind; }
/* (game/game.h's note wait, as the game side answers it: hos_oc_wait set by the cases as the ocarina sites set it, a
   button wait with no new beat for 500 ms over at the poll) */
static int hos_oc_wait, hos_oc_last_kind;
static unsigned hos_oc_beat;
int game_note_wait(void) { return hos_oc_wait; }
int game_note_kind(void) { return hos_oc_last_kind; }
int game_note_wait_poll(void) {
    static unsigned last_beat;
    static int64_t beat_ns;
    if (hos_oc_wait == 1) {
        if (hos_oc_beat != last_beat) last_beat = hos_oc_beat, beat_ns = hos_now_ns();
        else if (hos_now_ns() - beat_ns > 500000000LL) hos_oc_wait = 0;
    }
    return hos_oc_wait;
}
#include "c_check.h"
#include "host/kmap_down.h"
#include "cut/pads_ocarina.inc"
static void release(void) { memset(held, 0, sizeof held); }
/* what read_input()'s Switch-key loop does with bound_down, and pads_read's with the pad table */
static uint64_t switch_bits(void) {
    uint64_t b = 0;
    for (int i = 0; i < HOS_SW_N; i++) if (bound_down(i, 0)) b |= 1ULL << i;
    return b;
}
static uint64_t pad_bits(uint64_t raw) {
    uint64_t b = 0;
    for (int i = 0; i < HOS_SW_N; i++) {
        const int a = binds.pad[i][0], alt = binds.pad[i][1];
        if ((a >= 0 && (raw >> a & 1) && !(oc_consumed_pads >> a & 1)) ||
            (alt >= 0 && (raw >> alt & 1) && !(oc_consumed_pads >> alt & 1))) b |= 1ULL << i;
    }
    return b;
}
int main(int argc, char **argv) {
    (void)argc;
    ini_dir = argv[1];
    binds_load();
    /* (unset) rows the player never bound change nothing: the game's own note buttons play on */
    hos_oc_wait = 1, hos_oc_beat++;
    release(), held['Q'] = held['E'] = 1;   /* the l and a rows' own keys */
    oc_notes();
    CHECK(hos_oc_note_bits == 0);
    const uint64_t own = switch_bits();
    CHECK((own & (1ULL << HOS_SW_L)) && (own & (1ULL << HOS_SW_A)));
    CHECK(oc_pad_word(own) == own);   /* nothing stripped: the Xbox / PC layout's B still puts the ocarina away */
    hos_oc_wait = 0;
    /* the rest of this test is a player who bound the rows: only then does the layer take the buttons over */
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_L, 0, VK_NUMPAD0);
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_R, 0, VK_NUMPAD2);
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_A, 0, VK_NUMPAD4);
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_Y, 0, VK_NUMPAD6);
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_X, 0, VK_NUMPAD8);
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_L, 0, HOS_PAD_LSHOULDER);
    /* (a) NumPad 4 is the (A) note and also bound to D-pad down: during the wait it is only the note */
    game_bind(HOS_BIND_KEY, HOS_SW_DOWN, 0, VK_NUMPAD4);   /* shared: both rows hold it */
    hos_oc_wait = 1;
    release(), held[VK_NUMPAD4] = held['2'] = 1;
    oc_notes();
    CHECK((hos_oc_note_bits & (1ULL << 2)) != 0);
    CHECK(!(switch_bits() & (1ULL << HOS_SW_DOWN)));            /* consumed as the note */
    CHECK((switch_bits() & (1ULL << HOS_SW_UP)) != 0);          /* the D-pad's own key still works */
    /* (b) a note key shared with a Move/Cam row: its stick contribution reads nothing during the wait */
    game_bind(HOS_BIND_KEY, HOS_KEY_MOVE_LEFT, 0, VK_NUMPAD2);
    hos_oc_wait = 1;
    release(), held[VK_NUMPAD2] = 1;
    oc_notes();
    CHECK((hos_oc_note_bits & (1ULL << 1)) != 0);
    CHECK(!bound_down(HOS_KEY_MOVE_LEFT, 0));
    /* (c) the (L) note's pad input is the l row's (both HOS_PAD_LSHOULDER by default): during the wait the pad
       gives the note, not L; and the row has a key too (NumPad 0), so l's own key 'Q' gives no L either */
    hos_oc_wait = 1;
    release();
    pad_raw_now = 1 << HOS_PAD_LSHOULDER;
    oc_notes();
    CHECK((hos_oc_note_bits & 1ULL) != 0);
    CHECK((pad_bits(1ULL << HOS_PAD_LSHOULDER) & (1ULL << HOS_SW_L)) == 0);
    held['Q'] = 1;
    oc_notes();
    CHECK((switch_bits() & (1ULL << HOS_SW_L)) == 0);
    pad_raw_now = 0;
    /* (d) wait off: the note bits are clear and nothing is consumed */
    hos_oc_wait = 0;
    release(), held[VK_NUMPAD4] = 1;
    oc_notes();
    CHECK(hos_oc_note_bits == 0);
    CHECK((switch_bits() & (1ULL << HOS_SW_DOWN)) != 0);
    /* (e) the microphone wait: notes clear, nothing consumed, humming is the game's own path */
    hos_oc_wait = 2;
    oc_notes();
    CHECK(hos_oc_note_bits == 0);
    CHECK((switch_bits() & (1ULL << HOS_SW_DOWN)) != 0);
    /* (f) the word the game polls: during the button wait the five note buttons are the controls and nothing
       else; native presses of A/X/Y/L/R cannot reach the game's note code */
    hos_oc_wait = 1;
    release();
    held[VK_NUMPAD2] = held['Q'] = held['E'] = 1;   /* the (R) note; keys of the l and a rows */
    oc_notes();
    const uint64_t raww = switch_bits();
    CHECK(!(raww & (1ULL << HOS_SW_L)) && !(raww & (1ULL << HOS_SW_A)));   /* (the rows' keys replace the buttons' keys) */
    const uint64_t w = oc_pad_word(raww);
    CHECK((w & (1ULL << HOS_SW_R)) && !(w & (1ULL << HOS_SW_L)) && !(w & (1ULL << HOS_SW_A)));
    CHECK((w & (1ULL << HOS_SW_X)) == 0 && (w & (1ULL << HOS_SW_Y)) == 0);
    /* (g) mic wait: the word is the player's own, untouched */
    hos_oc_wait = 2;
    oc_notes();
    CHECK(oc_pad_word(raww) == raww);
    /* (h) the song lesson (kind 2) as any other wait: the icons show the rows' inputs there too, so the buttons the rows
       replace play nothing */
    hos_oc_wait = 1;
    hos_oc_last_kind = 2;
    oc_notes();
    CHECK(switch_bits() == raww);
    CHECK((oc_pad_word(raww) & (1ULL << HOS_SW_R)) != 0 && (oc_pad_word(raww) & (1ULL << HOS_SW_L)) == 0);
    hos_oc_last_kind = 1;
    /* (i) a mouse button is never a note: a note row does not accept one */
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_A, 1, VK_LBUTTON);
    CHECK(game_binding(HOS_BIND_KEY, HOS_KEY_OC_NOTE_A, 1) == 0);
    game_bind(HOS_BIND_KEY, HOS_SW_Y, 0, VK_LBUTTON);   /* a normal row still takes the mouse button */
    CHECK(game_binding(HOS_BIND_KEY, HOS_SW_Y, 0) == VK_LBUTTON);
    /* (j) the note window shares read_input's own gates: Insert menu open, or the game behind another window, and
       the word the game reads is the player's own; a pad input still held since the menu plays no note */
    release(), held[VK_NUMPAD2] = held['Q'] = held['E'] = 1;
    hos_oc_wait = 1;
    oc_notes();
    const uint64_t raw2 = switch_bits();
    uint64_t w2 = oc_pad_word(raw2);
    CHECK((w2 & (1ULL << HOS_SW_R)) && !(w2 & (1ULL << HOS_SW_L)));
    oc_menu = 1;
    CHECK(oc_pad_word(raw2) == raw2);
    oc_menu = 0;
    pad_raw_now = 1 << HOS_PAD_LSHOULDER;   /* (the (L) note's pad input, held since the menu) */
    pad_after_menu = 1ULL << HOS_PAD_LSHOULDER;
    oc_notes();
    CHECK(!(hos_oc_note_bits & 1ULL) && !(oc_pad_word(raw2) & (1ULL << HOS_SW_L)));
    CHECK(oc_pad_word(raw2) & (1ULL << HOS_SW_R));   /* (the keys' notes still play) */
    pad_after_menu = 0;   /* (let go and pressed again) */
    oc_notes();
    CHECK((hos_oc_note_bits & 1ULL) && (oc_pad_word(raw2) & (1ULL << HOS_SW_L)));
    pad_raw_now = 0;
    oc_notes();
    oc_front = 0;
    CHECK(oc_pad_word(raw2) == raw2);
    /* (j2) behind other windows with the pads counting there: the pads' notes play, the keyboard's do not (it is the
       window in front's) */
    oc_behind = 1;
    CHECK(!(oc_pad_word(0) & (1ULL << HOS_SW_R)));   /* (the r row's key, held) */
    pad_raw_now = 1 << HOS_PAD_LSHOULDER;            /* (the l row's pad input) */
    oc_notes();
    CHECK(oc_pad_word(0) == 1ULL << HOS_SW_L);
    oc_front = 1;   /* (in front: both) */
    CHECK(oc_pad_word(0) == ((1ULL << HOS_SW_L) | (1ULL << HOS_SW_R)));
    /* (j3) an exclusive source (the control bridge's, HOS_INPUT_EXCLUSIVE's script: read_input keeps the player's devices
       out) gives the game its word as it is, in front or behind: no note of the player's pads or keys is put in */
    sprint_excluded = 1;
    CHECK(oc_pad_word(0) == 0 && oc_pad_word(raw2) == raw2);
    oc_front = 0, oc_behind = 1;
    CHECK(oc_pad_word(0) == 0 && oc_pad_word(raw2) == raw2);
    sprint_excluded = 0;
    oc_front = 0, oc_behind = 0, pad_raw_now = 0;
    oc_notes();
    oc_front = 1;
    CHECK((oc_pad_word(raw2) & (1ULL << HOS_SW_R)) && !(oc_pad_word(raw2) & (1ULL << HOS_SW_L)));
    /* (k) a wait that goes off at the poll (the game side's NotePoll ends a button wait nobody ticked for half a second:
       its own test is game/crates/game-core video.rs a_wait_nobody_ticks_goes_stale; the stand-in above does the same, so the
       500 ms here is the stand-in's): the host must give the shared keys back at once, and take them again when a live
       action re-arms the wait, or they stay eaten forever. What is checked is the host's side of it */
    hos_oc_beat++;
    oc_now = 1000000000LL;
    oc_notes();
    CHECK(hos_oc_wait == 1);
    CHECK((oc_pad_word(raw2) & (1ULL << HOS_SW_R)) && !(oc_pad_word(raw2) & (1ULL << HOS_SW_L)));
    oc_now = 1600000000LL;   /* 600 ms with no beat: the wait was left behind */
    oc_notes();
    CHECK(hos_oc_wait == 0);
    CHECK(oc_pad_word(raw2) == raw2);
    CHECK((switch_bits() & (1ULL << HOS_SW_L)) && (switch_bits() & (1ULL << HOS_SW_A)));   /* the eaten keys live again */
    hos_oc_wait = 1, hos_oc_beat++;       /* and a live action re-arms the guard */
    oc_notes();
    CHECK((oc_pad_word(raw2) & (1ULL << HOS_SW_R)) && !(oc_pad_word(raw2) & (1ULL << HOS_SW_L)));
    /* (l) a note row on a way of the right stick (binds pad_takes: the note rows alone take one), as the N64's C buttons
       played them (kingo's #1303 layout: R (F) down, A (A) right, Y (B) left, X (high D) up): the way plays its note, in
       the song lesson too, and while the wait is on the stick is the notes', pads_read giving the camera nothing */
    hos_oc_wait = 1;
    release();
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_L, 0, -1);   /* (the (L) row: its key alone from here, (a)'s LB let go) */
    static const int way[4] = {HOS_PAD_RS_DOWN, HOS_PAD_RS_RIGHT, HOS_PAD_RS_LEFT, HOS_PAD_RS_UP};
    static const uint64_t row_sw[4] = {1ULL << HOS_SW_R, 1ULL << HOS_SW_A, 1ULL << HOS_SW_Y, 1ULL << HOS_SW_X};
    for (int k = 0; k < 4; k++) game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R + k, 0, way[k]);
    for (int kind = 1; kind <= 2; kind++) {
        hos_oc_last_kind = kind;
        for (int k = 0; k < 4; k++) {
            hos_oc_beat++;
            pad_raw_now = 1 << way[k];
            oc_notes();
            CHECK(hos_oc_note_bits == 1ULL << (k + 1));
            CHECK(hos_oc_note_pad_bits == 1ULL << (k + 1));
            CHECK((oc_consumed_pads & HOS_PAD_RS_MASK) == HOS_PAD_RS_MASK);   /* (every bound way: pads_read zeroes the stick) */
            CHECK(oc_pad_word(0) == row_sw[k]);
        }
    }
    hos_oc_last_kind = 1;
    /* the ways' rows replace their Switch buttons' controller inputs (the per-column rule): the controller's A plays no
       A note; L, whose row has no pad input, still plays on its button */
    hos_oc_beat++;
    pad_raw_now = 0;
    oc_notes();
    CHECK(oc_consumed_pads & (1ULL << sampled_pad(HOS_SW_A, 0)));
    CHECK(!(oc_consumed_pads & (1ULL << sampled_pad(HOS_SW_L, 0))));
    /* one way bound: the whole stick is the notes' while the wait is on */
    for (int k = 1; k < 4; k++) game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R + k, 0, -1);
    hos_oc_beat++;
    oc_notes();
    CHECK((oc_consumed_pads & HOS_PAD_RS_MASK) == 1ULL << HOS_PAD_RS_DOWN);
    /* none bound: the stick plays nothing and stays the camera's */
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R, 0, -1);
    hos_oc_beat++;
    pad_raw_now = 1 << HOS_PAD_RS_DOWN;
    oc_notes();
    CHECK(!(hos_oc_note_bits & (1ULL << 1)) && !(oc_consumed_pads & HOS_PAD_RS_MASK));
    /* the ocarina put away: the stick is the camera's again, the row bound or not */
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R, 0, HOS_PAD_RS_DOWN);
    hos_oc_wait = 0;
    oc_notes();
    CHECK(hos_oc_note_bits == 0 && !(oc_consumed_pads & HOS_PAD_RS_MASK));
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R, 0, -1);
    pad_raw_now = 0;
    /* (n) a note row's column replaces its Switch button's in that column alone (#4349): a row with a key leaves the
       controller's button playing its note, a row with a pad input leaves the button's keys playing it; the song lesson
       as any other wait */
    hos_oc_last_kind = 1;
    for (int r = HOS_KEY_OC_NOTE_L; r <= HOS_KEY_OC_NOTE_X; r++) game_bind(HOS_BIND_KEY, r, 0, 0);
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_L, 0, -1);
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_R, 0, VK_NUMPAD2);     /* the (R) row: a key alone */
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_Y, 0, HOS_PAD_DOWN);   /* the (Y) row: a pad input alone */
    game_bind(HOS_BIND_KEY, HOS_SW_Y, 0, 'F');                      /* (Y on a key: the mouse's buttons are read apart) */
    hos_oc_wait = 1, hos_oc_beat++;
    release();
    oc_notes();
    const int r_pad = binds.pad[HOS_SW_R][0], y_pad = binds.pad[HOS_SW_Y][0];
    CHECK(r_pad >= 0 && y_pad >= 0 && y_pad != HOS_PAD_DOWN);
    const uint64_t sw_r = 1ULL << HOS_SW_R, sw_y = 1ULL << HOS_SW_Y;
    for (int lesson = 0; lesson < 2; lesson++) {
        hos_oc_last_kind = lesson ? 2 : 1;
        release(), pad_raw_now = 1 << r_pad;   /* the controller's R: its column has no row input */
        oc_notes();
        CHECK(oc_pad_word(pad_bits(pad_raw_now) | switch_bits()) & sw_r);
        release(), pad_raw_now = 0, held['R'] = 1;   /* R's key: the row's key plays the note in its place */
        oc_notes();
        CHECK(!(oc_pad_word(pad_bits(0) | switch_bits()) & sw_r));
        held[VK_NUMPAD2] = 1;
        oc_notes();
        CHECK(oc_pad_word(pad_bits(0) | switch_bits()) & sw_r);
        release(), held['F'] = 1;   /* Y's key: its column has no row input */
        oc_notes();
        CHECK(oc_pad_word(pad_bits(0) | switch_bits()) & sw_y);
        release(), pad_raw_now = 1 << y_pad;   /* the controller's Y: the row's pad input plays the note in its place */
        oc_notes();
        CHECK(!(oc_pad_word(pad_bits(pad_raw_now) | switch_bits()) & sw_y));
        pad_raw_now = 1 << HOS_PAD_DOWN;
        oc_notes();
        const uint64_t down = oc_pad_word(pad_bits(pad_raw_now) | switch_bits());
        CHECK((down & sw_y) && !(down & (1ULL << HOS_SW_DOWN)));
    }
    hos_oc_last_kind = 1, hos_oc_wait = 0, pad_raw_now = 0;
    release();
    oc_notes();
    /* (o) a Toggle (the Controls page's hold toggles, hold_toggle_apply) latched on a note's Switch button before the
       ocarina came out: when the note's row replaces an input of that button, the latch plays no note while the wait
       lasts (the retired row's N64 / GameCube kept it out too); a latch made during the wait, by an input the row leaves
       to the button, plays it as before, and with no row the latch is the game's button as before */
    game_bind(HOS_BIND_KEY, HOS_KEY_OC_NOTE_R, 0, 0);
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R, 0, HOS_PAD_RS_DOWN);   /* the (R) row on the stick: R's controller input replaced */
    toggles.latched = sw_r;   /* (R latched before the wait: the shield) */
    oc_notes();
    CHECK(oc_pad_word(sw_r) == sw_r);   /* no wait: the game's R */
    hos_oc_wait = 1, hos_oc_beat++;
    oc_notes();
    CHECK(!(oc_pad_word(sw_r) & sw_r));   /* the latch carried in plays no F */
    oc_notes();
    CHECK(!(oc_pad_word(sw_r) & sw_r));   /* nor at the next read */
    toggles.latched = 0;   /* let go, then latched again in the wait by R's key (the column the row leaves to R) */
    oc_notes();
    toggles.latched = sw_r;
    oc_notes();
    CHECK(oc_pad_word(sw_r) & sw_r);
    game_bind(HOS_BIND_PAD, HOS_KEY_OC_NOTE_R, 0, -1);   /* no row on R: a latch carried in is the game's R */
    hos_oc_wait = 0;
    oc_notes();
    hos_oc_wait = 1, hos_oc_beat++;
    oc_notes();
    CHECK(oc_pad_word(sw_r) & sw_r);
    toggles.latched = 0, hos_oc_wait = 0;
    oc_notes();
    /* (m) the stick's ways as pads_read makes them: past half way by its main axis, as the player holds it (the
       Invert camera rows, which pads_read's readers already applied, undone), nothing near the middle */
    {
        const int32_t up[4] = {0, 0, 0, 30000}, right[4] = {0, 0, 30000, -2000}, half[4] = {0, 0, 16000, 16000};
        const int32_t down_left[4] = {0, 0, -20000, -25000}, left_up[4] = {0, 0, -25000, 20000};
        CHECK(pad_right_stick_way(up) == 1ULL << HOS_PAD_RS_UP);
        CHECK(pad_right_stick_way(right) == 1ULL << HOS_PAD_RS_RIGHT);
        CHECK(pad_right_stick_way(half) == 0);
        CHECK(pad_right_stick_way(down_left) == 1ULL << HOS_PAD_RS_DOWN);
        CHECK(pad_right_stick_way(left_up) == 1ULL << HOS_PAD_RS_LEFT);
        oc_invert_y = 1;   /* (read inverted: the player pushed it down) */
        CHECK(pad_right_stick_way(up) == 1ULL << HOS_PAD_RS_DOWN);
        oc_invert_y = 0, oc_invert_x = 1;
        CHECK(pad_right_stick_way(right) == 1ULL << HOS_PAD_RS_LEFT);
        oc_invert_x = 0;
        CHECK((pad_right_stick_way(up) & ~(uint64_t)HOS_PAD_RS_MASK) == 0);   /* (bits no control binds) */
        /* a way held (the last read's, pad_raw_now) stays until its axis comes back under 30 percent, as the left
           stick's (pad_left_stick_way): a stick turned from down toward right crosses the diagonal as one note, not
           down, right, down */
        const int32_t down_right[4] = {0, 0, 22000, -20000}, right_down[4] = {0, 0, 20000, -22000};
        const int32_t eased[4] = {0, 0, 30000, -9000};
        pad_raw_now = 1 << HOS_PAD_RS_DOWN;
        CHECK(pad_right_stick_way(down_right) == 1ULL << HOS_PAD_RS_DOWN);
        pad_raw_now = 1 << HOS_PAD_RS_RIGHT;
        CHECK(pad_right_stick_way(right_down) == 1ULL << HOS_PAD_RS_RIGHT);
        pad_raw_now = 1 << HOS_PAD_RS_DOWN;
        CHECK(pad_right_stick_way(eased) == 1ULL << HOS_PAD_RS_RIGHT);   /* (down let go: the way it leans most) */
        oc_invert_y = 1;   /* (held as the player holds it: read inverted, pushed down) */
        const int32_t read_up[4] = {0, 0, 22000, 20000};
        CHECK(pad_right_stick_way(read_up) == 1ULL << HOS_PAD_RS_DOWN);
        oc_invert_y = 0;
        pad_raw_now = 0;
    }
    return LS_DONE();
}
