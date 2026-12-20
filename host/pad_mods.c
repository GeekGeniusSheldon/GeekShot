/* The mods' controller (host/game_host.h's hos_pad_* and hos_pointer_*, host/pad_mods.h's hook; game/DESIGN.md, "The
   controller"): what the player holds each time the game reads the controller (host/nn_hid.c npad_states), and what the
   game is to read instead or as well: a replacement (the mods' filters, input.pad.intercept), buttons kept from it (an
   action's `consume`), buttons held for it until a time (input.press) and a transform of the sticks, the motion sensor
   and the mouse camera (input.pad.transform: host/nn_hid.c, host/gyro_aim.c and host/mouse_native.c ask for its motion
   and mouse parts). The game side's input service sets these at
   the acquire phase; npad_states applies them at every read, on whichever thread reads (the game reads the controller
   from its job workers too).

   Each side copies whole records under a sequence count (one writer at a time; readers retry a torn copy), so no lock
   is taken on the game's read. The records' bytes are atomics, 8-byte words loaded and stored relaxed, so a copy made
   while a writer writes is a torn copy, never a data race. `active` is recomputed by whoever changes what it is made of,
   on any thread, and looked at again after it is stored: a store of a value already stale (a worker's 0 after the main
   thread's press stored 1) is followed by its own fix. With nothing watched, set or pressed (no mod uses input) the
   game's read costs one load: hos_pad_hook returns at once.

   The pointer: a mod's capture (input.pointer.capture) takes the captured mouse's movement (host/display.c,
   host/posix/display_sdl.c hos_mouse_take) from the mouse look while it holds it. */
#include "game_host.h"
#include "pad_mods.h"

#include <stdlib.h>
#include <string.h>

#define PAD_BUTTONS 16
/* What hos_pad_set set holds without being set again: the acquire phase sets it every frame while a mod wants it, so
   if the phase stops, the player's own controller is back */
#define SET_LIVE_NS 250000000LL

int hos_mouse_take(int32_t *dx, int32_t *dy);   /* display.c, posix/display_sdl.c */
extern double hos_mouse_sens;                   /* nn_hid.c: the menu's Mouse sensitivity */

typedef struct {
    int32_t replace;
    HosPad pad;
    uint32_t consume;
    int64_t at_ns;
} Set;
enum { LAST_WORDS = sizeof(HosPad) / 8, SET_WORDS = sizeof(Set) / 8, TRANSFORM_WORDS = sizeof(HosPadTransform) / 8,
       MOST_WORDS = 8 };
_Static_assert(sizeof(HosPad) % 8 == 0 && sizeof(Set) % 8 == 0 && sizeof(HosPadTransform) % 8 == 0,
               "the records are copied in 8-byte words");
_Static_assert(LAST_WORDS <= MOST_WORDS && SET_WORDS <= MOST_WORDS && TRANSFORM_WORDS <= MOST_WORDS,
               "a record's copy fits its buffer");

static int active;                 /* anything watched, set, pressed or transformed: the hook does its work */
static int watching, set_any, pointer_held;
/* The transform (hos_pad_transform): one record under its own count, as the replacement's (one writer, the main thread;
   readers on any thread retry a torn copy). transform_on while it is anything but the identity */
static int transform_on;
static unsigned transform_seq;
static uint64_t transform_w[TRANSFORM_WORDS];   /* a HosPadTransform */
static unsigned last_seq;          /* (odd while written) */
static uint64_t last_w[LAST_WORDS];   /* a HosPad */
static int have_last;
static unsigned set_seq;
static uint64_t set_w[SET_WORDS];  /* a Set */
static int64_t press_until[PAD_BUTTONS];

static void words_out(const uint64_t *w, void *to, int n) {
    uint64_t v[MOST_WORDS];
    for (int i = 0; i < n; i++) v[i] = __atomic_load_n(&w[i], __ATOMIC_RELAXED);
    memcpy(to, v, (size_t)n * 8);
}
static void words_in(uint64_t *w, const void *from, int n) {
    uint64_t v[MOST_WORDS];
    memcpy(v, from, (size_t)n * 8);
    for (int i = 0; i < n; i++) __atomic_store_n(&w[i], v[i], __ATOMIC_RELAXED);
}

