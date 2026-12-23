/* (longshot) UI's renderer contract: the draw list the game side's UI thread makes each present
   (game/crates/ui/src/draw.rs, whose types these twin field for field), the input the renderer hands it and what it asks back
   (game/crates/ui/src/input.rs). The contract, for this renderer and any other: docs/dev/reference/ui-draw-list.md.
   game/game.h's game_ui_present gives a frame; the renderer's is gpu/vk/vk_ui.cpp. Plain C: game.h includes it.

   Coordinates are the target's pixels, from its top-left. Colours are linear light (Rec. 709 primaries), premultiplied by
   alpha, 1.0 the paper white: the renderer encodes them for its target. MKW_UI_VERSION changes with any struct here, and MKWVK_API_VERSION (vk_api.h)
   with a change to MkwUiInput or MkwUiOutput: ui_present takes and fills them before a frame's version is read. */
#ifndef LONGSHOT_UI_DRAW_H
#define LONGSHOT_UI_DRAW_H

#include <stddef.h>
#include <stdint.h>

#define MKW_UI_VERSION 20u

/* a quad's kind */
#define MKW_UI_QUAD_SHAPE 0u    /* a rounded rect: its fill, and its border inside its edge (a width a side) */
#define MKW_UI_QUAD_SHADOW 1u   /* a rounded rect's shadow: its fill blurred by a Gaussian of sigma blur (an erf) */
#define MKW_UI_QUAD_MASK 2u     /* a glyph: the texture's red (an R8 page's coverage) times color */
#define MKW_UI_QUAD_IMAGE 3u    /* a picture: the texture's RGBA (premultiplied) times color, cut to the radii */
#define MKW_UI_QUAD_GRADIENT 4u /* a radial gradient, dithered: border_color at its centre to color a radius away */
/* a batch's kind */
#define MKW_UI_BATCH_QUADS 0u   /* count quads from first, instanced */
#define MKW_UI_BATCH_MESH 1u    /* count indices from first: triangles of MkwUiVertex */
/* a batch's texture: 0 none, a page's id with this bit, else an image's id */
#define MKW_UI_PAGE_BIT 0x80000000u
/* a page's format */
#define MKW_UI_FORMAT_R8 1u     /* coverage, a byte a texel */
#define MKW_UI_FORMAT_RGBA8 2u  /* premultiplied RGBA, sRGB-encoded bytes, sampled as linear */

/* the input's actions, pressed (or repeated, as the Insert menu repeats them) this present */
#define MKW_UI_NAV_UP 1u
#define MKW_UI_NAV_DOWN 2u
#define MKW_UI_NAV_LEFT 4u
#define MKW_UI_NAV_RIGHT 8u
#define MKW_UI_NAV_CONFIRM 16u
#define MKW_UI_NAV_BACK 32u
#define MKW_UI_NAV_TAB_PREV 64u
#define MKW_UI_NAV_TAB_NEXT 128u
#define MKW_UI_NAV_RESET 256u
#define MKW_UI_NAV_COMPACT 512u      /* Right Shift, the pad's Y: the Insert menu compact or full */
/* the input's switches */
#define MKW_UI_IN_MENU_OPEN 1u   /* the Insert menu is open: it has every input */
#define MKW_UI_IN_POINTER_IN 2u  /* the pointer is over the window's client area */
#define MKW_UI_IN_PAD 4u         /* the last input was the controller's */
#define MKW_UI_IN_SHIFT 8u
#define MKW_UI_IN_CTRL 16u
#define MKW_UI_IN_HOSTED 64u     /* the input is the hosted page's (host_*): the Insert menu's, given to it */
#define MKW_UI_IN_TAKEN 128u     /* taken holds the serial of the last frame whose texture changes the renderer took */
#define MKW_UI_IN_POPOUTS 256u   /* the host can pop a window out into a system window of its own: each window's title bar
                                    has a pop-out box (MkwUiOutput.popouts, MkwUiInput.popouts) */
