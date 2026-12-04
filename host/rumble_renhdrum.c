/* (longshot) RenHDrum's backends: host/rumble_renhdrum.h says what they are and who calls what. */
#include "hos.h"
#include "rumble_renhdrum.h"
#include "pad_speaker.h"   /* (the speaker's two channels on this stream) */
#include "hos_sdl.h"
#include "audio_output_devices.h"   /* (HOS_OUTPUT_ID_CAP, HOS_OUTPUT_NAME_CAP) */
#include "vibration.h"
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#ifndef LONGSHOT_ENV_H   /* (env_on: the switches' one rule) */
#include "../gpu/vk/compat/longshot_env.h"
#endif
#include "../third_party/renhdrum/include/renhdrum.h"

#define RH_STALE_NS 250000000LL     /* a side the game stopped sending to goes silent: the DSPs hold their last value */
#define RH_TEST_AMP 0.5f
#define RH_FREQ_LOW 160.0f          /* the game's own when it sends none */
#define RH_FREQ_HIGH 320.0f
#define RH_PADS 8
#define RH_EFFECTS RENHDRUM_DS5_EFFECTS_SIZE   /* a DualSense's effects block: SDL's SendGamepadEffect sends it */

/* ---- RenHDrum, built into the game's Rust (game/crates/renhdrum): the functions used here ---- */
#define RH_FUNCS(X)                                                                                                    \
    X(uint32_t, version, (void))                                                                                       \
    X(void, set_nx2_mode, (int32_t))                                                                                   \
    X(RenHdcDualSenseDsp *, dualsense_dsp_create, (int32_t, bool))                                                    \
    X(void, dualsense_dsp_destroy, (RenHdcDualSenseDsp *))                                                             \
    X(int32_t, dualsense_dsp_set_half_target, (RenHdcDualSenseDsp *, bool, float, float, float, float))               \
    X(int32_t, dualsense_dsp_fill_f32, (RenHdcDualSenseDsp *, float *, size_t))                                       \
    X(int32_t, dualsense_dsp_build_bt_report, (RenHdcDualSenseDsp *, uint8_t, uint8_t *))                             \
    X(int32_t, dualsense_dsp_set_speaker, (RenHdcDualSenseDsp *, int32_t))                                            \
    X(int32_t, dualsense_dsp_build_bt36_report, (RenHdcDualSenseDsp *, const uint8_t *, uint8_t, uint8_t *))          \
    X(RenHdcTriTrigger *, tri_trigger_create, (void))                                                                  \
    X(void, tri_trigger_destroy, (RenHdcTriTrigger *))                                                                 \
    X(int32_t, tri_trigger_update, (RenHdcTriTrigger *, uint32_t, uint8_t, float, float, float, float, bool, uint8_t *)) \
    X(void, tri_trigger_note_action, (RenHdcTriTrigger *, uint32_t))                                                   \
    X(int32_t, hd_haptics_speaker_block, (int32_t, uint8_t *))                                                         \
    X(int32_t, hd_haptics_trigger_block, (int32_t, const uint8_t *, uint8_t *))                                        \
    X(RenHdcDualSenseDsp *, valve_grip_dsp_create_ex, (int32_t, bool, bool))                                           \
    X(int32_t, valve_grip_build_report, (RenHdcDualSenseDsp *, uint8_t, uint8_t *))                                    \
    X(int32_t, valve_grip_mode_tick, (RenHdcDualSenseDsp *, uint8_t, uint64_t, bool, uint8_t *))                       \
    X(int32_t, valve_grip_mode_off, (uint8_t, uint8_t *))                                                              \
    X(RenHdcXboxRumble *, xbox_rumble_create, (bool))                                                                  \
    X(void, xbox_rumble_destroy, (RenHdcXboxRumble *))                                                                 \
    X(int32_t, xbox_rumble_push_half_sample, (RenHdcXboxRumble *, int64_t, bool, float, float, float, float))         \
    X(int32_t, xbox_rumble_tick, (RenHdcXboxRumble *, int64_t, uint16_t *))                                           \
    X(RenHdcEngine *, engine_create, (bool, bool))                                                                     \
    X(void, engine_destroy, (RenHdcEngine *))                                                                          \
    X(int32_t, engine_push_half_sample, (RenHdcEngine *, int64_t, bool, float, float, float, float))                  \
    X(int32_t, settings_resolve_pure, (const RenHdcConfig *, RenHdcSettings *))                                         \
    X(int32_t, store_to_config, (const RenHdcStore *, RenHdcConfig *))                                                 \
    X(int32_t, engine_apply_settings, (RenHdcEngine *, const RenHdcSettings *))                                         \
    X(int32_t, engine_tick, (RenHdcEngine *, int64_t, uint8_t *))                                                      \
    X(RenHdcTriggerDirector *, trigger_director_create, (void))                                                        \
    X(void, trigger_director_destroy, (RenHdcTriggerDirector *))                                                       \
    X(void, trigger_director_intent, (RenHdcTriggerDirector *, uint8_t, uint8_t, float, uint32_t))                     \
    X(void, trigger_director_item, (RenHdcTriggerDirector *, uint8_t, uint8_t))                                        \
    X(void, trigger_director_pull, (RenHdcTriggerDirector *, uint8_t, float, uint32_t))                                \
    X(void, trigger_director_ammo, (RenHdcTriggerDirector *, uint8_t, int32_t))                                        \
    X(void, trigger_director_game_rumble, (RenHdcTriggerDirector *, float, uint32_t))                                  \
    X(int32_t, trigger_director_tick, (RenHdcTriggerDirector *, uint8_t, uint32_t, uint8_t *))                         \
    X(int32_t, game_audio_push, (RenHdcDualSenseDsp *, uint32_t, int32_t, const float *, size_t, int32_t, int32_t))    \
    X(RenHdcPro2 *, pro2_create, (uint16_t))                                                                           \
    X(void, pro2_destroy, (RenHdcPro2 *))                                                                              \
    X(int32_t, pro2_push_half_sample, (RenHdcPro2 *, int64_t, bool, float, float, float, float))                       \
    X(int32_t, pro2_build_report, (RenHdcPro2 *, int64_t, uint8_t *))                                                  \
    X(RenHdcStore *, store_create, (void))                                                                             \
    X(int32_t, store_set, (RenHdcStore *, const char *, int32_t))                                                      \
    X(float, store_shape_amplitude, (const RenHdcStore *, float))                                                      \
    X(RenHdcXboxDirect *, xbox_direct_create, (void))                                                                  \
    X(void, xbox_direct_destroy, (RenHdcXboxDirect *))                                                                 \
    X(int32_t, xbox_direct_push, (RenHdcXboxDirect *, const RenHdcStore *, int64_t, bool, float, float, bool, uint16_t *)) \
    X(int32_t, xbox_direct_tick, (RenHdcXboxDirect *, int64_t, bool, uint16_t *))
static const struct {
#define X(ret, name, args) ret(*name) args;
    RH_FUNCS(X)
#undef X
} rh = {
#define X(ret, name, args) renhdrum_##name,
    RH_FUNCS(X)
#undef X
};
static int rh_tried, rh_ok;
static RenHdcStore *store;           /* (lk: not thread-safe) the options RenHDrum shapes by */
/* (lk) the same with RenHDrum's Intensity at the Vibration strength, for the pads whose strength can only go into the
   values: a Switch Pro's Detailed packets at any strength, and above 100 % a Bluetooth DualSense and a Steam
   Controller, whose own volume stops there */
static RenHdcStore *loud;

