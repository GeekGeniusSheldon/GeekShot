/* The Vulkan back end (longshot_vk.dll, longshot_vk.so on Linux) and the game executable: what each gives the other.

   The executable records the game's NVN command buffers (host/nvn_native.c) and calls a renderer through the rx_*
   functions (gpu/render/rx_nvn.h). host/rx_backend.c loads it, the only renderer, hands it the host functions below
   and routes the rx_* calls to the table it returns (without it they go to stand-ins that draw nothing). The DLL
   carries Eden's shader recompiler (gpu/vk/eden, SPIR-V back end) and sirit. */
#pragma once

#include <stdint.h>

#include "../render/rx_nvn.h"   /* (the NVN objects and command records: C) */

#ifdef __cplusplus
extern "C" {
#endif

/* (longshot) what MkwVkHost.take_key_press gives: a press of the window's own keyboard, or one the control bridge sent
   (host/control.c's key command). A bridge press is the game's whatever has the desktop's focus: a windowed test run
   is seldom focused; a real press counts only while the game's window has the focus. */
enum { MKW_VK_KEY_PRESS_OWN = 1, MKW_VK_KEY_PRESS_BRIDGE = 2 };
static inline int mkw_vk_key_press_counts(int taken, int focused) {
    return taken == MKW_VK_KEY_PRESS_BRIDGE || (taken != 0 && focused);
}

#ifdef __cplusplus
#endif

#define MKWVK_API_VERSION 81   /* (81, #2434: main's keyboard_counts (#152) and turf_actor_position (#2772) last on MkwVkHost, turf_stats last on MkwVkRenderer) (80, #2434: builder_perf_send, builder_save_download, builder_open, once broker_*: the names alone) (79, #2434: frame_stats, last: the FPS counter is the system mod fps-counter, on longshot/stats) (78, #2434: startup_view: the game side draws the start-up screen) (77, #2434: no setting, setting_set or renderer_setting_*: the game's settings own every row) (45: Windows Vulkan loader resolver; 46: romfs_read; 47: no romfs_dir; 48: game_menu_rows; 49: the game side's
                                  settings, options lines, Debug actions and post-process passes in its place; 50: the Mods
                                  tab's snapshot; 51: the sandbox broker's members; 52: the mods' UI, ui_snapshot and ui_post,
                                  after the mods_* and cheat_* members; 53: GameSettingRow's default_value; 54: texture packs,
                                  the game side's game_texture_replacement*; 55: the mods' screen effects' reports and the
                                  world layer, game_post_report and game_world_draws; 56: the world layer's models,
                                  game_world_models; 57: the Insert menu's settings as declarations, MkwVkRenderer's
                                  renderer_setting_*; 58: output effects,
                                  GamePass's step/steps/hdr/out and GAME_PASS_OUTPUT_FX at GAME_PASS_PRESENT; 59: the world
                                  drawn for them, GamePass.when and GAME_FILL_WORLD_DRAWN; 60: no CRT or colour-vision
                                  pass kinds (output effects of their mods'), GamePass without params; 61: an output
                                  effect's before/after line, GamePass.split; 62: GAME_OUT_RGBA32F and GamePass.hdr 2,
                                  nits in full floats; 63: the Insert menu's own drawing gone: mod_keys and mods_state
                                  in the Mods tab's seven members' place, no game_cheat_action; 64: the UI's draw list, ui_present,
                                  ui_theme and ui_font; 65: engine_text; 66: UI's input method and clipboard,
                                  text_compose, text_area and clipboard_put; 67: renderer_setting_states, a page's
                                  rows in one call, last; 68: the old mods' UI gone, no ui_snapshot or ui_post; 69: control_state, what
                                  is up for the control bridge's status, last; 70: the settings declarations' texts as
                                  keys and values, MKWVK_TEXT_SEP; 71: the game's settings as a typed snapshot,
                                  settings_apply, and what the renderer alone knows, capabilities and renderer_status,
                                  last: game/settings_abi.h, game/settings_caps.h; 72: the mods' program hooks,
                                  game_program_hooks and game_programs_seen, last, GamePass.program and
                                  GAME_PASS_AFTER_DRAW: game/game.h; 73: scene_rgba16f, last, the scene buffer as
                                  the host picks it, the program hooks' CURVE in FRAGMENT's place, GAME_HOOK_HISTORY
                                  with GameProgramHook's history_* fields after the CONSTANT ones, and wide_sides in
                                  wide_menus' place, the menu sides and worldDrawn told by the game side; 74: the game's
                                  actions typed, renderer_action, and a mod's screen effects listed, renderer_effects, last:
                                  game/settings_caps.h's LsRendererAction and LsEffectStatus; 75: no option: the host
                                  reads its settings from the game's snapshot and the renderer's state from its status; 76: output_preview,
                                  last, the Output resolution's preview driven by the game, and the menu's close held
                                  for the game's question: LS_ACTION_HOLD_CLOSE, LS_ACTION_CLOSE, close_asked) */

enum { OUTPUT_TRIAL_EXPIRED, OUTPUT_TRIAL_PREPARING, OUTPUT_TRIAL_READY, OUTPUT_TRIAL_ACTIVE, OUTPUT_TRIAL_SHOWN };
enum { HOS_MONITOR_CURRENT = 1, HOS_MONITOR_PRIMARY = 2 };
/* (version 73) ultrawide's menu sides at a present (MkwVkHost.wide_sides; game/game.h's GameWideSides) */
typedef struct MkwVkWideSides {
    float x0;        /* the middle 16:9's left edge, a share of the width; 0 with no sides */
    int32_t side;    /* 0 no sides, 1 out of focus, 2 black */
    int32_t possible;/* 1 when the sides may show: the scale pass kept ready */
    int32_t world;   /* 1 when the frame drew the game's world (the output effects' worldDrawn and when) */
} MkwVkWideSides;
/* (version 42) what an input recording does now (MkwVkHost.input_status; host/input_movie.h's HosInputMovieStatus) */
typedef struct MkwVkInputStatus {
    int mode;   /* 0 nothing, 1 recording, 2 playing */
    int started, held, diverged;
    uint32_t frame, end, link_apart, syncs;
    float largest;   /* metres: Link's largest correction */
    char path[512];  /* the file recorded or played; with nothing, the last recording made ("" none) */
    char why[128];   /* why the last playback was given up before its start ("" none) */
} MkwVkInputStatus;
typedef struct MkwVkMonitor {
    char id[512];             /* opaque persistent preference; never a runtime handle or list index */
    char name[256];           /* UTF-8 label, may collide: the UI also shows dimensions */
    int width, height;        /* desktop pixels, not DPI-scaled window coordinates */
    int flags;                /* HOS_MONITOR_* */
} MkwVkMonitor;
/* The option ids of the game's own features (Field of view, Damage taken, the cheats, the HUD's layout...) are the game's:
   game/options.h. The ones here are the renderer's and the host's. Every id is answered by the one option callback. */
#include "../../game/game.h"   /* (and game/options.h, which it includes: the option ids; GameSettingRow, GamePassList) */
/* (longshot) the Motion page's rows (host/pad_sdl.c reads them, vk_replay.cpp's option answers them): Motion controls on
   or off, the horizontal's and the vertical's sensitivity in percent, each turned around, and the deadzone (0 to 2) */
enum { HOS_OPT_GYRO = 18, HOS_OPT_GYRO_SENS_X, HOS_OPT_GYRO_INV_X, HOS_OPT_GYRO_INV_Y, HOS_OPT_GYRO_SENS_Y, HOS_OPT_GYRO_DEADZONE };
/* (longshot) NVIDIA DLSS's camera jitter (host/rx_backend.c, gpu/vk/vk_dlss.cpp): the scene's width and height while DLSS
   draws, 0 when there is to be no jitter, and the jitter sequence's length. 24 on: 18 to 23 are the motion rows' */
enum { HOS_OPT_DLSS_JITTER_W = 24, HOS_OPT_DLSS_JITTER_H, HOS_OPT_DLSS_JITTER_PHASES };
/* (longshot) the Audio tab's rows (host/nn_audio.c reads them every 100 ms): the volume in percent, and no sound while
   another window has the focus */
enum { HOS_OPT_VOLUME = 27, HOS_OPT_MUTE_BACKGROUND };
/* (longshot) Pause in background, HOS_OPT_PAUSE_BACKGROUND, 170 (host/background_pause.c: system/gameplay's
   pause_in_background, read from the game's settings; the number only names it): 1 the game held while its window is
   behind another one or minimised. While it is on, the host keeps the sound off and the controller from playing behind
   other windows (host/nn_audio.c, host/nn_hid.c). HOS_OPT_BACKGROUND_PAUSED, 171: set by the host (rx_option_set), never
   read: the game was held and goes on, so the present after it ends no frame (gpu/vk/vk_fps.cpp). */
enum { HOS_OPT_PAUSE_BACKGROUND = 170, HOS_OPT_BACKGROUND_PAUSED = 171 };
/* (49 and 50 were Walk mode and Walk speed, 97 the Sprint row: the sprint-walk system mod's settings now (game/mods/sprint-walk),
   which keep the numbers only as their legacy ids, for input recordings made before. Not reused) */
/* (longshot) the HDR setting set to Native (host/nn_vi.c QueryDisplayHdrStatus and QueryDisplayHdrPaperWhite; the renderer
   answers from the HDR values it is given): whether the game is told its display is HDR10 (the swapchain is one), and the peak and paper white it is told, in nits */
enum { HOS_OPT_HDR_NATIVE = 40, HOS_OPT_HDR_PEAK, HOS_OPT_HDR_WHITE };   /* (43 and 44 are the game's: game/options.h) */
/* (longshot) the Insert menu's Camera speed: the right stick's camera turn in percent of the game's, 50 to 400 (host/nn_vi.c
   hos_camera_scale, the hook sites camera.*Speed*). 48: after the HDR and Discord rows' 40 to 43, Skip title's 44 and camera centering's 45 */
enum { HOS_OPT_CAMERA_SPEED = 48 };
/* (HOS_OPT_PROMPTS, 46: the Button prompts row, host/prompts.c: 0 Auto, else HOS_PROMPT_* + 1; a change shows at once) */
enum { HOS_OPT_PROMPTS = 46 };
/* (47 was HOS_OPT_HDR_TONEMAP, the renderer's Tone mapper row: the hdr system mod's setting now (game/mods/hdr), which asks
   for the RGBA16F scene itself, MkwVkHost.scene_rgba16f. Not reused) */
/* (HOS_OPT_FPS_CAP, 53: the Game frame rate cap row, host/nn_vi.c fps_refresh reads it at each present:
   -2: 45, -1: 30, 0: 60, 1–5: 90–240, 6: Uncapped; a change applies in play) */
enum { HOS_OPT_FPS_CAP = 53 };
/* Hold-to-toggle's enabled Switch buttons, 1 << HOS_SW_*. Off (zero) by default; the existing option callback. */
enum { HOS_OPT_HOLD_TOGGLE = 54 };
/* (HOS_OPT_KEYBOARD, 99: Controls' Keyboard row, host/nn_hid.c keyboard_counts: 1 On (the default, a keyboard beside a
   controller), 0 Auto (the keyboard's controls and the Insert menu's keys count only while no controller is connected,
   which stops Steam Input's Desktop layout doubling them on a Steam Deck in Desktop Mode), 2 Off. With no controller
   connected the open menu keeps the keyboard whatever the row says, so Off can be undone without a mouse; mouse buttons
   stay independent, and F1 and the enabled Insert shortcut always answer. The renderer's key intake asks the same member,
   so gameplay and the menu answer by one rule (issue #1563). The existing option callback: no new member. 99 because 62 to
   70, 80, 88 and 90 are taken by open pull requests and 93, 97 and 98 are main's) */
enum { HOS_OPT_KEYBOARD = 99 };
/* Audio output: 0 Auto, 1 Stereo, 2 5.1, 3 Mono. Only Mono averages final stereo output live. */
enum { HOS_OPT_AUDIO_OUTPUT = 57 };
/* (HOS_OPT_SPRINT_TOGGLE, 98: the Controls page's Toggle for Sprint, toggle_sprint=: 1, a press of Sprint's key or button
   turns it on and the next or Link's state turns it off (game/mods/sprint-walk); 0, the default: Sprint while held) */
enum { HOS_OPT_SPRINT_TOGGLE = 98 };
/* (HOS_OPT_RENDER_THREAD, 58: whether the render thread runs on this run, 1 or 0, as the renderer resolved it once at the
   start (gpu/vk/vk_replay.cpp async_on: RX_VK_ASYNC=1, or unset and the Insert menu's Threaded rendering On, or its Auto's
   choice). host/nvn_native.c answers the game's present poll at once with it. The existing option callback: no new member.) */
enum { HOS_OPT_RENDER_THREAD = 58 };
/* (HOS_OPT_MOUSE_INVERT_X, 61: Controls' Invert mouse horizontal, 1 on: the mouse's left and right swapped, as option
   8, Invert mouse vertical, swaps its up and down. host/mouse_native.c (the camera's yaw) and host/nn_hid.c (the mouse
   as the right stick) read it by its number, as they read 8. The existing option callback: no new member. 59 is the
   transition autosave's and 60 stays the item wheel's.) */
enum { HOS_OPT_MOUSE_INVERT_X = 61 };
/* (longshot) Vibration: 0 Auto, 1 Basic, 2 Off (host/vibration.h). Auto plays the best each controller can do (a
   DualSense on a cable its voice coils through RenHDrum, a Switch controller its own HD rumble, the others their motors),
   Basic every controller's motors, Off nothing. The strength is option 9, every backend's. 63 and 64: 58 is the render
   thread's, 59 transition autosave, 60 reserved for the item wheel, 61 mouse invert X, 65 native zstd's default; 62 and 66 are free */
enum { HOS_OPT_VIBRATION = 63 };
/* (longshot) What plays the controller used last, written back by the host each poll (host/pad_sdl.c): its kind times 16
   plus what it says (host/vibration.h's VIB_PAD_*, VIB_SAY_*); Test vibration's cell and help read it. */
enum { HOS_OPT_VIBRATION_STATUS = 64 };
/* (HOS_OPT_NATIVE_ZSTD, 65: an unset HOS_NATIVE_ZSTD on this GPU, host/hos_zstd.c: 1 or 2; 0 until the device is made) */
enum { HOS_OPT_NATIVE_ZSTD = 65 };
/* (longshot) Controls' DualSense HD Haptics, 1 on (the default): a DualSense that RenHDrum plays (host/rumble_renhdrum.c)
   taps its speaker and kicks back its held L2/R2 from the game's vibration, the motors' heavy hits a little deeper; 0
   its voice coils only, as before. host/pad_sdl.c reads it by its number each poll. The existing option callback: no new
   member. 93: 62 to 70, 80, 88 and 90 are taken by open pull requests */
enum { HOS_OPT_DS_HD_HAPTICS = 93 };
/* (longshot) the Controller speaker page (host/pad_speaker.c), a block of its own from 140 (the numbers below are taken by
   main or by open pull requests). HOS_OPT_PAD_SPEAKER_VOLUME, 140: its volume in percent. 141 to 152 were the kinds of
   sound's rows, the controller-speaker system mod's settings now (game/mods/controller-speaker): never used again */
enum { HOS_OPT_PAD_SPEAKER_VOLUME = 140 };
/* (HOS_OPT_PAD_SPEAKER_SYNC, 153: the Controller speaker page's Controller sync, -100 to 150 ms: above 0 the pad's sound
   held back by that much more, for a TV that plays later than the pad; below 0 the TV's copy of the Controller + TV
   sounds held back instead, for a pad that plays later than the TV. host/pad_speaker.c, host/nn_audio.c) */
enum { HOS_OPT_PAD_SPEAKER_SYNC = 153 };
/* (HOS_OPT_PAD_SPEAKER_HEADPHONES, 154: Headphones on the controller, 0 Off, 1 the controller's sounds, 2 all sound;
   HOS_OPT_PAD_SPEAKER_HEADPHONE_VOLUME, 155: their volume in percent. host/pad_speaker.c) */
enum { HOS_OPT_PAD_SPEAKER_HEADPHONES = 154 };
enum { HOS_OPT_PAD_SPEAKER_HEADPHONE_VOLUME = 155 };
/* (longshot) not a row: rx_option_set(HOS_OPT_OPTIONS_SAVE, 1) asks the menu to write longshot_options.ini again, as a row's
   change does, when the game side changed one of its own lines in it without the menu (a mod set a setting kept there:
   host/game_host.c hos_options_save). Far past the rows' numbers */
enum { HOS_OPT_OPTIONS_SAVE = 3999 };
/* (longshot) not a row: LsRendererStatus.memory_tier (HOS_OPT_MEMORY_TIER the old id) is the memory tier the Quality preset and Auto picked
   (1 Minimum ... 5 Ultra; 0 not known yet), for the game side's choices made by it (Shadow resolution's Auto) */
enum { HOS_OPT_MEMORY_TIER = 3998 };
/* (longshot) not a row: LsRendererStatus.render_state (HOS_OPT_RENDER_STATE the old id) is the renderer's state now, for longshot/gfx's
   gfx.renderer(): bit 0 an HDR10 swapchain (the Insert menu's HDR presenting), bit 1 the game's own HDR10 picture presented
   (Native HDR: present_native_pq), bit 2 the Insert menu open. Its tier is HOS_OPT_MEMORY_TIER's */
enum { HOS_OPT_RENDER_STATE = 3997 };
enum { HOS_RENDER_HDR = 1, HOS_RENDER_NATIVE_HDR = 2, HOS_RENDER_MENU_OPEN = 4 };
/* (longshot) not a row: LsRendererStatus.upscaler (HOS_OPT_UPSCALER the old id) is the vendor's upscaler that runs now, one of HOS_UPSCALER_*
   (DLAA is DLSS's, FSR 3.1 and FSR 4 are FSR; the game's own network and Off are NONE), for longshot/settings-host's
   state().upscaler: the About page's trademark line */
enum { HOS_OPT_UPSCALER = 3995 };
enum { HOS_UPSCALER_NONE = 0, HOS_UPSCALER_DLSS = 1, HOS_UPSCALER_FSR = 2, HOS_UPSCALER_XESS = 3 };
/* (longshot) not a row: rx_option_set(HOS_OPT_RESHADE_SPLIT, v) sets the ReShade preset's before/after line, v ten-thousandths
   of the width from the left (0 to 10000; -1 none), for longshot/gfx's gfx.setReShadeSplit (reshade::set_split) */
enum { HOS_OPT_RESHADE_SPLIT = 3996 };

/* (longshot) the controls' names (host/nn_hid.c, host/pad_sdl.c, the pad_ and key_ lines of longshot_options.ini):
   the Switch's buttons in nn::hid's bit order, and a gamepad's inputs by position (the bottom face button first:
   A on an Xbox pad, cross on a DualSense). Keep the saved position values when adding inputs. */
enum { HOS_SW_A, HOS_SW_B, HOS_SW_X, HOS_SW_Y, HOS_SW_LS, HOS_SW_RS, HOS_SW_L, HOS_SW_R, HOS_SW_ZL, HOS_SW_ZR,
       HOS_SW_PLUS, HOS_SW_MINUS, HOS_SW_LEFT, HOS_SW_UP, HOS_SW_RIGHT, HOS_SW_DOWN, HOS_SW_N };
enum { HOS_PAD_SOUTH, HOS_PAD_EAST, HOS_PAD_WEST, HOS_PAD_NORTH, HOS_PAD_BACK, HOS_PAD_GUIDE, HOS_PAD_START,
       HOS_PAD_LSTICK, HOS_PAD_RSTICK, HOS_PAD_LSHOULDER, HOS_PAD_RSHOULDER, HOS_PAD_UP, HOS_PAD_DOWN, HOS_PAD_LEFT,
       HOS_PAD_RIGHT, HOS_PAD_LTRIGGER, HOS_PAD_RTRIGGER, HOS_PAD_RPADDLE1, HOS_PAD_LPADDLE1,
       HOS_PAD_RPADDLE2, HOS_PAD_LPADDLE2, HOS_PAD_N };
/* (longshot) the inputs that have prompt artwork (host/prompts.c, builder/crates/build-assets/src/prompts's PADS): the prompt font's code
   points go by this count, so the paddles past it show their Switch button's default icon */
enum { HOS_PAD_ART_N = HOS_PAD_RTRIGGER + 1 };
/* (longshot) a DualShock 4's or DualSense's touchpad click, which opens the Insert menu as F1 does (host/pad_sdl.c,
   gpu/vk/vk_menu.cpp): its own bit past HOS_PAD_N, so it is not one of the inputs the Controls page binds */
enum { HOS_PAD_TOUCHPAD = 31 };
/* HOS_BIND_SPRINT_AUTO gets/sets the packed provenance of Sprint's automatic bindings (button and slot unused).
   HOS_BIND_SPRINT_BEGIN starts a layout update, finished by HOS_BIND_SPRINT_ON setting Sprint to 1 or 0.
   HOS_BIND_SPRINT_TOGGLE publishes the Controls page's toggle mode. Input reads these values and bindings together
   (button and slot unused). */
enum { HOS_BIND_PAD, HOS_BIND_KEY, HOS_BIND_SPRINT_AUTO, HOS_BIND_SPRINT_ON, HOS_BIND_SPRINT_BEGIN, HOS_BIND_SPRINT_TOGGLE };
enum { HOS_SPRINT_AUTO_KEY = 1, HOS_SPRINT_AUTO_B = 2, HOS_SPRINT_AUTO_PAD = 4, HOS_SPRINT_AUTO_LS_SHIFT = 3 };
/* rebind_control's approved flags, above every row's bit (HOS_REBIND_ONE_KEY: a key binds that slot alone, else slot 0
   with the second key cleared, as the Controls grid's one key cell) */
#define HOS_REBIND_ONE_KEY (UINT64_C(1) << 61)
#define HOS_REBIND_PROBE (UINT64_C(1) << 62)
#define HOS_REBIND_SWAP (UINT64_C(1) << 63)
/* (longshot) the controller faces of the button prompts (host/prompts.c): the Switch, then builder/crates/build-assets/src/prompts/faces.rs FACES' order,
   then the keyboard's (builder/crates/build-assets/src/prompts/keys.rs: the keys bound, not the pad inputs); the Button prompts row's value is one more (0
   Auto) */
enum { HOS_PROMPT_SWITCH, HOS_PROMPT_XBOX, HOS_PROMPT_PS4, HOS_PROMPT_PS5, HOS_PROMPT_STEAMDECK, HOS_PROMPT_KEYBOARD, HOS_PROMPT_N };
/* (longshot) what of the button prompts follows a new face or new controls at once (MkwVkHost.prompts_live, a bit each):
   the textures (the ocarina's notes, the Talk ring's letters, the System page's controller), the layouts (the Talk ring's
   places, the ocarina hint's spacing), the icons in texts; the rest at the next start */
enum { HOS_PROMPTS_LIVE_TEXTURES = 1, HOS_PROMPTS_LIVE_LAYOUTS = 2, HOS_PROMPTS_LIVE_TEXTS = 4, HOS_PROMPTS_LIVE_ALL = 7 };
/* after the Switch's buttons: the left stick's and the camera's directions, keys only (HOS_BIND_KEY), and Walk (while its
   key is held, the movement keys tilt the left stick less: host/nn_hid.c walk_held). The ocarina's five note controls
   take a gamepad input too, and share it: a note's key can be some other control's key at once, host/nn_hid.c has_pad.
   The HUD shortcut (keys and gamepad inputs, its own: host/nn_hid.c hud_pad_mask). Then Sprint, keys and gamepad inputs,
   which sets the game's dash input in Link's flags (game/mods/sprint-walk: the game's run after a roll) */
enum { HOS_KEY_MOVE_UP = HOS_SW_N, HOS_KEY_MOVE_DOWN, HOS_KEY_MOVE_LEFT, HOS_KEY_MOVE_RIGHT, HOS_KEY_CAM_UP,
       HOS_KEY_CAM_DOWN, HOS_KEY_CAM_LEFT, HOS_KEY_CAM_RIGHT, HOS_KEY_OC_NOTE_L, HOS_KEY_OC_NOTE_R,
       HOS_KEY_OC_NOTE_A, HOS_KEY_OC_NOTE_Y, HOS_KEY_OC_NOTE_X, HOS_KEY_WALK, HOS_KEY_TOGGLE_HUD, HOS_KEY_SPRINT, HOS_KEY_N };

/* (longshot) the mouse over the window while it is free (not captured): the Insert menu's (host/display.c,
   host/posix/display_sdl.c). x and y: the cursor in the window's pixels, of a window width x height pixels (the
   swapchain's, as a rule); held: the buttons down now, pressed: those pressed since the last read (1 left, 2 right,
   4 middle); wheel: the wheel's notches since then, away from the player positive */
enum { HOS_MOUSE_LEFT = 1, HOS_MOUSE_RIGHT = 2, HOS_MOUSE_MIDDLE = 4 };
typedef struct MkwVkPointer {
    int32_t x, y, width, height;
    uint32_t held, pressed;
    int32_t wheel;
} MkwVkPointer;


/* (longshot, version 22) typed text for the Insert menu's text fields (MkwVkHost.take_text, host/rx_backend.c): a character
   comes as its Unicode code point, an editing key as HOS_TEXT_KEY | its Windows key code (VK_LEFT, VK_RIGHT, VK_HOME, VK_END,
   VK_BACK, VK_DELETE, VK_RETURN, VK_ESCAPE). The focus take_text is given: none, a field has the keyboard, or that and a paste
   asked (the clipboard's first line comes as typed) */
enum { HOS_TEXT_KEY = 0x40000000 };
enum { HOS_TEXT_OFF, HOS_TEXT_ON, HOS_TEXT_PASTE };

/* what the executable gives the back end */
typedef struct MkwVkHost {
    uint32_t version;   /* MKWVK_API_VERSION */
    void (*log)(const char *line);
    /* guest memory: the window, and GPU addresses (pools, below 1 TB the guest address itself) */
    uint8_t *(*guest_base)(void);
    uint64_t (*guest_size)(void);
    uint8_t *(*gpu_ptr)(uint64_t gpu, uint64_t *avail);
    uint64_t (*gpu_guest)(uint64_t gpu);
    int (*gpu_read)(uint64_t gpu, void *dst, uint64_t n);
    int (*gpu_write)(uint64_t gpu, const void *src, uint64_t n);
    /* guest pages written since the last call (the soft write watch): count, page numbers in *pages (freed with
       free_pages) */
    int64_t (*collect_written)(uint32_t **pages);
    void (*free_pages)(uint32_t *pages);
    void (*mark_written)(const void *p, uint64_t n);
    /* clocks: the guest tick (31.25 MHz from the start), host ns */
    uint64_t (*ticks)(void);
    int64_t (*now_ns)(void);
    /* NVN texture layouts (nvn_tex.c) */
    void (*tex_layout)(const nvn_texdesc *d, nvn_texlayout *o);
    uint64_t (*tex_level_offset)(const nvn_texdesc *d, unsigned level);
    int (*fmt_bpb)(int format, int *bw, int *bh);
    void (*tex_level_tiles)(const nvn_texdesc *d, unsigned level, unsigned *tile_h, unsigned *tile_d);
    uint32_t (*tex_linear_stride)(const nvn_texdesc *d);
    int (*depth_minus_w)(void);
    /* the memory pools ({guest start, size} each; returns the count, at most max) and a number that changes with
       them (host/nvdrv.c) */
    int (*gpu_pools)(uint64_t (*out)[2], int max);
    uint32_t (*maps_generation)(void);
    /* a number that changes with every mapping of NVN's virtual pools' pages (MapVirtual: sparse textures) */
    uint32_t (*vmap_generation)(void);
    /* the logical processors kept from the game's threads, for the replay thread (0: none) */
    uint64_t (*reserved_cpus)(void);
    /// The soft write watch's marks within [ranges[i][0], ranges[i][1]) only, read and cleared (free with free_pages)
    int64_t (*collect_written_in)(const uint64_t (*ranges)[2], int n, uint32_t **pages);
    /// Zeroed guest memory of the renderer's own (address space above the heap, never freed; 0 when none is left):
    /// what the NVN driver keeps in GPU memory of its own, such as its constant banks
    uint64_t (*guest_alloc)(uint64_t size);
    /// (debugging) CPU writes to [guest, guest + size) logged with the writer's guest call stack (a page watch)
    void (*watch_guest_writes)(uint64_t guest, uint64_t size);
    /* (longshot) the gamepads' inputs held now (1 << HOS_PAD_*), whatever they are bound to: the Insert menu's
       (host/nn_hid.c) */
    uint32_t (*pad_raw)(void);
    /* (longshot) the controls, for the Insert menu's Controls page. button: the Switch's, HOS_SW_*; set HOS_BIND_PAD:
       the gamepad inputs that press it (HOS_PAD_* positions, -1 none; slots 0 and 1); set HOS_BIND_KEY: the keys that
       do (Windows key codes, 0 none; slots 0 and 1; a mouse button's too, and HOS_KEY_* past the Switch's buttons).
       bind with button -1: all back to their defaults.
       (version 19: HOS_BIND_PAD takes the ocarina's note rows too, HOS_KEY_OC_NOTE_*, which start unset;
       version 37: and Sprint, HOS_KEY_SPRINT, a key and a gamepad input of its own) */
    int (*binding)(int set, int button, int slot);
    void (*bind)(int set, int button, int slot, int code);
    /// Display aspect of the presented picture, after crop: the camera aspect applied at startup.
    /// Zero means no override; the renderer then fits the cropped texture's pixel aspect.
    float (*aspect_ratio)(void);
    /* One press of `key` (a Windows virtual key) taken from the window's queue: 0 none, MKW_VK_KEY_PRESS_OWN a press in
       the window, MKW_VK_KEY_PRESS_BRIDGE one the control bridge's key command sent (a test's keyboard). */
    int (*take_key_press)(int key);
    /* (longshot) the free mouse (MkwVkPointer), read and its presses and wheel cleared: 1 when the cursor is over the
       window and the window has the focus. The Insert menu releases the mouse while it is open: WM_APP + 8 to the
       window, wParam 1 open, 0 closed (the capture it had then comes back) */
    int (*pointer)(MkwVkPointer *out);
    /* (longshot) the microphones for the game's input streams (host/nn_audio_in.c), for the Insert menu's Microphone row:
       how many there are (listing them again), one's name, and the row's choice: mode 0 off, 1 the system's default, 2 the
       microphone of that name (index: its place in the list, -1 while it is not plugged in) */
    int (*mic_count)(void);
    const char *(*mic_name)(int index);
    void (*mic_select)(int mode, const char *name, int index);
    /* (longshot) the controllers' motion sensors, for the Insert menu's Motion controls row (host/pad_sdl.c): 0 no
       controller, 1 controllers with no gyroscope, 2 one with a gyroscope */
    int (*gyro_status)(void);
    /* (longshot) the log lines queued so far written out now (host/hos_thread.c log_queue): before the back end ends
       the process itself (replay_fatal), so a device lost's report is not lost with it */
    void (*log_flush)(void);
    /* (longshot) the controller face of the button prompts the game was given at its start (host/prompts.c): HOS_PROMPT_*;
       -1 none (the game's own icons), or not chosen yet */
    int (*prompt_face)(void);
    /* (version 73, longshot) each present: the sides of the middle 16:9 to show out of focus or black, and whether the
       frame drew the game's world, as the game side's widescreen system mod decides them (MkwVkWideSides) */
    void (*wide_sides)(MkwVkWideSides *out);
    /* (version 15, longshot) the FPS counter's Breakdown (gpu/vk/vk_fps.cpp): time asleep so far, in ns (host/hos_thread.c):
       [0] the game's present poll, waiting for its frame's GPU work; [1] the window's acquire pacing the frames (both whichever
       thread they are on), and the calling thread's other guest sleeps. Asked by the thread that presents, at its present */
    void (*slept_ns)(int64_t out[2]);
    /* (version 15, longshot) whether the host times those sleeps: 1 while the Breakdown shows, 0 (the default) costs nothing */
    void (*fps_timing)(int on);
    /* (version 17, longshot) what of the button prompts a change of face or controls reaches at once (host/prompts.c):
       HOS_PROMPTS_LIVE_* bits; 0 none (a mod's files, built without the prompts, or not loaded yet) */
    int (*prompts_live)(void);
    /* (version 20, longshot) the main screen's size in pixels, as host/hos_main.c takes its shape at the start (Windows: the
       primary's; Linux: SDL's primary desktop), for the Insert menu's Aspect ratio and Output resolution rows: 0 when not known */
    int (*screen_size)(int *width, int *height);
    /* (version 22, longshot) the Insert menu's text fields (21 added the renderer's nvn_program_created).
       focus HOS_TEXT_OFF while none has the keyboard (the window takes no text then: no input method opens over the game,
       and what was queued is dropped), HOS_TEXT_ON while one has it,
       HOS_TEXT_PASTE to paste the clipboard's first line into it; then what was typed since the last call into out, at most
       max, in order (characters and HOS_TEXT_KEY editing keys, repeats included; Ctrl+V and Shift+Insert paste): the count.
       host/display.c (WM_CHAR, WM_KEYDOWN) and host/posix/display_sdl.c (SDL's text input and key events) put them in */
    int (*take_text)(int focus, uint32_t *out, int max);
    /* (version 23, longshot) the player's settings file, longshot_options.ini in the user folder (host/options_path.c): the
       Insert menu's (gpu/vk/vk_menu.cpp ini_path) and the switches its rows read before it loads. "" when none could be chosen:
       every row at its default, and nothing saved */
    const char *(*options_path)(void);
    /* Version 24: playback metadata and requests, appended after version 23's settings path.
       Only the audio thread changes playback handles.
       info copies an opaque ID and UTF-8 name. State: 1 default fallback, 2 environment override, 4 no output. */
    int (*audio_output_count)(void);
    int (*audio_output_info)(int index, char *id, int id_capacity, char *name, int name_capacity);
    void (*audio_output_select)(const char *id);
    int (*audio_output_state)(void);
    /* Version 25: explicit microphone test; gain 0..400 percent, levels[2] pre/post gain peak permille.
       Call every menu tick (enabled=0 releases only the test reference). Does not play or save capture.
       Result: 1 testing, 2 capture open, 4 default fallback, 8 fresh samples, 16 clipping, 32 mic Off. */
    int (*mic_test)(int enabled, int gain, int *levels);
    /* (version 26, longshot) the performance summary (gpu/vk/perf_report.cpp), asked about once a second while the launcher's
       Send performance statistics is ticked: the map Link is in and his age ("Kokiri Forest (child)", as the log's map: line;
       "" before a save is loaded) into map, and the movies' totals so far (host/nn_video.c): [0] pictures shown, [1] skipped to
       keep up with the sound, [2] shown late (over 50 ms after the one before), [3] decoding time in ns, [4] decoders that did
       not start (another one took over). Returns the build's version (LONGSHOT_VERSION).
       Version 30: and Link's pose, for the one-second samples: pose = {x, y, z} his world position (game units), then the
       gameplay camera's {yaw, pitch} (radians: yaw 0 toward +z and pi/2 toward +x, in [-pi, pi]; pitch above 0 looking up, in
       [-pi/2, pi/2]), exact (perf_report.h sends them as cells and bins). *has_pose is 1 only when they are current: 0 unless
       perf_tracking(1) was called, 0 while Link isn't updating (the title, the file select, a load: nothing set in the last
       second), while no map is set (map is empty), while an event plays (a cutscene) and from a change of the map until his
       next update, or when camera zero isn't the gameplay view */
    const char *(*perf_info)(char *map, int cap, int64_t movie[5], float pose[5], int *has_pose);
    /* Version 27 (longshot): the frame trace's main-thread columns (RX_VK_FRAME_TRACE, gpu/vk/vk_replay.cpp): the game's main
       thread's (sead::MainThread) time so far, in ns: [0] waiting for a virtual core, [1] blocked in a wait or sleep, both
       counted while fps_timing is on, [2] its CPU time. 0 before the game names that thread */
    int (*main_thread_times)(int64_t out[3]);
    /* Version 28 (longshot): a C++ allocation of the renderer's refused for 5 s (its new_handler, gpu/vk/vk_main.cpp
       new_refused, tried again meanwhile): the host's out-of-memory line and notice, waited for, then the game stops, as for the
       host's own allocations (host/mkw_glue.c hos_alloc_gave_up). what names it in the log. Does not return */
    void (*out_of_memory)(const char *what);
    /* Version 29: named fullscreen output selection. Snapshot metadata is copied; empty ID means the
       current window's screen. select queues work to the window thread, never moves it here.
       The saved preference may be unavailable; flags describe the actual current/primary screen. */
    int (*monitor_count)(void);
    int (*monitor_info)(int index, struct MkwVkMonitor *out);
    void (*monitor_select)(const char *id);
    /* Version 30: the opt-in performance sample is being collected (1, at the first frame with the tick on) or not (0: the
       tick undone, the exit); the host reads Link's pose only while enabled, and forgets it at 0. */
    void (*perf_tracking)(int enabled);
    /* (version 32, longshot) a short rumble on the controllers at the Rumble strength as it is now: the Insert menu's row plays it when
       it is changed (host/pad_sdl.c) */
    void (*rumble_test)(void);
    /* (version 33, longshot) the NFC tags of the player's folder (host/nn_nfp.c), for the Insert menu's NFC tab: how many there
       are (listing them again), one's name (its file's, without the ending), one held to the reader (index; -1: taken away;
       returns 0 when its file is not an NFC tag's), and what the reader is doing (bits: 1 the game uses NFC tags, 2 it waits for
       one now, 4 one is held to it, 8 the game has read it), and the folder */
    int (*nfc_count)(void);
    const char *(*nfc_name)(int index);
    int (*nfc_tap)(int index);
    int (*nfc_state)(void);
    const char *(*nfc_dir)(void);
    /* (version 33) a tag on the Switch 2 Pro Controller's reader copied into that folder (host/nn_nfp.c, host/pad_switch2.c):
       start 1 begins a scan; returns 0 none, 1 looking for a tag, 2 saved (nfc_scan_name: its file's name), 3 no tag in ten
       seconds, 4 the tag is not a figure's, 5 no such controller over USB, 6 it could not be read or written,
       7 controller scanning is unavailable in the sandbox */
    int (*nfc_scan)(int start);
    const char *(*nfc_scan_name)(void);
    /* (version 34, longshot): the A/B within one run (host/hos_ab.c, HOS_AB), for the frame trace's ab_side column: the side
       of the frame from from_ns to to_ns (the host's clock, now_ns; from_ns 0 when not known): -1 outside the A/B (none set,
       its warm-up), 0 the switch's normal value, 1 the A/B's, 2 or 3 those sides in a transition (a flip inside the frame,
       or less than 0.3 s before its end), which scripts/perf.py ab leaves out */
    int (*ab_frame)(int64_t from_ns, int64_t to_ns);
    /* (version 63, longshot) the mods in play, the Mods tab being the mods-tab system mod's (game/game.h): mod_keys, the keys
       each mod with a page binds, a line a mod: its UI id, its debug page's key ("" none), then its keybind settings' keys,
       tab-separated, into out (cap bytes, NUL-ended), returning the bytes the whole text needs; mods_state, the serial of the
       permission prompt waiting for an answer (0 none: the menu opens for the hosted tree to show it) and a number for the
       mods' order and switches (0 while they are the start's: the restart question names them). Any thread */
    size_t (*mod_keys)(char *out, size_t cap);
    void (*mods_state)(uint32_t *prompt, uint64_t *changed);
    /* (version 36, longshot) a renderer switch's value under that A/B (host/hos_ab.c hos_ab_value): normal outside the A/B, on
       side 0 and for any other name; the A/B's value on side 1 when name is its switch. name is a string literal (the host
       keeps the names it has seen by their address). gpu/vk/vk_draw.cpp asks for RX_VK_MESH_CONV at each recording's start,
       so HOS_AB=RX_VK_MESH_CONV=<v> measures the indirect mesh draws' conversion one way against the other */
    int (*ab_value)(const char *name, int normal);
    /* Version 41: request a live output preview. */
    int (*output_preview_request)(uint32_t width, uint32_t height);
    /* (version 42, longshot) input recordings (host/input_movie.c), for the Insert menu's Debug tab (gpu/vk/menu/
       input_recording.cpp). input_record: start 1 a recording to the player's recordings folder from Link's next update, 0 its
       stop; 1 done, 0 something is recorded or played already. input_play: start 1 the recording at path (NULL: the last
       made, or the folder's newest), put back at every sync-th update (HOS_INPUT_SYNC's; 0 never), 0 its stop; 1 started,
       0 busy, -1 none, -2 it starts on a map no teleport goes to. input_status: what is recorded or played now.
       input_recording: the i-th newest of the recordings folder (its path), 0 past the last */
    int (*input_record)(int start);
    int (*input_play)(int start, int sync, const char *path);
    void (*input_status)(MkwVkInputStatus *out);
    int (*input_recording)(int i, char *out, size_t cap);
    /* Version 43: restore one control's default bindings. Returns 0 if another row owns a needed input. */
    int (*reset_binding)(int button);
    /* Version 43: apply the Controls menu's rebind only if the conflicting rows match approved.
       On conflict, return 0 and report a bit per affected HOS_KEY_* or HOS_SW_* row.
       HOS_REBIND_PROBE in approved: only report the conflicts (1 none, 0 some), change nothing. HOS_REBIND_SWAP: each
       conflicting row gets the slot's old input where it had the new one (cleared when the slot had none).
       HOS_REBIND_ONE_KEY: HOS_BIND_KEY sets that slot alone. */
    int (*rebind_control)(int set, int button, int slot, int code, uint64_t approved, uint64_t *conflicts);
    /* Version 44: whether the row's bindings match its current reset defaults. */
    int (*binding_is_default)(int button);
    /* (version 45) Resolve vkGetInstanceProcAddr through the executable on Windows. */
    uintptr_t (*vulkan_loader_proc)(void);
    /* (version 46, longshot) a whole file of the game's RomFS (host/romfs.h: the .nup's index, or a romfs folder), by its
       path there: malloc'd, *n its size; NULL when there is none or it is larger than limit. Freed with romfs_free. The
       renderer's only way to the game's files (the overlays' menu font: gpu/vk/vk_paint.cpp) */
    uint8_t *(*romfs_read)(const char *rel, size_t *n, size_t limit);
    void (*romfs_free)(void *p);
    /* (version 49, longshot) the game side (game/game.h, the game's Rust in the executable), which the renderer's module
       reaches only through this table. The game's settings, every system mod's (GameSettingRow), which the renderer reads by
       key (gpu/vk/vk_menu.cpp menu_game_setting, menu_game_set): their rows (valid until settings_generation has changed twice), a value
       by key as an int, a set as the player's, a value's text and its hint. The options file's lines: each line read handed
       over, and the game's own lines to write back (gpu/vk/vk_menu.cpp's load and save). (Version 63: no Debug tab action:
       those are the cheats mod's rows.) The post-process passes to draw this frame (the mods' screen and output effects:
       game_post_passes).
       Any thread. Version 48's game_menu_rows (game/menu/rows.c) is gone: those rows are system mods' settings */
    uint64_t (*game_settings_generation)(void);
    int (*game_setting_count)(void);
    const struct GameSettingRow *(*game_setting_row)(int i);
    int (*game_setting_get)(const char *key);
    void (*game_setting_set)(const char *key, int value);
    void (*game_setting_text)(const char *key, int value, char *out, size_t cap);
    void (*game_setting_hint)(const char *key, int value, char *out, size_t cap);
    void (*game_options_load)(const char *key, const char *value);
    const char *(*game_options_key)(int i);
    void (*game_options_value)(const char *key, char *out, size_t cap);
    int (*game_options_has)(const char *key);
    const GamePassList *(*game_post_passes)(void);
    /* (version 51, longshot; named builder_* since 80) what the renderer asks the builder for, every run being confined: the builder's ops
       over the game's channel (builder_perf_send, builder_open: build_driver::game_ops) (game/game.h game_builder_*;
       docs/dev/reference/sandbox.md#what-the-builder-does-for-the-game), each -1 when none serves the game (the renderer then
       does it itself, as before). builder_perf_send: a performance
       summary's file (path, UTF-8) posted to longshot_version.txt's perf_reports= address: the HTTP status, 0 no answer.
       builder_save_download: size bytes at data saved as name (longshot-<...>.zip) in the player's Downloads folder, else the
       home folder (*where 1), the folder opened when show: 1 saved, the folder in dir (cap bytes), 0 refused or failed.
       builder_open: a https link under Longshot's pages opened in the browser: 1 opened, 0 not. Any thread but a frame's: each
       waits for the answer (a summary's send up to 45 s) */
    int (*builder_perf_send)(const char *path);
    int (*builder_save_download)(const char *name, const void *data, size_t size, int show, char *dir, size_t cap, int *where);
    int (*builder_open)(const char *what);
    /* (version 54, longshot) texture packs (game/game.h's game_texture_replacement*; gpu/vk/texture_pack.h has the renderer's
       rules, docs/dev/reference/architecture.md#texture-packs-replace-at-upload the why): replacement i of the packs that are
       on, 1 with it in *out, 0 past the last (0 for i = 0: no pack, and the renderer adds nothing for them). The pack's
       image of replacement i decoded to RGBA8, *w x *h, no side over max_side (NULL when it cannot be read, and the game
       side's log says why), given back with game_texture_replacement_free. Any thread */
    int (*game_texture_replacement)(int i, struct GameTextureReplacement *out);
    void *(*game_texture_replacement_image)(int i, uint32_t max_side, uint32_t *w, uint32_t *h);
    void (*game_texture_replacement_free)(void *pixels);
    /* (version 55, longshot) the mods' screen effects and world layer (game/game.h; gpu/vk/vk_effects.cpp and
       vk_world_layer.cpp draw them, docs/dev/reference/architecture.md#screen-effects and #the-world-layer). A mod's effect
       is a GAME_PASS_SHADER pass of game_post_passes: game_post_report says what the renderer made of it (GAME_PASS_RUNNING
       ..., its GPU time last frame in us, why it stopped), from the thread that presents, when that changes. The world
       layer's shapes to draw (game_world_draws: valid until its generation has changed twice; the renderer copies what it
       draws at once). Any thread */
    void (*game_post_report)(uint64_t id, int state, uint32_t gpu_us, const char *why);
    const GameWorldList *(*game_world_draws)(void);
    /* (version 56, longshot) the world layer's models (game/game.h's GameWorldModelList: each a mod's glTF mesh at a
       transform; gpu/vk/world_models.h copies each mesh once by its id, vk_world_layer.cpp draws them in the scene before
       the shapes). Published with the shapes, the same generation, valid until it has changed twice. Any thread */
    const GameWorldModelList *(*game_world_models)(void);
    /* (version 64, longshot) UI, the mods' UI in Rust (game/game.h's game_ui_*, the frame's and
       the input's layout gpu/vk/ui_draw.h, the contract docs/dev/reference/ui-draw-list.md): ui_present hands this
       present's input to the game side's UI thread and gives the newest frame it finished, the renderer's until the next call
       (NULL: nothing to draw), its asks in *out; called by one present at a time, from whichever thread makes it
       (gpu/vk/vk_ui.cpp). ui_theme: the
       Menu theme its tokens resolve against; ui_font: a font's bytes (copied) for its fallbacks. Any thread */
    const struct MkwUiFrame *(*ui_present)(const struct MkwUiInput *in, uint32_t width, uint32_t height,
                                             struct MkwUiOutput *out);
    void (*ui_theme)(int theme);
    void (*ui_font)(const unsigned char *data, size_t len);
    /* (version 65, longshot) the engine's own texts in a language (game/strings/<lang>.json, longshot-game engine_text.rs):
       english in lang (a menu language code, "fr", "pt-BR"), down its first part, else english itself; the string stays
       valid for the run. What the renderer draws itself: the start-up screen, the FPS counter, the menu frame's prompts.
       Any thread */
    const char *(*engine_text)(const char *lang, const char *english);
    /* (version 66, longshot) UI's text fields (gpu/vk/vk_ui.cpp), while take_text is given HOS_TEXT_ON: text_compose, the
       input method's composition being typed (UTF-8 into out, at most max bytes, cut at a character; its caret in bytes into
       *caret, -1 its end): its length, 0 none. text_area: where the field's caret is (left, top, right, bottom in pixels of
       a target width x height), for the input method's windows. clipboard_put: len bytes of UTF-8 (copied) on the system's
       clipboard (a field's selection copied or cut). Each on the thread that presents; the window's thread does the rest */
    int (*text_compose)(char *out, int max, int *caret);
    void (*text_area)(const float rect[4], uint32_t width, uint32_t height);
    void (*clipboard_put)(const char *utf8, size_t len);
    /* (version 72, longshot) the mods' program hooks (game/game.h's GameProgramHookList: gfx.programs; gpu/vk/program_hooks.h
       takes them, docs/dev/reference/architecture.md#program-hooks): the list, valid until its generation has changed
       twice (any thread), and once a present the watched programs' presents since each was drawn (the thread that
       presents) */
    const GameProgramHookList *(*game_program_hooks)(void);
    void (*game_programs_seen)(const uint64_t *programs, const int64_t *ago, uint32_t n);
    /* (version 73, longshot) whether the scene buffer is RGBA16F now, not the game's R11G11B10F (host/nn_vi.c
       hos_scene_rgba16f, the hook site render.sceneFormat): a mod asks for it, and the host takes it with Native HDR
       alone (HOS_OPT_HDR_NATIVE). The upscalers take that scene then. Any thread */
    int (*scene_rgba16f)(void);
    /* (version 77, #2434) the game's settings not at their defaults, a line each, into out (cap bytes, NUL-ended): the bug
       report's "Changes from the defaults" (game/game.h game_settings_changed) */
    void (*game_settings_changed)(char *out, size_t cap);
    /* (version 81, longshot) shared keyboard acceptance policy; mouse buttons stay independent. nn_hid.c's
       keyboard_counts(): 1 On (a keyboard beside a controller), 0 Auto (only while no controller is connected), 2 Off -
       gameplay's key() and the Insert menu's own key intake answer by the same rule (issue #1563) */
    int (*keyboard_counts)(int key);
    /* (version 81) Link's current world position, in game units (game/game.h game_turf_actor_position). Returns zero before
       play and when the actor has not been updated recently. Independent of the active camera (#2772) */
    int (*turf_actor_position)(float position[3]);
} MkwVkHost;

/* One completed temporal-upscale sample; all zero while inactive. */
typedef struct MkwVkJitter {
    uint32_t width, height, phases;
} MkwVkJitter;

/* what the back end gives the executable: the rx_* functions (gpu/render/rx_nvn.h, rx_core) */
typedef struct MkwVkTurfStats {
    uint32_t blades, blade_budget;
    uint32_t compute_groups, compute_limit;
    uint32_t mesh_groups, mesh_limit;   /* busiest pool and hardware limit, native mesh or compute fallback */
    uint32_t blade_demand, mesh_submitted, fade_power;
    uint32_t mesh_trigger_groups;   /* workgroups that first activated automatic fade for these settings */
} MkwVkTurfStats;

typedef struct MkwVkRenderer {
    uint32_t version;
    int (*start)(void *hwnd);
    void (*resize)(int width, int height);
    const char *(*describe)(void);
    void (*stats)(int64_t *draws, int64_t *skipped, int64_t *pipelines);
    void (*nvn_submit)(const uint64_t *handles, int n);
    uint64_t (*nvn_fence)(void);
    uint64_t (*nvn_pushed)(void);
    uint64_t (*nvn_replayed)(void);
    int (*nvn_wait)(uint64_t fence, uint64_t timeout_ns);
    void (*wait_writebacks_reading)(const void *p, uint64_t n);
    void (*nvn_finish)(void);
    void (*nvn_present)(const nvn_tex *t, const int crop[4]);
    void (*nvn_register_texture)(int id, const nvn_tex *t, const nvn_view *v);
    void (*nvn_register_sampler)(int id, const nvn_samp_par *p);
    void (*nvn_set_texture_pool_size)(int n);
    void (*nvn_texture_released)(const nvn_tex *t);
    void (*nvn_program_released)(const nvn_prog *p);
    void (*nvn_read_texels)(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r, uint8_t *dst,
                            uint64_t row_pitch, uint64_t image_pitch);
    void (*nvn_write_texels)(const nvn_tex *t, unsigned level, unsigned layer0, const NVNcopyRegion *r,
                             const uint8_t *src, uint64_t row_pitch, uint64_t image_pitch);
    void (*nvn_invalidate)(uint64_t gpu, uint64_t size);
    void (*nvn_pool_created)(uint64_t gpu, uint64_t size);   /* a memory pool made (non-virtual): imported early */
    /* whether the GPU may use guest memory in [lo, hi) through an import (the host keeps such pages committed) */
    int (*guest_imported)(uint64_t lo, uint64_t hi);
    /* virtual pages [gpu, gpu + size) mapped now are about to be unmapped or remapped (the old mapping still in place):
       what the GPU wrote into textures there goes into their memory first */
    void (*nvn_vmap_changing)(uint64_t gpu, uint64_t size);
    /* a texture initialized (its storage: whether the CPU's reads of a range may need a texture's texels) */
    void (*nvn_texture_created)(const nvn_tex *t);
    /* the CPU set an event's value: in order with the submits (the GPU's waits on it) */
    void (*nvn_event_signal)(uint64_t gpu, uint32_t value);
    /* a submit with its queue */
    void (*nvn_submit_q)(const uint64_t *handles, int n, uint64_t queue);
    /* (longshot) a fence of one queue: the value its own last submission signals (nvnQueueFenceSync) */
    uint64_t (*nvn_fence_q)(uint64_t queue);
    /* (longshot, the Insert menu) a setting changed from the game's side, kept in the options file: 7 the mouse's sensitivity
       in percent (the - and = keys, host/nn_hid.c) */
    void (*option_set)(int id, int value);
    /* (version 14) one coherent camera-jitter sample, without per-axis queries */
    void (*jitter_sample)(MkwVkJitter *out);
    /* (version 16, longshot) the control bridge (host/control.c, docs/dev/reference/control-bridge.md) */
    /* the presents replayed so far, the draws recorded since the start, and the picture's size (the window's swapchain, or
       the offscreen image's) */
    void (*frame_info)(int64_t *presents, int64_t *draws, int *width, int *height);
    /* a PNG of the first present replayed after present `after` (-1: the next one), RX_VK_SHOTS' size, written to
       path on a thread of its own, which then calls done(ctx, the present, 1 when the file was written). 0: not taken
       (too many waiting) */
    int (*shot)(const char *path, int64_t after, void (*done)(void *ctx, int64_t present, int ok), void *ctx);
    /* (version 21, longshot: 20 is the host's screen_size, which main added while this was 20 on its branch) the game gave a program its shaders (nvnProgramSetShaders, nvnProgramInitializeFromBuilder), on the
       game's thread, before any draw uses it: what the back end kept ready for it can be loaded now (gpu/vk/vk_programs.cpp).
       Its stages' code and control sections are in the game's memory at this call */
    void (*nvn_program_created)(const nvn_prog *p);
    /* (version 31, longshot) nvn_invalidate when nothing in [gpu, gpu + size) can make it wait: 1, done (the host keeps the
       game thread's virtual core for it); 0, call nvn_invalidate (with the core given up, as before). Never waits: no lock
       but a short one of its own (RX_VK_WB_MAX_KB's table), any thread */
    int (*nvn_invalidate_quick)(uint64_t gpu, uint64_t size);
    /* Version 41: live output preview. */
    int (*output_preview_stage)(const nvn_tex *targets);
    int (*output_preview_retired)(uint64_t last_serial);
    int (*output_trial_phase)(uint64_t serial, int cancel);
    int (*output_trial_publish)(uint64_t serial, void (*apply)(void *state, uint64_t generation), void *state);
    void (*nvn_present_trial)(const nvn_tex *t, const int crop[4], uint64_t generation);
    /* (version 69) what is up, for the control bridge's status (host/control.c, docs/dev/reference/control-bridge.md): a
       JSON object into out (cap bytes; "{}" when it does not fit), its length: menu_open, hosted (the mod whose page UI
       hosts and shows: system/menu's in the Insert menu, a debug page's mod in play; null none), focus (the focused
       control's label; null none) and ui_focus (a UI window or the hosted page has the focus). Any thread */
    int (*control_state)(char *out, size_t cap);
    /* (version 71) the game's settings, which it owns (#2434): `now` the values as the game holds them, `at_start` as they
       were when this run started (a setting that applies at the next start is read from it, never from `now`). Each a
       snapshot of game/settings_abi.h's layout (a size or layout of another is refused: 0); valid during the call alone.
       1 taken. Any thread: the renderer applies it as the menu's own change would, without saving (the game saves) */
    int (*settings_apply)(const LsSettings *now, const LsSettings *at_start);
    /* (version 71) what this PC can run, for the declarations' "needs" and lists (game/settings_caps.h): 1 filled, 0 not
       yet known (the card not chosen). Any thread */
    int (*capabilities)(LsCapabilities *out);
    /* (version 71) what the renderer does now: 1 filled. Any thread */
    int (*renderer_status)(LsRendererStatus *out);
    /* (version 74) what the game asks the renderer to do (game/settings_caps.h LsRendererAction, #2434): a button pressed,
       the menu's question answered, a mod's screen effect's player switch, a mod's debug page opened. 1 done, 0 no such
       button, mod or question, -2 refused (a value out of its range, an action of another layout). Any thread */
    int (*renderer_action)(const LsRendererAction *action);
    /* (version 74) a mod's screen effects as the renderer runs them, in the order they run: the count (out filled up to cap
       of them; NULL with cap 0 asks the count alone). The menu's thread or any: the effects' lock */
    int (*renderer_effects)(const char *mod_id, LsEffectStatus *out, int cap);
    /* (version 76) the Output resolution's live preview, which the game drives (LS_PREVIEW_*, game/settings_caps.h):
       asked for, its seconds left, kept or put back. Any thread: the menu's lock, then the trial's */
    int (*output_preview)(int op, uint32_t width, uint32_t height);
    /* (version 78) the start-up screen as it is now (game/settings_caps.h LsStartupView), which the game side draws on UI
       (longshot-game screens/startup.rs): 1 filled. Any thread: the start-up screen's lock */
    int (*startup_view)(LsStartupView *out);
    /* (version 79) the frame statistics a mod reads (game/settings_caps.h LsFrameStats, longshot/stats): detail (LS_STATS_*)
       is what the reader needs, measured from now while one asks within a second; 1 filled. Any thread: the stats' lock */
    int (*frame_stats)(LsFrameStats *out, int detail);
    /* (version 81) the simulated turf around Link's statistics (#2772, MkwVkTurfStats): 1 filled. The control bridge's
       turf_stats. Any thread */
    int (*turf_stats)(MkwVkTurfStats *out);
} MkwVkRenderer;

/* the DLL's one export: null when Vulkan is not usable (the executable then draws nothing) */
typedef const MkwVkRenderer *(*mkwvk_init_fn)(const MkwVkHost *host);

/* (longshot) mkwvk_texture_decode, looked up by name as mkwvk_close_asked is (gpu/vk/texture_decode.cpp): level 0 of a texture
   of the game's BNTX files, as stored there, made RGBA8 on the CPU for an upscale recipe's job (the game side's
   game/crates/longshot-game textures.rs, through host/rx_backend.c's hos_texture_decode; docs/modding/textures.md#upscale-recipes).
   format: the BRTI's (nn::gfx's, channels << 8 | type); width x height pixels; the Switch 2's block-linear layout with
   2^block_height_log2 GOBs a block; size bytes at data. rgba: width * height * 4 bytes, the values as stored (no colour space
   conversion: an sRGB texture's bytes), one channel as grey with alpha 255, two as red and green. 1 done, 0 a format it does
   not take (float, signed, 16-bit), -1 data shorter than the level or a size past 16384. Any thread; no Vulkan and no
   mkwvk_init needed */
typedef int (*mkwvk_texture_decode_fn)(uint32_t format, uint32_t width, uint32_t height, uint32_t block_height_log2,
                                       const void *data, uint64_t size, uint8_t *rgba);
#ifdef MKWVK_BUILDING
#ifdef _WIN32
__declspec(dllexport) const MkwVkRenderer *mkwvk_init(const MkwVkHost *host);
#else
__attribute__((visibility("default"))) const MkwVkRenderer *mkwvk_init(const MkwVkHost *host);
#endif
#endif

#ifndef _WIN32
/* (linux) what start() is given in place of a window handle (host/posix/display_sdl.c): the window makes the
   surface (SDL_Vulkan_CreateSurface: X11 or Wayland) and says its size in pixels */
#define MKWVK_WINDOW_VERSION 3
typedef struct MkwVkWindow {
    uint32_t version;   /* MKWVK_WINDOW_VERSION */
    int (*create_surface)(void *window, void *instance, void *surface_out);   /* (VkInstance, VkSurfaceKHR *): 1 if made */
    void (*drawable_size)(void *window, int *width, int *height);
    void *window;
    /* (version 2) the refresh rate of the display the window is on, in mHz; 0 when not known (frame generation's Auto) */
    int (*refresh_mhz)(void *window);
    /* (version 3) the desktop's size in pixels, 0 x 0 when not known (the Quality preset Auto (this PC)) */
    void (*desktop_size)(void *window, int *width, int *height);
} MkwVkWindow;
#endif

#ifdef __cplusplus
}
#endif
