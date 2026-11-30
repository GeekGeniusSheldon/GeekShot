/* What the host gives the game: the one header of host/ (and gpu/) that the game's C (game/) includes. The lift's runtime
   (a64.h: Ctx, the guest's registers and memory) is the other. tests/test_game_boundary.py checks both sides of the line:
   game/ includes nothing else of host/ or gpu/, and host/ and gpu/ reach the game only through game/game.h and
   game/options.h. game/README.md says what belongs on which side.

   It is what the game's code called before it moved out of host/, and nothing more. Each part stays the host's own
   header, re-exported here:
   - the game folder's paths (hos_paths.h: first, as it brings windows.h on Windows and host/posix's on Linux);
   - guest memory and Ctx, the guest window, logging, the clock, the host's allocations and its chains (hos.h);
   - calling the game's own functions (game_call.h: game_call, game_call_more);
   - the RomFS and its file readers (romfs.h), the resource size tables (restbl.h);
   - the settings file's path (options_path.h) and the options' old ids (the game's in
     game/options.h, the others in gpu/vk/vk_api.h with HOS_MOUSE_*);
   - the switches' one rule (env_on: gpu/vk/compat/longshot_env.h);
   - the widescreen picture's size (hos_wide_size.h);
   - the input recording's clock and its menu choices (input_movie.h), the control bridge's watches (control.h);
   - the profile's mods/ and profile.json's change notices, for hot reload (mod_watch.h: mod_watch_open, _wait, _wake,
     _stats, _close, and the walk's mod_watch_hash and mod_watch_file_sig; the game side's thread waits in it);
   - and, declared below, the host's functions and values the game's code declared one by one where it used them:
     the options' changes, the frame's clock, input, the recordings, files, the zstd streams and the button prompts;
   - and what the game's Rust needs besides (game/crates/host-sys binds this header by its names): guest memory as
     ranges, words and marks (host/game_guest.c), the replace sites' callee, the thread's CPU time, the game's folders,
     switches, whole-file writes, the options file's write, keys, the renderer's CPU texture decoder (host/game_call.c,
     host/hos_thread.c, host/game_host.c, host/rx_backend.c).
   The hook sites' flags and slots and the frame's phases (game/phases.h) are the game's own (game/crates/game-sites);
   the replace sites' callee is the host's thread-local, which the lifted code writes (host/game_call.c). */
#ifndef LONGSHOT_GAME_HOST_H
#define LONGSHOT_GAME_HOST_H

#include "hos_paths.h"
#include "hos.h"
#include "game_call.h"
#include "romfs.h"
#include "restbl.h"
#include "options_path.h"
#include "hos_wide_size.h"
#include "shadow_res.h"
#include "input_movie.h"
#include "control.h"
#include "mod_watch.h"
#include "../gpu/vk/vk_api.h"
#ifndef LONGSHOT_ENV_H
#include "../gpu/vk/compat/longshot_env.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif
/* ---- the options (host/rx_backend.c) */
void rx_option_set(int id, int value);  /* the game's change of one, which the menu shows */
/* (version 71, #2434) the game's settings to the renderer as a typed snapshot (game/settings_abi.h): 1 taken, 0 none or
   refused; and what only the renderer knows (game/settings_caps.h): 1 filled, 0 none yet */
int rx_settings_apply(const LsSettings *now, const LsSettings *at_start);
int rx_capabilities(LsCapabilities *out);
int rx_renderer_status(LsRendererStatus *out);
/* (version 74, #2434) the game's actions, typed (LsRendererAction: 1 done, 0 none, -2 refused), and a mod's screen effects
   (LsEffectStatus, their count: out filled up to cap) */
int rx_renderer_action(const LsRendererAction *action);
int rx_renderer_effects(const char *mod_id, LsEffectStatus *out, int cap);
/* (version 76) the Output resolution's live preview, the game's op (LS_PREVIEW_*: game/settings_caps.h) */
int rx_output_preview(int op, uint32_t width, uint32_t height);
int rx_startup_view(LsStartupView *out);   /* (version 78: the start-up screen the game side draws) */
int rx_frame_stats(LsFrameStats *out, int detail);   /* (version 79: the frame statistics longshot/stats reads) */
int hos_dlss_jitter_clip(uint64_t projection, float out[2]);   /* the temporal upscalers' jitter, in the game's projection */

