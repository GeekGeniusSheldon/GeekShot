/* (longshot) The button prompts' faces (host/prompts.c): their names and the Switch's default pad inputs, as the build draws
   them (prompts_faces.h, generated from builder/crates/build-assets/src/prompts/faces.rs), and the face Auto picks for a
   controller by its name and the type SDL gives it. host/tests/prompts/auto_face.c and pad_type.c compile this file. */
#include "prompts_parts.h"
#include "prompts_faces.h"
#include "hd_rumble.h"   /* (hd_rumble_kind: SDL's types of the Switch's controllers) */
#include <ctype.h>

const char *const hos_prompt_faces[HOS_PROMPT_N] = HOS_PROMPT_FACE_NAMES;
/* (builder/crates/build-assets/src/prompts DEFAULT: host/nn_hid.c's default controls) */
const unsigned char hos_prompt_switch_pad[HOS_SW_N] = HOS_PROMPT_SWITCH_PADS;

static int contains(const char *text, const char *word) {   /* (any case) */
    for (; *text; text++) {
        size_t i = 0;
        while (word[i] && tolower((unsigned char)text[i]) == word[i]) i++;
        if (!word[i]) return 1;
    }
    return 0;
}

/* The type Auto goes by for a pad of these USB ids: SDL's, but for two.
   - Steam Input's stand-in for a Switch pad says no type: Steam can swap its buttons to the letters printed on them, so its
     name's face.
   - HORI's 0f0d:00dc looks like a Switch pad but speaks the Xbox 360's protocol, and sends an Xbox pad's buttons by the
     letters printed on it (#4401, the GameCube-style Battle Pad, NSW-108): the Xbox's face, whatever its name says. SDL calls
     the id the HORIPAD S, a few models in one that can't be told apart. The same pad can come up as 0f0d:00c1 instead, in its
     Switch mode, and is a Switch's then. The id decides, whatever type SDL gives (a mapping can name another) */
int hos_prompts_type_of_pad(int sdl, int type, uint16_t vendor, uint16_t product, int steam) {
    if (steam) return hd_rumble_kind(sdl, type) == HD_RUMBLE_NONE ? type : 0;
    return vendor == 0x0f0d && product == 0x00dc ? HOS_PAD_TYPE_XBOX_BUTTONS : type;
}

/* the face of a controller by the type SDL gives it (sdl: the SDL it came from, 3 or 2; type: SDL_GetGamepadType's or
   SDL_GameControllerGetType's number), HOS_PROMPT_*; -1 a type that names no face (unknown, standard, virtual, the others):
   its name says then. SDL knows the type from the pad's USB ids, where names vary ("Wireless Controller" is a DualShock 4 or a
   DualSense on some systems), and through Steam Input from the pad behind the stand-in */
int hos_prompts_face_of_type(int sdl, int type) {
    if (hd_rumble_kind(sdl, type) != HD_RUMBLE_NONE) return HOS_PROMPT_SWITCH;   /* (a Pro Controller, Joy-Cons) */
    if (sdl == 3) {   /* (SDL_GAMEPAD_TYPE_XBOX360 2, XBOXONE 3, PS3 4, PS4 5, PS5 6) */
        if (type == 2 || type == 3) return HOS_PROMPT_XBOX;
        if (type == 4 || type == 5) return HOS_PROMPT_PS4;
        if (type == 6) return HOS_PROMPT_PS5;
    } else if (sdl == 2) {   /* (SDL_CONTROLLER_TYPE_XBOX360 1, XBOXONE 2, PS3 3, PS4 4, PS5 7) */
        if (type == 1 || type == 2) return HOS_PROMPT_XBOX;
        if (type == 3 || type == 4) return HOS_PROMPT_PS4;
        if (type == 7) return HOS_PROMPT_PS5;
    }
    return -1;
}

/* the face of a controller by its name (SDL's) and type (hos_prompts_face_of_type), HOS_PROMPT_*: "" no controller, the
   Switch's (the game's own icons). A pad known to send an Xbox pad's buttons gets the Xbox's (HOS_PAD_TYPE_XBOX_BUTTONS);
   else a name that says the maker's buttons wins, then the type (a name that says none of them: "Wireless Controller",
   Steam Input's "Steam Virtual Gamepad"), else the Xbox's */
int hos_prompts_face_of_pad(const char *name, int sdl, int type) {
    if (!name[0]) return HOS_PROMPT_SWITCH;
    if (type == HOS_PAD_TYPE_XBOX_BUTTONS) return HOS_PROMPT_XBOX;
    /* (a Steam Controller names its buttons as the Deck does: L1/R1, View, Menu, Steam. SDL3 calls it "Steam Controller",
       and SteamOS Game Mode can pass the unlocalized token "#SettingsController_SteamController"; SDL has no type for
       either, and Steam Input's stand-in for one says Xbox) */
    if (contains(name, "steam deck") || contains(name, "steamdeck") ||
        contains(name, "steam controller") || contains(name, "steamcontroller")) return HOS_PROMPT_STEAMDECK;
    if (contains(name, "dualsense") || contains(name, "ps5")) return HOS_PROMPT_PS5;
    if (contains(name, "dualshock") || contains(name, "ps4") || contains(name, "playstation")) return HOS_PROMPT_PS4;
    if (contains(name, "nintendo") || contains(name, "switch") || contains(name, "joy-con")) return HOS_PROMPT_SWITCH;
    const int by_type = hos_prompts_face_of_type(sdl, type);
    return by_type >= 0 ? by_type : HOS_PROMPT_XBOX;   /* (Xbox pads, and the many that copy their layout) */
}

/* Auto's face: the first controller's (by SDL's name and type: sdl, the SDL it came from); with none, an XInput pad's or
   the headset's controllers laid out as a gamepad (the Steam Frame's, host/headset_pad.c), the Xbox's; with neither, the
   keyboard's (keyboard_built: the build made the keyboard face, prompts/keyboard/) */
int hos_prompts_auto_face(const char *name, int sdl, int type, int keyboard_built) {
    if (!name[0] && (hos_xinput_pads() || hos_headset_gamepad())) return HOS_PROMPT_XBOX;
    if (!name[0] && keyboard_built) return HOS_PROMPT_KEYBOARD;
    return hos_prompts_face_of_pad(name, sdl, type);
}