/* (any thread: atomics only, in one order across threads) what active is made of, now */
static unsigned item_use; /* custom item selected (1), or waiting for trigger release (2) */
/* The pause menu's cursor on a mod's button (game.pauseMenu): A there is the mod's, not the game's. slot: the button
   it is on (1 up, 0 none); watch: there are mods' buttons, so A is followed at every read (a hold begun elsewhere is
   known as one); down: A at the last read; ours: this hold of A began on a button, and is kept from the game until let
   go; presses: each button's */
#define MENU_BUTTONS 4
static unsigned button_slot, button_watch, button_down, button_ours, button_presses[MENU_BUTTONS];
static int64_t button_at_ns;   /* when a slot was last said: it lapses as hos_pad_set's does */
/* The game reads an A pressed while the cursor moves onto a button (7 frames) and acts on it as the move ends, so it
   cannot be kept from it: when the cursor arrives on a mod's button, an A that began on none in the last MOVE_NS is its press */
#define MOVE_NS 200000000LL
static int64_t button_free_a_ns;   /* when an A began with no mod's button selected, after a direction was pushed (0 none) */
/* An A the game acts on where the cursor stands (Title Screen's) is not the next button's: only an A that follows a push
   of a direction within MOVE_NS is one pressed during a move */
static int64_t button_dir_ns;      /* when a direction (D-pad, stick) was last read pushed */
/* (any thread) the cursor's arrival and a read's classifying of A are one step each, in one order: a read that found
   a fresh A and the arrival publishing its slot cannot interleave, so the A is the game's or the button's, once */
static int button_lock;
static void button_enter(void) { while (__atomic_exchange_n(&button_lock, 1, __ATOMIC_ACQUIRE)) {} }
static void button_leave(void) { __atomic_store_n(&button_lock, 0, __ATOMIC_RELEASE); }
static int active_now(void) {
    int on = __atomic_load_n(&item_use, __ATOMIC_SEQ_CST) || __atomic_load_n(&watching, __ATOMIC_SEQ_CST) ||
             __atomic_load_n(&set_any, __ATOMIC_SEQ_CST) || __atomic_load_n(&transform_on, __ATOMIC_SEQ_CST);
    for (int i = 0; i < PAD_BUTTONS && !on; i++) on = __atomic_load_n(&press_until[i], __ATOMIC_SEQ_CST) != 0;
    return on;
}
/* (any thread) active stored, and stored again while what it is made of changed meanwhile: the last store of all is then
   one made after the last change, whichever thread made it */
static void update_active(void) {
    for (int on = active_now();;) {
        __atomic_store_n(&active, on, __ATOMIC_SEQ_CST);
        const int again = active_now();
        if (again == on) return;
        on = again;
    }
}

void hos_pad_item_use(int selected) {
    __atomic_store_n(&item_use, selected ? 1u : 2u, __ATOMIC_RELEASE);
    update_active();
}

void hos_pad_menu_button(int slot) {
    const unsigned on = slot > 0 && slot <= MENU_BUTTONS ? (unsigned)slot : 0u;
    button_enter();
    if (on) {
        const int64_t now = hos_now_ns(), a_at = __atomic_exchange_n(&button_free_a_ns, 0, __ATOMIC_ACQ_REL);
        __atomic_store_n(&button_at_ns, now, __ATOMIC_RELEASE);
        if (!__atomic_load_n(&button_slot, __ATOMIC_ACQUIRE) && a_at && now - a_at <= MOVE_NS)
        {
            __atomic_add_fetch(&button_presses[on - 1], 1u, __ATOMIC_ACQ_REL);
            /* (A still down: its hold is the press's, kept from the game until let go, wherever the cursor goes) */
            if (__atomic_load_n(&button_down, __ATOMIC_ACQUIRE)) __atomic_store_n(&button_ours, 1u, __ATOMIC_SEQ_CST);
        }
    }
    __atomic_store_n(&button_slot, on, __ATOMIC_SEQ_CST);
    __atomic_store_n(&button_watch, slot >= 0 ? 1u : 0u, __ATOMIC_SEQ_CST);
    button_leave();
}

uint32_t hos_pad_menu_presses(int slot) {
    return slot > 0 && slot <= MENU_BUTTONS ? __atomic_load_n(&button_presses[slot - 1], __ATOMIC_ACQUIRE) : 0u;
}