/* ---- the frame's clock and the picture (host/nn_vi.c, host/display.c, host/hos_main.c, host/hos_thread.c) */
extern volatile uint32_t hos_frame_seconds_bits;   /* the frame's seconds, a float's bits */
extern volatile uint64_t hos_step_probe;
extern volatile int64_t hos_present_count;
extern volatile int hos_fps_timing;
extern volatile int hos_scene_rgba16f;   /* (the rendering sites' state: game/crates/game-core's render, through host-sys) */
extern volatile int hos_scene_rgba16f_wanted;   /* (a mod asks for the RGBA16F scene: game/crates/game-core's render) */
extern volatile uint32_t hos_fixed_scale_bits;
extern volatile uint64_t hos_res_module;
extern volatile float hos_camera_scale;   /* the Insert menu's Camera speed, 1.0 as shipped */
extern volatile int hos_fixed_resolution, hos_dynres_runs;
extern volatile uint64_t hos_wide_out, hos_wide_scene;   /* (host/hos_main.c: the wide screen's picture sizes) */
extern volatile float hos_wide_ratio, hos_wide_squeeze, hos_wide_margin;
#ifndef __cplusplus
extern _Thread_local int64_t hos_slept_ns[2];   /* the FPS counter's Breakdown: the guest's sleeps (host/hos_thread.c) */
#endif
void hos_movie_stats(int64_t out[5]);   /* (host/nn_video.c) */
int hos_camera_trace_enabled(void);
const char *hos_version(void);          /* (host/version.c) */
const char *hos_build_stamp(void);      /* (host/version.c: the builder's stamp the channel's hello says) */

/* ---- input (host/nn_hid.c, host/display.c, host/mouse_native.c) */
extern volatile uint64_t hos_hid_buttons;
extern volatile int hos_oc_wait, hos_oc_last_kind;   /* the ocarina's note controls */
void hos_hid_tap(const char *presses);
void hos_hid_stick(int lx, int ly, int rx, int ry, int hold_ms);
void hos_hid_drag(int dx, int dy, int right);
void hos_input_clear_toggles(void);
int hos_move_stick_held(void);
uint64_t hos_flight_input(void);
uint64_t hos_free_camera_input(int *height);
void hos_mouse_game_menu(void);
void hos_mouse_game_menu_gone(void);
int hos_mouse_game_pointer(int *x, int *y, int *w, int *h, uint32_t *pressed, int *wheel);
int hos_mouse_wheel_take(void);
/* (host/mouse_native.c) the native mouse look's host half, for game/crates/game-core's camera::mouse at each camera update */
int hos_mouse_cam_on(void);
int hos_mouse_cam_invert(int axis);
void hos_mouse_cam_away(void);
int hos_mouse_cam_ran(int32_t state);
int hos_mouse_cam_free(void);
int hos_mouse_cam_held(void);
int hos_mouse_cam_take(int32_t *dx, int32_t *dy);
double hos_mouse_sensitivity(void);   /* (nn_hid.c: the menu's Mouse sensitivity) */

/* ---- the input recordings (host/input_movie.c) */
int hos_input_movie_cam_begin(MovieCam *c, uint32_t *block, uint32_t *inputs);
void hos_input_movie_cam_end(const MovieCam *c);
void hos_input_movie_menu(int kind, uint64_t screen, uint64_t button, const char *key);
int hos_input_movie_menu_take(uint64_t screen, MovieMenu *out);
void hos_input_movie_menu_done(int met);
int hos_input_movie_playing(void);
int hos_input_movie_action(int live, int *dropped);
void hos_input_movie_action_taken(int a);
int hos_input_movie_active(void);
int hos_input_movie_link(const float pos[3], float to[3]);
int64_t hos_input_movie_time(HosMovieTime *t, int64_t wall_ns);   /* a clock that keeps a recording's time */

/* ---- files, the zstd streams and the button prompts (host/nn_fs.c, host/zs.c, host/hos_zstd.c, host/prompts.c, host/hos_mem.c) */
const char *hos_saves_root(void);   /* where the saves are kept: a mod's save profile's, else the launcher profile's saves/, else the
                                       player's (host/save_dir.h) */
