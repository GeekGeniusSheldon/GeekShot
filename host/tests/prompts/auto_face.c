/* host/prompts_face.c, the prompts' Auto face: a name that says the maker's buttons wins, else SDL's type (SDL3's numbers
   or SDL2's; a DualSense named "Wireless Controller" got the Xbox's); a Steam Controller the Deck's; then
   hos_prompts_auto_face: Xbox for an XInput pad alone or the Steam Frame's controllers alone, else the keyboard's face or
   the Switch's with no controller. */
#include "c_check.h"
#include "host/prompts_parts.h"
static int pads_xinput;
int hos_xinput_pads(void) { return pads_xinput; }
static int headset_gamepad;
int hos_headset_gamepad(void) { return headset_gamepad; }
static const struct { const char *name; int sdl, type, face; } names[] = {
    {"", 3, 0, HOS_PROMPT_SWITCH},
    {"Steam Controller", 3, 0, HOS_PROMPT_STEAMDECK},
    {"Steam Controller", 3, 2, HOS_PROMPT_STEAMDECK},   /* (Steam Input's stand-in for one: an Xbox 360's type) */
    {"Steam Deck", 3, 0, HOS_PROMPT_STEAMDECK},
    {"Steam Deck Controller", 3, 1, HOS_PROMPT_STEAMDECK},
    {"#SettingsController_SteamController", 3, 0, HOS_PROMPT_STEAMDECK},   /* (SteamOS Game Mode unlocalized name) */
    {"#SettingsController_SteamController", 3, 2, HOS_PROMPT_STEAMDECK},
    {"#SettingsController_SteamDeck", 3, 0, HOS_PROMPT_STEAMDECK},
    {"Steam Virtual Gamepad", 3, 0, HOS_PROMPT_XBOX},
    {"Steam Virtual Gamepad", 3, 6, HOS_PROMPT_PS5},   /* (a DualSense behind Steam Input) */
    {"DualSense Wireless Controller", 3, 0, HOS_PROMPT_PS5},
    {"PS4 Controller", 3, 0, HOS_PROMPT_PS4},
    {"Nintendo Switch Pro Controller", 3, 0, HOS_PROMPT_SWITCH},
    {"Xbox 360 Controller", 3, 0, HOS_PROMPT_XBOX},
    {"8BitDo Ultimate 2C", 3, 0, HOS_PROMPT_XBOX},
    {"Wireless Controller", 3, 6, HOS_PROMPT_PS5},   /* (SDL3's types) */
    {"Wireless Controller", 3, 5, HOS_PROMPT_PS4},
    {"PS3 Controller", 3, 4, HOS_PROMPT_PS4},
    {"Xbox Series X Controller", 3, 3, HOS_PROMPT_XBOX},
    {"Pro Controller", 3, 7, HOS_PROMPT_SWITCH},
    {"Joy-Con (L)", 3, 8, HOS_PROMPT_SWITCH},
    {"Joy-Con Pair", 3, 10, HOS_PROMPT_SWITCH},
    {"Generic USB Joystick", 3, 1, HOS_PROMPT_XBOX},   /* (standard: by name) */
    {"Wireless Controller", 3, 0, HOS_PROMPT_XBOX},   /* (no type: by name) */
    {"Wireless Controller", 2, 7, HOS_PROMPT_PS5},   /* (SDL2's types) */
    {"Wireless Controller", 2, 4, HOS_PROMPT_PS4},
    {"Xbox One Controller", 2, 2, HOS_PROMPT_XBOX},
    {"Pro Controller", 2, 5, HOS_PROMPT_SWITCH},
    {"Joy-Con (R)", 2, 12, HOS_PROMPT_SWITCH},
    {"Virtual Controller", 2, 6, HOS_PROMPT_XBOX},   /* (virtual: by name) */
    {"PS5 Controller", 2, 6, HOS_PROMPT_PS5},
    {"PS4 Controller", 2, 1, HOS_PROMPT_PS4},   /* (the name wins over the type) */
    {"Nintendo Switch Pro Controller", 3, 2, HOS_PROMPT_SWITCH},
    {"Wireless Controller", 0, 6, HOS_PROMPT_XBOX},   /* (no SDL loaded: by name) */
};

int main(void) {
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if (hos_prompts_face_of_pad(names[i].name, names[i].sdl, names[i].type) != names[i].face) {
            fprintf(stderr, "\"%s\" SDL%d type %d: ", names[i].name, names[i].sdl, names[i].type);
            CHECK(0);
        }
    CHECK(hos_prompts_auto_face("", 0, 0, 1) == HOS_PROMPT_KEYBOARD);
    CHECK(hos_prompts_auto_face("Xbox 360 Controller", 3, 0, 1) == HOS_PROMPT_XBOX);
    pads_xinput = 1;
    CHECK(hos_prompts_auto_face("", 0, 0, 1) == HOS_PROMPT_XBOX);
    pads_xinput = 0;
    headset_gamepad = 1;   /* (the Steam Frame's controllers alone, with or without the keyboard's face) */
    CHECK(hos_prompts_auto_face("", 0, 0, 1) == HOS_PROMPT_XBOX);
    CHECK(hos_prompts_auto_face("", 0, 0, 0) == HOS_PROMPT_XBOX);
    CHECK(hos_prompts_auto_face("DualSense Wireless Controller", 3, 0, 1) == HOS_PROMPT_PS5);   /* (a pad's face wins) */
    headset_gamepad = 0;
    CHECK(hos_prompts_auto_face("", 0, 0, 0) == HOS_PROMPT_SWITCH);
    CHECK(hos_prompts_auto_face("Wireless Controller", 3, 6, 0) == HOS_PROMPT_PS5);
    CHECK(hos_prompts_auto_face("Wireless Controller", 2, 7, 0) == HOS_PROMPT_PS5);
    CHECK(hos_prompts_auto_face("Wireless Controller", 2, 6, 0) == HOS_PROMPT_XBOX);
    CHECK(hos_prompts_auto_face("Wireless Controller", 0, 6, 0) == HOS_PROMPT_XBOX);
    return LS_DONE();
}