/* (any thread) the read's A. While the cursor is on a mod's button the game never sees it, a hold begun elsewhere too;
   a press begun there is counted as that button's, and its whole hold kept from the game after the cursor leaves */
static void menu_button_read(uint64_t *buttons, int dir) {
    const uint64_t a = 1ull;   /* (HidNpadButton_A) */
    if (!__atomic_load_n(&button_watch, __ATOMIC_ACQUIRE) && !__atomic_load_n(&button_ours, __ATOMIC_ACQUIRE)) return;
    button_enter();
    if (dir) __atomic_store_n(&button_dir_ns, hos_now_ns(), __ATOMIC_RELEASE);
    unsigned slot = __atomic_load_n(&button_slot, __ATOMIC_ACQUIRE);
    if (slot && hos_now_ns() - __atomic_load_n(&button_at_ns, __ATOMIC_ACQUIRE) > SET_LIVE_NS) slot = 0;
    const unsigned down = (*buttons & a) != 0, was = __atomic_exchange_n(&button_down, down, __ATOMIC_ACQ_REL);
    if (!down) {
        __atomic_store_n(&button_ours, 0u, __ATOMIC_RELEASE);
        button_leave();
        return;
    }
    if (slot && !was) {
        __atomic_store_n(&button_ours, 1u, __ATOMIC_SEQ_CST);
        __atomic_add_fetch(&button_presses[slot - 1], 1u, __ATOMIC_ACQ_REL);
    }
    if (!slot && !was) {
        const int64_t t = hos_now_ns(), d = __atomic_load_n(&button_dir_ns, __ATOMIC_ACQUIRE);
        if (d && t - d <= MOVE_NS) __atomic_store_n(&button_free_a_ns, t, __ATOMIC_RELEASE);
    }
    if (slot || __atomic_load_n(&button_ours, __ATOMIC_ACQUIRE)) *buttons &= ~a;
    button_leave();
}

void hos_pad_watch(int on) {
    __atomic_store_n(&watching, on != 0, __ATOMIC_SEQ_CST);
    if (!on) __atomic_store_n(&have_last, 0, __ATOMIC_RELAXED);
    update_active();
}

int hos_pad_last(HosPad *out) {
    for (int tries = 0; tries < 64; tries++) {
        const unsigned a = __atomic_load_n(&last_seq, __ATOMIC_ACQUIRE);
        if (a & 1u) continue;
        HosPad copy;
        words_out(last_w, &copy, LAST_WORDS);
        const int have = __atomic_load_n(&have_last, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&last_seq, __ATOMIC_RELAXED) != a) continue;
        if (!have) return 0;
        *out = copy;
        return 1;
    }
    return -1;
}

void hos_pad_set(int replace, const HosPad *pad, uint32_t consume) {
    Set s;   /* (the main thread is its one writer: the words it had, then the changes) */
    words_out(set_w, &s, SET_WORDS);
    s.replace = replace != 0;
    if (replace && pad) s.pad = *pad;
    s.consume = consume & 0xffffu;
    s.at_ns = hos_now_ns();
    __atomic_add_fetch(&set_seq, 1u, __ATOMIC_ACQ_REL);
    __atomic_thread_fence(__ATOMIC_RELEASE);   /* (the odd count before any of the words written after it) */
    words_in(set_w, &s, SET_WORDS);
    __atomic_add_fetch(&set_seq, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&set_any, (replace || s.consume) ? 1 : 0, __ATOMIC_SEQ_CST);
    update_active();
}

void hos_pad_press(int button, int64_t until_ns) {
    if (button < 0 || button >= PAD_BUTTONS) return;
    int64_t was = __atomic_load_n(&press_until[button], __ATOMIC_RELAXED);
    while (was < until_ns &&
           !__atomic_compare_exchange_n(&press_until[button], &was, until_ns, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED)) {
    }
    update_active();
}

void hos_pad_press_set(int button, int64_t until_ns) {
    if (button < 0 || button >= PAD_BUTTONS) return;
    __atomic_store_n(&press_until[button], until_ns > 0 ? until_ns : 0, __ATOMIC_SEQ_CST);
    update_active();
}

static int transform_identity(const HosPadTransform *t) {
    for (int i = 0; i < 4; i++)
        if (t->stick[i] != 1.0f) return 0;
    return t->mouse[0] == 1.0f && t->mouse[1] == 1.0f && (t->motion & 7u) == 0;
}