#define MKW_UI_IN_POINTER_STILL 1024u   /* the mouse did not move: a new pointer place is the window's (moved, resized) */
#define MKW_UI_IN_WHEEL_AT 512u  /* (version 16) wheel_at is where the wheel turned (else at the pointer) */
/* a root group's kind */
#define MKW_UI_ROOT_SCREEN 0u    /* over the picture: a HUD root, a window */
#define MKW_UI_ROOT_WORLD 1u     /* a World root: placed at its point on the picture, scaled about it, faded; or in the scene */
#define MKW_UI_ROOT_HOSTED 2u    /* the page the renderer hosts: drawn by the host where it asked (host_rect) */
#define MKW_UI_ROOT_HOSTED_BAR 3u /* the hosted page's top Tabs' titles, drawn by the host in its banner (bar_rect) */
#define MKW_UI_ROOT_OVER_HOSTED 4u /* an engine screen the host draws over its hosted page (the menu's prompts) */
#define MKW_UI_ROOT_POPOUT 5u    /* a window popped out: drawn into its own system window (its pixels, its top-left at
                                    0, 0), never over the picture */
#define MKW_UI_ROOT_PAUSE 6u     /* a mod's pause body, clipped to the template and drawn only while the native menu hosts it */
#define MKW_UI_ROOT_PAUSE_FOOTER 7u /* shared pause action row */
#define MKW_UI_ROOT_PAUSE_HEADER 8u /* the native pause header's overflow caption */
#define MKW_UI_ROOT_PAUSE_BACK 9u   /* fill beneath the native Back label, in rect */
/* a World root's occlusion */
#define MKW_UI_OCCLUDE_NONE 0u
#define MKW_UI_OCCLUDE_HIDE 1u
#define MKW_UI_OCCLUDE_FADE 2u
#define MKW_UI_OCCLUDE_DEPTH 3u
/* what the UI asks back */
#define MKW_UI_OUT_FOCUS 1u          /* a UI window has the focus: its keys, controller and typed text */
#define MKW_UI_OUT_TEXT 2u           /* a text field is typed into: the window's text input on, ime_rect where */
#define MKW_UI_OUT_PASS_INPUT 4u     /* the focused window leaves the game its keys and controller (passInput) */
#define MKW_UI_OUT_POINTER_OVER 8u   /* the pointer is over a UI window: a click there is the UI's */
#define MKW_UI_OUT_ANIMATING 16u     /* something animates: tick again next present */
#define MKW_UI_OUT_COPY 32u          /* a field's selection copied or cut: copy goes on the system's clipboard (once) */
#define MKW_UI_OUT_BACK 64u          /* the hosted page did not take Back: the host goes back (the menu closes; once) */
#define MKW_UI_OUT_CLOSE 128u        /* a hosted page's "@close" control was pressed: the host closes (once) */
#define MKW_UI_OUT_POINTER 256u      /* the last input was the pointer, not the keys or the pad: the pointer's look */
#define MKW_UI_OUT_PAD 512u          /* the last input was the controller: the controller's look (the menu's controller bar) */
#define MKW_UI_OUT_DROPDOWN 1024u    /* a Choice is open as a dropdown: Up/Down move, Confirm picks, Back closes */
#define MKW_UI_OUT_LISTENS 2048u     /* a Keybind listens: every key is sent, the modifiers and Caps Lock too */
#define MKW_UI_OUT_LISTENS_PAD 4096u /* with LISTENS: it is a pad Keybind, which takes the controller's buttons (the game's
                                        read of them, not the renderer's: longshot-game menu_input.rs) and no key but
                                        Esc and Delete; the controller's moves are none meanwhile */
#define MKW_UI_OUT_LEAVES_PAD 8192u  /* with FOCUS: the focused window is popped out: the keys and the text are its, the
                                        controller stays the game's (but while a pad's Keybind listens in it) */
