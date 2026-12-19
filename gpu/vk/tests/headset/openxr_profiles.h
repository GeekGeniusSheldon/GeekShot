// What OpenXR defines for each controller headset_controls.h suggests bindings for, written from the specification on its own
// (OpenXR 1.1, "Interaction Profile Paths", and each extension's chapter), not from the tables it checks: the profile's path,
// the extension that brings it (nullptr: OpenXR's own) and the component paths of each hand under /user/hand/<side>/. A
// runtime may refuse a whole profile's suggested bindings over one path it doesn't have, so a binding to a path that isn't
// here is a controller that plays nothing.
//
// A stick or a trackpad that has /x and /y is listed by its own path too (input/thumbstick): a two-axis action binds it.
#pragma once

namespace openxr_profiles {

struct Profile {
    const char* path;
    const char* extension;
    const char* const* hand[2];   // (each list ends with nullptr)
};

#define OXR_TOUCH_COMMON                                                                                                       \
    "input/squeeze/value", "input/trigger/value", "input/trigger/touch", "input/thumbstick", "input/thumbstick/x",           \
        "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch", "input/thumbrest/touch", "input/grip/pose", \
        "input/aim/pose", "output/haptic"
#define OXR_TOUCH_LEFT "input/x/click", "input/x/touch", "input/y/click", "input/y/touch", "input/menu/click"
#define OXR_TOUCH_RIGHT "input/a/click", "input/a/touch", "input/b/click", "input/b/touch", "input/system/click"

// Oculus Touch
inline const char* const kTouchL[] = {OXR_TOUCH_LEFT, OXR_TOUCH_COMMON, nullptr};
inline const char* const kTouchR[] = {OXR_TOUCH_RIGHT, OXR_TOUCH_COMMON, nullptr};
// Meta Touch Plus (XR_META_touch_controller_plus): Touch's, and the trigger's force, curl and slide
#define OXR_PLUS                                                                                                               \
    "input/trigger/force", "input/trigger/curl_meta", "input/trigger/slide_meta", "input/trigger/proximity_meta",            \
        "input/thumb_meta/proximity_meta"
inline const char* const kPlusL[] = {OXR_TOUCH_LEFT, OXR_TOUCH_COMMON, OXR_PLUS, nullptr};
inline const char* const kPlusR[] = {OXR_TOUCH_RIGHT, OXR_TOUCH_COMMON, OXR_PLUS, nullptr};
// Meta Quest Touch Pro (XR_FB_touch_controller_pro): Touch's, a stylus, the thumb rest's force, more haptics
#define OXR_PRO                                                                                                                \
    "input/thumbrest/force", "input/stylus_fb/force", "input/trigger/curl_fb", "input/trigger/slide_fb",                     \
        "input/trigger/proximity_fb", "input/thumb_fb/proximity_fb", "output/haptic_trigger_fb", "output/haptic_thumb_fb"
inline const char* const kProL[] = {OXR_TOUCH_LEFT, OXR_TOUCH_COMMON, OXR_PRO, nullptr};
inline const char* const kProR[] = {OXR_TOUCH_RIGHT, OXR_TOUCH_COMMON, OXR_PRO, nullptr};
// Pico 4 (XR_BD_controller_interaction): the grip has a click and a value, the trigger a click; System on both hands
#define OXR_PICO                                                                                                               \
    "input/system/click", "input/trigger/click", "input/trigger/value", "input/trigger/touch", "input/thumbstick",           \
        "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch", "input/squeeze/click", \
        "input/squeeze/value", "input/grip/pose", "input/aim/pose", "output/haptic"
inline const char* const kPicoL[] = {"input/x/click", "input/x/touch", "input/y/click", "input/y/touch", "input/menu/click",
                                     OXR_PICO, nullptr};
inline const char* const kPicoR[] = {"input/a/click", "input/a/touch", "input/b/click", "input/b/touch", OXR_PICO, nullptr};
// HP Reverb G2 (XR_EXT_hp_mixed_reality_controller): no touches; Menu on both hands
#define OXR_HP                                                                                                                 \
    "input/menu/click", "input/squeeze/value", "input/trigger/value", "input/thumbstick", "input/thumbstick/x",              \
        "input/thumbstick/y", "input/thumbstick/click", "input/grip/pose", "input/aim/pose", "output/haptic"
inline const char* const kHpL[] = {"input/x/click", "input/y/click", OXR_HP, nullptr};
inline const char* const kHpR[] = {"input/a/click", "input/b/click", OXR_HP, nullptr};
// HTC Vive Cosmos (XR_HTC_vive_cosmos_controller_interaction): a shoulder button, the grip a click
#define OXR_COSMOS                                                                                                             \
    "input/shoulder/click", "input/squeeze/click", "input/trigger/click", "input/trigger/value", "input/thumbstick",         \
        "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch", "input/grip/pose",    \
        "input/aim/pose", "output/haptic"
inline const char* const kCosmosL[] = {"input/x/click", "input/y/click", "input/menu/click", OXR_COSMOS, nullptr};
inline const char* const kCosmosR[] = {"input/a/click", "input/b/click", "input/system/click", OXR_COSMOS, nullptr};
// HTC Vive Focus 3 (XR_HTC_vive_focus3_controller_interaction)
#define OXR_FOCUS3                                                                                                             \
    "input/squeeze/click", "input/squeeze/touch", "input/squeeze/value", "input/trigger/click", "input/trigger/touch",       \
        "input/trigger/value", "input/thumbstick", "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click",      \
        "input/thumbstick/touch", "input/thumbrest/touch", "input/grip/pose", "input/aim/pose", "output/haptic"
inline const char* const kFocus3L[] = {"input/x/click", "input/y/click", "input/menu/click", OXR_FOCUS3, nullptr};
inline const char* const kFocus3R[] = {"input/a/click", "input/b/click", "input/system/click", OXR_FOCUS3, nullptr};
// Valve Index: both hands alike; the trackpad has a force and a touch, no click
inline const char* const kIndex[] = {
    "input/system/click", "input/system/touch", "input/a/click", "input/a/touch", "input/b/click", "input/b/touch",
    "input/squeeze/value", "input/squeeze/force", "input/trigger/click", "input/trigger/value", "input/trigger/touch",
    "input/thumbstick", "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch",
    "input/trackpad", "input/trackpad/x", "input/trackpad/y", "input/trackpad/force", "input/trackpad/touch",
    "input/grip/pose", "input/aim/pose", "output/haptic", nullptr};
// HTC Vive wands: both hands alike, no stick
inline const char* const kVive[] = {
    "input/system/click", "input/squeeze/click", "input/menu/click", "input/trigger/click", "input/trigger/value",
    "input/trackpad", "input/trackpad/x", "input/trackpad/y", "input/trackpad/click", "input/trackpad/touch",
    "input/grip/pose", "input/aim/pose", "output/haptic", nullptr};
// Windows Mixed Reality, and Samsung Odyssey's (XR_EXT_samsung_odyssey_controller) the same: both hands alike
inline const char* const kWmr[] = {
    "input/menu/click", "input/squeeze/click", "input/trigger/value", "input/thumbstick", "input/thumbstick/x",
    "input/thumbstick/y", "input/thumbstick/click", "input/trackpad", "input/trackpad/x", "input/trackpad/y",
    "input/trackpad/click", "input/trackpad/touch", "input/grip/pose", "input/aim/pose", "output/haptic", nullptr};
// Steam Frame (XR_VALVE_frame_controller_interaction; not in OpenXR's registry: Valve's Unity package's table,
// com.valvesoftware.openxr.utils, and the paths SteamVR 2.19's vrclient.so holds). A B X Y and Menu on the right, a D-pad
// and View on the left; a shoulder button (the bumper) and System on both
#define OXR_FRAME                                                                                                              \
    "input/system/click", "input/system/touch", "input/shoulder/click", "input/shoulder/touch", "input/squeeze/value",       \
        "input/squeeze/click", "input/squeeze/touch", "input/trigger/value", "input/trigger/click", "input/trigger/touch",    \
        "input/thumbstick", "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch",  \
        "input/grip/pose", "input/aim/pose", "output/haptic"
inline const char* const kFrameL[] = {"input/dpad_up/click", "input/dpad_up/touch", "input/dpad_right/click",
                                      "input/dpad_right/touch", "input/dpad_down/click", "input/dpad_down/touch",
                                      "input/dpad_left/click", "input/dpad_left/touch", "input/view/click", "input/view/touch",
                                      OXR_FRAME, nullptr};
inline const char* const kFrameR[] = {"input/a/click", "input/a/touch", "input/b/click", "input/b/touch", "input/x/click",
                                      "input/x/touch", "input/y/click", "input/y/touch", "input/menu/click", "input/menu/touch",
                                      OXR_FRAME, nullptr};
// Khronos Simple Controller
inline const char* const kSimple[] = {"input/select/click", "input/menu/click", "input/grip/pose", "input/aim/pose",
                                      "output/haptic", nullptr};

inline const Profile kProfiles[] = {
    {"/interaction_profiles/oculus/touch_controller", nullptr, {kTouchL, kTouchR}},
    {"/interaction_profiles/meta/touch_controller_plus", "XR_META_touch_controller_plus", {kPlusL, kPlusR}},
    {"/interaction_profiles/facebook/touch_controller_pro", "XR_FB_touch_controller_pro", {kProL, kProR}},
    {"/interaction_profiles/bytedance/pico4_controller", "XR_BD_controller_interaction", {kPicoL, kPicoR}},
    {"/interaction_profiles/hp/mixed_reality_controller", "XR_EXT_hp_mixed_reality_controller", {kHpL, kHpR}},
    {"/interaction_profiles/htc/vive_cosmos_controller", "XR_HTC_vive_cosmos_controller_interaction", {kCosmosL, kCosmosR}},
    {"/interaction_profiles/htc/vive_focus3_controller", "XR_HTC_vive_focus3_controller_interaction", {kFocus3L, kFocus3R}},
    {"/interaction_profiles/valve/index_controller", nullptr, {kIndex, kIndex}},
    {"/interaction_profiles/htc/vive_controller", nullptr, {kVive, kVive}},
    {"/interaction_profiles/microsoft/motion_controller", nullptr, {kWmr, kWmr}},
    {"/interaction_profiles/samsung/odyssey_controller", "XR_EXT_samsung_odyssey_controller", {kWmr, kWmr}},
    {"/interaction_profiles/valve/frame_controller_valve", "XR_VALVE_frame_controller_interaction", {kFrameL, kFrameR}},
    {"/interaction_profiles/khr/simple_controller", nullptr, {kSimple, kSimple}},
};

#undef OXR_TOUCH_COMMON
#undef OXR_TOUCH_LEFT
#undef OXR_TOUCH_RIGHT
#undef OXR_PLUS
#undef OXR_PRO
#undef OXR_PICO
#undef OXR_HP
#undef OXR_COSMOS
#undef OXR_FOCUS3
#undef OXR_FRAME

}  // namespace openxr_profiles
