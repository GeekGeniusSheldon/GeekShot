/* Auto's face for the type the poll keeps of the first controller (host/pad_sdl.c, host/prompts_face.c): a HORI pad that SDL
   types as the Switch's but that sends an Xbox pad's buttons (USB 0f0d:00dc, the GameCube-style Battle Pad) gets the Xbox's
   icons, whatever its name and SDL's type say; the HORIPAD for Nintendo Switch (0f0d:00c1), a Switch Pro Controller and
   Joy-Cons keep the Switch's. */
#include "c_check.h"
#include "host/hd_rumble.h"
#include "host/prompts_parts.h"
int hos_xinput_pads(void) { return 0; }
int hos_headset_gamepad(void) { return 0; }
static struct { void *gc; uint16_t vendor, product; uint64_t steam; } pads[1];
static int sdl_type;
static int hos_sdl_pad_type(void *gc) { return (void)gc, sdl_type; }

/* the face Auto shows for a pad of these USB ids, by the name and the type SDL gives it (says; steam: Steam Input's stand-in) */
static int face(const char *name, int sdl, int says, uint16_t vendor, uint16_t product, int steam) {
    const int i = 0;
    int state_type = -100, state_sdl = 0;
    pads[0].vendor = vendor, pads[0].product = product, pads[0].steam = (uint64_t)steam;
    sdl_type = says;
#include "cut/prompts_pad_type.inc"
    return hos_prompts_auto_face(name, state_sdl, state_type, 1);
}

int main(void) {
    CHECK(face("XInput Controller #1", 3, 7, 0x0f0d, 0x00dc, 0) == HOS_PROMPT_XBOX);   /* (#4401: Windows' name for it) */
    CHECK(face("HORI Battle Pad for Nintendo Switch", 3, 7, 0x0f0d, 0x00dc, 0) == HOS_PROMPT_XBOX);
    CHECK(face("XInput Controller #1", 2, 5, 0x0f0d, 0x00dc, 0) == HOS_PROMPT_XBOX);   /* (SDL2's type) */
    /* (a type SDL doesn't call a Switch's, a mapping's or none: the id still says it, not a name with "Switch" in it) */
    CHECK(face("HORI Battle Pad for Nintendo Switch", 3, 0, 0x0f0d, 0x00dc, 0) == HOS_PROMPT_XBOX);
    CHECK(face("HORI Battle Pad for Nintendo Switch", 3, 2, 0x0f0d, 0x00dc, 0) == HOS_PROMPT_XBOX);
    CHECK(face("HORIPAD", 3, 7, 0x0f0d, 0x00c1, 0) == HOS_PROMPT_SWITCH);   /* (the same maker's, by its type: the id #1125 tested) */
    CHECK(face("Pro Controller", 3, 7, 0x057e, 0x2009, 0) == HOS_PROMPT_SWITCH);
    CHECK(face("Joy-Con (L)", 3, 8, 0x057e, 0x2006, 0) == HOS_PROMPT_SWITCH);
    CHECK(face("Other maker's pad", 3, 7, 0x0e6f, 0x00dc, 0) == HOS_PROMPT_SWITCH);
    CHECK(face("Wireless Controller", 3, 6, 0x054c, 0x0ce6, 0) == HOS_PROMPT_PS5);
    /* Steam Input's stand-in for a Switch pad says no type: its name's face */
    CHECK(face("Steam Virtual Gamepad", 3, 7, 0x057e, 0x2009, 1) == HOS_PROMPT_XBOX);
    CHECK(face("Nintendo Switch Pro Controller", 3, 7, 0x057e, 0x2009, 1) == HOS_PROMPT_SWITCH);
    CHECK(face("Steam Virtual Gamepad", 3, 7, 0x0f0d, 0x00dc, 1) == HOS_PROMPT_XBOX);
    CHECK(face("Nintendo Switch Pro Controller", 3, 7, 0x0f0d, 0x00dc, 1) == HOS_PROMPT_SWITCH);
    CHECK(face("Steam Virtual Gamepad", 3, 6, 0x054c, 0x0ce6, 1) == HOS_PROMPT_PS5);
    return LS_DONE();
}
