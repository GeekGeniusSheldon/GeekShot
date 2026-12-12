/* The mouse as the right stick (host/nn_hid.c mouse_stick, cut): each Invert row turns its own direction around, panning
   and pointing; a mod's pointer capture leaves it at rest; over the item carousel the motion and the wheel press D-pad
   Left and Right through one scheduler, a step taken once across threads. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
double hos_mouse_sens;
const char *hos_user_dir = "no-such-folder";   /* (no mouse_sens.txt there: the sensitivity stays 1) */
static int sens_from_file;
static int64_t clock_ns = 1000000000LL;
static int64_t hos_now_ns(void) { return clock_ns; }
static int32_t move_x, move_y;
static int captured = 1, menu_invert, menu_invert_x, menu_items = 1;   /* (the last: Controls' Mouse turns items) */
#include <pthread.h>
typedef pthread_mutex_t SRWLOCK;
#define SRWLOCK_INIT PTHREAD_MUTEX_INITIALIZER
static void AcquireSRWLockExclusive(SRWLOCK *l) { pthread_mutex_lock(l); }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { pthread_mutex_unlock(l); }
enum { B_LEFT = 12, B_RIGHT = 14 };
static int setting_value(const char *field, int otherwise) {
    return !strcmp(field, "invert_mouse_vertical") ? menu_invert : !strcmp(field, "invert_mouse_horizontal") ? menu_invert_x
         : !strcmp(field, "mouse_item_choice") ? menu_items : otherwise;
}
static int hos_mouse_take(int32_t *dx, int32_t *dy) { *dx = move_x, *dy = move_y; move_x = move_y = 0; return captured; }
static int pointer_held;   /* (host/pad_mods.c: a mod's pointer capture has the mouse) */
static int hos_pointer_held(void) { return pointer_held; }
static void mouse_sens_keys(void) {}
static int row_shown;   /* (the item carousel shown) */
int hos_mouse_item_choice(void) { return row_shown; }
#include "host_settings.h"
#include "cut/mouse_stick.inc"

static int fails;
static int32_t rx, ry;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s (stick %d %d)\n", __LINE__, #c, (int)rx, (int)ry); fails++; } } while (0)
/* one movement of the captured mouse, read 10 ms after the last read; the deflection held from the read before is let go
   first (a read while the mouse is not captured centres the stick) */
