/* The mods' controller, the host's own side (host/pad_mods.c): what the game's reads of the controller (host/nn_hid.c
   npad_states) and the mouse look (nn_hid.c mouse_stick, host/mouse_native.c) ask of it. What the game side sets is
   host/game_host.h's hos_pad_* and hos_pointer_*. Not for the game: game/ reaches the host through game_host.h alone. */
#ifndef LONGSHOT_PAD_MODS_H
#define LONGSHOT_PAD_MODS_H
#include <stdint.h>

/* (any thread that reads the controller) The player's read (buttons and sticks after the player's own settings, before
   the stick directions are added), recorded when watched, and changed as the mods set it: their replacement, the
   buttons they keep, the buttons they press. With nothing watched, set or pressed, one load */
void hos_pad_hook(int connected, int played, uint64_t *buttons, int32_t stick[4]);
/* (a playback) the word the recording gives the game, with the pause menu's mod buttons' A read from it as from a live read */
uint64_t hos_pad_menu_played(uint64_t word, const int32_t stick[4]);
/* (any thread) 1 while a mod's pointer capture holds the mouse: the mouse look leaves its movement */
int hos_pointer_held(void);
/* (any thread) The mods' transform of the motion sensor (hos_pad_transform): 1 with each of the controller's axes'
   sign, -1 where it is reversed (host/hos_motion.h hos_motion_reflect), 0 none */
int hos_pad_transform_motion(int sign[3]);
/* (the camera's thread) The native mouse camera's motion times the transform's factors, the parts of a count left
   carried to the next take; as it was with none */
void hos_pad_transform_mouse(int32_t *dx, int32_t *dy);
/* (any thread) The sticks times the transform's factors, as the game is given them (hos_pad_hook); as they were with
   none */
void hos_pad_transform_sticks(int32_t stick[4]);

#endif
