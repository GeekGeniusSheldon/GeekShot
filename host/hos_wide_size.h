/* The widescreen picture's size and the Output resolution's checks: game/crates/wide-size's C ABI (its src/ffi.rs), in
   the game's Rust library (longshot-rs). Written once there, in exact whole-number arithmetic, for the host's start
   (host/hos_main.c, through game/game.h's game_wide_picture), the renderer's picture when the start made none
   (host/rx_backend.c, hos_wide_shown), the host's Output resolution (host/nn_applet.c) and the Insert menu's Output
   resolution row (api services/output.rs): none draws a picture another does not. Only HOS_WIDE_MAX_PX's reading is
   here (hos_wide_max_env), the host's own environment cached. C and C++. */
#ifndef HOS_WIDE_SIZE_H
#define HOS_WIDE_SIZE_H

#include <stdint.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Whether a custom output size is one the host and the menu accept: at least 640 x 360, at most 7680 x 2160's pixels
   (a 32:9 monitor's native size, the 57-inch dual-4K picture; 5120 x 2880 and every smaller size still fit; 7680 x 4320
   does not), from 5:4 to 48:9. 1 or 0. */
int hos_output_size_valid(uint32_t w, uint32_t h);

/* The Output resolution when none is chosen (no output_res= setting, none for the run): the game's docked picture,
   2560 x 1440 (its display size at the full graphics scale: host/nn_applet.c hos_output_parse), or the main screen's
   own size (sw x sh, each side rounded down to 8) where that has fewer pixels (a Steam Deck's 1280 x 800, a 1080p
   monitor), so the game draws no more than the screen shows. That size keeps the screen's shape, on purpose: 2560 x
   1080 (21:9) starts at its own size, pixel for pixel, a picture of the monitor's shape. A screen not known (0 x 0), or
   of no size the game takes, gets 2560 x 1440 too. host/nn_applet.c at boot and the Insert menu's first start take it alike,
   so the run and the menu agree with no restart. */
void hos_output_default(uint32_t sw, uint32_t sh, uint32_t *w, uint32_t *h);

/* HOS_ASPECT's text as a shape of two whole numbers in lowest terms (*num / *den): "a:b" or "a/b" (21:9, 3440:1440),
   or a number (2.3889: its digits over their power of ten, as many as 32 bits hold). 1, or 0 for none (null, nothing written, 0, a negative),
   both then 0. */
int hos_wide_ratio_parse(const char *text, uint32_t *num, uint32_t *den);

/* The budget HOS_WIDE_MAX_PX's text sets, as the start and the Insert menu read it (wide_size max_switch): its pixels,
   from 1920 x 360's to 7680 x 2160's, or 0 for none (null, under 640 x 360's pixels, no number: 0x800000 too). */
double hos_wide_max_parse(const char *text);

/* The picture an output of ow x oh shows, worked out without the start's (hos_wide_out): its own shape when it has one
   (more than 1 % off 16:9), else the screen's (sw x sh, 0 x 0 not known) where the Aspect ratio follows it
   (ultrawide), widened or narrowed when that is more than 1 % off 16:9 and wider than tall (for a headset, the VR
   Headset row as the run started, of any shape: an eye's, down to 3:4); otherwise the output itself. At most HOS_WIDE_MAX_PX's pixels (max_switch_px, hos_wide_max_env's: 0 when not set) or 5120 x 2160's with the
   shape kept; an output already of that shape that the game accepts keeps its own pixels (7680 x 2160) unless
   HOS_WIDE_MAX_PX is set. */
void hos_wide_shown(unsigned ow, unsigned oh, int ultrawide, int headset, unsigned sw, unsigned sh, double max_switch_px,
                    unsigned *w, unsigned *h);

/* Whether the renderer is told the picture host/hos_main.c made (hos_wide_out, w x h; 0 x 0 none) rather than one worked out
   here from the Output resolution and the screen (hos_wide_shown): where an output is chosen, the picture made is that
   output's; a headset's picture (the VR Headset row as the run started) takes the eye's shape, which the screen here is
   not, whatever the Output resolution. */
static inline int hos_wide_reported(int chosen, int headset, unsigned w, unsigned h) {
    return w && h && (chosen || headset);
}

/* Whether a shape w x h (a screen's, HOS_ASPECT's) is one only a headset's picture takes: the VR Headset row on as the run
   started (headset) and narrower than 5:4, an eye's (square or taller too). Only there does the game's own size, none chosen,
   take the screen's shape (hos_main.c); a screen's, and a headset's on a wider monitor, keeps the game's 16:9 (the Insert
   menu's Output::eye, api services/output.rs). */
