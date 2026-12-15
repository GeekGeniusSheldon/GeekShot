/* (longshot) The headset's controllers as plain tables (gpu/vk/vk_headset_controls.cpp): the inputs the game reads from each
   hand, and where each controller's interaction profile has them. No Vulkan and no OpenXR: gpu/vk/tests/headset/
   headset_controls.cpp checks the tables as they are.

   Every profile binds the same few inputs in the same places, so one controller plays as another: the trigger, the grip
   (squeeze), the stick, its click, the button nearer the player's thumb (lower: X and A on Touch) and the one beyond it
   (upper: Y and B), the left hand's menu button, the aim pose and the vibration. A controller without one of them leaves it
   unbound: the Button mapping page puts what the game needs elsewhere. The runtime binds the profile of the controller in
   the player's hands, or one it maps that controller to. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mkwvk::headset_controls {

enum Input { kAim, kTrigger, kSqueeze, kStick, kStickClick, kLower, kUpper, kMenu, kHaptic, kInputs };

/// The action of each input: its name (OpenXR's rule: lower case, digits, '_', '-', '.') and the name players see
struct Action {
    const char* name;
    const char* label;
};
inline constexpr Action kActions[kInputs] = {
    {"aim", "Aim"},          {"trigger", "Trigger"},       {"grip", "Grip"},   {"stick", "Stick"},  {"stick_click", "Stick click"},
    {"lower", "X / A"},      {"upper", "Y / B"},           {"menu", "Menu"},   {"rumble", "Rumble"},
};

/// A profile: its path, the instance extension that brings it (nullptr: OpenXR's own), and each hand's input paths under
/// /user/hand/<left|right>/ (nullptr: unbound)
struct Profile {
    const char* path;
    const char* extension;
    const char* hand[2][kInputs];
};

#define LS_HAND(lower, upper, squeeze, menu)                                                                                  \
    {"input/aim/pose", "input/trigger/value", squeeze, "input/thumbstick", "input/thumbstick/click", lower, upper, menu,     \
     "output/haptic"}
/// Touch's layout: X and Y on the left, A and B on the right, the left Menu (the right one is the system's)
#define LS_TOUCH(squeeze)                                                                                                     \
    {LS_HAND("input/x/click", "input/y/click", squeeze, "input/menu/click"),                                                  \
     LS_HAND("input/a/click", "input/b/click", squeeze, nullptr)}

/// Windows Mixed Reality's layout: a stick and a trackpad; the trackpad's press is X and A, the right Menu B
#define LS_WMR                                                                                                                \
    {{"input/aim/pose", "input/trigger/value", "input/squeeze/click", "input/thumbstick", "input/thumbstick/click",          \
      "input/trackpad/click", nullptr, "input/menu/click", "output/haptic"},                                                  \
     {"input/aim/pose", "input/trigger/value", "input/squeeze/click", "input/thumbstick", "input/thumbstick/click",          \
      "input/trackpad/click", "input/menu/click", nullptr, "output/haptic"}}

inline constexpr Profile kProfiles[] = {
    // Quest 1, 2, 3, 3S, Rift S, Rift CV1
    {"/interaction_profiles/oculus/touch_controller", nullptr, LS_TOUCH("input/squeeze/value")},
    {"/interaction_profiles/meta/touch_controller_plus", "XR_META_touch_controller_plus", LS_TOUCH("input/squeeze/value")},
    {"/interaction_profiles/facebook/touch_controller_pro", "XR_FB_touch_controller_pro", LS_TOUCH("input/squeeze/value")},
    {"/interaction_profiles/bytedance/pico4_controller", "XR_BD_controller_interaction", LS_TOUCH("input/squeeze/value")},
    {"/interaction_profiles/hp/mixed_reality_controller", "XR_EXT_hp_mixed_reality_controller", LS_TOUCH("input/squeeze/value")},
    {"/interaction_profiles/htc/vive_cosmos_controller", "XR_HTC_vive_cosmos_controller_interaction", LS_TOUCH("input/squeeze/click")},
    {"/interaction_profiles/htc/vive_focus3_controller", "XR_HTC_vive_focus3_controller_interaction", LS_TOUCH("input/squeeze/click")},
    // Valve Index: A and B on both hands, no menu button (System is SteamVR's): the left trackpad pressed firmly is Menu. The
    // grip by its force: its value reads near 1 from a hand merely closed round the strapped-on controller
    {"/interaction_profiles/valve/index_controller", nullptr,
     {LS_HAND("input/a/click", "input/b/click", "input/squeeze/force", "input/trackpad/force"),
      LS_HAND("input/a/click", "input/b/click", "input/squeeze/force", nullptr)}},
    // HTC Vive wands: the trackpad is the stick and its press the stick's click; no face buttons, so the right Menu is A
    {"/interaction_profiles/htc/vive_controller", nullptr,
     {{"input/aim/pose", "input/trigger/value", "input/squeeze/click", "input/trackpad", "input/trackpad/click", nullptr,
       nullptr, "input/menu/click", "output/haptic"},
      {"input/aim/pose", "input/trigger/value", "input/squeeze/click", "input/trackpad", "input/trackpad/click",
       "input/menu/click", nullptr, nullptr, "output/haptic"}}},
    // Windows Mixed Reality (and Samsung Odyssey's): a stick and a trackpad; the trackpad's press is X and A, the right Menu B
    {"/interaction_profiles/microsoft/motion_controller", nullptr, LS_WMR},
    {"/interaction_profiles/samsung/odyssey_controller", "XR_EXT_samsung_odyssey_controller", LS_WMR},
    // What every runtime offers: select is X and A, no stick (a last resort)
    {"/interaction_profiles/khr/simple_controller", nullptr,
     {{"input/aim/pose", nullptr, nullptr, nullptr, nullptr, "input/select/click", nullptr, "input/menu/click", "output/haptic"},
      {"input/aim/pose", nullptr, nullptr, nullptr, nullptr, "input/select/click", nullptr, "input/menu/click", "output/haptic"}}},
};
#undef LS_WMR
#undef LS_TOUCH
#undef LS_HAND

/// Whether a profile is offered: OpenXR's own always; one an extension brings only where the runtime has it on (asked at
/// the instance's start: a runtime refuses the paths of an extension not on)
template <class On>
inline bool offered(const Profile& p, On extension_on) {
    return !p.extension || extension_on(p.extension);
}

/// OpenXR's XrSpaceLocationFlags for the orientation (XR_SPACE_LOCATION_ORIENTATION_VALID_BIT and _TRACKED_BIT:
/// vk_headset_controls.cpp checks they are OpenXR's)
inline constexpr uint64_t kOrientationValid = 0x1, kOrientationTracked = 0x4;

/// Whether an aim pose's orientation is the controller's turn now: valid and tracked. One the runtime only estimates
/// or keeps from before (tracked clear) is not: the host's Aim hand starts again from the next tracked one, so the jump
/// back to it is no flick
inline bool aim_usable(uint64_t location_flags) {
    return (location_flags & (kOrientationValid | kOrientationTracked)) == (kOrientationValid | kOrientationTracked);
}

/// The full path of one hand's input, into out (XR_MAX_PATH_LENGTH is 256); false when it is unbound
inline bool input_path(const Profile& p, int hand, Input in, char* out, size_t cap) {
    const char* part = p.hand[hand][in];
    if (!part) return false;
    const char* side = hand ? "/user/hand/right/" : "/user/hand/left/";
    if (std::strlen(side) + std::strlen(part) + 1 > cap) return false;
    std::strcpy(out, side);
    std::strcat(out, part);
    return true;
}

}  // namespace mkwvk::headset_controls