HANDLE hos_fs_open_read(const char *path);
const char *hos_fs_romfs_rel(const char *path);
int hos_fs_resolve_read(const char *guest, char *path, size_t cap);
uint8_t *hos_zs_read(const char *path, size_t *n, size_t limit);
uint64_t hos_zs_content_size(const char *path);
uint8_t *hos_zs_read_romfs(const char *rel, size_t *n, size_t limit);
uint8_t *hos_zs_read_romfs_named(const char *rel, size_t *n, size_t limit, const char *named);
uint64_t hos_zs_romfs_content_size(const char *rel);
/* a .zs file of the RomFS decoded as it streams, fn taking each piece (0 stops it): the texture index's headers */
int hos_zs_romfs_stream(const char *rel, int (*fn)(void *arg, const uint8_t *piece, size_t n), void *arg);
int hos_zs_write(const char *path, const uint8_t *data, size_t n);
int hos_zstd_stream(Ctx *c);
int hos_zstd_frames(Ctx *c);
/* The present's and the output preview's callbacks on the game's sites (host/nvn_native.c, the poll's sleep host/hos_thread.c) */
int hos_site_present_event_poll(Ctx *c);
int hos_site_present_poll_sleep(Ctx *c);
int hos_site_present_queue_wait(Ctx *c);
int hos_site_present_pre_acquire(Ctx *c);
int hos_site_present_window_made(Ctx *c);
uint32_t hos_prompts_font_entry(uint32_t entry);
int hos_prompts_romfs(const char *key, const char *mod, char *out, size_t cap);
int hos_mem_mapped(uint64_t addr, uint64_t n);

/* ---- main's image (gen/image.c, the lift's; hos.h has its build id) */
extern uint64_t hos_main_base, hos_main_size, hos_main_code_end;

/* ---- guest memory for the game's Rust (host/game_guest.c, host/hos_thread.c: game/crates/host-sys binds these, a64.h's
   are inline) */
uint64_t hos_guest_end(void);                                       /* the guest window's end: an address below it is in it */
uint64_t hos_guest_load(Ctx *c, uint64_t a, unsigned size);         /* 1, 2, 4 or 8 bytes, as recomp_load* */
void hos_guest_store(Ctx *c, uint64_t a, unsigned size, uint64_t v);   /* as recomp_store*: its pages marked */
void *hos_guest_bytes(uint64_t a, uint64_t n);                      /* the n bytes' host address, NULL unless all in the window */
void *hos_guest_word(uint64_t a, unsigned size);                   /* an aligned 4- or 8-byte word's host address, or NULL */
void hos_guest_mark(uint64_t a, unsigned size);                     /* every page of the range marked, after the Rust wrote it */
/* the n guest bytes at a copied into dst without faulting: 1, or 0 when the range is not all in the window or (Windows)
   a page of it has no memory behind it now (the heap is committed as it is touched, pages given back are decommitted).
   ReadProcessMemory on Windows, a plain copy where the window is mapped whole */
int hos_mem_copy_out(uint64_t a, void *dst, uint64_t n);
/* sleep while the guest word at a is expected, at most ms (UINT32_MAX: no limit): 1 woken or changed, 0 the time ran out
   (or no wait on this system, or no word); and wake one sleeper on it, or all. On the same WaitOnAddress as hos_wait_on */
int hos_guest_wait32(uint64_t a, uint32_t expected, uint32_t ms);
void hos_guest_wake32(uint64_t a, int all);
void hos_free(void *p);   /* frees what the host allocated and handed the game (hos_romfs_read's, hos_zs_read_romfs's) */
/* asks the builder that started the game, over its channel, to build it again and start it (restart_to_apply): 1 it
   answered yes (the game then exits normally), 0 no channel, -1 not (host/builder_channel.c) */
int bc_restart_to_apply(void);
int bc_has_channel(void);   /* 1 when the game holds a channel to its builder (host/builder_channel.c) */
int bc_take(long long *rd, long long *wr);   /* the claimed ends to their one owner (host/builder_channel.h) */
int hos_sandbox_confined(void);   /* (host/sandbox.h: the confined game's pads are the builder's, game/game.h game_builder_pads_remote) */
/* ---- what the game's Rust (game/crates/host-sys) needs besides (host/game_call.c) */
/* The game build's named locations (game/crates/game-core's Location): their names, NULL-terminated, and in *at their guest
   addresses, one each; both live for the whole run. gen/locations.c, which the lift writes for every build, answers it
   through the game module's table (host/game_module.c; a build whose tables name none: NULL, *at NULL). */
