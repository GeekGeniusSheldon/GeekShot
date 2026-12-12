/* (longshot) The SDL video driver order a run asks for (host/posix/display_sdl.c).

   Wayland first by default: its mailbox present keeps vblank on drivers whose X11 surface has none, and an immediate
   present there drops vblank for every output. Started by Steam on a Steam Deck in Desktop Mode, X11 first instead:
   Steam is an X11 client and does not follow the focus of a native Wayland window, so it never sees the game as the
   foreground application, keeps its desktop layout bound to the controller, and the player's presses arrive as the
   desktop's keys (a face button opening the in-game menu, the left trigger sending Escape). Given an X11 window Steam
   follows the focus and hands the controller to the game, as it does in Game Mode.

   The Deck is the only hardware this is evidenced on, and that is where the default stops: the same fault affects any
   native Wayland game started from Steam on a Wayland desktop, but switching a desktop from Wayland to X11 can also
   move V-Sync Auto off mailbox onto a surface without one, and that cost has not been measured elsewhere. Under
   gamescope (Game Mode) SDL keeps its own order.

   Pure apart from hos_sdl_is_deck's one file read (host/deck_identity.h): host/tests/display/video_order.c compiles them. */
#pragma once
#include <stdio.h>
#include <string.h>

#include "deck_identity.h"   /* (the Deck's own model name: the LCD's Jupiter, the OLED's Galileo - one place, shared with
                                the renderer's Deck rule in gpu/vk/gpu_clock.h, so no second list of the two names) */

static inline int hos_sdl_deck_name(const char *product) {
    return deck_identity_name(product) != DECK_ID_UNKNOWN;
}

static inline int hos_sdl_is_deck(void) {
    return deck_identity_read() != DECK_ID_UNKNOWN;
}

/* NULL when SDL keeps its own order, else the order to hint. steam_launch: the process was started by Steam.
   gamescope: XDG_CURRENT_DESKTOP names gamescope. deck: a Steam Deck of either model. */
static inline const char *hos_sdl_video_order(int steam_launch, int gamescope, int deck) {
    if (gamescope) return 0;
    return (steam_launch && deck) ? "x11,wayland" : "wayland,x11";
}