/* the cursor's shape the UI asks for (MkwUiOutput.cursor; input.rs's cursor): what a click under the pointer does */
#define MKW_UI_CURSOR_DEFAULT 0u      /* the arrow: nothing to click, the keys' or the pad's mode, a disabled control */
#define MKW_UI_CURSOR_POINTER 1u      /* a hand: a click works (a button, a checkbox, a choice, a slider, a tab...) */
#define MKW_UI_CURSOR_TEXT 2u         /* an I-beam: a text field */
#define MKW_UI_CURSOR_NOT_ALLOWED 3u
#define MKW_UI_CURSOR_EW_RESIZE 4u    /* a slider dragged, a Compare's divider */
#define MKW_UI_CURSOR_NS_RESIZE 5u
#define MKW_UI_CURSOR_NWSE_RESIZE 6u  /* a window's grip */
#define MKW_UI_CURSOR_MOVE 7u         /* a window dragged */
#define MKW_UI_CURSOR_CROSSHAIR 8u
#define MKW_UI_CURSOR_NONE 9u         /* none: the pointer hidden (over the pause map while its own cursor is on) */
/* the mouse's buttons */
#define MKW_UI_BUTTON_LEFT 1u
#define MKW_UI_BUTTON_RIGHT 2u
#define MKW_UI_BUTTON_MIDDLE 4u
#define MKW_UI_BUTTON_X1 8u       /* the side buttons: Mouse 4 */
#define MKW_UI_BUTTON_X2 16u      /* Mouse 5 */
#define MKW_UI_BUTTONS 31u        /* every one of them */

/* One quad (112 bytes) */
typedef struct MkwUiQuad {
    float rect[4];           /* left, top, right, bottom; a shadow's is the shape's (drawn grown by 3 sigma) */
    float uv[4];             /* u0, v0, u1, v1 of the texture over the box (MASK, IMAGE); a GRADIENT's centre x, y
                                and radius across, down, in pixels; a SHADOW's box, cut out of it (all 0: none) */
    float color[4];          /* the fill (SHAPE, SHADOW), a GRADIENT's outer colour, or what the texture is multiplied
                                by (MASK, IMAGE) */
    float border_color[4];   /* SHAPE; a GRADIENT's centre colour */
    float radii[4];          /* top-left, top-right, bottom-right, bottom-left */
    float border[4];         /* SHAPE's inset widths, or MASK/IMAGE's optional fade: opaque X [0], transparent X [2] */
    float blur;              /* sigma (SHADOW) */
    uint32_t kind;           /* MKW_UI_QUAD_* */
    uint32_t clip;           /* an index into the clips, 0 the whole target */
    uint32_t pad;
} MkwUiQuad;

/* One mesh vertex (24 bytes) */
typedef struct MkwUiVertex {
    float pos[2];
    float color[4];   /* linear, premultiplied; a fringe's outer vertices at 0 */
} MkwUiVertex;

/* A clip (48 bytes): a pixel shows inside rect (a scissor) and inside the rounded rect round with radii */
typedef struct MkwUiClip {
    float rect[4];
    float round[4];
    float radii[4];
} MkwUiClip;

/* One batch, drawn in order each over the last */
typedef struct MkwUiBatch {
    uint32_t kind;      /* MKW_UI_BATCH_* */
    uint32_t texture;   /* 0, MKW_UI_PAGE_BIT | a page's id, or an image's id */
    uint32_t first;     /* its first quad, or index */
    uint32_t count;
    uint32_t clip;      /* a mesh's clip (a quad has its own) */
} MkwUiBatch;

/* An atlas page live, and what of it changed since the last frame taken (48 bytes) */
typedef struct MkwUiPage {
    uint32_t id;
    uint32_t format;          /* MKW_UI_FORMAT_* */
    uint32_t width, height;
    uint32_t dirty[4];        /* x, y, width, height (width 0: nothing changed) */
    const uint8_t *pixels;    /* the dirty rect's texels, tightly packed, rows top first; NULL with no dirty rect */
    uint32_t fresh;           /* 1: new since the last frame taken (make its texture) */
    uint32_t pad;
} MkwUiPage;

/* An image live (24 bytes) */
typedef struct MkwUiImage {
    uint32_t id;              /* never 0, never with MKW_UI_PAGE_BIT, never used again in a run */
    uint32_t width, height;
    uint32_t fresh;           /* 1: new since the last frame taken (upload rgba) */
    const uint8_t *rgba;      /* width * height * 4 bytes, premultiplied, sRGB-encoded (fresh only, else NULL) */
} MkwUiImage;

