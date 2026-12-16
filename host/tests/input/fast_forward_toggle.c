/* Fast-forward toggle (gameplay's row, with any trigger): a press of the trigger turns fast-forward on, the next turns
   it off, and it never stays on where the player can't see or reach it. host/nn_hid.c's latch (ff_events, the window's
   F3 key-downs and focus losses, the pads' polls, the present's step) and hos_fast_forward_held/_percent are cut out
   and stepped as nn_vi.c steps them, once a present, with the trigger's presses delivered between presents as the
   window's thread and the pads' poll deliver them:
   - with each Fast-forward keybind (a chord: ZL, ZR, ZL + ZR; or a key: F3) a press turns it on and the next off; a
     whole tap within one frame counts and two cancel; ZL + ZR is a press when both are down, the second going down;
     each keybind its own trigger (ff_trigger);
   - a focus lost (and won back) between two presents clears it, and only a press after the loss counts;
   - a press while the menu or a mod holds input never counts, and the latch clears when one takes input; for F3, when
     the Keyboard row drops the keyboard;
   - turning the toggle on, or choosing a trigger, with the trigger already held is no press; another trigger chosen,
     or the toggle turned off, clears it; a press made under the new trigger before its first present counts, and one
     made for the trigger before never does;
   - the first pad poll after a focus loss or after the menu let go of the input takes the trigger as it is (no press);
   - Enable cheats off: no fast-forward, held or toggled; a toggled one clears and presses never count;
   - without the toggle every trigger holds as it did. What it cannot see: the game's speed itself (game-core) or how
     Windows and SDL deliver the events (a run in the game; host/tests/input/key_press_queue.c reads SDL's key-down). */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef long LONG;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