int rh_load(void) {
    if (rh_tried) return rh_ok;
    rh_tried = 1;
    store = rh.store_create();   /* (the player's options RenHDrum shapes by: rh_options) */
    loud = rh.store_create();
    if (!store || !loud) {
        hos_log("vibration: RenHDrum made no settings store: the plain rumble only");
        return 0;
    }
    rh.set_nx2_mode(2);   /* (a Switch 2 game: RenHDrum's Mode 2 curves, for every pad it plays) */
    const uint32_t v = rh.version();
    hos_log("vibration: RenHDrum %u.%u.%u", (v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
    return rh_ok = 1;
}

/* ---- what the game sends, and everything that plays it (lk) ---- */
static SRWLOCK lk = SRWLOCK_INIT;
static SRWLOCK life = SRWLOCK_INIT;   /* (opening and closing: the pad thread's, and the game's end; never inside lk) */
static int closed;                    /* (the game is over: nothing opens again) */
static int64_t at[2];                 /* when each side last sent (0 never) */
static int quiet[2] = {1, 1};
static int testing;
static volatile LONG gain_percent = 100;
static volatile LONG usb_gain_percent = 100;
static RenHdcDualSenseDsp *sv_dsp;   /* (a Steam Controller (2026)'s grips) */
static void *sv_pad;
static volatile LONG crisp = 1;      /* (a DualSense's "accent each note") */
static volatile LONG low_boost;      /* (0 to 100: "Lift weak rumble") */
static volatile LONG direct_on;      /* (an Xbox pad's direct mix in place of RenHDrum's translation) */
/* (a DualSense's HD Haptics, the Controls page's row, on by default: its speaker taps and its L2/R2 kick back from the
   same vibration, the motors' heavy hits a little deeper. Off: it plays as RenHDrum 0.4 did, the speaker at 0 and the
   Bluetooth report the plain 0x32) */
static volatile LONG hd_on = 1;
static float last[2][4] = {{0.0f, RH_FREQ_LOW, 0.0f, RH_FREQ_HIGH}, {0.0f, RH_FREQ_LOW, 0.0f, RH_FREQ_HIGH}};
static uint32_t fed[2];               /* (each side's values sent so far: a trigger's "fresh") */
/* (the game-aware R2: RenHDrum's trigger director, told the item on ZR; the pad thread's, under lk) */
typedef struct {
    RenHdcTriggerDirector *d;
    int quiet;          /* (told a menu is open) */
    int holds[2];       /* (its effect is on L2, R2: the reactive trigger waits there) */
    uint8_t sent[2][11];
    int hits;           /* (the game's count of Link's hits, as last seen) */
} Aim;
static void aim_drop(Aim *a) {   /* (lk held) */
    if (a->d) rh.trigger_director_destroy(a->d);
    memset(a, 0, sizeof *a);
}
/* a DualSense whose voice coils play, over its cable or over Bluetooth: several at once, each on its own stream */
#define RH_DS 4
#define RH_MIRROR 4096   /* (frames: 85 ms) */
typedef struct {
    void *pad;                      /* (NULL: the slot is free) */
    RenHdcDualSenseDsp *dsp;        /* (lk) */
    RenHdcTriTrigger *tri[2];       /* (left then right, made while HD Haptics plays on it; the pad thread updates them) */
    uint32_t seen[2];
    Aim aim;
    /* a cable's */
    void *stream;
    int token;
    uint32_t mirror_at;   /* (lk: the next mirrored frame this one plays) */
    float before[RH_MIRROR / 2][2];   /* (its callback's: channels 0 and 1 before the game's sounds went in) */
    int hd;                         /* (the speaker opened and the triggers in use: the pad thread's) */
    int spk_open, spk_told_gain, going;   /* (going: it is being closed, so its speaker is given back) */
    int pinned, was_mute;           /* (HOS_PAD_VOLUME_PIN: Windows' volume as it was, put back at the close) */
    float was_level;
    /* Bluetooth's */
    void *hid;
    HANDLE thread;
    volatile LONG run, failed;
    volatile LONG jack;   /* (headphones in the pad's jack: rh_bt_jack) */
    uint8_t state[RH_EFFECTS];      /* (both triggers' effects as report 0x36 carries them every time) */
} Link;
static Link cable[RH_DS], air[RH_DS];
/* (lk) what the game's sounds added to the first cable's two speaker channels, kept for the other cabled pads to add to
   their own (their HD Haptics' taps stay theirs): each reads at its own pace */
static float mirror[RH_MIRROR][2];
static uint32_t mirrored;
/* (HOS_PAD_VOLUME_PIN: a pad unplugged takes its audio device with it, so the player's volume could not be put back;
   the next pin keeps it as what to put back) */
static int volume_owed, owed_mute;
static float owed_level;
/* the first that plays: the one the controller speaker follows */
static Link *cable_first(void) {
    for (int i = 0; i < RH_DS; i++)
        if (cable[i].pad) return &cable[i];
    return NULL;
}
static Link *air_first(void) {
    for (int i = 0; i < RH_DS; i++)
        if (air[i].pad && air[i].run) return &air[i];
    return NULL;
}
static Link *link_of(Link links[RH_DS], const void *pad) {
    for (int i = 0; i < RH_DS; i++)
        if (pad && links[i].pad == pad) return &links[i];
    return NULL;
}
static struct {
    void *pad;
    int backend;
    RenHdcXboxRumble *xbox;
    RenHdcXboxDirect *direct;
    uint16_t motors[4];   /* (the direct mix's, as last made) */
    int motors_due;
    RenHdcEngine *engine;
    int detailed;         /* (lk: its engine is the Detailed thread's, below) */
    RenHdcPro2 *pro2;
} pads[RH_PADS];

static int64_t now_us(void) { return hos_now_ns() / 1000; }

/* the direct mix's answer: bit 0 the grips' two values, bit 1 the triggers' */
static void direct_take(int i, int mask, const uint16_t out[4]) {   /* (lk held) */
    if (mask <= 0) return;
    if (mask & 1) pads[i].motors[0] = out[0], pads[i].motors[1] = out[1];
    if (mask & 2) pads[i].motors[2] = out[2], pads[i].motors[3] = out[3];
    pads[i].motors_due = 1;
}
static void feed(int side, float al, float fl, float ah, float fh) {   /* (lk held) */
    const bool right = side == 1;
    const int64_t us = now_us();
    /* (the direct mix shapes by the store itself, so it gets the game's own; everything else the lifted values) */
    for (int i = 0; i < RH_PADS; i++) {
        uint16_t out[4];
        if (pads[i].direct) direct_take(i, rh.xbox_direct_push(pads[i].direct, store, us, right, al, ah, true, out), out);
    }
    const float ll = rh.store_shape_amplitude(loud, al), lh = rh.store_shape_amplitude(loud, ah);   /* (see loud) */
    if (low_boost > 0) al = rh.store_shape_amplitude(store, al), ah = rh.store_shape_amplitude(store, ah);
    const int over = gain_percent > 100;
    const float vl = over ? ll : al, vh = over ? lh : ah;   /* (for a DualSense over Bluetooth and a Steam Controller) */
    last[side][0] = al, last[side][1] = fl, last[side][2] = ah, last[side][3] = fh, fed[side]++;
    for (int i = 0; i < RH_DS; i++) {
        if (cable[i].dsp) rh.dualsense_dsp_set_half_target(cable[i].dsp, right, al, fl, ah, fh);
        if (air[i].dsp) rh.dualsense_dsp_set_half_target(air[i].dsp, right, vl, fl, vh, fh);
    }
    if (sv_dsp) rh.dualsense_dsp_set_half_target(sv_dsp, right, vl, fl, vh, fh);
    for (int i = 0; i < RH_PADS; i++) {
        if (pads[i].xbox) rh.xbox_rumble_push_half_sample(pads[i].xbox, us, right, al, fl, ah, fh);
        /* (Detailed packets are not rescaled after the core: the strength goes in here) */
        if (pads[i].engine)
            rh.engine_push_half_sample(pads[i].engine, us, right, pads[i].detailed ? ll : al, fl, pads[i].detailed ? lh : ah, fh);
        if (pads[i].pro2) rh.pro2_push_half_sample(pads[i].pro2, us, right, al, fl, ah, fh);
    }
}

void rh_push(int side, const float v[4]) {
    if (!rh_ok || side < 0 || side > 1 || !v) return;
    float al = v[0], ah = v[2];
    al = al > 0.0f ? (al < 1.0f ? al : 1.0f) : 0.0f;   /* (also a NaN: 0) */
    ah = ah > 0.0f ? (ah < 1.0f ? ah : 1.0f) : 0.0f;
    const float fl = v[1] > 0.0f ? v[1] : RH_FREQ_LOW, fh = v[3] > 0.0f ? v[3] : RH_FREQ_HIGH;
    AcquireSRWLockExclusive(&lk);
    at[side] = hos_now_ns(), quiet[side] = 0;
    if (!testing) feed(side, al, fl, ah, fh);
    ReleaseSRWLockExclusive(&lk);
}

static void recreate_dsps(int percent, int cables);
static void recreate_pro2(int percent);
static void usb_hd_set(Link *l, int on);
void rh_options(const RhOptions *o) {
    if (!rh_ok || !o) return;
    const int boost = o->low_boost < 0 ? 0 : o->low_boost > 100 ? 100 : o->low_boost;
    AcquireSRWLockExclusive(&lk);
    rh.store_set(store, "low_boost", boost);
    rh.store_set(loud, "low_boost", boost);
    rh.store_set(store, "xbox_mode", o->xbox_direct != 0);
    rh.store_set(store, "xbox_strength", o->xbox_strength);
    rh.store_set(store, "xbox_detail", o->xbox_detail);
    rh.store_set(store, "xbox_accents", o->xbox_accents);
    rh.store_set(store, "xbox_trigger_mix", o->xbox_trigger_mix);
    InterlockedExchange(&low_boost, boost);
    InterlockedExchange(&direct_on, o->xbox_direct != 0);   /* (pad_sdl.c opens an Xbox pad again on a change) */
    ReleaseSRWLockExclusive(&lk);
    const int sharp = o->crisp_notes != 0;
    if (InterlockedExchange(&crisp, sharp) != sharp) recreate_dsps((int)gain_percent, 1);
}
void rh_tick(int64_t now, int test, float mod, int percent, int usb_percent, int hd) {
    if (!rh_ok) return;
    const int was_percent = (int)InterlockedExchange(&gain_percent, percent);
    InterlockedExchange(&usb_gain_percent, usb_percent);
    const int was_hd = (int)InterlockedExchange(&hd_on, hd != 0);
    AcquireSRWLockExclusive(&lk);
    rh.store_set(loud, "gain", percent);
    /* (over the game's own while either lasts: the Test vibration row, or a strength just changed, at half the game's
       top; a mod's rumble (input.rumble) at its level; both bands) */
    if (test || mod >= 0.0f) {
        const float amp = test ? RH_TEST_AMP : mod < 1.0f ? mod : 1.0f;
        testing = 1;
        for (int s = 0; s < 2; s++) feed(s, amp, 180.0f, amp, RH_FREQ_HIGH), quiet[s] = 0, at[s] = now;
    } else if (testing) {
        testing = 0;
        for (int s = 0; s < 2; s++) feed(s, 0.0f, RH_FREQ_LOW, 0.0f, RH_FREQ_HIGH), quiet[s] = 1, at[s] = 0;
    }
    for (int s = 0; s < 2; s++)   /* (a side gone quiet: the game stopped sending, and the DSP would hold its value) */
        if (at[s] && !quiet[s] && now - at[s] > RH_STALE_NS) feed(s, 0.0f, RH_FREQ_LOW, 0.0f, RH_FREQ_HIGH), quiet[s] = 1;
    ReleaseSRWLockExclusive(&lk);
    if (percent != was_percent) recreate_dsps(percent, 0);
    if (percent != was_percent) recreate_pro2(percent);
    if ((hd != 0) != was_hd) {
        hos_log("vibration: a DualSense's HD Haptics (speaker and triggers) %s", hd ? "on" : "off");
        AcquireSRWLockExclusive(&life);   /* (as the cable's open and close: one of them at a time) */
        for (int i = 0; i < RH_DS; i++)   /* (Bluetooth's senders see hd_on at their next report) */
            if (cable[i].pad) usb_hd_set(&cable[i], hd != 0);
        ReleaseSRWLockExclusive(&life);
    }
}

/* ---- a DualSense's HD Haptics: its speaker and its triggers, from the same vibration ---- */
static void send_effects(void *pad, const uint8_t block[RH_EFFECTS]) {   /* (never inside lk: SDL's own lock) */
    if (pad && hos_sdl_pad_has_effect()) hos_sdl_pad_effect(pad, block, RH_EFFECTS);
}
static void tri_pair(RenHdcTriTrigger *t[2], int make) {   /* (lk held) */
    for (int s = 0; s < 2; s++) {
        if (make && !t[s]) t[s] = rh.tri_trigger_create();
        if (!make && t[s]) rh.tri_trigger_destroy(t[s]), t[s] = NULL;
    }
}
static void bt_state_off(Link *l) {   /* (lk held) both triggers Off, as 0x36 carries them */
    uint8_t one[RH_EFFECTS];
    memset(l->state, 0, sizeof l->state);
    for (int s = 0; s < 2; s++) {
        rh.hd_haptics_trigger_block(s, NULL, one);
        const int at = s ? 10 : 21;
        l->state[0] |= one[0];
        memcpy(l->state + at, one + at, 11);
    }
}
/* (longshot) the controller speaker's wish for the cable's speaker (rh_usb_speaker), the first cable's: the speaker is
   opened and given back here only, by RenHDrum's speaker block, for HD Haptics and the game's sounds alike */
static volatile int usb_spk_want;
static int usb_spk_gain;
static int usb_speaker_sync(Link *l) {   /* (life held) */
    void *pad = l ? l->pad : NULL;
    if (!pad) return 0;
    /* (the others play the first's sounds on their speakers too; never while its headphones have the sound) */
    const int want = l->going ? RH_SPEAKER_NONE
                     : l == cable_first() ? usb_spk_want
                     : usb_spk_want == RH_SPEAKER_GAME ? RH_SPEAKER_GAME : RH_SPEAKER_NONE;
    const int jack = want == RH_SPEAKER_JACK, game = want == RH_SPEAKER_GAME;
    const int open = !jack && (l->hd || game);
    const int gain = open && game ? usb_spk_gain : -1;   /* (-1: the block's own) */
    AcquireSRWLockExclusive(&lk);   /* (HD Haptics' taps: silent while the jack has the sound) */
    if (l->dsp) rh.dualsense_dsp_set_speaker(l->dsp, l->hd && !jack ? RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT : 0);
    ReleaseSRWLockExclusive(&lk);
    if (open == l->spk_open && (!open || gain == l->spk_told_gain)) return 1;
    uint8_t block[RH_EFFECTS];
    rh.hd_haptics_speaker_block(open, block);
    if (gain >= 0) block[37] = (uint8_t)((block[37] & ~7) | (gain & 7));   /* (the preamp's gain: its low three bits) */
    if (!hos_sdl_pad_has_effect() || !hos_sdl_pad_effect(pad, block, RH_EFFECTS)) return 0;
    l->spk_open = open, l->spk_told_gain = gain;
    return 1;
}
/* A cable's HD Haptics on or off: its speaker opened (or given back), the DSP's speaker level, and both triggers
   released when it goes off. Under life: the pad thread's (rh_tick, rh_usb_open, rh_usb_close) and the game's end */
static void usb_hd_set(Link *l, int on) {
    void *pad = l->pad;
    if (!pad || on == l->hd) return;
    uint8_t block[RH_EFFECTS];
    AcquireSRWLockExclusive(&lk);
    tri_pair(l->tri, on);
    if (!on) aim_drop(&l->aim);
    l->seen[0] = fed[0], l->seen[1] = fed[1];
    ReleaseSRWLockExclusive(&lk);
    l->hd = on;
    usb_speaker_sync(l);   /* (its speaker level, and the speaker opened or given back) */
    if (!on)
        for (int s = 0; s < 2; s++) rh.hd_haptics_trigger_block(s, NULL, block), send_effects(pad, block);
}
int rh_usb_speaker(int want, int gain) {
    if (!rh_ok) return 0;
    AcquireSRWLockExclusive(&life);
    usb_spk_want = want, usb_spk_gain = gain;
    Link *first = cable_first();
    int sent = usb_speaker_sync(first);
    for (int i = 0; i < RH_DS; i++)
        if (cable[i].pad && &cable[i] != first) usb_speaker_sync(&cable[i]);
    ReleaseSRWLockExclusive(&life);
    return sent;
}
/* (lk held) Both triggers as the director has them: R2 for what Link holds on ZR, L2 a pulse as he is hit. A bit per side
   (1 L2, 2 R2) for each whose 11 bytes in effect changed. a->holds says whether a trigger is still the director's (the
   reactive trigger's effects are then left out there). Without a game (game->aware 0: the row off), nothing, and each
   trigger it had is let go once. */
static int aim_update(Aim *a, const RhGame *game, uint32_t ms, int depth, uint8_t effect[2][11]) {
    static const uint8_t off[11] = {0x05};
    if (!game || !game->aware) {
        int held = 0;
        for (int s = 0; s < 2; s++)
            if (a->holds[s]) held |= 1 << s, memcpy(effect[s], off, sizeof off);
        aim_drop(a);
        return held;
    }
    if (!a->d) {
        a->d = rh.trigger_director_create();
        if (!a->d) return 0;
        for (int s = 0; s < 2; s++) memcpy(a->sent[s], off, sizeof off);
        a->hits = game->hits;
    }
    if (game->quiet != a->quiet) {   /* (a menu, a load, the ocarina: both triggers let go; items again after) */
        for (int s = 0; s < 2; s++)
            rh.trigger_director_intent(a->d, (uint8_t)s, game->quiet ? RENHDRUM_INTENT_MENU : RENHDRUM_INTENT_NONE, 0.0f, ms);
        a->quiet = game->quiet;
    }
    float rumble = 0.0f;
    for (int s = 0; s < 2; s++) {
        if (last[s][0] > rumble) rumble = last[s][0];
        if (last[s][2] > rumble) rumble = last[s][2];
    }
    rh.trigger_director_game_rumble(a->d, rumble, ms);
    if (game->hits != a->hits) {
        a->hits = game->hits;
        if (!game->quiet) rh.trigger_director_intent(a->d, 0, RENHDRUM_INTENT_IMPACT, 1.0f, ms);
    }
    rh.trigger_director_item(a->d, 1, (uint8_t)game->item);
    rh.trigger_director_ammo(a->d, 1, game->ammo);
    rh.trigger_director_pull(a->d, 1, (float)depth / 255.0f, ms);
    int changed = 0;
    for (int s = 0; s < 2; s++) {
        uint8_t out[11];
        if (rh.trigger_director_tick(a->d, (uint8_t)s, ms, out) != 1) continue;   /* (nothing new: held, or never had it) */
        a->holds[s] = out[0] != off[0];
        if (!memcmp(out, a->sent[s], sizeof out)) continue;
        memcpy(a->sent[s], out, sizeof out);
        memcpy(effect[s], out, sizeof out);
        changed |= 1 << s;
    }
    return changed;
}
static void trigger_put(Link *l, int usb, int side, const uint8_t effect[11], uint8_t send[][RH_EFFECTS],
                        int *sends) {   /* (lk held) */
    if (usb) {
        rh.hd_haptics_trigger_block(side, effect, send[(*sends)++]);
    } else {   /* (Bluetooth: into the state each 0x36 carries) */
        const int at = side ? 10 : 21;
        l->state[0] |= side ? 0x04 : 0x08;
        memcpy(l->state + at, effect, 11);
    }
}
void rh_ds_triggers(void *pad, int64_t now, int left_depth, int right_depth, int other_held, const RhGame *game) {
    if (!rh_ok || !pad || !hd_on) return;
    Link *l = link_of(cable, pad);
    const int usb = l != NULL;
    if (!l) l = link_of(air, pad);
    if (!l) return;
    const uint32_t ms = (uint32_t)(now / 1000000);
    const int depth[2] = {left_depth < 0 ? 0 : left_depth > 255 ? 255 : left_depth,
                          right_depth < 0 ? 0 : right_depth > 255 ? 255 : right_depth};
    uint8_t send[4][RH_EFFECTS];
    int sends = 0;
    AcquireSRWLockExclusive(&lk);
    uint8_t aimed[2][11];
    const int held_before[2] = {l->aim.holds[0], l->aim.holds[1]};
    const int moved = l->tri[0] && l->tri[1] ? aim_update(&l->aim, game, ms, depth[1], aimed) : 0;
    for (int s = 0; s < 2; s++)
        if (moved & (1 << s)) trigger_put(l, usb, s, aimed[s], send, &sends);
    for (int s = 0; s < 2; s++) {
        if (!l->tri[s]) continue;
        if (other_held) rh.tri_trigger_note_action(l->tri[s], ms);   /* (another button held: a posture, or muted) */
        const bool fresh = fed[s] != l->seen[s];
        l->seen[s] = fed[s];
        uint8_t effect[11];
        /* (the reactive trigger runs on while the director has this one, so it is current when it is its own again) */
        if (rh.tri_trigger_update(l->tri[s], ms, (uint8_t)depth[s], last[s][0], last[s][1], last[s][2], last[s][3], fresh,
                                  effect) != 1)
            continue;
        if (l->aim.holds[s] || held_before[s]) continue;
        trigger_put(l, usb, s, effect, send, &sends);
    }
    ReleaseSRWLockExclusive(&lk);
    for (int i = 0; i < sends; i++) send_effects(pad, send[i]);
}

/* ---- a DualSense on a cable: its sound card's third and fourth channels are the voice coils ---- */
/* the first cable's: the game's sounds added to its channels 0 and 1 (host/pad_speaker.c), and what they added kept */
static void speaker_first(Link *l, float *f, int frames) {
    const int n = frames < RH_MIRROR / 2 ? frames : RH_MIRROR / 2;
    for (int i = 0; i < n; i++) l->before[i][0] = f[i * 4], l->before[i][1] = f[i * 4 + 1];
    hos_pad_speaker_fill(f, frames);
    AcquireSRWLockExclusive(&lk);
    for (int i = 0; i < n; i++, mirrored++)
        mirror[mirrored % RH_MIRROR][0] = f[i * 4] - l->before[i][0],
        mirror[mirrored % RH_MIRROR][1] = f[i * 4 + 1] - l->before[i][1];
    ReleaseSRWLockExclusive(&lk);
}
/* another cabled pad's: the same sounds added to its own channels */
static void speaker_other(Link *l, float *f, int frames) {
    AcquireSRWLockExclusive(&lk);
    if (usb_spk_want == RH_SPEAKER_GAME) {
        const uint32_t n = (uint32_t)(frames < RH_MIRROR / 2 ? frames : RH_MIRROR / 2);
        if (mirrored - l->mirror_at > RH_MIRROR / 2) l->mirror_at = mirrored - n;   /* (too far behind: to the newest) */
        /* (not a whole buffer there yet: this one is left as it is, and nothing is played twice) */
        if (mirrored - l->mirror_at >= n)
            for (uint32_t i = 0; i < n; i++, l->mirror_at++)
                for (int ch = 0; ch < 2; ch++) {
                    const float v = f[i * 4 + ch] + mirror[l->mirror_at % RH_MIRROR][ch];
                    f[i * 4 + ch] = v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
                }
    }
    ReleaseSRWLockExclusive(&lk);
}
static void usb_pull(void *user, uint8_t *out, int len) {   /* (the sound card's thread: lk, for one fill) */
    Link *l = (Link *)user;
    float *f = (float *)out;
    const int frames = len / (int)(4 * sizeof(float));
    int filled = 0;
    AcquireSRWLockExclusive(&lk);
    if (l->dsp) filled = rh.dualsense_dsp_fill_f32(l->dsp, f, (size_t)frames) >= 0;
    const int speaks = l == cable_first();   /* (the controller speaker's sounds: the first cable's; the slots under lk) */
    ReleaseSRWLockExclusive(&lk);
    if (!filled) {
        memset(out, 0, (size_t)len);   /* (nothing to play: silence, never a held waveform) */
        if (speaks) speaker_first(l, f, frames);
        else speaker_other(l, f, frames);
        return;
    }
    /* the Vibration strength, once, on the samples the DSP made: its law stays the core's (a gain before it would go
       through its curve, and past 100 % its normalising held the output still) */
    /* (the first's may be quieter while its speaker plays a sound that shakes it; the others' is the player's) */
    const float g = vibration_gain((int)InterlockedCompareExchange(speaks ? &usb_gain_percent : &gain_percent, 0, 0));
    for (int i = 0; i < frames; i++)
        for (int ch = 1; ch < 4; ch++) {   /* (1: HD Haptics' speaker; 2 and 3: the voice coils) */
            const float v = f[i * 4 + ch] * g;
            f[i * 4 + ch] = v < -1.0f ? -1.0f : v > 1.0f ? 1.0f : v;
        }
    /* (longshot) the game's sounds added to channels 0 and 1, HD Haptics' taps on 1 kept: host/pad_speaker.c, after the
       strength above, which is the vibration's and not theirs */
    if (speaks) speaker_first(l, f, frames);
    else speaker_other(l, f, frames);
}
/* another cable's stream is on this endpoint */
static int endpoint_taken(int token) {
    for (int i = 0; i < RH_DS; i++)
        if (cable[i].pad && cable[i].token == token) return 1;
    return 0;
}
/* The vibration's endpoint: the pad's own where the system can say (hos_sdl_pad_audio_endpoint), else found by its name
   as before the controller speaker, on every system, Linux and the Steam Deck too: the first no other pad has (two
   DualSenses there may then play each other's, which are the same vibration) */
int rh_usb_find(void *pad) {
    if (!rh_ok) return -1;
    int found = hos_sdl_pad_audio_endpoint(pad), named = 0;
    if (found >= 0 && endpoint_taken(found)) found = -1;
    char id[HOS_OUTPUT_ID_CAP], name[HOS_OUTPUT_NAME_CAP];
    const int n = hos_sdl_output_count();
    for (int i = 0; i < n && found < 0; i++) {
        if (!hos_sdl_output_info(i, id, (int)sizeof id, name, (int)sizeof name)) continue;
        if (!strstr(name, "DualSense") && !strstr(name, "Wireless Controller")) continue;
        named++;
        if (hos_sdl_output_channels(i) < 4) continue;
        const int token = hos_sdl_output_resolve(id);
        if (token >= 0 && !endpoint_taken(token)) found = token;
    }
    static int said = -2;   /* (said when it changes, not at every look) */
    if (found != said) {
        said = found;
        hos_log(found >= 0 ? "vibration: the DualSense's four-channel sound card is there"
                           : "vibration: %d playback devices, %d named for a DualSense, none free with four channels", n,
                named);
    }
    return found;
}
static void usb_close_locked(Link *l);
int rh_usb_open(void *pad, int token) {
    if (!rh_ok || !pad || token < 0) return 0;
    AcquireSRWLockExclusive(&life);
    int ok = 0;
    Link *l = NULL;
    for (int i = 0; i < RH_DS && !l; i++)
        if (!cable[i].pad) l = &cable[i];
    if (!closed && l && !link_of(cable, pad) && !endpoint_taken(token)) {
        /* (its full gain: the strength is ours) */
        RenHdcDualSenseDsp *dsp = rh.dualsense_dsp_create(100, crisp != 0);
        if (dsp) {
            AcquireSRWLockExclusive(&lk);
            l->dsp = dsp;
            ReleaseSRWLockExclusive(&lk);
            l->stream = hos_sdl_audio_open((unsigned)token, 48000, 4, 0, hos_pad_speaker_share_frames(pad, token), usb_pull, l);
            if (l->stream) {
                AcquireSRWLockExclusive(&lk);   /* (the audio callbacks look the slots over) */
                l->pad = pad, l->token = token;
                ReleaseSRWLockExclusive(&lk);
                ok = 1;
                hos_log("vibration: the DualSense's voice coils on its cable (48 kHz, four channels)");
                l->spk_open = 0, l->spk_told_gain = -1, l->going = 0;
                /* (Windows scales the voice coils by the endpoint's volume: held at full while we play, when asked) */
                l->pinned = 0;
                if (env_on("HOS_PAD_VOLUME_PIN") && hos_sdl_pad_volume(pad, &l->was_level, &l->was_mute, 0)) {
                    float full = 1.0f;
                    int unmuted = 0;
                    l->pinned = hos_sdl_pad_volume(pad, &full, &unmuted, 1);
                    if (l->pinned && volume_owed) l->was_level = owed_level, l->was_mute = owed_mute, volume_owed = 0;
                }
                if (l == cable_first()) usb_spk_want = RH_SPEAKER_NONE;   /* (the speaker asks again) */
                if (hd_on) usb_hd_set(l, 1);
                /* (this one's speaker too, with HD Haptics off; a pad that took an earlier slot takes the first's part) */
                for (int i = 0; i < RH_DS; i++)
                    if (cable[i].pad) usb_speaker_sync(&cable[i]);
            } else {
                AcquireSRWLockExclusive(&lk);
                l->dsp = NULL;
                ReleaseSRWLockExclusive(&lk);
                rh.dualsense_dsp_destroy(dsp);
                hos_log("vibration: the DualSense's sound card would not open");
            }
        }
    }
    ReleaseSRWLockExclusive(&life);
    return ok;
}
int rh_usb_owns(const void *pad) { return link_of(cable, pad) != NULL; }
int rh_usb_room(void) {
    for (int i = 0; i < RH_DS; i++)
        if (!cable[i].pad) return 1;
    return 0;
}
int rh_usb_plays(const void *pad) {
    const Link *l = link_of(cable, pad);
    return l && l->stream && hos_sdl_audio_alive(l->stream);
}
int rh_usb_alive(void) {
    const Link *l = cable_first();
    return l && l->stream && hos_sdl_audio_alive(l->stream);
}
int rh_usb_token_of(const void *pad) {
    const Link *l = link_of(cable, pad);
    return l && l->stream ? l->token : -1;
}
int rh_usb_token(void) {
    const Link *l = cable_first();
    return l && l->stream ? l->token : -1;
}
/* (the controller speaker's route change: the stream closed and opened again, its queued samples gone. The endpoint is
   matched to the pad again first: one that changed under the same name is refused, and the stream given up, so the
   pads' poll finds the pad's own again) */
int rh_usb_restart_audio(void) {
    AcquireSRWLockExclusive(&life);
    int ok = 0;
    Link *l = cable_first();
    if (l && l->stream && hos_sdl_pad_audio_endpoint(l->pad) == l->token) {
        hos_sdl_audio_close(l->stream);
        l->stream = hos_sdl_audio_open((unsigned)l->token, 48000, 4, 0, hos_pad_speaker_share_frames(l->pad, l->token),
                                       usb_pull, l);
        ok = l->stream != NULL;
    } else if (l && l->stream) {
        hos_log("vibration: the DualSense's sound card no longer matches the pad: let go");
    }
    if (!ok && l) usb_close_locked(l);   /* (none open, or not the pad's: rh_usb_plays says so to the pads' poll) */
    ReleaseSRWLockExclusive(&life);
    return ok;
}
static void usb_close_locked(Link *l) {   /* (life held) */
    if (!l || !l->pad) return;
    const int first = l == cable_first();
    if (first) usb_spk_want = RH_SPEAKER_NONE;   /* (longshot: the controller speaker's wish ends with its stream) */
    l->going = 1;
    usb_hd_set(l, 0);   /* (the speaker given back and the triggers released, while the pad is still open) */
    usb_speaker_sync(l);   /* (given back also when only the controller speaker had it open) */
    if (l->pinned && !hos_sdl_pad_volume(l->pad, &l->was_level, &l->was_mute, 1))
        volume_owed = 1, owed_level = l->was_level, owed_mute = l->was_mute;
    l->pinned = 0;
    void *stream = l->stream;
    l->stream = NULL;
    if (stream) hos_sdl_audio_close(stream);   /* (waits for its callback, which takes lk: lk is not held here) */
    AcquireSRWLockExclusive(&lk);
    RenHdcDualSenseDsp *dsp = l->dsp;
    l->dsp = NULL, l->pad = NULL, l->token = -1;
    ReleaseSRWLockExclusive(&lk);
    if (dsp) rh.dualsense_dsp_destroy(dsp);
    if (first)   /* (the others' speakers too: the sounds ask again) */
        for (int i = 0; i < RH_DS; i++)
            if (cable[i].pad) usb_speaker_sync(&cable[i]);
}
void rh_usb_close(const void *pad) {
    AcquireSRWLockExclusive(&life);
    usb_close_locked(link_of(cable, pad));
    ReleaseSRWLockExclusive(&life);
}
void *rh_usb_owner(void) {
    const Link *l = cable_first();
    return l ? l->pad : NULL;
}

/* ---- a DualSense over Bluetooth: report 0x36 every 10.7 ms with HD Haptics (the voice coils, the speaker in Opus and
   the triggers), else the plain 0x32; written beside SDL's own reports ---- */
/* Relative, high-resolution deadlines are shared by the two HID audio threads. */
static HANDLE rh_report_timer(void) {
    return CreateWaitableTimerExW(NULL, NULL, 0x2 /* HIGH_RESOLUTION */, 0x00100002 /* SYNCHRONIZE | TIMER_MODIFY_STATE */);
}
static void rh_wait_until(HANDLE timer, int64_t deadline) {
    const int64_t ns = deadline - hos_now_ns();
    if (ns <= 0) return;
    LARGE_INTEGER due;
    due.QuadPart = -(ns + 99) / 100;
    if (timer && SetWaitableTimerEx(timer, &due, 0, NULL, NULL, NULL, 0)) {
        WaitForSingleObject(timer, INFINITE);
        return;
    }
    Sleep((DWORD)((ns + 999999) / 1000000));
}

/* A stalled HID write can outlive shutdown. Keep its handles and DSP until the writer has exited. */
static int rh_join_writer(HANDLE *thread, volatile LONG *run, DWORD timeout) {
    InterlockedExchange(run, 0);
    if (!*thread) return 1;
    if (WaitForSingleObject(*thread, timeout) != WAIT_OBJECT_0) return 0;
    CloseHandle(*thread);
    *thread = NULL;
    return 1;
}

static DWORD WINAPI bt_main(LPVOID arg) {
    Link *l = (Link *)arg;
    void hos_host_thread_register_self(const char *name);   /* (mkw_glue.c) */
    hos_host_thread_register_self("vibration (DualSense, Bluetooth)");
    HANDLE timer = rh_report_timer();
    uint8_t report[RENHDRUM_DS5_BT36_REPORT_SIZE > RENHDRUM_DS5_BT_REPORT_SIZE ? RENHDRUM_DS5_BT36_REPORT_SIZE
                                                                              : RENHDRUM_DS5_BT_REPORT_SIZE];
    int64_t next = hos_now_ns(), loud_at = 0;
    int fails = 0, hd = -1, jack = 0;
    RenHdcDualSenseDsp *set_for = NULL;   /* (the DSP whose speaker level is set: a new strength makes a new one) */
    while (l->run) {
        next += (int64_t)RENHDRUM_DS5_BT_PERIOD_NS;
        int r = -1, size = 0, send = 0;
        AcquireSRWLockExclusive(&lk);
        const int want = (int)hd_on;
        const int plugged = (int)l->jack;
        /* (HD Haptics turned on or off, a new DSP, or headphones in or out: with them in, its taps are silent, as on a
           cable) */
        if (l->dsp && (want != hd || l->dsp != set_for || plugged != jack)) {
            rh.dualsense_dsp_set_speaker(l->dsp, want && !plugged ? RENHDRUM_HD_HAPTICS_SPEAKER_PERCENT : 0);
            jack = plugged;
            if (want != hd) tri_pair(l->tri, want), l->seen[0] = fed[0], l->seen[1] = fed[1], bt_state_off(l);
            if (!want) aim_drop(&l->aim);
            /* (going off: one last 0x36 with both triggers Off, then the plain 0x32) */
            if (!want && hd == 1) r = rh.dualsense_dsp_build_bt36_report(l->dsp, l->state, 0, report), size = RENHDRUM_DS5_BT36_REPORT_SIZE;
            hd = want, set_for = l->dsp;
        }
        if (l->dsp && !size) {
            if (hd) r = rh.dualsense_dsp_build_bt36_report(l->dsp, l->state, 0, report), size = RENHDRUM_DS5_BT36_REPORT_SIZE;
            else r = rh.dualsense_dsp_build_bt_report(l->dsp, RENHDRUM_DS5_BT_BUFFER_LENGTH_DEFAULT, report),
                 size = RENHDRUM_DS5_BT_REPORT_SIZE;
        }
        ReleaseSRWLockExclusive(&lk);
        const int64_t now = hos_now_ns();
        if (size == RENHDRUM_DS5_BT36_REPORT_SIZE) {
            send = r == 1;   /* (0x36: 1 to send; RenHDrum stops by itself two seconds after the last of it) */
        } else {
            if (r == 1) loud_at = now;
            /* (sent while something plays and two seconds after: the radio stays free for the pad's input otherwise) */
            send = r >= 0 && loud_at && now - loud_at < 2000000000LL;
        }
        if (send) {
            if (hos_sdl_hid_write(l->hid, report, size) < 0) {
                if (++fails >= 50) {
                    hos_log("vibration: the DualSense's Bluetooth reports keep failing: its motors instead");
                    InterlockedExchange(&l->failed, 1);
                    break;
                }
            } else {
                fails = 0;
            }
        }
        const int64_t after_write = hos_now_ns();
        if (after_write > next + 4 * (int64_t)RENHDRUM_DS5_BT_PERIOD_NS) next = after_write;
        rh_wait_until(timer, next);
    }
    if (timer) CloseHandle(timer);
    if (hd == 1 && !l->failed) {   /* (closing: both triggers Off, so none stays stiff; the speaker stops with the reports) */
        int r = -1;
        AcquireSRWLockExclusive(&lk);
        bt_state_off(l);
        if (l->dsp) r = rh.dualsense_dsp_build_bt36_report(l->dsp, l->state, 0, report);
        ReleaseSRWLockExclusive(&lk);
        if (r == 1) hos_sdl_hid_write(l->hid, report, RENHDRUM_DS5_BT36_REPORT_SIZE);
    }
    AcquireSRWLockExclusive(&lk);
    tri_pair(l->tri, 0);
    aim_drop(&l->aim);
    ReleaseSRWLockExclusive(&lk);
    return 0;
}
/* a new DSP in a link's place: Bluetooth's and a Steam Controller's samples are made inside the report, so the strength
   is the DSP's own volume (10 to 100 %), which RenHDrum sets only when one is made. cables: a cable's too (its "accent
   each note" is set only when one is made) */
static void swap_dsp(RenHdcDualSenseDsp **at, RenHdcDualSenseDsp *fresh) {
    if (!fresh) return;
    AcquireSRWLockExclusive(&lk);
    RenHdcDualSenseDsp *old = *at;
    *at = fresh;
    ReleaseSRWLockExclusive(&lk);
    rh.dualsense_dsp_destroy(old);
}
static void recreate_dsps(int percent, int cables) {
    const int v = percent < 10 ? 10 : percent > 100 ? 100 : percent;
    AcquireSRWLockExclusive(&life);
    if (sv_dsp) swap_dsp(&sv_dsp, rh.valve_grip_dsp_create_ex(v, true, true));
    for (int i = 0; i < RH_DS; i++) {
        if (air[i].dsp) swap_dsp(&air[i].dsp, rh.dualsense_dsp_create(v, crisp != 0));
        if (cables && cable[i].dsp) {
            swap_dsp(&cable[i].dsp, rh.dualsense_dsp_create(100, crisp != 0));
            usb_speaker_sync(&cable[i]);   /* (the new one's speaker level) */
        }
    }
    ReleaseSRWLockExclusive(&life);
}
static void bt_close_locked(Link *l, DWORD timeout);
int rh_bt_open(void *pad) {
    if (!rh_ok || !pad || !hos_sdl_pad_hid_can(pad)) return 0;
    AcquireSRWLockExclusive(&life);
    int ok = 0;
    Link *l = NULL;
    for (int i = 0; i < RH_DS; i++) {
        if (air[i].thread && !air[i].run) bt_close_locked(&air[i], 0);
        if (!l && !air[i].pad) l = &air[i];
    }
    if (!closed && l && !link_of(air, pad)) {
        void *hid = hos_sdl_pad_hid_open(pad);
        const int p = (int)gain_percent;
        RenHdcDualSenseDsp *dsp = hid ? rh.dualsense_dsp_create(p < 10 ? 10 : p > 100 ? 100 : p, crisp != 0) : NULL;
        if (dsp) {
            AcquireSRWLockExclusive(&lk);
            l->dsp = dsp;
            ReleaseSRWLockExclusive(&lk);
            InterlockedExchange(&l->run, 1), InterlockedExchange(&l->failed, 0), InterlockedExchange(&l->jack, 0);
            AcquireSRWLockExclusive(&lk);   /* (the speaker's thread looks the slots over) */
            l->hid = hid, l->pad = pad;
            ReleaseSRWLockExclusive(&lk);
            l->thread = CreateThread(NULL, 0, bt_main, l, 0, NULL);
            ok = l->thread != NULL;
        }
        if (!ok) {
            hos_log("vibration: the DualSense's HID device would not open for its Bluetooth haptics: its motors instead");
            AcquireSRWLockExclusive(&lk);
            l->dsp = NULL;
            ReleaseSRWLockExclusive(&lk);
            if (dsp) rh.dualsense_dsp_destroy(dsp);
            if (hid) hos_sdl_hid_close(hid);
            l->hid = NULL, l->pad = NULL;
            InterlockedExchange(&l->run, 0);
        } else {
            hos_log("vibration: the DualSense's voice coils over Bluetooth (report %s)", hd_on ? "0x36, HD Haptics" : "0x32");
        }
    }
    ReleaseSRWLockExclusive(&life);
    return ok;
}
int rh_bt_owns(const void *pad) {
    const Link *l = link_of(air, pad);
    return l && l->run;
}
int rh_bt_room(void) {
    for (int i = 0; i < RH_DS; i++)
        if (!air[i].pad) return 1;
    return 0;
}
int rh_bt_plays(const void *pad) {
    const Link *l = link_of(air, pad);
    return l && l->thread && !l->failed;
}
static void bt_close_locked(Link *l, DWORD timeout) {   /* (life held) */
    if (!l || !rh_join_writer(&l->thread, &l->run, timeout)) return;
    if (l->hid) hos_sdl_hid_close(l->hid);
    l->hid = NULL;
    AcquireSRWLockExclusive(&lk);
    RenHdcDualSenseDsp *dsp = l->dsp;
    l->dsp = NULL, l->pad = NULL;
    ReleaseSRWLockExclusive(&lk);
    if (dsp) rh.dualsense_dsp_destroy(dsp);
}
void rh_bt_close(const void *pad) {
    AcquireSRWLockExclusive(&life);
    bt_close_locked(link_of(air, pad), 100);
    ReleaseSRWLockExclusive(&life);
}
void *rh_bt_owner(void) {
    const Link *l = air_first();
    return l ? l->pad : NULL;
}
/* the controller speaker over Bluetooth: RenHDrum encodes what is pushed into report 0x36's Opus frame, beside HD
   Haptics' taps (without HD Haptics the report is 0x32, which has no speaker: RenHDrum's speaker level is what lets the
   sounds through, and above 0 it also changes how the motors play). On every Bluetooth DualSense; the first says whether
   it can */
void rh_bt_jack(const void *pad, int plugged) {
    Link *l = link_of(air, pad);
    if (l) InterlockedExchange(&l->jack, plugged != 0);
}
int rh_bt_speaker_ready(void *pad) {   /* (the pads' thread and the mixer's) */
    AcquireSRWLockShared(&lk);
    const Link *l = air_first();
    const int ready = pad && l && !l->failed && l->pad == pad && hd_on;
    ReleaseSRWLockShared(&lk);
    return ready;
}
void rh_bt_speaker_write(const float *mono, int frames) {
    if (!rh_ok || !mono || frames <= 0) return;
    AcquireSRWLockExclusive(&lk);
    for (int i = 0; i < RH_DS; i++)   /* (every Bluetooth DualSense; RenHDrum drops them for one with headphones in) */
        if (hd_on && air[i].dsp && air[i].run) rh.game_audio_push(air[i].dsp, 1, RENHDRUM_SND_DEVICE, mono, (size_t)frames, 1, 48000);
    ReleaseSRWLockExclusive(&lk);
}

/* ---- a Steam Controller (2026)'s grips: report 0x88 every 3.875 ms on its cable, 7.75 ms over Bluetooth or its dongle,
   and the 0x86 reports that keep it in that mode, written beside SDL's own. RenHDrum's experimental: built from one
   person's measurements of the pad (RenHDrum#5) ---- */
#define RH_SV_TAIL_NS 100000000LL   /* (silent reports sent this long after the last that carried vibration) */
static void *sv_hid;
static HANDLE sv_thread;
static volatile LONG sv_run, sv_failed;
static uint8_t sv_format;
static DWORD WINAPI sv_main(LPVOID unused) {
    (void)unused;
    void hos_host_thread_register_self(const char *name);   /* (mkw_glue.c) */
    hos_host_thread_register_self("vibration (Steam Controller)");
    HANDLE timer = rh_report_timer();
    const int64_t period = (int64_t)(sv_format == RENHDRUM_VALVE_GRIP_FORMAT_MULAW_8K ? RENHDRUM_VALVE_GRIP_PERIOD_NS_8K
                                                                                      : RENHDRUM_VALVE_GRIP_PERIOD_NS_4K);
    uint8_t report[RENHDRUM_VALVE_GRIP_REPORT_SIZE], modes[RENHDRUM_VALVE_GRIP_MODE_REPORTS_SIZE];
    int64_t next = hos_now_ns(), loud_at = 0;
    int fails = 0, stalled = 0;
    while (sv_run) {
        next += period;
        int r = -1, m = 0;
        AcquireSRWLockExclusive(&lk);
        if (sv_dsp) {
            r = rh.valve_grip_build_report(sv_dsp, sv_format, report);
            m = rh.valve_grip_mode_tick(sv_dsp, sv_format, (uint64_t)hos_now_ns(), stalled != 0, modes);
        }
        ReleaseSRWLockExclusive(&lk);
        stalled = 0;
        const int64_t now = hos_now_ns();
        /* (its mode: on at the first vibration and every 3 s, at once after a stalled write, off after 100 ms quiet) */
        if (m == RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT)
            for (int k = 0; k < m; k++)
                if (hos_sdl_hid_write(sv_hid, modes + k * RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE,
                                      RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE) < 0)
                    stalled = 1;
        if (r == 1) loud_at = now;
        /* (2: RenHDrum skips one for its clock's drift; silent ones only just after the last that played) */
        if (r >= 0 && r != RENHDRUM_VALVE_GRIP_SKIP && loud_at && now - loud_at < RH_SV_TAIL_NS) {
            if (hos_sdl_hid_write(sv_hid, report, (int)sizeof report) < 0) {
                stalled = 1;
                if (++fails >= 100) {
                    hos_log("vibration: the Steam Controller's grip reports keep failing: its motors instead");
                    InterlockedExchange(&sv_failed, 1);
                    break;
                }
            } else {
                fails = 0;
            }
        }
        const int64_t after_write = hos_now_ns();
        if (after_write > next + 4 * period) next = after_write;
        rh_wait_until(timer, next);
    }
    if (timer) CloseHandle(timer);
    /* (every way out: its mode off, so it is not left waiting for grip audio) */
    if (rh.valve_grip_mode_off(sv_format, modes) == RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT)
        for (int k = 0; k < RENHDRUM_VALVE_GRIP_MODE_REPORT_COUNT; k++)
            hos_sdl_hid_write(sv_hid, modes + k * RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE, RENHDRUM_VALVE_GRIP_MODE_REPORT_SIZE);
    return 0;
}
static void sv_close_locked(DWORD timeout);
int rh_steam_open(void *pad, int cable) {
    if (!rh_ok || !hos_sdl_pad_hid_can(pad)) return 0;
    AcquireSRWLockExclusive(&life);
    int ok = 0;
    if (sv_thread && !sv_run) sv_close_locked(0);
    if (!closed && !sv_pad) {
        void *hid = hos_sdl_pad_hid_open(pad);
        const int p = (int)gain_percent;
        /* (crisp notes on, and RenHDrum's 40 ppm drift compensation, as its guide says) */
        RenHdcDualSenseDsp *dsp = hid ? rh.valve_grip_dsp_create_ex(p < 10 ? 10 : p > 100 ? 100 : p, true, true) : NULL;
        if (dsp) {
            AcquireSRWLockExclusive(&lk);
            sv_dsp = dsp;
            ReleaseSRWLockExclusive(&lk);
            sv_hid = hid, sv_pad = pad;
            sv_format = cable ? RENHDRUM_VALVE_GRIP_FORMAT_MULAW_8K : RENHDRUM_VALVE_GRIP_FORMAT_MULAW_4K;
            InterlockedExchange(&sv_run, 1), InterlockedExchange(&sv_failed, 0);
            sv_thread = CreateThread(NULL, 0, sv_main, NULL, 0, NULL);
            ok = sv_thread != NULL;
        }
        if (!ok) {
            hos_log("vibration: the Steam Controller's HID device would not open for its grips: its motors instead");
            AcquireSRWLockExclusive(&lk);
            sv_dsp = NULL;
            ReleaseSRWLockExclusive(&lk);
            if (dsp) rh.dualsense_dsp_destroy(dsp);
            if (hid) hos_sdl_hid_close(hid);
            sv_hid = NULL, sv_pad = NULL;
        } else {
            hos_log("vibration: the Steam Controller's grips (report 0x88, %s; RenHDrum's experimental)",
                    cable ? "8 kHz on its cable" : "4 kHz without one");
        }
    }
    ReleaseSRWLockExclusive(&life);
    return ok;
}
int rh_steam_alive(void) { return sv_thread && !sv_failed; }
static void sv_close_locked(DWORD timeout) {   /* (life held) */
    if (!rh_join_writer(&sv_thread, &sv_run, timeout)) return;
    if (sv_hid) hos_sdl_hid_close(sv_hid);
    sv_hid = NULL, sv_pad = NULL;
    AcquireSRWLockExclusive(&lk);
    RenHdcDualSenseDsp *dsp = sv_dsp;
    sv_dsp = NULL;
    ReleaseSRWLockExclusive(&lk);
    if (dsp) rh.dualsense_dsp_destroy(dsp);
}
void rh_steam_close(void) {
    AcquireSRWLockExclusive(&life);
    sv_close_locked(100);
    ReleaseSRWLockExclusive(&life);
}
void *rh_steam_owner(void) { return sv_run ? sv_pad : NULL; }

/* ---- a Switch Pro Controller's settings, and its Detailed (5 ms) mode ----
   RenHDrum's recommended settings (its store's) play 5 ms AM/FM frames, which need rumble writes that never queue:
   upstream patches SDL for that (integrations/sdl3/sdl3-patches/0002). Here a thread of ours writes the pad's HID device
   instead, under the same rules: nothing while the last write is under way (RenHDrum merges what the game sends
   meanwhile), at least 10 ms apart, a rumble that goes on sent again every 50 ms (150 over Bluetooth). Off unless
   HOS_SWITCH_DETAILED=1: it has run on no controller. Otherwise, and once its writes keep failing, the stock transport's
   settings, as upstream's bridge clears them. */
#define RH_SW_GAP_NS 10000000LL
static int switch_settings(RenHdcEngine *e, int detailed) {   /* (lk held: the store) */
    RenHdcConfig config;
    RenHdcSettings s;
    if (rh.store_to_config(store, &config) < 0 || rh.settings_resolve_pure(&config, &s) < 0) return 0;
    if (!detailed) s.usb_no_queue = s.bt_after_input = s.bt_fast = false;
    return rh.engine_apply_settings(e, &s) >= 0;
}
static void *sw_pad, *sw_hid;
static HANDLE sw_thread;
static volatile LONG sw_run, sw_refused;
static int sw_bt;
static const uint8_t sw_neutral[10] = {0x10, 0, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
static int sw_write(const uint8_t packet[10]) {   /* (padded to the pad's report size, as SDL writes it) */
    uint8_t report[64] = {0};
    memcpy(report, packet, 10);
    return hos_sdl_hid_write(sw_hid, report, sw_bt ? 49 : 64);
}
static DWORD WINAPI sw_main(LPVOID unused) {
    (void)unused;
    void hos_host_thread_register_self(const char *name);   /* (mkw_glue.c) */
    hos_host_thread_register_self("vibration (Switch Pro)");
    HANDLE timer = rh_report_timer();
    uint8_t packet[10];
    int64_t next = hos_now_ns(), wrote = 0, stuck = 0;   /* (stuck: since when a packet has not been taken) */
    int waiting = 0, loud = 0, fails = 0;
    const int64_t refresh = sw_bt ? 150000000LL : 50000000LL;
    while (sw_run) {
        const int64_t now = hos_now_ns();
        if (now - wrote >= RH_SW_GAP_NS) {
            if (!waiting) {
                int fresh = 0;
                uint8_t made[10];
                AcquireSRWLockExclusive(&lk);
                for (int i = 0; i < RH_PADS; i++)
                    if (pads[i].detailed && pads[i].engine) fresh = rh.engine_tick(pads[i].engine, now / 1000, made) == 1;
                ReleaseSRWLockExclusive(&lk);
                if (fresh) {
                    memcpy(packet, made, sizeof packet);
                    loud = memcmp(packet + 2, sw_neutral + 2, 8) != 0;
                    waiting = 1;
                } else if (loud && now - wrote >= refresh) {
                    packet[1] = (uint8_t)((packet[1] + 1) & 0x0F);   /* (its number goes on, as SDL's would) */
                    waiting = 1;
                }
            }
            if (waiting) {
                const int n = sw_write(packet);
                if (n > 0) {
                    waiting = 0, fails = 0, stuck = 0, wrote = now;
                } else {   /* (0: the builder's last write is under way; the same packet again) */
                    if (!stuck) stuck = now;
                    if ((n < 0 && ++fails >= 50) || now - stuck >= 2000000000LL) break;
                }
            }
        }
        next += 4000000LL;
        const int64_t after = hos_now_ns();
        if (after > next + 16000000LL) next = after;
        rh_wait_until(timer, next);
    }
    if (timer) CloseHandle(timer);
    if (sw_run) {   /* (its writes keep failing: SDL's way from here on, for the rest of the run) */
        hos_log("vibration: the Switch Pro's own writes keep failing: Compatible mode instead of Detailed");
        InterlockedExchange(&sw_refused, 1);
        AcquireSRWLockExclusive(&lk);
        for (int i = 0; i < RH_PADS; i++)
            if (pads[i].detailed && pads[i].engine) switch_settings(pads[i].engine, 0), pads[i].detailed = 0;
        ReleaseSRWLockExclusive(&lk);
    }
    for (int i = 0; i < 20 && sw_write(sw_neutral) == 0; i++) Sleep(5);   /* (stopped, however it ends) */
    return 0;
}
/* (life held) pad slot i's engine on the Detailed thread, when asked for and it can be: else 0 */
static void sw_close_locked(DWORD timeout);
static int sw_open(int i, void *pad, int bluetooth) {
    if (sw_thread && !sw_run) sw_close_locked(0);   /* (one that did not end in time at its close) */
    if (!env_on("HOS_SWITCH_DETAILED") || sw_refused || sw_pad || !hos_sdl_pad_hid_can(pad)) return 0;
    void *hid = hos_sdl_pad_hid_open(pad);
    if (!hid) return 0;
    sw_hid = hid, sw_pad = pad, sw_bt = bluetooth;
    AcquireSRWLockExclusive(&lk);
    pads[i].detailed = switch_settings(pads[i].engine, 1);
    ReleaseSRWLockExclusive(&lk);
    InterlockedExchange(&sw_run, 1);
    sw_thread = pads[i].detailed ? CreateThread(NULL, 0, sw_main, NULL, 0, NULL) : NULL;
    if (!sw_thread) {
        AcquireSRWLockExclusive(&lk);
        switch_settings(pads[i].engine, 0), pads[i].detailed = 0;
        ReleaseSRWLockExclusive(&lk);
        InterlockedExchange(&sw_run, 0);
        hos_sdl_hid_close(hid);
        sw_hid = NULL, sw_pad = NULL;
        return 0;
    }
    hos_log("vibration: the Switch Pro in RenHDrum's Detailed (5 ms) mode over %s (experimental)",
            bluetooth ? "Bluetooth" : "its cable");
    return 1;
}
static void sw_close_locked(DWORD timeout) {   /* (life held) */
    if (!rh_join_writer(&sw_thread, &sw_run, timeout)) return;
    if (sw_hid) hos_sdl_hid_close(sw_hid);
    sw_hid = NULL, sw_pad = NULL;
}

/* ---- an Xbox pad's four motors, a Switch pad's packets ---- */
/* (a Switch 2 Pro's Vibration strength is its encoder's ceiling, RenHDrum's default at 100 % and no higher: what a USB
   port can power) */
static uint16_t pro2_ceiling(int percent) {
    const int p = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    return (uint16_t)(RENHDRUM_PRO2_AMP_CEILING_DEFAULT * p / 100);
}
static void recreate_pro2(int percent) {
    AcquireSRWLockExclusive(&life);
    for (int i = 0; i < RH_PADS; i++) {
        if (!pads[i].pro2) continue;
        RenHdcPro2 *fresh = rh.pro2_create(pro2_ceiling(percent)), *old;
        if (!fresh) continue;
        AcquireSRWLockExclusive(&lk);
        old = pads[i].pro2, pads[i].pro2 = fresh;
        ReleaseSRWLockExclusive(&lk);
        rh.pro2_destroy(old);
    }
    ReleaseSRWLockExclusive(&life);
}
int rh_pad_open(void *pad, int backend, int bluetooth, int pro) {
    if (!rh_ok || !pad) return 0;
    AcquireSRWLockExclusive(&life);
    int ok = 0;
    for (int i = 0; i < RH_PADS && !closed && !ok; i++) {
        if (pads[i].pad) continue;
        RenHdcXboxRumble *x = backend == VIB_RH_XBOX ? rh.xbox_rumble_create(bluetooth != 0) : NULL;
        RenHdcEngine *e = backend == VIB_RH_SWITCH ? rh.engine_create(bluetooth != 0, pro != 0) : NULL;
        if (e) {
            AcquireSRWLockExclusive(&lk);
            const int set = switch_settings(e, 0);
            ReleaseSRWLockExclusive(&lk);
            if (!set) {
                rh.engine_destroy(e);
                e = NULL;
            }
        }
        RenHdcPro2 *p2 = backend == VIB_RH_SWITCH2 ? rh.pro2_create(pro2_ceiling((int)gain_percent)) : NULL;
        RenHdcXboxDirect *d = backend == VIB_RH_XBOX ? rh.xbox_direct_create() : NULL;
        if (!x && !e && !p2) {
            if (d) rh.xbox_direct_destroy(d);
            break;
        }
        AcquireSRWLockExclusive(&lk);
        pads[i].pad = pad, pads[i].backend = backend, pads[i].xbox = x, pads[i].engine = e, pads[i].pro2 = p2;
        pads[i].direct = d;
        ReleaseSRWLockExclusive(&lk);
        ok = 1;
        if (e && pro) sw_open(i, pad, bluetooth);
    }
    ReleaseSRWLockExclusive(&life);
    return ok;
}
void rh_pad_close(void *pad) {
    AcquireSRWLockExclusive(&life);
    if (pad && sw_pad == pad) sw_close_locked(100);   /* (its thread first: it ticks the engine) */
    for (int i = 0; i < RH_PADS; i++) {
        if (!pad || pads[i].pad != pad) continue;
        AcquireSRWLockExclusive(&lk);
        RenHdcXboxRumble *x = pads[i].xbox;
        RenHdcEngine *e = pads[i].engine;
        RenHdcPro2 *p2 = pads[i].pro2;
        RenHdcXboxDirect *d = pads[i].direct;
        memset(&pads[i], 0, sizeof pads[i]);
        ReleaseSRWLockExclusive(&lk);
        if (x) rh.xbox_rumble_destroy(x);   /* (out of the list first: nothing else reaches it now) */
        if (e) rh.engine_destroy(e);
        if (p2) rh.pro2_destroy(p2);
        if (d) rh.xbox_direct_destroy(d);
    }
    ReleaseSRWLockExclusive(&life);
}
int rh_xbox_poll(void *pad, int64_t now, uint16_t motors[4]) {
    int due = 0, direct = 0;
    AcquireSRWLockExclusive(&lk);
    for (int i = 0; i < RH_PADS; i++) {
        if (pads[i].pad != pad || !pads[i].xbox) continue;
        /* (both are fed, so a change of mode plays at once; the one not chosen is ticked and left unheard) */
        uint16_t out[4], made[4];
        const int translated = rh.xbox_rumble_tick(pads[i].xbox, now / 1000, made) == 1;
        if (pads[i].direct) direct_take(i, rh.xbox_direct_tick(pads[i].direct, now / 1000, true, out), out);
        if (direct_on && pads[i].direct) {
            direct = 1;
            due = pads[i].motors_due;
            pads[i].motors_due = 0;
            memcpy(motors, pads[i].motors, sizeof pads[i].motors);
        } else {
            due = translated;
            if (translated) memcpy(motors, made, sizeof made);
        }
    }
    ReleaseSRWLockExclusive(&lk);
    if (due && !direct) {   /* (the Vibration strength on each motor's speed; the direct mix has it in its store) */
        const float g = vibration_gain((int)gain_percent);
        for (int m = 0; m < 4; m++) {
            const float v = motors[m] * g;
            motors[m] = (uint16_t)(v > 65535.0f ? 65535.0f : v);
        }
    }
    return due;
}
int rh_switch_poll(void *pad, int64_t now, uint8_t packet[10]) {
    int due = 0;
    AcquireSRWLockShared(&lk);
    for (int i = 0; i < RH_PADS; i++)
        if (pads[i].pad == pad && pads[i].engine && !pads[i].detailed)
            due = rh.engine_tick(pads[i].engine, now / 1000, packet) == 1;
    ReleaseSRWLockShared(&lk);
    return due;
}

int rh_switch2_poll(void *pad, int64_t now, uint8_t report[64]) {
    int due = 0;
    AcquireSRWLockExclusive(&lk);
    for (int i = 0; i < RH_PADS; i++)
        if (pads[i].pad == pad && pads[i].pro2) due = rh.pro2_build_report(pads[i].pro2, now / 1000, report) == 1;
    ReleaseSRWLockExclusive(&lk);
    return due;
}

void rh_shutdown(void) {
    if (!rh_ok) return;
    AcquireSRWLockExclusive(&life);
    closed = 1;
    for (int i = RH_DS - 1; i >= 0; i--) usb_close_locked(&cable[i]);   /* (the first last: it has the speaker) */
    for (int i = 0; i < RH_DS; i++) bt_close_locked(&air[i], 100);
    sv_close_locked(100);
    sw_close_locked(100);
    ReleaseSRWLockExclusive(&life);
    for (int i = 0; i < RH_PADS; i++)
        if (pads[i].pad) rh_pad_close(pads[i].pad);
}