const char *const *hos_locations_resolved(const uint64_t **at);
/* The calling thread's hos_site_callee (what a replace site's hook stored before its callback), read and set: the game
   module's C thread-local (builder/rt/a64_rt.c), which neither the Rust nor, on Windows, another image can name: through
   the module's table (host/game_module.c). */
uint64_t hos_site_callee_get(void);
void hos_site_callee_set(uint64_t callee);
/* (host/hos_thread.c) The calling thread's CPU time in ns (Windows: from its cycle count; the monotonic clock where the
   system answers neither), and its page faults that waited for the disk so far, -1 where they are not counted */
int64_t hos_thread_cpu_ns(void);
int64_t hos_thread_major_faults(void);
/* (host/hos_thread.c) The calling thread's user-mode CPU time in ns, what the mods' budgets count: Linux RUSAGE_THREAD's
   ru_utime (its page faults and the kernel's zram work are system time, left out); elsewhere, Windows too, its whole CPU
   time (hos_thread_cpu_ns): Windows tells user time apart only in the scheduler's 15.6 ms ticks */
int64_t hos_thread_user_ns(void);
/* (host/hos_thread.c) The three above at once: [0] user ns, [1] CPU ns, [2] major page faults (-1 where not counted); on
   Linux one system call for all three (getrusage), so a script call's start and end read one each */
void hos_thread_usage(int64_t out[3]);
/* The game's folders, UTF-8: the game folder with its separator at the end, "" when not known (host/game_host.c); the RomFS
   folder the game is served from, NULL for a .nup, and the user folder (the saves' and the player's settings), both set
   once at the start before any game thread (host/nn_fs.c, host/hos_main.c) */
const char *hos_game_folder(void);
extern const char *hos_romfs_dir, *hos_user_dir;
/* (host/nn_fs.c) A mod's save profile: folder (a whole path, <saves>/save/.profiles/<name>) keeps the run's saves from now
   on, made and checked as the launcher profile's saves/ is. game_init, before the guest's first instruction; a folder that cannot be used
   ends the start (never the player's own saves instead) */
void hos_saves_profile(const char *folder);
/* Main's place in guest memory (the lift's gen/image.c, copied from the game module's table when it loads): its address (0 when the build has none), its size, and the end of
   its code, where its read-only data starts; and main's NSO build id in hex (hos.h's hos_main_build_id) */
extern uint64_t hos_main_base, hos_main_size, hos_main_code_end;
/* (host/game_host.c) An environment switch's value, NULL when it is not set (what env_on reads, out of line); and a file
   written whole or not at all (hos_atomic_file.h's hos_atomic_write): 1 when path is the new file, 0 when it is as it was */
const char *hos_switch(const char *name);
int hos_write_whole(const char *path, const void *data, size_t size);
/* (host/game_host.c, over the game's channel: game/game.h game_builder_trust) a change of the trust file (the profile's
   trust.json; key "granted" with a JSON array, or "accepted" with a hash) asked of the builder, for a confined game, which
   cannot write the file: 1 kept, 0 refused or failed (the builder keeps only a narrowing, a grant taken back), -1 no
   channel to a builder (the game writes the file itself). The calling thread waits for the answer, at most 30 s */
int hos_trust_set(const char *id, const char *key, const char *value);
/* (host/control.c, host/control.h) a control bridge client the builder listens for, handed over on the game's channel
   (Linux an fd, Windows a handle value): 1 the bridge's from now on, 0 not taken (the caller closes it) */
int hos_control_adopt(intptr_t h);
/* (host/game_host.c) longshot_options.ini written again by the Insert menu's writer, the game side's lines with it: one of
   them changed without the menu */
void hos_options_save(void);
/* (host/game_host.c) Whether the player's input is not the game's now (the Insert menu open, another window in front); and
   whether the key of a Windows key code (VK_*, 1 to 255) is down for the game now: never while the input is not its */
int hos_input_taken(void);
int hos_key_down(int vk);
/* (host/game_host.c, host/rx_backend.c) The key's own state, the input the game's or not (an action's key closing its
   mod's focused window, closeOn); and every key's presses since the last take, all taken at once (out's bit vk: a press of
   it, held or let go since: a tap shorter than a game frame, the control bridge's presses). The game side takes them once
   a frame, every frame, so a press is never kept for a later reader */