/* One root's batches (and its slots' fillers'), and how they are placed (88 bytes) */
typedef struct MkwUiRoot {
    uint32_t first, count;    /* its batches */
    uint32_t kind;            /* MKW_UI_ROOT_* */
    uint32_t occlude;         /* a World root's MKW_UI_OCCLUDE_* */
    uint64_t key;             /* its mod's serial << 32 | its root's id: the same root from frame to frame */
    float anchor[2];          /* a World root's point as the UI placed it, pixels: its batches are drawn about it */
    float frac[2];            /* its point on the game's picture, 0 to 1: where the renderer moves anchor to */
    float rect[4];            /* its painted box, pixels */
    float point[3];           /* a World root's point in the world, metres */
    float metres;             /* its height in the world (0: its own size on the screen) */
    float scale;              /* its batches scaled by this about anchor (1: as they are) */
    float alpha;              /* its fade, 0 to 1 */
    float depth;              /* metres along the view */
    uint32_t pad;
} MkwUiRoot;

/* One frame (152 bytes): the renderer's from game_ui_present until its next call */
typedef struct MkwUiFrame {
    uint32_t version;         /* MKW_UI_VERSION */
    uint32_t width, height;   /* the target it was laid out for */
    uint32_t same;            /* 1: the lists are the last frame taken's (draw what was uploaded for them again) */
    uint64_t serial;          /* changes with every new list */
    const MkwUiQuad *quads;
    const MkwUiVertex *vertices;
    const uint32_t *indices;
    const MkwUiClip *clips;  /* clip 0 the whole target */
    const MkwUiBatch *batches;
    const MkwUiPage *pages;
    const uint32_t *dropped_pages;    /* let go since the last frame taken: destroyed once no present in flight samples them */
    const MkwUiImage *images;
    const uint32_t *dropped_images;
    uint32_t nquads, nvertices, nindices, nclips, nbatches, npages, ndropped_pages, nimages, ndropped_images;
    uint32_t nroots;
    const MkwUiRoot *roots;  /* every batch in one root group, in order */
    uint64_t pause_display;   /* (version 17) visit owning the pause body and footer, zero if absent or stale */
} MkwUiFrame;

/* One present's input (160 bytes on 64-bit). (version 14: a pop-out's navigation repeats are separate; version 18: a
   pop-out's size as the player resized it, MkwUiPopoutIn.size) */
typedef struct MkwUiInput {
    uint32_t version;         /* MKW_UI_VERSION */
    uint32_t flags;           /* MKW_UI_IN_* */
    float pointer[2];         /* the target's pixels */
    uint32_t buttons;         /* MKW_UI_BUTTON_* held */
    uint32_t pressed;         /* pressed since the last present */
    uint32_t released;        /* let go since the last present */
    uint32_t nav;             /* MKW_UI_NAV_* */
    float wheel[2];           /* lines, y up positive */
    float dt;                 /* seconds since the last present */
    uint32_t glyphs;          /* low byte: family; nibbles at 8, 12, 16: one-based Confirm, Back, Compact */
    const uint16_t *keys;     /* Windows key codes pressed this present */
    const uint8_t *text;      /* typed UTF-8, ntext bytes, not NUL-terminated */
    const uint8_t *compose;   /* the IME's composition, UTF-8 (ncompose 0: none) */
    uint32_t nkeys, ntext, ncompose;
    int32_t compose_caret;    /* bytes into compose, -1 its end */
    uint64_t taken;           /* MKW_UI_IN_TAKEN: the serial of the last frame whose texture changes were taken; until
                                 then a frame's changes are handed over again (carried into newer frames), never dropped */
    int64_t now_ns;           /* (version 9) this present on the host's clock (hos_now_ns: longshot/time's now()), 0 none */
    const struct MkwUiPopoutIn *popouts;   /* (version 12) the windows the host shows popped out, npopouts of them */
    uint32_t npopouts, nrepeat_keys;
    uint64_t pointer_in;      /* the popped-out window the pointer is in (its key; 0 the game's picture): pointer is in
                                 its pixels then */
    uint64_t focus_in;        /* the popped-out window with the system's focus (its key; 0 none): the keys are its */
    const uint16_t *repeat_keys; /* the focused pop-out's navigation repeats, Windows key codes */
    float wheel_at[2];        /* (version 16) MKW_UI_IN_WHEEL_AT: where the wheel turned, the target's pixels: what it
                                 scrolls, wherever the pointer went since */
    uint64_t serial;          /* (version 16) this present's number, rising: MkwUiOutput.seen says the last one ticked */
} MkwUiInput;

