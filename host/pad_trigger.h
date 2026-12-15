/* (longshot) An SDL pad's trigger as a press: its axis past 8000 of 32767 (host/pad_sdl.c's poll: the trigger's button,
   what marks the pad used, and the rest a trigger must read before it counts), one rule for the three.
   host/tests/input/trigger_rest.c checks its edge, 8000 not pressed and 8001 pressed. XInput's triggers (nn_hid.c) and the
   VR controllers' (headset_pad.h hs_pulled) have their own. */
#pragma once

#define HOS_PAD_TRIGGER_PRESSED(axis) ((axis) > 8000)
