/* The System page's controller guide (pause menu > System, "Basic Controls"), laid out from the controls at run time:
   which label rows go where, one bar and one line per group of labels, the frames round the controls, all in the guide
   textures' pixels (ControllerGuide_Pro_00, 1555x1511, BC4), then drawn and encoded for the game's own texture. Pure
   computation: no game, no host state (host/tests/prompts/guides.cpp compiles it alone). host/prompts.c feeds it the
   page and the face's parts (prompts/guides.bin, nx2/prompt_assets.py) and writes the results into the game's copy. */
#ifndef PROMPT_GUIDES_H
#define PROMPT_GUIDES_H

#include <stddef.h>
#include <stdint.h>

#define PG_PADS 21   /* HOS_PAD_*: south east west north back guide start lstick rstick lshoulder rshoulder up down left right
                        ltrigger rtrigger, then the back paddles: rpaddle1 lpaddle1 rpaddle2 lpaddle2 */
#define PG_ROWS 16   /* HOS_SW_*: a b x y ls rs l r zl zr plus minus left up right down */
#define PG_W 1555
#define PG_H 1511
#define PG_KEEP 8
#define PG_SEGS 128
#define PG_STRIPS 12
#define PG_PTS 25   /* the most points a line has */
#define PG_HOPS 32
#define PG_GUIDE_TEXTURES 5

/* a part of the face's picture, in guide pixels: round (a button, a stick: its centre and radius) or a point on the
   outline (r 0) a line comes to from above (a shoulder button: from 1) or from below (a back paddle, behind a grip:
   from 2) */
typedef struct {
    float x, y, r;
    uint8_t on, from;
} PgPart;

typedef struct {
    PgPart part[PG_PADS];
    int nkeep;
    float keep[PG_KEEP][4];   /* boxes the lines keep off (a touchpad, a screen), guide pixels */
} PgFace;

/* The face geometry produced by the Builder (HPGF v1). A rejected input leaves the caller's face untouched. */
int pg_read_face(const uint8_t *data, size_t size, PgFace *face);

/* a label strip pane of the page (P_Line*_01): its side, how many rows its texture is drawn for, its place as the game
   has it (label layout units: the rows' y, the middle of its rows) */
typedef struct {
    int8_t side, rows;
    float y;
} PgStripPane;

typedef struct {
    float x0, y0, x1, y1;   /* a filled box (a line's piece, a bar), guide pixels */
} PgBox;

typedef struct {
    float cx, cy, a, b;   /* a frame round controls: its middle, half width and half height; diamond: a = b, its corners */
    uint8_t diamond;
} PgFrame;

typedef struct {
    float row_y[PG_ROWS];           /* each label row's y (label layout units, up: the game's own numbers), hidden rows as given */
    int8_t row_side[PG_ROWS];       /* each row's label side (0 left, 1 right, -1 hidden): a label may take a slot on the other side */
    float strip_y[PG_STRIPS], strip_h[PG_STRIPS];   /* each strip pane: y and height (layout units); h 0: not used (hidden) */
    int nbox;
    PgBox box[PG_SEGS];             /* bars and line pieces */
    int ndot;
    float dot[PG_ROWS][2];          /* a line's end on a single control */
    int nframe;
    PgFrame frame[4];
    /* the label rows (HOS_SW bits) each bar or piece, dot, frame and jump is drawn for: pg_draw_rows draws some of them (the
       game shows each guide texture with its rows) */
    int box_rows[PG_SEGS], dot_rows[PG_ROWS], frame_rows[4], hop_rows[PG_HOPS];
    int nline;
    float line[PG_ROWS][PG_PTS][2]; /* each line's points (for the checks): line_n[i] of them */
    int line_n[PG_ROWS];
    int line_cluster_rows[PG_ROWS]; /* (the rows of the line's label group, as a mask of HOS_SW bits) */
    int conflicts;                  /* lines that cross, overlap or run through a control: 0 when the page is clean */
    int nhop;                       /* the last resort, when no clean page was found: a level piece jumping an upright one */
    float hop[PG_HOPS][2];          /* (where, guide pixels: the level piece has a gap there and an arc over it) */
    int as_game;                    /* 1: the rows are where the game puts them (its own grouping and order) */
} PgLayout;

/* A startup plan in logical action order. The layout mod uses each action's own native pane for its text. */
typedef struct {
    float row_y[PG_ROWS];
    float strip_y[PG_STRIPS], strip_h[PG_STRIPS];
    int8_t row_side[PG_ROWS];
} PgStartupPlacement;

/* Solve and draw into the caller's five fresh buffers. No game data is written by the solver. */
int pg_prepare_startup(const uint8_t *geometry, size_t size, const int *bind, PgStartupPlacement *result,
                       uint8_t *const textures[PG_GUIDE_TEXTURES], const size_t lengths[PG_GUIDE_TEXTURES],
                       const int gobs[PG_GUIDE_TEXTURES]);

/* the page as the game lays it out: each row's side (0 left, 1 right, -1 not shown), its y and whether a second line
   (Dash, Reset Camera) hangs under it; and the strips */
extern const int8_t pg_row_side[PG_ROWS];
extern const float pg_row_y[PG_ROWS];
extern const uint8_t pg_row_sub[PG_ROWS];
extern const PgStripPane pg_strips[PG_STRIPS];
extern const int pg_nstrips;

/* label layout units to guide pixels (rows: y up there, down here) */
float pg_guide_y(float label_y);

/* where lines may go, guide pixels: what of the guide texture shows (the page's capture pane, N_CapGuide_00: layout y
   -550..550) less the title (A_Title_00: to layout y 466) and a margin. The host may give its own, from the panes and
   the screen as they are (another aspect may show more or less) */
typedef struct {
    float left, top, right, bottom;
} PgArea;
#define PG_AREA_LEFT 0.0f
#define PG_AREA_TOP 316.0f      /* (the title's foot, guide y 309, and a margin) */
#define PG_AREA_RIGHT 1555.0f
#define PG_AREA_BOTTOM 1430.0f  /* (the capture's foot, guide y 1437, and a margin) */
extern const PgArea pg_area_default;

/* lay the page out for these controls: bind[HOS_SW] is the pad input bound (-1 none; LS's and RS's not used: Move and
   Rotate Camera are the sticks); area NULL: pg_area_default; 0 when the face has no parts */
int pg_solve(const PgFace *face, const int *bind, const PgArea *area, PgLayout *out);

/* draw the layout (white on black, the game's guide look) into img (PG_W x PG_H, one byte a pixel); pg_draw_rows: only
   what is drawn for any of these rows (HOS_SW bits) */
void pg_draw(const PgLayout *l, uint8_t *img);
void pg_draw_rows(const PgLayout *l, uint8_t *img, int rows);

/* img (w x h, one byte a pixel) as BC4 blocks laid out block-linear as a Switch 2 texture of that size (gobs: its block
   height in GOBs); returns the bytes written (out must hold pg_bc4_size) */
size_t pg_bc4_size(int w, int h, int gobs);
size_t pg_bc4(const uint8_t *img, int w, int h, int gobs, uint8_t *out);

#endif