/* A window the host shows popped out (32 bytes; 16 before version 18) */
typedef struct MkwUiPopoutIn {
    uint64_t key;             /* its root's (MkwUiRoot.key, MkwUiPopoutAsk.key) */
    float scale;              /* its system window's pixels per virtual px (its monitor's scale; 1 at 96 dpi) */
    uint32_t close;           /* 1: the player closed the system window (it goes back in the picture) */
    float size[2];            /* (version 18) the system window's size as the player last resized it (the desktop's edge
                                 or Alt+drag), virtual px; 0, 0 while the player has not: the UI lays the window out at it
                                 and asks it back (MkwUiPopoutAsk.size), so the host keeps that size */
    uint32_t size_gen;        /* (version 18) that size's number: one more for every size the player gives it (the same
                                 size given again counts), 0 none yet; the UI's ask says the one it answers */
} MkwUiPopoutIn;

/* A window the player popped out, as the UI wants it shown, every present while it is (56 bytes; 48 before version 18) */
typedef struct MkwUiPopoutAsk {
    uint64_t key;             /* its root's: its group is MKW_UI_ROOT_POPOUT once the host shows it */
    float size[2];            /* virtual px: the system window's pixels are these times its scale */
    float drag[4];            /* its title bar but for its boxes, virtual px: a press there moves the system window */
    const uint8_t *title;     /* the system window's title, UTF-8, ntitle bytes (lives until the next present) */
    uint32_t ntitle;
    uint32_t flags;           /* (version 15) MKW_UI_POPOUT_*: how the host shows it (a change applies to the one open) */
    uint32_t size_gen;        /* (version 18) the player's resize this size answers (the newest MkwUiPopoutIn.size_gen the
                                 UI had): the host sizes the window to an ask answering an older one never, as stale */
} MkwUiPopoutAsk;
#define MKW_UI_POPOUT_ON_TOP 1u   /* its mod's popOutOnTop: the system window asked to stay above ordinary windows
                                     (Windows: topmost; SDL: always on top); with a full-screen game, the system decides */

/* What the UI asks of the renderer, as of the last tick done (72 bytes). Its texts are UTF-8, not NUL-terminated, and live
   until the next game_ui_present */
typedef struct MkwUiOutput {
    uint32_t flags;           /* MKW_UI_OUT_* */
    uint32_t ncopy;
    float ime_rect[4];        /* the caret's box while typing: left, top, right, bottom */
    const uint8_t *copy;      /* MKW_UI_OUT_COPY: the text for the clipboard (else NULL) */
    const uint8_t *label;     /* the focused control's name (its label; NULL none): a host's help box's title */
    const uint8_t *help;      /* the focused control's help (NULL none) */
    uint32_t nlabel, nhelp;
    const uint8_t *focus;     /* the focused control's name for a host's status: its label, else a Tabs' shown title, else
                                 its focusKey (NULL none): the control bridge's overlays.focus */
    uint32_t nfocus;
    uint32_t cursor;          /* MKW_UI_CURSOR_*: the system cursor's shape for what is under the pointer */
    const MkwUiPopoutAsk *popouts;   /* (version 12) the windows popped out that are mounted: the host shows each in a
                                        system window of its own (opened, closed when no longer asked, sized as asked) */
    uint32_t npopouts, nhits;
    const float *hits;        /* (version 16) where a click in the game's picture is the UI's, as drawn: nhits rectangles of
                                 4 floats (left, top, right, bottom, pixels): the windows open there and an open dropdown's
                                 options (MkwVkHost.ui_hits) */
    uint64_t seen;            /* (version 16) the serial of the newest input this output answers (MkwUiInput.serial) */
    uint8_t moves[4];         /* (version 20) the keys at a US keyboard's W, A, S and D places on the Keyboard layout's
                                 keyboard (0: that letter): the hosted page's moves, the held ones the renderer repeats */
} MkwUiOutput;