void hos_pad_transform(const HosPadTransform *t) {
    HosPadTransform v = {{1.0f, 1.0f, 1.0f, 1.0f}, {1.0f, 1.0f}, 0u, 0u};
    if (t) v = *t, v.motion &= 7u, v.reserved = 0;
    const int on = !transform_identity(&v);
    __atomic_add_fetch(&transform_seq, 1u, __ATOMIC_ACQ_REL);
    __atomic_thread_fence(__ATOMIC_RELEASE);   /* (the odd count before any of the words written after it) */
    words_in(transform_w, &v, TRANSFORM_WORDS);
    __atomic_add_fetch(&transform_seq, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&transform_on, on, __ATOMIC_SEQ_CST);
    update_active();
}

/* (any thread) the transform now: 1 with a whole copy while there is one, 0 none (or every copy torn: as read); `seq`,
   when given, which hand-over the copy is (each hos_pad_transform is another, the same factors again included) */
static int transform_read_at(HosPadTransform *out, unsigned *seq) {
    if (!__atomic_load_n(&transform_on, __ATOMIC_ACQUIRE)) return 0;
    for (int tries = 0; tries < 64; tries++) {
        const unsigned a = __atomic_load_n(&transform_seq, __ATOMIC_ACQUIRE);
        if (a & 1u) continue;
        words_out(transform_w, out, TRANSFORM_WORDS);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&transform_seq, __ATOMIC_RELAXED) == a) {
            if (seq) *seq = a;
            return 1;
        }
    }
    return 0;
}
static int transform_read(HosPadTransform *out) { return transform_read_at(out, NULL); }

/* an axis times a factor, rounded and held to the axis's range (-32767 to 32767: -32768 times -1 is 32767) */
static int32_t axis_scaled(int32_t v, float f) {
    if (f == 1.0f) return v;   /* (an axis the transform leaves: exactly as read) */
    double s = (double)v * (double)f;
    if (!(s == s)) s = v;   /* (no number: as read) */
    s = s > 32767.0 ? 32767.0 : s < -32767.0 ? -32767.0 : s;
    return (int32_t)(s >= 0 ? s + 0.5 : s - 0.5);
}

int hos_pad_transform_motion(int sign[3]) {
    HosPadTransform t;
    if (!transform_read(&t) || !(t.motion & 7u)) return 0;
    for (int i = 0; i < 3; i++) sign[i] = t.motion >> i & 1u ? -1 : 1;
    return 1;
}

void hos_pad_transform_mouse(int32_t *dx, int32_t *dy) {
    static double carry[2];   /* (the parts of a count a factor left, for the next take) */
    static unsigned carried_seq = 1u;   /* (the hand-over they were left under: another, a factor changed or a transform
                                           released and set again, drops them; odd: none yet) */
    HosPadTransform t;
    unsigned seq;
    if (!transform_read_at(&t, &seq) || (t.mouse[0] == 1.0f && t.mouse[1] == 1.0f)) return;
    if (seq != carried_seq) carry[0] = carry[1] = 0, carried_seq = seq;
    int32_t *v[2] = {dx, dy};
    for (int i = 0; i < 2; i++) {
        /* (a factor held to -4 to 4, as the service hands over: a count times it stays far inside int64) */
        const double m = t.mouse[i], f = m != m ? 1.0 : m > 4 ? 4.0 : m < -4 ? -4.0 : m;
        const double s = *v[i] * f + carry[i];
        const double whole = s >= 0 ? (double)(int64_t)s : -(double)(int64_t)-s;
        carry[i] = s - whole;
        *v[i] = whole > 2147483647.0 ? INT32_MAX : whole < -2147483647.0 ? -INT32_MAX : (int32_t)whole;
    }
}

void hos_pad_transform_sticks(int32_t stick[4]) {
    HosPadTransform t;
    if (transform_read(&t))
        for (int i = 0; i < 4; i++) stick[i] = axis_scaled(stick[i], t.stick[i]);
}

void hos_pointer_hold(int on) { __atomic_store_n(&pointer_held, on != 0, __ATOMIC_RELAXED); }
int hos_pointer_held(void) { return __atomic_load_n(&pointer_held, __ATOMIC_RELAXED); }