int hos_key_held(int vk);
void hos_key_take_presses(uint8_t out[32]);
/* (host/rx_backend.c) Level 0 of a texture of the game's BNTX files (format the BRTI's, width x height pixels, the Switch 2's
   block-linear layout with 2^block_height_log2 GOBs a block, size bytes at data) made RGBA8 into rgba (width * height * 4
   bytes, the values as stored) by the renderer's CPU decoder, for an upscale recipe's job: 1 done, 0 a format it does not
   take, -1 bad data (gpu/vk/vk_api.h's mkwvk_texture_decode_fn); -2 the renderer is not loaded yet (ask again later), -3
   there will be no decoder (no Vulkan back end, or one without it). Any thread */
int hos_texture_decode(uint32_t format, uint32_t width, uint32_t height, uint32_t block_height_log2, const void *data,
                       uint64_t size, uint8_t *rgba);

/* ---- (host/nn_fs.c, host/nn_applet.c) for the game's Rust */
int hos_fs_save_root(char *out, size_t cap);   /* the save folder's host path, held until hos_fs_save_end: 1, or 0 before it is mounted */
void hos_fs_save_end(void);                      /* lets go of what hos_fs_save_root held */
const char *hos_game_language(void);             /* the game's language as the player chose it */
const char *hos_game_language_id(void);          /* that, or the id of a game language a mod adds when it is one */

/* ---- the mods' controller (host/pad_mods.c, host/pad_sdl.c). Buttons are the HID's bits (A 0, B 1, X 2, Y 3, LS 4, RS 5,
   L 6, R 7, ZL 8, ZR 9, Plus 10, Minus 11, Left 12, Up 13, Right 14, Down 15); sticks -32767 to 32767 an axis, y up. Main
   thread (the acquire phase) unless a line says otherwise. The game's reads (host/nn_hid.c npad_states, on whichever
   thread reads) take what is set here through the host's own hook (host/pad_mods.h) */
typedef struct HosPad { int32_t connected; uint32_t buttons; int32_t stick[4]; } HosPad;   /* left x, y, right x, y */
/* Reserving (1) or releasing (0) the native item triggers while a custom item is selected */
void hos_pad_item_use(int selected);
/* Recording (1) or not (0) the player's read at each read of the game's, before any mod */
void hos_pad_watch(int on);
/* That read: 1 with *out, 0 none since watching began, -1 every copy torn (keep the last) */
int hos_pad_last(HosPad *out);
/* What the game reads from now on: *pad in place of the player's when replace, the consume buttons kept from it
   either way; replace 0 and consume 0 give the player's own back. Lapses 250 ms after it was set */
void hos_pad_set(int replace, const HosPad *pad, uint32_t consume);
/* A button held for the game until until_ns (hos_now_ns's clock), the later of this and what it had; _set to exactly
   that (0: let go) */
void hos_pad_press(int button, int64_t until_ns);
void hos_pad_press_set(int button, int64_t until_ns);
/* A mod takes the mouse's movement (1): the mouse look (nn_hid.c mouse_stick, mouse_native.c) leaves it while held */
void hos_pointer_hold(int on);
/* The mouse's movement since the last call, the sensitivity applied: 1 while the window captures the mouse, else 0 */
int hos_pointer_motion(double *dx, double *dy);
/* (host/pad_sdl.c) A mod's rumble, strength 0 to 1 for ms (0 ends it), over the game's own, which resumes after it;
   played by the pads' poll at the Rumble strength row's scale */
void hos_rumble_mod(double strength, int ms);
/* (host/nn_hid.c) The motion the game is handed now (GetSixAxisSensorStates' newest reading), for the mods' pad state:
   1 with the acceleration (G) and the angular velocity (turns a second) in the Switch's frame (x right, y away from the
   player, z out of the face), after the player's Motion rows; 0 while the game is handed a controller lying still
   (Motion controls off, no controller with a gyroscope, the window behind another). Any thread */
int hos_pad_motion(float accel[3], float gyro[3]);
/* (host/pad_sdl.c) Whether a controller with a gyroscope is connected, for the Motion controls row's text: 2 one is, 1 the
   connected one has none, 0 no controller. Any thread */
int hos_sdl_gyro_status(void);
/* (host/prompts.c) The kind of controller the player plays with, as Auto's button prompts tell it (HOS_PROMPT_*: 0 Switch,
   1 Xbox, 2 PlayStation 4, 3 PlayStation 5, 4 Steam Deck, 5 keyboard): the first controller's, an XInput pad's the
   Xbox's, else the keyboard's. Whatever the player's Button prompts row shows. Any thread */