/* the Rust twins' layout (game/crates/ui/src/draw.rs and input.rs test the same numbers) */
#if UINTPTR_MAX == 0xFFFFFFFFFFFFFFFFu
#ifdef __cplusplus
#define MKW_UI_ASSERT static_assert
#else
#define MKW_UI_ASSERT _Static_assert
#endif
MKW_UI_ASSERT(sizeof(MkwUiQuad) == 112 && offsetof(MkwUiQuad, radii) == 64 && offsetof(MkwUiQuad, border) == 80 &&
               offsetof(MkwUiQuad, kind) == 100 && offsetof(MkwUiQuad, clip) == 104, "MkwUiQuad: draw.rs's Quad");
MKW_UI_ASSERT(sizeof(MkwUiVertex) == 24 && sizeof(MkwUiClip) == 48 && sizeof(MkwUiBatch) == 20,
               "MkwUiVertex, MkwUiClip, MkwUiBatch: draw.rs's");
MKW_UI_ASSERT(sizeof(MkwUiPage) == 48 && offsetof(MkwUiPage, pixels) == 32 && offsetof(MkwUiPage, fresh) == 40,
               "MkwUiPage: draw.rs's Page");
MKW_UI_ASSERT(sizeof(MkwUiImage) == 24 && offsetof(MkwUiImage, rgba) == 16, "MkwUiImage: draw.rs's Image");
MKW_UI_ASSERT(sizeof(MkwUiFrame) == 152 && offsetof(MkwUiFrame, quads) == 24 && offsetof(MkwUiFrame, dropped_images) == 88 &&
               offsetof(MkwUiFrame, nquads) == 96 && offsetof(MkwUiFrame, roots) == 136 &&
               offsetof(MkwUiFrame, pause_display) == 144, "MkwUiFrame: draw.rs's FrameC");
MKW_UI_ASSERT(sizeof(MkwUiRoot) == 88 && offsetof(MkwUiRoot, key) == 16 && offsetof(MkwUiRoot, pad) == 84,
               "MkwUiRoot: draw.rs's RootGroup");
MKW_UI_ASSERT(sizeof(MkwUiInput) == 160 && offsetof(MkwUiInput, repeat_keys) == 136 && offsetof(MkwUiInput, wheel_at) == 144 &&
               offsetof(MkwUiInput, serial) == 152 && offsetof(MkwUiInput, keys) == 48 && offsetof(MkwUiInput, nkeys) == 72 &&
               offsetof(MkwUiInput, compose_caret) == 84 && offsetof(MkwUiInput, taken) == 88 && offsetof(MkwUiInput, now_ns) == 96 &&
               offsetof(MkwUiInput, popouts) == 104 && offsetof(MkwUiInput, pointer_in) == 120 && offsetof(MkwUiInput, focus_in) == 128 &&
               offsetof(MkwUiInput, nrepeat_keys) == 116 && offsetof(MkwUiInput, repeat_keys) == 136 &&
               sizeof(MkwUiPopoutIn) == 32 && offsetof(MkwUiPopoutIn, size) == 16 && offsetof(MkwUiPopoutIn, size_gen) == 24 &&
               sizeof(MkwUiPopoutAsk) == 56 && offsetof(MkwUiPopoutAsk, title) == 32 && offsetof(MkwUiPopoutAsk, flags) == 44 &&
               offsetof(MkwUiPopoutAsk, size_gen) == 48,
               "MkwUiInput: input.rs's InputC");
MKW_UI_ASSERT(sizeof(MkwUiOutput) == 112 && offsetof(MkwUiOutput, seen) == 96 && offsetof(MkwUiOutput, popouts) == 72 && offsetof(MkwUiOutput, hits) == 88 && offsetof(MkwUiOutput, ime_rect) == 8 && offsetof(MkwUiOutput, copy) == 24 &&
               offsetof(MkwUiOutput, nlabel) == 48 && offsetof(MkwUiOutput, focus) == 56 &&
               offsetof(MkwUiOutput, cursor) == 68 && offsetof(MkwUiOutput, moves) == 104, "MkwUiOutput: input.rs's OutputC");
#undef MKW_UI_ASSERT
#endif

#endif