static inline int hos_wide_eye(int headset, unsigned w, unsigned h) {
    return headset && w && h && (uint64_t)w * 4 < (uint64_t)h * 5;
}

/* Whether the start's picture keeps the game's 16:9 though the run asks for a shape w x h (a screen's, HOS_ASPECT's;
   0 x 0 none): the game's own size (no Output resolution chosen) for a screen, whose frame a wider or narrower camera
   was only squeezed into (host/hos_main.c). Not with an output chosen (its picture is drawn at that shape), not at a
   headset's eye (hos_wide_eye), and not under the Handheld profile (handheld, as the run started): handheld takes the
   Aspect ratio as v4.1.0 did, its own frame (1536 x 864) with the cameras at the shape, which the presenter fits to it
   (hos_aspect_ratio). */
static inline int hos_wide_keeps_16_9(int chosen, int handheld, int headset, unsigned w, unsigned h) {
    return h && !chosen && !handheld && !hos_wide_eye(headset, w, h);
}

/* The shape the start's picture takes (host/hos_main.c): HOS_ASPECT's (aspect_set, its shape an x ad: 0 x 0 none, "0")
   whatever the Aspect ratio says; else the screen's (sw x sh) where the Aspect ratio follows it (ultrawide). *w x *h,
   whole (hos_wide_shown's screen, as the start's game_wide_picture takes it): 1 when there is one, else 0 (both 0). */
static inline int hos_wide_start_shape_of(int aspect_set, uint32_t an, uint32_t ad, int ultrawide, int sw, int sh,
                                          unsigned *w, unsigned *h) {
    uint32_t n = 0, d = 0;
    if (aspect_set) n = an, d = ad;
    else if (ultrawide && sw > 0 && sh > 0) n = (uint32_t)sw, d = (uint32_t)sh;
    *w = n, *h = d;
    return n && d;
}

/* The same from HOS_ASPECT's text (aspect; null not set). */
static inline int hos_wide_start_shape(const char *aspect, int ultrawide, int sw, int sh, unsigned *w, unsigned *h) {
    uint32_t n = 0, d = 0;
    if (aspect) hos_wide_ratio_parse(aspect, &n, &d);
    return hos_wide_start_shape_of(aspect != 0, n, d, ultrawide, sw, sh, w, h);
}

#ifdef __cplusplus
}
#endif

/* HOS_WIDE_MAX_PX's value (0 where it is not set), read once: a getenv takes the C runtime's lock and walks the whole
   environment, and the renderer may ask for the picture often. The environment is set before any thread reads it
   (game_host.c hos_switch_set). Each translation unit keeps its own; a thread that still sees -1 reads it again and
   stores the same value (relaxed atomics: no torn read). The budget it sets: the most pixels a widescreen picture
   takes, 5120 x 2160's when not set (the game's render targets come from a pool scaled with the picture's pixels:
   host/nn_applet.c hos_rt_pool_size; issue 1031), read as the start reads it (hos_wide_max_parse). */
static inline double hos_wide_max_env(void) {
    static double v = -1.0;
    double got;
    __atomic_load(&v, &got, __ATOMIC_RELAXED);
    if (got < 0.0) {
        const char *e = getenv("HOS_WIDE_MAX_PX");
        got = e ? hos_wide_max_parse(e) : 0.0;
        if (!(got > 0.0)) got = 0.0;
        __atomic_store(&v, &got, __ATOMIC_RELAXED);
    }
    return got;
}

/* HOS_ASPECT's shape (*num x *den, hos_wide_ratio_parse's), read once as hos_wide_max_env reads its own and kept as
   numbers, not the environment's text: the start's shape (hos_wide_start_shape_of), for the renderer's picture. 1 where
   HOS_ASPECT is set, else 0. A thread that still sees it unread reads it again and stores the same. */
static inline int hos_wide_aspect_env(uint32_t *num, uint32_t *den) {
    static uint64_t shape;
    static int state;   /* (0 not read yet, 1 not set, 2 set) */
    int s = __atomic_load_n(&state, __ATOMIC_ACQUIRE);
    if (s == 0) {
        const char *e = getenv("HOS_ASPECT");
        uint32_t n = 0, d = 0;
        if (e) hos_wide_ratio_parse(e, &n, &d);
        __atomic_store_n(&shape, (uint64_t)d << 32 | n, __ATOMIC_RELAXED);
        s = e ? 2 : 1;
        __atomic_store_n(&state, s, __ATOMIC_RELEASE);
    }
    const uint64_t v = __atomic_load_n(&shape, __ATOMIC_RELAXED);
    *num = (uint32_t)v, *den = (uint32_t)(v >> 32);
    return s == 2;
}

#endif