int hos_pointer_motion(double *dx, double *dy) {
    int32_t x = 0, y = 0;
    const int captured = hos_mouse_take(&x, &y);
    const double sens = hos_mouse_sens > 0 ? hos_mouse_sens : 1.0;
    *dx = x * sens, *dy = y * sens;
    return captured != 0;
}

/* a direction pushed: the D-pad (HidNpadButton Left, Up, Right, Down) or a stick well out */
static int dir_pushed(uint64_t buttons, const int32_t stick[4]) {
    return (buttons & (0xfull << 12)) != 0 || abs(stick[0]) > 16000 || abs(stick[1]) > 16000;
}

uint64_t hos_pad_menu_played(uint64_t word, const int32_t stick[4]) {
    menu_button_read(&word, dir_pushed(word, stick));
    return word;
}

void hos_pad_hook(int connected, int played, uint64_t *buttons, int32_t stick[4]) {
    if (!__atomic_load_n(&active, __ATOMIC_ACQUIRE) && !__atomic_load_n(&item_use, __ATOMIC_ACQUIRE)) {
        if (connected && !played) menu_button_read(buttons, dir_pushed(*buttons, stick));   /* (one load more while no mod has a pause menu button) */
        return;
    }
    const uint64_t raw_buttons = *buttons;
    if (__atomic_load_n(&watching, __ATOMIC_RELAXED)) {
        /* (several threads may read at once: the one that gets the odd count writes, the others skip this record) */
        unsigned s = __atomic_load_n(&last_seq, __ATOMIC_RELAXED);
        if (!(s & 1u) && __atomic_compare_exchange_n(&last_seq, &s, s + 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_thread_fence(__ATOMIC_RELEASE);   /* (the odd count before any of the words written after it) */
            HosPad rec;
            memset(&rec, 0, sizeof rec);
            rec.connected = connected != 0;
            rec.buttons = (uint32_t)(*buttons & 0xffffu);
            memcpy(rec.stick, stick, sizeof rec.stick);
            words_in(last_w, &rec, LAST_WORDS);
            __atomic_store_n(&have_last, 1, __ATOMIC_RELAXED);
            __atomic_store_n(&last_seq, s + 2u, __ATOMIC_RELEASE);
        }
    }
    if (!connected) return;
    const int64_t now = hos_now_ns();
    if (__atomic_load_n(&set_any, __ATOMIC_RELAXED))
        for (int tries = 0; tries < 64; tries++) {
            const unsigned a = __atomic_load_n(&set_seq, __ATOMIC_ACQUIRE);
            if (a & 1u) continue;
            Set cur;
            words_out(set_w, &cur, SET_WORDS);
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            if (__atomic_load_n(&set_seq, __ATOMIC_RELAXED) != a) continue;
            if (now - cur.at_ns > SET_LIVE_NS) break;   /* (lapsed: the acquire phase no longer runs) */
            if (cur.replace) {
                *buttons = (*buttons & ~(uint64_t)0xffffu) | (cur.pad.buttons & 0xffffu);
                memcpy(stick, cur.pad.stick, sizeof cur.pad.stick);
            }
            *buttons &= ~(uint64_t)cur.consume;
            break;
        }
    /* (the transform, after the replacement: a filter's draft is the player's controller, and the game reads it
       transformed, as it reads the player's own) */
    hos_pad_transform_sticks(stick);
    for (int i = 0; i < PAD_BUTTONS; i++) {
        int64_t until = __atomic_load_n(&press_until[i], __ATOMIC_RELAXED);
        if (!until) continue;
        if (now < until) *buttons |= 1ull << i;
        else if (__atomic_compare_exchange_n(&press_until[i], &until, 0, 0, __ATOMIC_SEQ_CST, __ATOMIC_RELAXED))
            update_active();   /* (the last press gone: the hook is one load again) */
    }
    if (!played) menu_button_read(buttons, dir_pushed(*buttons, stick));   /* (a playback: the recording's A, hos_pad_menu_played; after the presses: a mod's, a test's and the mouse's clicks are A as the pad's is) */
    unsigned use = __atomic_load_n(&item_use, __ATOMIC_ACQUIRE);
    if (use) {
        const uint64_t triggers = (1ull << 8) | (1ull << 9);
        int released = !((raw_buttons | *buttons) & triggers);
        *buttons &= ~triggers;
        if (use == 2 && released && __atomic_compare_exchange_n(&item_use, &use, 0u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
            update_active();
    }
}