#define HOS_PAD_LTRIGGER 6
#define HOS_PAD_RTRIGGER 7
#define ZL (1ULL << HOS_PAD_LTRIGGER)
#define ZR (1ULL << HOS_PAD_RTRIGGER)
static int setting_key, setting_chord, setting_toggle, setting_speed = 200;   /* (the keybind's key and chord) */
#define HOS_SETTING(field, otherwise)                                                                                   \
    (strcmp(#field, "fast_forward_trigger") == 0       ? setting_key                                                     \
     : strcmp(#field, "fast_forward_trigger_pad") == 0 ? setting_chord                                                   \
     : strcmp(#field, "fast_forward_toggle") == 0      ? setting_toggle                                                  \
                                                       : setting_speed)
#define PADS_IN_BACKGROUND_SETTING 0
static int f3_down, front = 1, input_held, keyboard_on = 1;
static char last_log[256];
static int logs;
static void hos_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
    logs++;
}
static short GetAsyncKeyState(int vk) { return vk == 0x72 && f3_down ? (short)0x8000 : 0; }
static int hos_input_held(void) { return input_held; }
static int keyboard_counts(int vk) { (void)vk; return keyboard_on; }
static int game_in_front(void) { return front; }
static int key(int vk) { return !hos_input_held() && keyboard_counts(vk) && (GetAsyncKeyState(vk) & 0x8000) != 0; }
static int pads_in_background(const char *env, int menu) { (void)env; return menu; }
static volatile LONG pad_raw_now;
static uint64_t pad_after_menu;
static uint64_t hud_pad_mask(void) { return 0; }
static int cheats_on = 1;   /* (the cheats system mod's Enable cheats: fast-forward is one of the cheats) */
static int game_setting_get(const char *key) { return strcmp(key, "debug_tools") == 0 ? cheats_on : 0; }

#include "cut/ff_latch.inc"
#include "cut/ff_held.inc"

/* one present: the game's speed that present (nn_vi.c) */
static int present(void) { return hos_fast_forward_percent(); }
/* a keybind as the 4.x Fast-forward trigger's choices were: 0 none, 1 ZL, 2 ZR, 3 ZL + ZR (chords), 4 F3 (a key) */
static void trigger(int t) {
    static const uint64_t chords[] = {0, ZL, ZR, ZL | ZR, 0};
    setting_chord = t >= 0 && t <= 4 ? (int)chords[t] : 0;
    setting_key = t == 4 ? 0x72 : 0;
}
/* a tap of F3 in the game's window, as its thread notes it (the window procedure has judged the Keyboard row) */
static void tap(void) { if (keyboard_on) hos_fast_forward_key_down(0x72); }
/* a poll of the pads (pads_read) with these inputs down */
static void pads(uint64_t down) { pad_raw_now = (LONG)down, ff_pad_poll(down); }
/* the trigger's whole press within one frame: up, down and up at three polls (the pads, polled every 2 ms: the first
   poll after a trigger is chosen takes its state as it is) or one key-down (F3) */
static void press(int trigger) {
    static const uint64_t bits[] = {0, ZL, ZR, ZL | ZR};
    if (trigger == 4) tap();
    else pads(0), pads(bits[trigger]), pads(0);
}
static int logged(const char *s) { return strstr(last_log, s) != NULL; }

int main(void) {
    /* each keybind its own trigger, none none */
    int ids[5];
    for (int t = 0; t <= 4; t++) trigger(t), ids[t] = ff_trigger();
    CHECK(ids[0] == 0);
    for (int a = 1; a <= 4; a++)
        for (int b = 0; b < a; b++) CHECK(ids[a] != ids[b]);
    setting_key = 0x2D, setting_chord = 0;
    CHECK(ff_trigger() != ids[4]);                /* (another key: another trigger) */

    /* each trigger, the toggle on */
    setting_toggle = 1;
    /* Shift, Ctrl or Alt by either side: the key-down's code the generic one or the sided (SDL gives the sided code,
       Windows the generic; the capture keeps the other) */
    {
        static const int keys[][2] = {{0x10, 0xA0}, {0x10, 0xA1}, {0x11, 0xA3}, {0x12, 0xA4}, {0xA1, 0x10}};
        for (int i = 0; i < 5; i++) {
            setting_key = keys[i][0], setting_chord = 0;
            CHECK(present() == 100);
            hos_fast_forward_key_down(keys[i][1]);
            CHECK(present() == 200);
            hos_fast_forward_key_down(keys[i][0]);
            CHECK(present() == 100);
        }
        setting_key = 0x10;
        hos_fast_forward_key_down(0xA2);          /* (Ctrl is not Shift) */
        CHECK(present() == 100);
        setting_key = 0xA0;
        hos_fast_forward_key_down(0xA1);          /* (nor the right one the left) */
        CHECK(present() == 100);
    }
    for (int t = 1; t <= 4; t++) {
        trigger(t);
        CHECK(present() == 100);
        press(t);
        CHECK(present() == 200);                  /* a whole press within one frame turns it on */
        CHECK(logged("fast-forward on (toggle,"));
        CHECK(present() == 200 && present() == 200);   /* no new press: stays on */
        press(t);
        CHECK(present() == 100);                  /* the next press turns it off */
        CHECK(logged("fast-forward off (toggle,"));
        press(t), press(t);
        CHECK(present() == 100);                  /* two presses within one frame: on and off again */
        press(t), press(t), press(t);
        CHECK(present() == 200);                  /* three: on */
        hos_fast_forward_focus_lost();
        CHECK(present() == 100);                  /* a focus lost and won back between two presents: off */
        CHECK(logged("cleared: the window lost the focus"));
        press(t);
        hos_fast_forward_focus_lost();
        CHECK(present() == 100);                  /* a press before the loss is dropped with it */
        hos_fast_forward_focus_lost();
        press(t);
        CHECK(present() == 200);                  /* one after it counts */
        input_held = 1;
        CHECK(present() == 100);                  /* the menu (or a mod) takes input: off */
        CHECK(logged(", cleared)"));
        press(t);
        CHECK(present() == 100);                  /* a press while the menu has input is not the game's */
        input_held = 0;
        CHECK(present() == 100);                  /* and it stays off when the menu closes */
        input_held = 1;
        CHECK(present() == 100);
        press(t);
        input_held = 0;
        CHECK(present() == 100);                  /* pressed with the menu open, closed before the present: not one */
        press(t);
        input_held = 1;
        CHECK(present() == 100);                  /* a press noted just before the menu took input: dropped */
        input_held = 0;
        CHECK(present() == 100);
    }
    CHECK(logged("(toggle, key 0x72, chord 0x0,"));   /* (the log names the keybind) */

    /* ZL + ZR: a press when both are down, the second going down; one alone never is */
    trigger(3);
    pads(ZL), pads(0), pads(ZR), pads(0);
    CHECK(present() == 100);
    pads(ZL), pads(ZL | ZR);
    CHECK(present() == 200);
    pads(ZL), pads(ZL | ZR), pads(0);             /* (let go of ZR, pressed again: the next press) */
    CHECK(present() == 100);

    /* a trigger held when the toggle is turned on, or when it is chosen, is no press: let go and press */
    trigger(1), setting_toggle = 0;
    pads(ZL);
    CHECK(present() == 200);                      /* (no toggle: ZL holds) */
    setting_toggle = 1;
    pads(ZL), pads(ZL);
    CHECK(present() == 100);
    pads(0), pads(ZL);
    CHECK(present() == 200);
    pads(0);
    pads(ZR);
    trigger(2);                                   /* ZR chosen while held: off (another trigger)... */
    CHECK(present() == 100);
    CHECK(logged("fast-forward off (toggle, key 0x00, chord 0x40, cleared)"));
    pads(ZR), pads(ZR);                           /* ...and its polls after that present make no press */
    CHECK(present() == 100);
    pads(0), pads(ZR), pads(0);
    CHECK(present() == 200);
    setting_toggle = 0;                           /* the toggle turned off while on: off */
    CHECK(present() == 100);
    CHECK(logged("fast-forward off (toggle, key 0x00, chord 0x80, cleared)"));
    setting_toggle = 1;
    CHECK(present() == 100);                      /* and on again: still off, waiting for a press */

    /* a press of another trigger never counts: F3 with ZL chosen, ZL with F3 chosen */
    trigger(1);
    tap();
    CHECK(present() == 100);
    trigger(4);
    pads(ZL), pads(0);
    CHECK(present() == 100);

    /* F3: the Keyboard row drops the keyboard (Auto with a controller, or Off): off, and F3 does nothing */
    tap();
    CHECK(present() == 200);
    keyboard_on = 0;
    CHECK(present() == 100);
    tap();
    CHECK(present() == 100);
    keyboard_on = 1;
    tap();
    CHECK(present() == 200);
    trigger(0);                                   /* Off: off, whatever the toggle */
    CHECK(present() == 100);
    tap(), pads(ZL), pads(0);
    CHECK(present() == 100);
    setting_key = 300, setting_chord = 0;         /* (a key past the keys' codes: none) */
    tap();
    CHECK(present() == 100);

    /* the pads aren't read behind another window (without Controller in background): a trigger held while coming back
       is no press at the first poll back; let go and pressed, it is (BeanBot's F1) */
    setting_toggle = 1, trigger(1);
    CHECK(present() == 100);
    pads(0);
    hos_fast_forward_focus_lost();
    CHECK(present() == 100);
    pads(ZL);
    CHECK(present() == 100);
    pads(0), pads(ZL);
    CHECK(present() == 200);
    pads(0);
    /* the first poll after the menu let go of the input: what is down then is kept from the game until let go (read_input's
       pad_after_menu), and is no press here (F2) */
    input_held = 1;
    CHECK(present() == 100);
    pads(0);
    input_held = 0;
    pads(ZL);
    CHECK(present() == 100);
    pads(0), pads(ZL);
    CHECK(present() == 200);
    pads(0);
    input_held = 1;                               /* (the menu takes the input as the trigger goes down, and lets go... */
    pads(ZL), pads(0);
    input_held = 0;
    pads(0);
    CHECK(present() == 200);                      /* ...within one frame: the press was the menu's, so it stays on) */
    /* a press under a new trigger before its first present counts (the toggle turned on, or the trigger chosen, by a mod or
       the control bridge and pressed at once, F3): off for the change, then on for the press */
    trigger(4);
    tap();
    CHECK(present() == 200);
    trigger(2);
    pads(0), pads(ZR), pads(0);
    CHECK(present() == 200);
    /* ...and a press made for the trigger before never counts for the new one: F3 tapped, ZR chosen before the next
       present (BeanBot's F3); the latch off for the change, and ZR's next press turns it on */
    trigger(4);
    CHECK(present() == 100);
    tap();
    trigger(2);
    CHECK(present() == 100);
    tap(), tap(), tap();                          /* (F3 now another trigger's: none) */
    CHECK(present() == 100);
    pads(0), pads(ZR), pads(0);
    CHECK(present() == 200);
    setting_toggle = 0;
    CHECK(present() == 100);
    setting_toggle = 1;
    tap();                                        /* (another trigger's press, the toggle on again: none) */
    CHECK(present() == 100);
    trigger(0);
    CHECK(present() == 100);

    /* Enable cheats off: a toggled fast-forward clears, presses (F3's, a pad's) never count, and the holds do nothing;
       turned on again it waits for a new press */
    setting_toggle = 1, trigger(4);
    CHECK(present() == 100);
    tap();
    CHECK(present() == 200);
    cheats_on = 0;
    CHECK(present() == 100);
    CHECK(logged("fast-forward off (toggle, key 0x72, chord 0x0, cleared)"));
    tap();
    CHECK(present() == 100);
    cheats_on = 1;
    CHECK(present() == 100);                      /* (F3 pressed with cheats off: no press) */
    trigger(1);
    CHECK(present() == 100);
    cheats_on = 0;
    press(1);
    cheats_on = 1;
    CHECK(present() == 100);                      /* (ZL pressed with cheats off: no press) */
    press(1);
    CHECK(present() == 200);                      /* (and one with them on: on) */
    setting_toggle = 0;
    CHECK(present() == 100);
    cheats_on = 0, trigger(4), f3_down = 1;
    CHECK(present() == 100);                      /* the hold, F3 */
    f3_down = 0, trigger(3);
    pads(ZL | ZR);
    CHECK(present() == 100);                      /* the hold, ZL + ZR */
    pads(0);
    cheats_on = 1;

    /* without the toggle every trigger holds, as it did, and leaves the latch and the log alone */
    setting_toggle = 0, trigger(4);
    const int logs_before = logs;
    f3_down = 1;
    CHECK(present() == 200 && present() == 200);
    f3_down = 0;
    CHECK(present() == 100);
    front = 0, f3_down = 1;
    CHECK(present() == 100);                      /* (the hold's own window check) */
    front = 1, f3_down = 0;
    trigger(3);
    pads(ZL);
    CHECK(present() == 100);
    pads(ZL | ZR);
    CHECK(present() == 200);
    pads(0);
    CHECK(present() == 100);
    CHECK(logs == logs_before);
    printf("PASS: Fast-forward toggle: with each trigger a press on, the next off, a tap within a frame counted; cleared "
           "by a focus loss, the menu, the Keyboard row, another trigger, the row and Enable cheats; the holds as they were, and off with cheats off\n");
    return 0;
}
