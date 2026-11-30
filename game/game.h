/* What the game gives the host and the renderer: the one header of game/ that host/ and gpu/ include (with
   game/options.h, the game's option ids). The other side of the line is host/game_host.h, what the host gives the game;
   tests/test_game_boundary.py checks both, and game/README.md says what belongs on which side.

   Each hook is a plain C function, called where the host called the game's code before it moved to game/. Names that
   said the game's title are generic here (game_*), so the host and the renderer name no symbol after it; the
   game's other hooks keep the hos_ names they had (hos_cheats_frame, hos_mod_info, hos_sprint_input, ...). A table of
   function pointers is only where the host keeps one already (the control bridge's HosControlGame, host/control.h).
   C and C++.

   The functions are the game side's Rust (game/crates/longshot-game, in liblongshot_rs.a: game/DESIGN.md). */
#ifndef LONGSHOT_GAME_GAME_H
#define LONGSHOT_GAME_GAME_H

#include <stddef.h>
#include <stdint.h>
#include "options.h"   /* (the game's option ids) */

#ifdef __cplusplus
extern "C" {
#endif
#include "phases.h"    /* (GamePhase, game_phase_run: the points of the game's frame where host code runs; game/crates/game-sites) */
#include "settings_abi.h"   /* (LsSettings: the game's settings as the native sides read them, generated; #2434) */
#include "settings_caps.h"  /* (LsCapabilities, LsRendererStatus: what the renderer alone knows; #2434) */

struct HosControlGameWatch;   /* (host/control.h) */

/* ---- the start (host/hos_main.c) */
/* The game side made: the core's engine callbacks installed on their sites, the host's parts worked out, the mods found
   (the loader's scan: the profile's mods and profile.json, the system mods, the Mods tab's rows) and their RomFS files published,
   and the mod runtime's step added to the acquire phase (the runtime itself is made at its first run, on the game's main
   thread, and starts the mods). Once, on the host's main thread, after the RomFS index is read and before the guest's
   first instruction. 1, or 0 when it was made before (a second call does nothing) */
int game_init(void);
void game_shutdown(void);                   /* (host/hos_relaunch.c) the host is quitting: the mods' stores written. Any thread */
/* The host's sandbox confines the game (1) or not (0): a player's script mod starts only in a confined game, or with
   HOS_SANDBOX=0. Any thread, before or after game_init; not confined until it is called */
void game_set_confined(int on);
/* why a player's script mod is held, as the host's sandbox says it (host/sandbox.h hos_sandbox_held_why: what was not
   confined, and what lets it: a sysctl, an AppArmor profile, a newer kernel), for the Mods tab and the log; "" or NULL
   when one may start. Copied; any thread, before or after game_init */
void game_set_held_why(const char *why);
/* the sandbox off or partial, in words (host/sandbox.h hos_sandbox_note: turned off, not confined and why, or files on a
   drive with no permissions left unprotected), for the Mods tab's first line; "" or NULL when it confined the game
   whole. Copied; any thread */
void game_set_sandbox_note(const char *note);
void hos_game_layout(void);                 /* the game folder's cache/ and logs/, before anything writes there */
void hos_game_layout_log(void);             /* what it moved or made, once the log is open */
/* `longshot --version [--json]` and `longshot --help`: the host's main calls it first, with its own argc and argv
   (UTF-8), before anything of the game starts. The command's exit code, or -1 when the command line is not the tools'
   (the game starts). `longshot mod` says the mod tools are the builder's (`Longshot.exe mod`) and exits 2 */
int game_mod_tool(int argc, char **argv);
/* The start's own arguments, after game_mod_tool returned -1 and before the options file, the sandbox and the mods are
   looked at (the mods are the profile's, LONGSHOT_PROFILE, read by the loader itself: docs/dev/reference/profiles.md):
   --mod-tests <folder> (else HOS_MOD_TESTS) sets the switches the rest of the start follows for the game's test mode
   (HOS_MOD_TESTS made whole, LONGSHOT_DEV_MODS the mods tested; the results' folder made and emptied), and --mod-dev
   dev mode. -1: the game starts; else the run did not start (a path
   too long: said on stderr) and this is the exit code. The host's main thread, before any other thread */
int game_start_args(int argc, char **argv);

/* ---- the picture (host/hos_main.c, at the start) */
typedef struct GameWidePicture {
    uint32_t out_w, out_h;       /* the picture the game draws (2560 x 1440 at 16:9) */
    uint32_t scene_w, scene_h;   /* the scene its upscaler takes in: 3/4 of the picture, as shipped */
    float ratio;                 /* the picture's ratio: what the 16:9 cameras take */
    float squeeze;               /* the middle 16:9's share of the width (1 on a narrower screen) */
    float margin;                /* what is left each side of it, a share of the width */
} GameWidePicture;
/* The picture for a screen of ratio want (0: none known) at the Output resolution output_w x output_h (an output of a
   shape of its own asks for that shape): 1 with *out filled, and the widescreen system mod's sites given it; 0 for 16:9
   (within 1%), the game's own picture. Once, before the game makes its render targets; the log line is the game side's */
int game_wide_picture(double want, uint32_t output_w, uint32_t output_h, GameWidePicture *out);

/* ---- the frame */
/* game_phase_run (phases.h, host/nn_vi.c at the window acquire): a frame phase's callbacks (the mod runtime's at order 50) */
/* Ultrawide's menu sides at a present, as the widescreen system mod decides them, with the scene mod's world */
typedef struct GameWideSides {
    float x0;        /* the middle 16:9's left edge, a share of the width (its right edge 1 - x0); 0 with no sides */
    int32_t side;    /* 0 no sides, 1 out of focus, 2 black */
    int32_t possible;/* 1 when the sides may show: the renderer keeps its scale pass ready */
    int32_t world;   /* 1 when the frame drew the game's 3D world, in the last presents: the scene mod's (the output effects' worldDrawn) */
} GameWideSides;
/* (host/rx_backend.c, each present) the HUD's layout for the picture's shape, and the menu sides in *out (none and the
   world drawn while the mod is off) */
void hos_wide_ui_tick(GameWideSides *out);
/* The game presented a frame at now_ns on the host's clock, the host pacing at cap frames a second (after its own
   fps_refresh): realtime_step's game part (the Camera and Game speed rows read, the limiter, the engine's rate, the
   frame's seconds). The present's thread */
void game_presented(int64_t now_ns, uint32_t cap);
float game_camera_scale(void);              /* (host/nn_vi.c) the camera's turn speed scale this frame: 1 the game's own */
/* (host/hos_thread.c, each GetSystemTick) the clock was read by the guest code returning to lr, with x19 as it left it:
   the game side finds its graphics module there (its frame-end clock read), for the real-time step. Any game thread */
void game_clock_read(uint64_t lr, uint64_t x19);
/* (host/hos_thread.c, once) the one lr game_clock_read looks for: the host compares inline and calls it only there, so a
   GetSystemTick elsewhere makes no call into the game side */
uint64_t game_clock_read_lr(void);
/* (host/nn_vi.c fps_refresh) when a movie player last updated, on the host's clock (ns; 0 none yet): a movie plays for a
   quarter second after it, and the host paces it. Any thread */
int64_t game_movie_seen_ns(void);

/* ---- input (host/nn_hid.c) */
extern volatile int game_live_action;       /* (test runs) the live input file's "!cheat <action>", taken at the next frame */
int game_flight_shortcut_ready(void);       /* Flight's shortcut may toggle: Link seen and no event */
void hos_gameplay_hud_toggle(void);         /* the HUD shown or hidden (the widescreen system mod) */
/* Sprint (the sprint-walk system mod): the buttons the game gets, with Sprint's dash held, toggled or let go; blocked
   is SPRINT_BLOCKED 1, SPRINT_AWAY 2, SPRINT_PAUSE 4 */
uint64_t hos_sprint_input(uint64_t buttons, int on, int down, int l3, int toggle, int reset, int blocked);
/* Walk (the sprint-walk system mod): one read of the Walk key (down: the key now; readable 0 while the keys are not the
   game's): whether Link walks now. And the movement keys' left stick for x and y (-1, 0 or 1), at the Walk speed row's
   share of the way while he walks, else at its edge */
int game_walk_read(int down, int readable);
void game_walk_stick(int x, int y, int walking, int32_t out[2]);
/* The ocarina's note wait, for the note controls: 0 none, 1 for the note buttons (the note controls play the notes), 2
   another way (the game's own). game_note_wait_poll is the controller read's (once a read): a button wait nobody ticked
   for half a second is over there, and a change is logged. game_note_kind: the last wait's input kind (2, the song
   lesson: the note controls add to its own buttons, never replace them). Any thread */
int game_note_wait(void);
int game_note_wait_poll(void);
int game_note_kind(void);
/* The ocarina's songs, how each is played: one controller read's five note buttons as the game reads them (held: the
   word's own bits) and whether the game listens on the microphone now (game-core's ocarina: a note pressed in a try
   makes its song the buttons', none and the microphone heard it sung). The input thread */
void game_ocarina_notes(uint64_t held, int mic);

/* ---- the control bridge's game commands (host/control.c) and the input recordings' (host/input_movie.c). Any thread:
   asks are taken at Link's next update, samples made there.
   teleport_result: 1 sent (map, *accepted), 2 Link already that age, -1 refused (why), 0 waiting, -2 replaced or
   cancelled. sample, poll: 1, 0 none yet, -1 it does not fit. */
int game_current_map(char *out, size_t cap);                          /* the map Link is in, and his age */
int game_state(int *event, int *loading, int *child);                 /* an event playing, a map loading, the child */
int game_destination(int index, const char **child, const char **adult);   /* a teleport's destination by index */
int game_teleport_ask(int index);                                     /* a teleport asked for: its ticket, or 0 */
int game_teleport_result(int ticket, char *why, size_t why_cap, char *map, size_t map_cap, int *accepted);
void game_teleport_cancel(int ticket);
int game_age_ask(int adult);                                          /* the age asked for: a ticket, as a teleport's */
uint64_t game_sample_ask(void);                                       /* the state tap */
void game_sample_cancel(uint64_t ticket);
int game_sample(uint64_t ticket, char *out, size_t cap);
void game_watch(int slot, const struct HosControlGameWatch *watch);   /* NULL stops it */
int game_poll(int slot, char *out, size_t cap);
/* The bridge's mod commands (docs/dev/reference/control-bridge.md#mods): one JSON request in, one JSON answer out
   (freed with game_free), NULL for a command the game side does not know. Any thread (the bridge's): the answers come
   from what the acquire phase published, the jobs are done there over the frames.
     {"cmd":"mods"}                                     the list: {"dev","mods":[...],"prompt"}
     {"cmd":"mod_logs","mod":id,"lines":n}              {"mod","lines":[{level,text}]}
     {"cmd":"mod_reload","mod":id}                      {} when queued (made at the next frame's end), or {"code","why"}
     {"cmd":"mod_restart"|"mod_test"|"mod_eval","mod":id,"filter"|"code":text}   {"ticket"} or {"code","why"}
     {"cmd":"mod_job","ticket":t}                       {"state":"waiting"}, the reply with "state":"done", or {"code","why"}
     {"cmd":"mod_drop","ticket":t}                      {} */
char *game_control_mods(const char *request_json);
/* Link's age now, "child" or "adult" ("" when not known), for a movie's header. Static text */
const char *game_movie_age(void);
/* A setting a movie recorded by its old number (HOS_OPT_*), set by key as the menu sets it (at the next acquire
   phase): 1 set, 0 no such setting */
int game_movie_setting(int legacy_id, int value);
/* That setting's value now by its old number, for a recording: 1 with *value (as game_setting_get reads it), 0 no such
   setting */
int game_movie_setting_value(int legacy_id, int *value);

/* ---- the renderer's table (host/rx_backend.c's MkwVkHost): the performance summary, the mods in play (below) */
const char *hos_perf_info(char *map, int cap, int64_t movie[5], float pose[5], int *has_pose);
void hos_perf_tracking(int enabled);
int game_turf_actor_position(float position[3]);

/* ---- the mods in play (the Mods tab is the mods-tab system mod's, game/mods/mods-tab, over longshot/mods-host) */
/* The keys each mod with a page binds, a line a mod: its UI id, its debug page's key ("" none), then its keybind settings'
   keys, tab-separated, into out (cap bytes, NUL-ended): the bytes the whole text needs. The renderer's menu thread */
size_t game_mod_keys(char *out, size_t cap);
/* The serial of the permission prompt waiting for the player's answer, 0 none (the Mods tab system mod draws it, and the
   menu opens for it), and a number for the mods' order and switches, 0 while they are the start's (the restart question
   names them). Either pointer may be NULL. Any thread */
void game_mods_state(uint32_t *prompt, uint64_t *changed);
/* (longshot) The engine's own texts (game/strings/<lang>.json): english in lang, else english itself; valid for the run
   (longshot-game engine_text.rs; MkwVkHost.engine_text) */
const char *game_engine_text(const char *lang, const char *english);
/* Whether a restart the menu asked goes through the builder: 1 when a mod on waits for a build and the builder that
   started the game took restart_to_apply over its channel (it builds the game and starts it again: the host exits with
   0), else 0 (the host starts the game again as before). game/crates/longshot-game rebuild.rs; host/hos_relaunch.c, at
   the window's close for a restart */
int game_restart_via_builder(void);

/* ---- files (host/nn_fs.c, host/prompts.c): what the mods replace, and the stand-ins for damaged files. Any thread */
int hos_mods_romfs(const char *rel, char *out, size_t cap);   /* the mods' file served for a RomFS path: 1, or 0 the game's */
/* (host/nn_applet.c) a language the game has not: 1 when a mod on adds it, its base (the game's language it is played in)
   in out; 2 when none does and its code's first part is the game's, that in out; 0 neither. After game_init's scan */
int hos_mod_language(const char *code, char *out, size_t cap);
int hos_mods_file(const char *rel, char *out, size_t cap);    /* a mod's own file of the path, before the button prompts' */
/* fn(arg, name, is_dir, size) for each mods' entry directly in the RomFS folder rel (all 0: only those the game's own
   folder does not list): how many */
int hos_mods_dir_extras(const char *rel, int all, void (*fn)(void *, const char *, int, uint64_t), void *arg);
int hos_stand_in_damaged(const char *guest, char *path, size_t cap);   /* a damaged texture of an incomplete dump: its stand-in */

/* ---- the button prompts (host/prompts.c, host/nvn_native.c; longshot-game prompts.rs). Any thread; each takes its file's
   lock. A base is what the build kept of a game file (prompts/<file>.base): parsed (the bytes copied), NULL when they are
   not one; freed with game_prompts_base_free. A run's bytes are the caller's, read during the call */
typedef struct { uint32_t off, len, idx; const uint8_t *data; } GamePromptsRun;   /* (idx: its place: a later over an earlier) */
#define GAME_PROMPTS_BINDS 36   /* (each Switch button's pad input, then its first key, then the movement keys' first keys) */
const void *game_prompts_base_parse(const uint8_t *bytes, size_t n);
void game_prompts_base_free(const void *base);
uint64_t game_prompts_base_size(const void *base);   /* the game's file's size, unpacked */
int game_prompts_base_at(const void *base, uint64_t off, void *dst, uint64_t n);   /* 1 when one run holds them all */
/* the game's file rel as it streams from the RomFS, checked against base, the runs over it, into out as a zstd frame of raw
   blocks: 1 when the whole file came and was written */
int game_prompts_patch(const char *rel, const void *base, const GamePromptsRun *runs, size_t n, const char *out);
/* The Button prompts system mod: the textures as served (1: a texture file known, its pool looked for), the host's events
   as the game makes and finalizes a memory pool (its storage), and a change's runs written over the pool (0: not there) */
int game_prompts_textures_served(const void *base, const GamePromptsRun *runs, size_t n);
void game_prompts_pool(uint64_t mem, uint64_t size);
void game_prompts_pool_gone(uint64_t mem);
int game_prompts_textures_found(uint32_t *found);   /* 1 found now; *found: how many times it was */
int game_prompts_textures_write(const GamePromptsRun *runs, size_t n, size_t *written, size_t *put_back, size_t *outside);
/* the layouts where the host found them (the ranges of the runs served still as served), and a change written there, each run
   only where the game's bytes are still the file's (0: not found) */
void game_prompts_layouts_found(const void *base, uint64_t at, uint64_t n, const uint32_t (*kept)[2], size_t nkept);
uint64_t game_prompts_layouts_at(void);
void game_prompts_layouts_gone(void);
int game_prompts_layouts_write(const GamePromptsRun *runs, size_t n, size_t *written, size_t *put_back, size_t *outside);
/* the texts (the engine callbacks on text.boxDraw, text.boxLayout and font.glyphRender): the face (HOS_PROMPT_*) and the
   controls now, the keyboard face built, the font served (its length with the header, its first 64 bytes decrypted), where
   the game keeps it (0 not found), a new font written there (1, 0 no longer there, -1 nothing to write over), and a font's
   cmap bound to a face and controls (how many buttons) */
void game_prompts_now(int face, const int *bind);
void game_prompts_keyboard_built(int on);
void game_prompts_font_served(uint32_t n, const uint8_t *head);
uint64_t game_prompts_font_at(void);
int game_prompts_font_write(uint8_t *otf, size_t n);
int game_prompts_font_bind(uint8_t *otf, size_t n, int face, const int *bind);

/* ---- audio: the mods' own sounds mixed into the game's output (host/nn_audio.c) */
/* frames frames of channels interleaved 16-bit samples at 48 kHz (the mods' bus goes to the first two), after the
   game's frame and before the player's volume. The audio thread; nothing is done with no mod sound playing */
void game_audio_mix(int16_t *pcm, size_t frames, int channels);

/* ---- the game's settings: every setting the system mods declare (game/DESIGN.md "Settings"), laid out by the Game
   settings system mod, each with a getter, a setter and its value's text. The game side keeps their values (a setting is
   its mod's; a set is made at the next acquire phase) and their lines of longshot_options.ini (game_options_* below);
   the renderer only draws them, in place by key. */
enum { GAME_SETTING_TOGGLE = 0, GAME_SETTING_SLIDER = 1, GAME_SETTING_CHOICE = 2, GAME_SETTING_BUTTON = 3,
       GAME_SETTING_TEXT = 4, GAME_SETTING_KEYBIND = 5, GAME_SETTING_HEADING = 6 };
typedef struct GameSettingRow {
    const char *key;           /* its line in longshot_options.ini: never changed (tests/test_menu_ini_keys.py FROZEN) */
    const char *label, *help;
    const char *tab, *heading; /* where it goes: a tab ("gameplay"), a heading's key ("" the tab's top) */
    const char *after, *before;/* placement beside another row by key (NULL: none) */
    int order;
    int kind;                  /* GAME_SETTING_* */
    int lo, hi, step;          /* a slider's range; a choice's 0 .. nchoices - 1 */
    const char *const *choices;
    int nchoices;
    int restart, preset_exempt;
    int shown;                 /* shown now (a row with a shown_if setting off is not) */
    const char *mod_id;        /* the system mod whose setting it is ("system/<name>") */
    int default_value;         /* its default, as game_setting_get gives a value (a bug report's "default:") */
    const char *unit;          /* (MKWVK_API_VERSION 70) a slider's unit when every value's text is its number and this
                                  ("%", "°"; "" the number alone); NULL when some have texts of their own */
} GameSettingRow;
/* The rows: valid until game_settings_generation has changed twice. Any thread */
uint64_t game_settings_generation(void);
int game_setting_count(void);
const GameSettingRow *game_setting_row(int i);   /* NULL past the last */
/* the control bridge's settings: every one, the area mods' too, as game_setting_row's (the menu's list leaves
   those to the renderer's rows) */
int game_control_setting_count(void);
const GameSettingRow *game_control_setting_row(int i);
/* A row's value as an int (a toggle 0 or 1, a choice's index, a slider's value), and setting it as the player does */
int game_setting_get(const char *key);
void game_setting_set(const char *key, int value);
/* (into out, cap bytes; "" none) */
void game_setting_text(const char *key, int value, char *out, size_t cap);
void game_setting_hint(const char *key, int value, char *out, size_t cap);
/* The game's settings as the native sides read them (game/settings_abi.h): the latest snapshot, NULL before
   game_init. Each snapshot handed out stays valid for the run (never freed); read the pointer again for the values now
   (host/game_settings.h). Any thread */
struct LsSettings;
const struct LsSettings *game_settings(void);
/* The settings as this run started with them (what applies at the next start is read from it), NULL before game_init:
   host/rx_backend.c hands both to the renderer when it loads it. Valid for the run */
const struct LsSettings *game_settings_at_start(void);
/* The options file read at start: each key and its text as the file holds it (the renderer's ini reader hands over
   every line it does not own; any thread, before game_init too). The game's keys to write back: those the game side
   read or set (index i, NULL past the last; index 0 takes a new list), their text, and whether a key is one of them
   (the renderer's writer leaves those out of the file's lines it keeps, so no key is written twice) */
void game_options_load(const char *key, const char *value);
const char *game_options_key(int i);
void game_options_value(const char *key, char *out, size_t cap);
/* the settings not at their defaults, a line each "<label>: <value> (default: <value>)", NUL-ended: the bug report's */
void game_settings_changed(char *out, size_t cap);
int game_options_has(const char *key);

/* ---- post-process passes: the mods' screen effects and output effects; the renderer draws them, the game decides which
   (game/DESIGN.md, "The post-process interface"; MkwVkHost version 60: GamePass has no params) */
/* (1 and 2 were the CRT filter's and colour vision's, output effects of game/mods/crt and game/mods/colour-vision now) */
typedef enum { GAME_PASS_SHADER = 3, GAME_PASS_OUTPUT_FX = 4 } GamePassKind;
/* GAME_PASS_AFTER_DRAW (MkwVkHost version 72): a shader pass run on the colour target of each draw of GamePass.program, right
   after that draw (gfx.programs.afterDraw) */
typedef enum { GAME_PASS_BEFORE_UPSCALE = 0, GAME_PASS_AFTER_UPSCALE = 1, GAME_PASS_OUTPUT = 2, GAME_PASS_PRESENT = 3,
               GAME_PASS_AFTER_DRAW = 4 } GamePassPoint;
/* An output effect's pass (GAME_PASS_OUTPUT_FX, at GAME_PASS_PRESENT: gfx.outputEffect, MkwVkHost version 58): the image it
   draws, what it samples at each binding, and the params the renderer writes into its block each frame */
enum { GAME_OUT_SIZE_OUTPUT = 0, GAME_OUT_SIZE_SCALE = 1, GAME_OUT_SIZE_LINES = 2 };
enum { GAME_OUT_RGBA16F = 0, GAME_OUT_RGBA8 = 1, GAME_OUT_RGBA32F = 2 };
enum { GAME_OUT_FROM_PREVIOUS = 0, GAME_OUT_FROM_PICTURE = 1, GAME_OUT_FROM_STEP = 2 };
/* SourceSize, OutputSize, FinalViewportSize (vec4: width, height, 1/width, 1/height), hdr, paperWhite, peakNits,
   worldDrawn (float; version 59) */
enum { GAME_FILL_SOURCE_SIZE = 1, GAME_FILL_OUTPUT_SIZE = 2, GAME_FILL_FINAL_VIEWPORT_SIZE = 3, GAME_FILL_HDR = 4,
       GAME_FILL_PAPER_WHITE = 5, GAME_FILL_PEAK_NITS = 6, GAME_FILL_WORLD_DRAWN = 7 };
/* When an output effect is drawn (GamePass.when, version 59): every frame, only in frames that drew the game's 3D world (in
   the last 3 presents), only in those that did not */
enum { GAME_OUT_ALWAYS = 0, GAME_OUT_WORLD = 1, GAME_OUT_NO_WORLD = 2 };
enum { GAME_OUT_INPUTS = 4, GAME_OUT_FILLS = 8 };
typedef struct {
    uint32_t from;               /* GAME_OUT_FROM_* */
    uint32_t step;               /* GAME_OUT_FROM_STEP: that pass's index, before this one */
    uint32_t nearest;            /* sampled nearest (0: linear) */
    uint32_t black_edge;         /* outside it reads opaque black (0: its edge) */
} GameOutInput;
typedef struct {
    uint32_t what;               /* GAME_FILL_* */
    uint32_t offset;             /* bytes into the block */
} GameOutFill;
typedef struct {
    uint32_t size;               /* GAME_OUT_SIZE_*: the last pass's is the output's whatever this says */
    float scale;                 /* SCALE: a share of the output each side */
    uint32_t lines;              /* LINES: its height, as wide as the output's aspect makes it */
    float max_scale;             /* LINES: at most this share of the output's height (0: no cap) */
    uint32_t format;             /* GAME_OUT_RGBA16F, _RGBA8, _RGBA32F (62) (not the last pass's: the stage's) */
    uint32_t ninputs;
    GameOutInput inputs[GAME_OUT_INPUTS];   /* binding i samples inputs[i] */
    uint32_t nfills;
    GameOutFill fills[GAME_OUT_FILLS];
} GameOutStep;
typedef struct {
    uint64_t id;                 /* stable while the pass lives */
    uint32_t kind, point;        /* GamePassKind, GamePassPoint */
    int32_t order;               /* lower first at one point */
    const char *code;            /* GAME_PASS_SHADER: GLSL fragment source (UTF-8), else NULL */
    uint32_t code_len;
    const uint32_t *spirv;       /* GAME_PASS_SHADER: its SPIR-V, checked against the effects' template, else NULL */
    uint32_t spirv_words;
    const uint8_t *block;        /* GAME_PASS_SHADER: its params' push constant block, else NULL */
    uint32_t block_len;
    int32_t enabled;             /* drawn (a mod's effect switched off stays listed) */
    uint32_t revision;           /* moves on with each change of its params or its switch */
    const char *owner;           /* the mod whose pass it is */
    /* GAME_PASS_OUTPUT_FX (MkwVkHost version 58): one entry a pass, listed together in their order under the effect's id */
    uint32_t step, steps;        /* this pass's index in its effect, and how many it has */
    uint32_t hdr;                /* the effect takes linear nits while the game presents HDR (0: the SDR picture only; 1 in
                                    half floats, 2 in full floats where the GPU is not small: version 62) */
    uint32_t when;               /* GAME_OUT_ALWAYS, _WORLD, _NO_WORLD (version 59) */
    float split;                 /* the before/after line, 0 to 1 of the width, the effect right of it; below 0 none (61) */
    const GameOutStep *out;      /* GAME_PASS_OUTPUT_FX: the pass's images; else NULL */
    uint64_t program;            /* GAME_PASS_AFTER_DRAW: the program (the renderer's program key) after whose draws it runs;
                                    else 0 (version 72) */
} GamePass;
typedef struct {
    uint64_t generation;
    uint32_t count;
    const GamePass *passes;
} GamePassList;
/* The passes to draw this frame. Any thread; the list stays valid until the generation changes twice */
const GamePassList *game_post_passes(void);
enum { GAME_PASS_WAITING = 0, GAME_PASS_RUNNING = 1, GAME_PASS_STOPPED = 2, GAME_PASS_UNSUPPORTED = 3 };
/* What the renderer makes of a shader pass: its state, its GPU time last frame (us, 0 not measured), why it stopped
   (NULL none). The renderer's thread */
void game_post_report(uint64_t id, int state, uint32_t gpu_us, const char *why);

/* ---- the mods' world layer (gfx.world): shapes the renderer draws in the scene (gpu/vk/world_list.h makes them its
   primitives, gpu/vk/vk_world_layer.cpp draws them; MkwVkHost version 55) */
enum { GAME_WORLD_LINE = 1, GAME_WORLD_BOX = 2, GAME_WORLD_CIRCLE = 3, GAME_WORLD_BILLBOARD = 4 };
typedef struct {
    uint64_t id;                 /* stable while the shape lives */
    uint32_t shape;              /* GAME_WORLD_* */
    uint32_t occlude;            /* 0 hidden behind the scene, 1 faded, 2 drawn over it */
    float a[3], b[3];            /* a line's ends, a box's corners; a circle's centre and a billboard's place in a (metres) */
    float radius, width, size;   /* a circle's radius; a line's width (pixels); a billboard's size (metres, or pixels) */
    float max_distance, fade;    /* not drawn past max_distance from the eye (0: no limit), faded over its last fade */
    float color[4], background[4];
    int32_t pixels;              /* a billboard sized in pixels on the screen */
    const char *text;            /* a billboard's text, else NULL */
    const uint8_t *image;        /* a billboard's RGBA8 image, image_w x image_h, else NULL */
    uint32_t image_w, image_h;
    uint64_t image_id;           /* its image's id, never another image's in a run (the renderer's texture of it); 0 none */
} GameWorldDraw;
typedef struct {
    uint64_t generation;
    uint32_t count;
    const GameWorldDraw *draws;
} GameWorldList;
/* The shapes to draw this frame. Any thread; the list stays valid until the generation changes twice */
const GameWorldList *game_world_draws(void);
/* The world layer's models (gfx.world.model): a mod's glTF model (game/crates/content assets::gltf, read by
   api::services::models) drawn at a transform in its base colours. Each names its mesh, which the renderer copies once
   by its id (gpu/vk/world_models.h) and draws in the scene with the shapes (MkwVkHost version 56) */
enum { GAME_MODEL_OPAQUE = 0, GAME_MODEL_MASK = 1, GAME_MODEL_BLEND = 2 };
typedef struct {
    uint32_t first, count;       /* its triangles: count indices (a multiple of 3) from first in the mesh's */
    float color[4];              /* its base colour factor, linear RGBA 0 to 1 */
    int32_t texture;             /* its base colour texture, an index into the mesh's textures; -1 none */
    uint32_t alpha;              /* GAME_MODEL_* */
    float cutoff;                /* MASK: drawn where its alpha is at least this */
} GameModelPart;
typedef struct {
    uint32_t width, height;
    const uint8_t *rgba;         /* RGBA8 in sRGB, rows top first, width x height */
} GameModelTexture;
typedef struct {
    uint64_t id;                 /* never another mesh's in a run: the renderer keeps its copy and buffers by it */
    uint32_t vertex_count, index_count, part_count, texture_count;
    const float *vertices;       /* 8 floats a vertex: position (metres, the model's own space), normal, uv */
    const uint32_t *indices;     /* three a triangle, counter-clockwise from its front, each below vertex_count */
    const GameModelPart *parts;
    const GameModelTexture *textures;
} GameModelMesh;
typedef struct {
    uint64_t id;                 /* its shape's, stable while it lives */
    const GameModelMesh *mesh;
    float transform[12];         /* the world from its own space: 3 rows of 4, rotation and scale, then the position */
    float color[4];              /* a tint its colours are multiplied by, RGBA 0 to 1, sRGB (as GameWorldDraw's) */
    uint32_t occlude;            /* 0 hidden behind the scene, 1 faded, 2 drawn over it */
    float max_distance, fade;    /* not drawn past max_distance from the eye, faded over its last fade */
} GameWorldModel;
typedef struct {
    uint64_t generation;         /* the shapes' (game_world_draws'): published with them */
    uint32_t count;
    const GameWorldModel *models;
} GameWorldModelList;
/* The models to draw this frame. Any thread; the list (and the meshes it names) stays valid until the generation
   changes twice */
const GameWorldModelList *game_world_models(void);

/* ---- program hooks (gfx.programs; MkwVkHost version 72): what the mods ask of the renderer's handling of a program of
   the game's, named by its program key (the 16 hex digits the renderer's log and dumps give a program). The renderer
   knows nothing of what a program draws: the mod that names it does. gpu/vk/program_hooks.h takes the list (game-free),
   docs/dev/reference/architecture.md#program-hooks has the rules */
enum { GAME_HOOK_WATCH = 1, GAME_HOOK_PIPELINE = 2, GAME_HOOK_CURVE = 3, GAME_HOOK_CONSTANT = 4, GAME_HOOK_HISTORY = 5 };
/* A CURVE hook's operations (curve_ops, 4 words each: the operation, then its operands as values; IMM's first operand a
   float's bits). Values 0 to 4 are the curve's inputs (the scene's red, green and blue before the exposure, the exposure,
   the peak); operation i is value 5 + i. Its last three are the colour written (red, green, blue), floats */
enum {
    GAME_CURVE_IMM = 1, GAME_CURVE_ADD, GAME_CURVE_SUB, GAME_CURVE_MUL, GAME_CURVE_FMA, GAME_CURVE_DIV, GAME_CURVE_NEG,
    GAME_CURVE_ABS, GAME_CURVE_MIN, GAME_CURVE_MAX, GAME_CURVE_SQRT, GAME_CURVE_LOG2, GAME_CURVE_EXP2, GAME_CURVE_SELECT,
    GAME_CURVE_GT, GAME_CURVE_LT, GAME_CURVE_EQ, GAME_CURVE_AND
};
#define GAME_CURVE_INPUTS 5u
#define GAME_HOOK_ANY 0xFFFFFFFFu
/* A draw's targets, for a PIPELINE hook by shape: each field GAME_HOOK_ANY or what it must be */
typedef struct {
    uint32_t colors;             /* colour targets bound */
    uint32_t depth;              /* 1 a depth target bound, 0 none */
    uint32_t square;             /* 1 width == height, 0 not */
    uint32_t min_side, max_side; /* the width at least, at most (0: no bound) */
} GameTargetShape;
typedef struct {
    uint64_t id;                 /* stable while the hook lives */
    uint32_t kind;               /* GAME_HOOK_* */
    uint32_t by_shape;           /* PIPELINE: matched by shape (program unused), else by program */
    uint64_t program;            /* the program key (WATCH, CONSTANT, a PIPELINE hook by program) */
    GameTargetShape shape;       /* PIPELINE by shape */
    /* PIPELINE: the depth bias (units, slope, clamp: Vulkan's constant, slope and clamp factors), added to the game's
       (bias_replace 0) or in its place (1) */
    float bias_constant, bias_slope, bias_clamp;
    uint32_t bias_replace;
    /* CURVE (program unused: matched by content): in every fragment program whose code holds each of the `find`
       constants and that writes target 0's colour as a per-channel fit of the scene times an exposure (a constant buffer
       word), each channel's fit an FMA by find[0] and find[1] and told apart by the luminance weight `weights[c]` it
       meets first, and the colour under a peak of the same bank: that colour replaced by the curve's (GAME_CURVE_*) */
    const float *curve_find;
    uint32_t curve_find_count;
    float curve_weights[3];
    const uint32_t *curve_ops;
    uint32_t curve_op_count;
    /* CONSTANT: the program's uniform buffer `buffer` (3 and up: the shaders' c3...) word `word` (a 32-bit float) times
       factor^power where it is positive (power 1, or -1 for a word holding a reciprocal) when it is uploaded: the copy the
       GPU reads, never the game's memory */
    uint32_t buffer, word;
    float factor;
    int32_t power;
    /* HISTORY (version 73): after each of the program's draws, its first colour target (RGBA8, one storable 2D level)
       blended with its own last result at history_weight (0 to 0.95), in the channels of history_channels (bit 0 R .. bit
       3 A; the others kept as drawn); history_radius 1 to 4 bounds the last result by the target's (2r+1)^2 neighbourhood
       this frame, 0 not at all */
    float history_weight;
    uint32_t history_radius, history_channels;
    const char *owner;           /* the mod whose hook it is */
} GameProgramHook;
typedef struct GameProgramHookList {
    uint64_t generation;
    uint32_t count;
    const GameProgramHook *hooks;
} GameProgramHookList;
/* The hooks to apply from the next draw. Any thread; the list stays valid until the generation changes twice */
const GameProgramHookList *game_program_hooks(void);
/* Once a present, the WATCH hooks' programs: ago[i] the presents since programs[i] was last drawn or dispatched (0: in
   this one; -1 never). The thread that presents */
void game_programs_seen(const uint64_t *programs, const int64_t *ago, uint32_t n);

/* ---- the controller speaker's routes (audio.routeToPad): which of the game's own sounds play on a DualSense's speaker.
   The host reads the player's sound archives (host/audio_source.c) and asks here which route each sound is, by its
   archive's name (without .bars.zs) and its own: it knows no sound's name. A route's id is 1 to GAME_PAD_ROUTES, stable
   while it stands. Any thread */
enum { GAME_PAD_ROUTES = 64 };
/* Changes when the routes' patterns do (a route made or released): the archives are read again. 0: no route ever */
uint64_t game_pad_routes_generation(void);
/* 1 when some route may match a sound of the archive (only those archives are read) */
int game_pad_route_wants(const char *archive);
/* The route of the sound asset of the archive: 0 none, else its id */
int game_pad_route_of(const char *archive, const char *asset);
/* A route's mode (HOS_PAD_SPEAKER_*: 0 off, 1 the controller alone, 2 both; 0 for one not standing) and the pad's
   vibration while its sounds play there, in percent (100 for one not standing) */
int game_pad_route_mode(int route);
int game_pad_route_rumble(int route);

/* ---- the mods' network engine (host/net_engine.c; the builder's net-broker reads its own, and reads the table, not the
   game's memory) */
/* The build's system mods' IPC endpoints' patterns (their mod.toml's "ipc"), the only endpoints the network engine
   opens: pattern i (static), 0 past the last. Any thread, any process */
int game_system_ipc(int i, const char **pattern);

/* ---- UI, the mods' UI in Rust (game/crates/ui, game/crates/longshot-game ui.rs; the
   frame's and the input's layout is gpu/vk/ui_draw.h, MKW_UI_VERSION 1; the contract docs/dev/reference/ui-draw-list.md) */
struct MkwUiFrame;    /* (gpu/vk/ui_draw.h) */
struct MkwUiInput;
struct MkwUiOutput;
/* This present's input handed to the UI thread (copied before it returns), and the newest frame it has finished: the
   renderer's until the next call (the one it held before goes back to the game side). *out what the UI asks of the
   renderer, as of that frame. NULL while nothing shows. Called by one thread at a time (the renderer's presents: the
   start-up screen's paint thread, then the game's), the frame and *out's texts read only until the next call */
const struct MkwUiFrame *game_ui_present(const struct MkwUiInput *in, uint32_t width, uint32_t height,
                                           struct MkwUiOutput *out);
/* The Menu theme the UI's tokens resolve against: 0 Modern dark, 1 Classic. Any thread */
void game_ui_theme(int theme);
/* A font the renderer has (the game's own menu font from the player's files), added to the UI's fallbacks; the bytes are
   copied. Any thread */
void game_ui_font(const unsigned char *data, size_t len);

/* ---- texture packs (gfx.textures): the textures the packs that are on replace, given to the renderer by MkwVkHost
   (version 54; gpu/vk/texture_pack.h has the renderer's rules, docs/dev/reference/architecture.md#texture-packs-replace-at-upload
   the why, docs/modding/textures.md a pack's format). Worked out by game_init, before the renderer starts, and fixed
   from then on: none when no pack is on (game/crates/longshot-game textures.rs over content::textures) */
/* The largest side a pack's image is given at */
#define GAME_TEXTURE_PACK_MAX_SIDE 8192u
/* One texture a pack replaces: its data's full hash, shape-free signature and size in the game's file (the numbers
   texture_pack.h's lookup makes of an upload), and for the log the texture ("<file>:<name>") and the mod */
typedef struct GameTextureReplacement {
    uint64_t hash, signature, size;
    const char *name, *mod;
} GameTextureReplacement;
/* Replacement i: 1 with it in *out (its strings live as long as the process), 0 past the last. Any thread */
int game_texture_replacement(int i, GameTextureReplacement *out);
/* Replacement i's image decoded to RGBA8 (*w x *h, at most max_side a side; 0: GAME_TEXTURE_PACK_MAX_SIDE), given back
   with game_texture_replacement_free; NULL when it cannot be read (the log says why). Any thread (the renderer's decode
   thread) */
void *game_texture_replacement_image(int i, uint32_t max_side, uint32_t *w, uint32_t *h);
void game_texture_replacement_free(void *pixels);

/* ---- memory the game side hands over */
void game_free(void *p);

/* The builder's `open` over the game's channel (game/crates/longshot-game builder_link.rs; the rule is the builder's,
   build_driver::game_ops): a https link under Longshot's pages or the crash issue's, or a log or bug report's file or
   folder. 1 opened, 0 not, -1 no channel to a builder. Any thread but a frame's (it waits for the answer) */
int game_builder_open(const char *what);
/* The builder's `trust` over the game's channel (builder_link.rs; build_driver::game_ops): id's key set to value in the
   profile's trust.json, kept only when it narrows the file (a grant taken back). 1 kept, 0 not, -1 no channel to a
   builder. Any thread but a frame's (it waits for the answer) */
int game_builder_trust(const char *id, const char *key, const char *value);
/* The builder's `perf_send` (builder_link.rs; build_driver::game_ops): a summary file of the game folder's perf_pending/
   (UTF-8 path, made whole here) posted to the stamp's perf_reports= address: the HTTP status, 0 none, -1 no channel to a builder or no
   address. Waits up to 45 s */
int game_builder_perf_send(const char *path);
/* The builder's `save_download` (builder_link.rs; build_driver::game_ops): size bytes at data saved as name
   (longshot-<...>.zip) in the player's Downloads folder (*where 0) or home folder (1), the folder opened when show; the
   bytes go as a memory file beside the request (Linux) or a temporary file's handle (Windows). 1 saved, the folder in dir
   (cap bytes), 0 not, -1 no channel to a builder. Any thread but a frame's */
int game_builder_save_download(const char *name, const void *data, size_t size, int show, char *dir, size_t cap, int *where);
/* The builder's `net_channel` (builder_link.rs; build_driver::net): a channel of mods' network engine in the builder,
   Linux its fd, Windows its pipe handle's value; -1 none. And whether the builder serves it (1) */
int game_builder_net_channel(void);
/* The builder's `reconnect` (builder_link.rs; build_core::sandbox_windows, sandbox_linux): a new connection for slot
   (GAME_BUILDER_PADS_SLOT, or on Windows GAME_BUILDER_FILES_SLOT) whose last one dropped: Windows its pipe end duplicated
   into this process, the handle's value; Linux its socket's fd. -1 none (no builder, the slot not one, or too many asked) */
long long game_builder_reconnect(int slot);
int game_builder_net_running(void);

/* ---- the builder's connections beside the channel (builder_link/slots.rs; docs/dev/reference/sandbox.md#what-the-builder-does-for-the-game) */
enum { GAME_BUILDER_MAIN_SLOT = 0, GAME_BUILDER_PADS_SLOT = 1, GAME_BUILDER_FILES_SLOT = 2 };
/* A reply's result (build_core::files_rules::result) */
enum {
    GAME_BUILDER_OK = 0,
    GAME_BUILDER_E_FRAME = 1,    /* the request broke the form: the builder drops the connection */
    GAME_BUILDER_E_POLICY = 2,   /* not allowed */
    GAME_BUILDER_E_NONE = 3,     /* nothing there */
    GAME_BUILDER_E_BUSY = 4,     /* a limit reached (the files' rate): ask again a little later */
    GAME_BUILDER_E_FAILED = 5,   /* tried, and it failed */
};
/* The file service's ops (builder_link/files.rs; build_core::files_rules::Op) */
enum {
    GAME_FILE_OPEN = 1,     /* CreateFileW: a handle */
    GAME_FILE_STAT = 2,     /* GetFileAttributesExW: what it is */
    GAME_FILE_MKDIR = 3,    /* CreateDirectoryW */
    GAME_FILE_DELETE = 4,   /* DeleteFileW: a file, never a folder */
    GAME_FILE_RMDIR = 5,    /* RemoveDirectoryW: an empty folder */
    GAME_FILE_RENAME = 6,   /* MoveFileExW within the roots (access 1: MOVEFILE_REPLACE_EXISTING) */
    GAME_FILE_LIST = 7,     /* a folder's handle, opened to list it only */
};
#ifdef _WIN32
/* (Windows, the confined game's file layer: host/hos_file_windows.c) One request of the builder's file service: op on
   path (UTF-8, whole; path2 RENAME's target, else NULL) with CreateFileW's access, share, disposition and flags (RENAME:
   access 1 to replace). The reply's data after the result in out (*out_n bytes, at most cap): u32 the Win32 error the
   game's call sets, then OPEN and LIST a u64 handle's value in this process, STAT u32 the attributes, three u64
   FILETIMEs and the u64 size. The result (GAME_BUILDER_*), -1 no builder or no answer. Any thread */
int game_builder_file(int op, uint32_t access, uint32_t share, uint32_t disp, uint32_t flags, const char *path,
                      const char *path2, uint8_t *out, size_t cap, size_t *out_n);
#endif
/* The builder's main connection made and greeted (Windows; Linux: nothing to make): 1 the builder serves this game, 0
   not. At the sandbox's start (host/sandbox_windows.c, host/sandbox_linux.c), once */
int game_builder_connect(void);

/* ---- the confined game's controllers through the builder (builder_link/pads.rs; host/hos_sdl.c's pad calls when
   game_builder_pads_remote says so). The poll thread alone (pad_sdl.c's), but game_builder_pads_remote: any thread.
   A pad's handle is opaque, NULL none; a lost connection gives neutral input and a reconnect at most once a second */
int game_builder_pads_remote(void);
void game_builder_pads_update(void);
int game_builder_pads_list(int32_t *ids, int *opens, int max);
int game_builder_pad_virtual(int32_t id);
void *game_builder_pad_open(int id);
void game_builder_pad_close(void *pad);
int game_builder_pad_connected(void *pad);
int16_t game_builder_pad_axis(void *pad, int axis);
int game_builder_pad_button(void *pad, int button);
int game_builder_pad_has_sensor(void *pad, int type);
int game_builder_pad_sensor_enable(void *pad, int type, int on);
int game_builder_pad_sensor(void *pad, int type, float *data, int n);
void game_builder_pad_rumble(void *pad, uint16_t low, uint16_t high, uint32_t ms);
/* (its name lives while the pad is open; the next poll may change it) */
const char *game_builder_pad_name(void *pad);
int32_t game_builder_pad_id(void *pad);
int game_builder_pad_type(void *pad);
uint16_t game_builder_pad_vendor(void *pad);
uint16_t game_builder_pad_product(void *pad);
uint64_t game_builder_pad_steam_handle(void *pad);
int game_builder_pad_wireless(void *pad);

/* Whether name matches a FindFirstFileExW pattern ('*' any run, '?' one character, ASCII case folded): 1 or 0 */
int game_builder_file_match(const char *pattern, const char *name);

#ifdef __cplusplus
}
#endif

#endif