int hos_pad_device(void);

/* ---- the run's switches, the quit and background threads (game/DESIGN.md "Still to port", 3 and 7) */
/* (host/game_host.c) An environment switch set for the rest of the run (setenv; _putenv_s on Windows, UTF-8): the
   host's main thread at the start, before any other thread. 1 set, 0 refused */
int hos_switch_set(const char *name, const char *value);
/* (host/hos_relaunch.c) The game quits with code: rx_close_asked, hos_close_finish (the mods' stores written), then
   ExitProcess(code), on a thread of its own, since the close waits for work of the main thread's: the caller returns at
   once and the game runs on until the exit. Once (a later call does nothing); the game's test mode's end */
void hos_quit(int code);
/* (host/hos_thread.c) The calling thread runs below the game's: below normal priority on Windows, nice 10 on Linux */
void hos_thread_background(void);

/* ---- the mods' network and local IPC (host/net_link.c, over host/net_engine.c's engine). Called by the game side at
   the acquire phase, one call at a time; none waits on the network. The link to the engine is opened at the first
   grant or open (the builder's net channel in a confined game, else the in-process engine's thread), never before. Strings
   and bytes given are copied before the call returns */
enum { HOS_NET_FETCH = 0, HOS_NET_WEBSOCKET = 1, HOS_NET_IPC = 2 };
enum { HOS_NET_OK = 0, HOS_NET_E_REFUSED = 1, HOS_NET_E_ADDRESS = 2, HOS_NET_E_REDIRECT = 3, HOS_NET_E_FAILED = 4,
       HOS_NET_E_TIMEOUT = 5, HOS_NET_E_LIMIT = 6, HOS_NET_E_UNAVAILABLE = 7 };
enum { HOS_NET_EV_OPENED = 1, HOS_NET_EV_DATA = 2, HOS_NET_EV_CLOSED = 3 };
typedef struct HosNetEvent {
    int type;                  /* HOS_NET_EV_* */
    uint32_t conn;
    int result;                /* HOS_NET_OK or HOS_NET_E_* */
    int status;                /* (OPENED, a fetch) the HTTP status */
    int code;                  /* (CLOSED, a WebSocket) the close code, 1006 when not closed cleanly */
    int binary;                /* (DATA) a binary message (an IPC connection's bytes always are) */
    char *url, *headers, *protocol, *reason;   /* the host's, or NULL: headers "name: value\n", names lower case */
    uint8_t *data;             /* (DATA) the host's */
    size_t len;
} HosNetEvent;
/* Whether that kind can be had here: 1 or 0 (a fetch or a WebSocket needs libcurl or WinHTTP, or the builder) */
int hos_net_available(int kind);
/* What mod (the game's number, never 0) may reach: its id ("owner/name"), any origin, net.lan, its granted origins
   ("wss://host[:port]", lower case) and its IPC endpoints' patterns; n 0 and any 0 withdraws it. The builder holds it to
   the mod's own mod.toml (a raw-data manifest is granted nothing). 1 sent, 0 no engine */
int hos_net_grant(uint32_t mod, const char *id, int any, int lan, const char *const *origins, int norigins,
                  const char *const *ipc, int nipc);
/* A connection: kind, url (an endpoint for IPC), a fetch's method, headers and body, a WebSocket's protocols ("a, b"),
   timeout_ms (a fetch's whole request, a handshake, an IPC connect). 1 sent (an OPENED event answers), 0 no engine */
int hos_net_open(uint32_t mod, uint32_t conn, int kind, const char *url, const char *method, const char *headers,
                 const char *protocols, const uint8_t *body, size_t body_len, uint32_t timeout_ms);
/* A WebSocket message or an IPC connection's bytes, queued in order: 1, 0 no engine */
int hos_net_send(uint32_t conn, int binary, const uint8_t *data, size_t n);
/* A connection closed (a WebSocket with code and reason, at most 123 bytes; a fetch abandoned): a CLOSED follows */
int hos_net_close(uint32_t conn, int code, const char *reason);
/* The next event without waiting: 1 (*ev filled: free it with hos_net_event_free), 0 none now, -1 the engine went
   (once: every connection with it, and no new link for 10 s). Every connection's events end with one CLOSED */
int hos_net_poll(HosNetEvent *ev);
void hos_net_event_free(HosNetEvent *ev);

#ifdef __cplusplus
}
#endif

#endif
