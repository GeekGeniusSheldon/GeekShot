/* What host/game_host.h gives the game that the host had only inline, or had not at all: small functions over the host's
   own, for the game's Rust (game/crates/host-sys binds every function of game_host.h by its name; Rust cannot call a static
   inline or name a macro). Each says which host part it stands on. */
#include "game_host.h"
#include "game_settings.h"   /* (#2434) the renderer's status: hos_input_held */
#include <stdlib.h>
#include <string.h>

/* 1 while a mod hides the game's lock-on cursor (longshot/ui's setHudVisibility("lockOn", false)), 0 otherwise: the value
   hud.lockOnHidden the site hud.lockOnHidden's inline rule ORs into the attention system's own "cursor hidden"
   (game/sites/sites.toml). Set by the game side (game/crates/game-core's hud::lock_on, game_sites::rules::set_value) */
volatile uint32_t hos_hud_lock_on_hidden = 0;

/* Where the mods' replacement effect names begin in guest memory (one block of game/crates/game-core's particles pool), 0
   until the first: the value particles.pool, which the site particles.id's inline rule tests a name against before it
   calls (game/sites/sites.toml). Set once by the game side (game_core::particles, game_sites::rules::set_value) */
volatile uint64_t hos_particles_pool = 0;

/* The game folder, UTF-8, with its separator at the end ("" when it cannot be found): the executable's folder, or the
   folder above when the game is an older builder's bin/longshot(.exe) beside image.bin (hos_paths.h's hos_game_path_*). Worked out once */
const char *hos_game_folder(void) {
    static char folder[MAX_PATH * 3];
    static volatile LONG state;   /* (0 not yet, 1 being worked out, 2 done) */
    if (InterlockedCompareExchange(&state, 0, 0) == 2) return folder;
    if (InterlockedCompareExchange(&state, 1, 0) != 0) {
        while (InterlockedCompareExchange(&state, 0, 0) != 2) Sleep(0);
        return folder;
    }
    char path[MAX_PATH * 3] = "";
#ifdef _WIN32
    wchar_t w[MAX_PATH];
    const DWORD n = hos_game_path_w(w, MAX_PATH);
    if (!n || n >= MAX_PATH || !WideCharToMultiByte(CP_UTF8, 0, w, -1, path, (int)sizeof path, NULL, NULL)) path[0] = 0;
#else
    const DWORD n = hos_game_path_a(path, MAX_PATH);
    if (!n || n >= MAX_PATH) path[0] = 0;
#endif
    size_t end = strlen(path);
    while (end && path[end - 1] != '/' && path[end - 1] != '\\') end--;
    memcpy(folder, path, end);
    folder[end] = 0;
    InterlockedExchange(&state, 2);
    return folder;
}

/* An environment switch's value (gpu/vk/switches.def, longshot_env.txt: the builder has set them in the game's
   environment, build_core::game_env), NULL when it is not set: longshot_env.h's env_on reads it so, inline. The string is the C library's,
   good until the environment changes */
const char *hos_switch(const char *name) { return name ? getenv(name) : NULL; }

/* An environment switch set for the rest of the run (setenv; _putenv_s on Windows): the host's main thread at the start,
   before any other thread reads the environment. 1 set, 0 refused (no name, a name with '=', or the C library's no) */
int hos_switch_set(const char *name, const char *value) {
    if (!name || !*name || strchr(name, '=') || !value) return 0;
#ifdef _WIN32
    return _putenv_s(name, value) == 0;
#else
    return setenv(name, value, 1) == 0;
#endif
}

/* A file written whole or not at all (hos_atomic_file.h's hos_atomic_write: "<path>.hosnew" written, flushed and moved over
   path): 1 when path is the new file, 0 (and path as it was) when anything failed. path UTF-8 */
#include "hos_atomic_file.h"
int hos_write_whole(const char *path, const void *data, size_t size) { return path && hos_atomic_write(path, data, size); }

/* A change of the trust file asked of the builder (game/game.h game_builder_trust: its `trust`, build_driver::game_ops),
   for the copy of the mod `from` names */
int hos_trust_set(const char *id, const char *key, const char *value, const char *from) {
    int game_builder_trust(const char *id, const char *key, const char *value, const char *from);
    return game_builder_trust(id, key, value, from);
}


#ifndef _WIN32
int hos_bridge_key_held(void);   /* (posix/win32_posix.c: a key the control bridge pushed is held now) */
#endif

int hos_window_focused(void) {
    HWND front = GetForegroundWindow();
    DWORD owner = 0;
    if (front) GetWindowThreadProcessId(front, &owner);
    return front && owner == GetCurrentProcessId();
}

int hos_popout_focused(void);   /* (display.c, posix/display_sdl.c) */

/* Whether the player's input is not the game's now: the Insert menu is open (its option 1), or another window is in front,
   a pop-out window of the game's own included (its keys are its; the controllers stay the game's: hos_pads_taken)
   (as the Debug tools' free camera tested before it read a key). On Linux a key the control bridge holds counts as the
   game's window in front: a scripted run's window has no focus (headless, or unfocused), and its key (a mod's action
   key, F8's inspector) must reach hos_key_down as a player's does */
int hos_input_taken(void) {
    if (hos_input_held() || hos_popout_focused()) return 1;
    HWND front = GetForegroundWindow();
    DWORD owner = 0;
#ifndef _WIN32
    if (!front && hos_bridge_key_held()) return 0;
#endif
    if (!front) return 1;
    GetWindowThreadProcessId(front, &owner);
    return owner != GetCurrentProcessId();
}

/* hos_input_taken for the controllers: a pop-out window in front leaves them to the game */
int hos_pads_taken(void) { return hos_popout_focused() ? hos_input_held() : hos_input_taken(); }

/* Whether the key with this Windows key code (VK_*: a letter's capital, a digit's character, VK_SHIFT...; 1 to 255) is down
   now for the game: never while hos_input_taken. GetAsyncKeyState (host/posix's on Linux: the window's keyboard) */
int hos_key_down(int vk) {
    if (vk <= 0 || vk > 255 || hos_input_taken()) return 0;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
int hos_key_held(int vk) {
    if (vk <= 0 || vk > 255) return 0;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}