static void moved(int32_t dx, int32_t dy, int pointing) {
    captured = 0;
    clock_ns += MOUSE_TICK_NS;
    mouse_stick(&rx, &ry, pointing);
    captured = 1;
    move_x = dx, move_y = dy;
    clock_ns += MOUSE_TICK_NS;
    rx = ry = 0;
    if (!mouse_stick(&rx, &ry, pointing)) printf("FAIL: the captured mouse gave no stick\n"), fails++;
}
#define LEFT (1ULL << B_LEFT)
#define RIGHT (1ULL << B_RIGHT)
static uint64_t row(void) { return item_choice_buttons(1, 1, clock_ns); }
static void later(void) { clock_ns += ITEM_STEP_NS; }
static void closed(void) { later(); item_choice_buttons(0, 0, clock_ns); later(); }
static int64_t race_ns;
static uint64_t race_bits[8];
static void *race(void *i) { race_bits[(intptr_t)i] = item_choice_buttons(1, 1, race_ns); return NULL; }
static void steps(void) {
    row_shown = 1;
    closed();
    /* a step of motion presses once, for ITEM_PRESS_NS, however far the flick */
    moved(5000, 0, 1);
    CHECK(row() == RIGHT);
    clock_ns += ITEM_PRESS_NS - 1; CHECK(row() == RIGHT);
    clock_ns += 1; CHECK(row() == 0);
    /* a flick while the step slides leaves nothing to come once the mouse has stopped */
    item_choice_motion(1500, clock_ns);
    later(); CHECK(row() == 0);
    later(); CHECK(row() == 0);
    /* less than a step waits for more */
    item_choice_motion(-ITEM_STEP_COUNTS / 2, clock_ns); CHECK(row() == 0);
    item_choice_motion(-ITEM_STEP_COUNTS / 2, clock_ns); CHECK(row() == LEFT);
    closed();
    menu_invert_x = 1; moved(ITEM_STEP_COUNTS, 0, 1); CHECK(row() == LEFT); menu_invert_x = 0;
    closed();
    menu_invert_x = 1; moved(INT32_MIN, 0, 1); CHECK(row() == RIGHT); menu_invert_x = 0;   /* (negated as a double) */
    closed();
    menu_items = 0; moved(5000, 0, 1); CHECK(row() == 0); menu_items = 1;
    closed();
    /* partial motion does not outlive the row or the mouse */
    item_choice_motion(100, clock_ns); item_choice_buttons(0, 0, clock_ns);
    item_choice_motion(20, clock_ns); CHECK(row() == 0);
    closed();
    item_choice_motion(100, clock_ns); item_choice_buttons(1, 0, clock_ns);
    item_choice_motion(20, clock_ns); CHECK(row() == 0);
    closed();
    /* a row closed ends its press at once */
    item_choice_motion(200, clock_ns); CHECK(row() == RIGHT);
    CHECK(item_choice_buttons(0, 0, clock_ns) == 0); CHECK(row() == 0);
    closed();
    /* nothing from no motion, or from a motion that is no number */
    item_choice_motion(0, clock_ns); item_choice_motion(0.0 / 0.0, clock_ns); item_choice_motion(1.0 / 0.0, clock_ns);
    CHECK(row() == 0);
    closed();
    /* the wheel and the motion share the scheduler: each notch its own press and release, before the motion */
    for (int way = -1; way <= 1; way += 2) {   /* (a notch toward the player, -1, is to the right) */
        const uint64_t wheel_way = way < 0 ? RIGHT : LEFT, other = way < 0 ? LEFT : RIGHT;
        hos_mouse_item_wheel(2 * way);
        CHECK(row() == wheel_way);
        item_choice_motion(way < 0 ? -500 : 500, clock_ns);   /* (the other way, during the press: dropped) */
        CHECK(row() == wheel_way);
        clock_ns += ITEM_PRESS_NS; CHECK(row() == 0);
        clock_ns += ITEM_STEP_NS - ITEM_PRESS_NS; CHECK(row() == wheel_way);
        later(); CHECK(row() == 0);
        item_choice_motion(way < 0 ? -500 : 500, clock_ns); hos_mouse_item_wheel(way);
        CHECK(row() == wheel_way);
        later(); CHECK(row() != other);
        closed();
    }
    /* opposite notches on separate menu ticks, within a press: both, in order */
    hos_mouse_item_wheel(-1); CHECK(row() == RIGHT);
    hos_mouse_item_wheel(-1); hos_mouse_item_wheel(1);
    later(); CHECK(row() == RIGHT);
    later(); CHECK(row() == LEFT);
    closed();
    /* the mouse lost ends a press of the motion's at once, not one of the wheel's */
    item_choice_motion(200, clock_ns); CHECK(row() == RIGHT);
    CHECK(item_choice_buttons(1, 0, clock_ns) == 0); CHECK(row() == 0);
    closed();
    hos_mouse_item_wheel(1); CHECK(item_choice_buttons(1, 0, clock_ns) == LEFT);
    closed();
    hos_mouse_item_wheel(-100);
    int presses = 0;
    for (int i = 0; i < 20; i++, later()) presses += row() == RIGHT;
    CHECK(presses == ITEM_WHEEL_MOST);
    closed();
    /* reads at once from several threads: one step is taken once */
    for (int round = 0; round < 200; round++) {
        item_choice_motion(ITEM_STEP_COUNTS, clock_ns);
        race_ns = clock_ns;
        pthread_t th[8];
        for (int i = 0; i < 8; i++) pthread_create(&th[i], NULL, race, (void *)(intptr_t)i);
        for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
        for (int i = 0; i < 8; i++) CHECK(race_bits[i] == RIGHT);
        later(); CHECK(row() == 0);
        later();
    }
}
int main(void) {
    for (int pointing = 0; pointing <= 1; pointing++) {
        menu_invert = menu_invert_x = 0;
        moved(100, 0, pointing);
        CHECK(rx > 0 && ry == 0);   /* right: the stick goes right */
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry < 0);   /* toward the player: the stick goes down */
        menu_invert = 1;   /* the menu's Invert mouse vertical: up and down only */
        moved(100, 0, pointing);
        CHECK(rx > 0 && ry == 0);
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry > 0);
        menu_invert = 0, menu_invert_x = 1;   /* the menu's Invert mouse horizontal: left and right only */
        moved(100, 0, pointing);
        CHECK(rx < 0 && ry == 0);
        moved(-100, 0, pointing);
        CHECK(rx > 0 && ry == 0);
        moved(0, 100, pointing);
        CHECK(rx == 0 && ry < 0);
        menu_invert = 1;   /* both rows */
        moved(100, 100, pointing);
        CHECK(rx < 0 && ry > 0);
    }
    /* a mod's pointer capture holds the mouse: its movement is left for the mod, and the stick eases back to rest */
    menu_invert = menu_invert_x = 0;
    moved(100, 0, 0);
    pointer_held = 1;
    move_x = 100, move_y = 0;
    for (int i = 0; i < 100; i++) clock_ns += MOUSE_TICK_NS, mouse_stick(&rx, &ry, 0);
    CHECK(move_x == 100);
    CHECK(rx == 0 && ry == 0);
    pointer_held = 0;
    /* the motion over the item row leaves the pointing stick at rest: when its frames pause for a moment (the 100 ms of
       hos_mouse_item_choice ran out), no held push comes through to turn it */
    row_shown = 1;
    moved(5000, 0, 1);
    row_shown = 0, clock_ns += MOUSE_TICK_NS;
    mouse_stick(&rx, &ry, 1);
    CHECK(rx == 0 && ry == 0);
    steps();
    return fails != 0;
}
