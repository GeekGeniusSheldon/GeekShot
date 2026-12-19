// The headset's controllers as the renderer reads them (vk_headset_controls.cpp, its own code: make and frame) against a
// small OpenXR of this check's: the Steam Frame's profile offered and bound, one of its paths held at a time, and the hand's
// buttons the export hands the game (MkwVkHeadsetPad) checked against the Frame's table in docs/dev/reference/headset.md,
// written here apart from headset_controls.h. Each press its own bit on its own hand, each let go again, the grips none.
#include "check.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "vk_headset_controls.h"
#include "cut/headset_controls.inc"

namespace mkwvk {   // (vk_internal.h's log, which the reader writes to)
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
void logf(const char*, ...) {}
void logf_at(LogLevel, const char*, ...) {}
}  // namespace mkwvk

#include "cut/headset_controls_reader.inc"

namespace {

constexpr const char* kFrame = "/interaction_profiles/valve/frame_controller_valve";

// The runtime: paths by number (1 on), actions by number (1 on), each profile's bindings as suggested, the paths held
std::vector<std::string> paths;
std::vector<std::string> action_names;
std::map<std::string, std::vector<std::pair<uint64_t, std::string>>> suggested;
std::set<std::string> held;

XrPath path_number(const std::string& s) {
    for (size_t i = 0; i < paths.size(); i++)
        if (paths[i] == s) return (XrPath)(i + 1);
    paths.push_back(s);
    return (XrPath)paths.size();
}
const std::string& path_text(XrPath p) { return paths.at((size_t)p - 1); }
uint64_t action_number(XrAction a) { return (uint64_t)(uintptr_t)a; }

XrResult XRAPI_CALL x_enumerate(const char*, uint32_t cap, uint32_t* n, XrExtensionProperties* props) {
    *n = 1;
    if (cap) std::strcpy(props[0].extensionName, "XR_VALVE_frame_controller_interaction");
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_string_to_path(XrInstance, const char* s, XrPath* p) { return *p = path_number(s), XR_SUCCESS; }
XrResult XRAPI_CALL x_path_to_string(XrInstance, XrPath p, uint32_t cap, uint32_t* n, char* out) {
    const std::string& s = path_text(p);
    *n = (uint32_t)s.size() + 1;
    if (cap >= *n) std::memcpy(out, s.c_str(), *n);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_create_action_set(XrInstance, const XrActionSetCreateInfo*, XrActionSet* s) {
    return *s = (XrActionSet)(uintptr_t)1, XR_SUCCESS;
}
XrResult XRAPI_CALL x_create_action(XrActionSet, const XrActionCreateInfo* ci, XrAction* a) {
    action_names.push_back(ci->actionName);
    return *a = (XrAction)(uintptr_t)action_names.size(), XR_SUCCESS;
}
XrResult XRAPI_CALL x_suggest(XrInstance, const XrInteractionProfileSuggestedBinding* sb) {
    auto& list = suggested[path_text(sb->interactionProfile)];
    for (uint32_t i = 0; i < sb->countSuggestedBindings; i++)
        list.push_back({action_number(sb->suggestedBindings[i].action), path_text(sb->suggestedBindings[i].binding)});
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_attach(XrSession, const XrSessionActionSetsAttachInfo*) { return XR_SUCCESS; }
XrResult XRAPI_CALL x_create_space(XrSession, const XrActionSpaceCreateInfo*, XrSpace* s) {
    return *s = (XrSpace)(uintptr_t)1, XR_SUCCESS;
}
XrResult XRAPI_CALL x_locate(XrSpace, XrSpace, XrTime, XrSpaceLocation* l) { return l->locationFlags = 0, XR_SUCCESS; }
XrResult XRAPI_CALL x_sync(XrSession, const XrActionsSyncInfo*) { return XR_SUCCESS; }
// (a boolean action on one hand: active where the Frame binds it on that hand, pressed while one of its paths is held)
XrResult XRAPI_CALL x_bool(XrSession, const XrActionStateGetInfo* gi, XrActionStateBoolean* st) {
    const std::string hand = path_text(gi->subactionPath) + "/";
    st->isActive = XR_FALSE, st->currentState = XR_FALSE;
    for (const auto& [action, at] : suggested[kFrame])
        if (action == action_number(gi->action) && at.compare(0, hand.size(), hand) == 0) {
            st->isActive = XR_TRUE;
            if (held.count(at)) st->currentState = XR_TRUE;
        }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_float(XrSession, const XrActionStateGetInfo*, XrActionStateFloat* st) {
    return st->isActive = XR_FALSE, XR_SUCCESS;
}
XrResult XRAPI_CALL x_vector(XrSession, const XrActionStateGetInfo*, XrActionStateVector2f* st) {
    return st->isActive = XR_FALSE, XR_SUCCESS;
}
XrResult XRAPI_CALL x_haptic(XrSession, const XrHapticActionInfo*, const XrHapticBaseHeader*) { return XR_SUCCESS; }
XrResult XRAPI_CALL x_stop(XrSession, const XrHapticActionInfo*) { return XR_SUCCESS; }
XrResult XRAPI_CALL x_profile(XrSession, XrPath, XrInteractionProfileState* ps) {
    return ps->interactionProfile = path_number(kFrame), XR_SUCCESS;
}

XrResult XRAPI_CALL x_proc(XrInstance, const char* name, PFN_xrVoidFunction* f) {
    static const std::map<std::string, PFN_xrVoidFunction> calls = {
        {"xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction)x_enumerate},
        {"xrStringToPath", (PFN_xrVoidFunction)x_string_to_path},
        {"xrPathToString", (PFN_xrVoidFunction)x_path_to_string},
        {"xrCreateActionSet", (PFN_xrVoidFunction)x_create_action_set},
        {"xrCreateAction", (PFN_xrVoidFunction)x_create_action},
        {"xrSuggestInteractionProfileBindings", (PFN_xrVoidFunction)x_suggest},
        {"xrAttachSessionActionSets", (PFN_xrVoidFunction)x_attach},
        {"xrCreateActionSpace", (PFN_xrVoidFunction)x_create_space},
        {"xrLocateSpace", (PFN_xrVoidFunction)x_locate},
        {"xrSyncActions", (PFN_xrVoidFunction)x_sync},
        {"xrGetActionStateBoolean", (PFN_xrVoidFunction)x_bool},
        {"xrGetActionStateFloat", (PFN_xrVoidFunction)x_float},
        {"xrGetActionStateVector2f", (PFN_xrVoidFunction)x_vector},
        {"xrApplyHapticFeedback", (PFN_xrVoidFunction)x_haptic},
        {"xrStopHapticFeedback", (PFN_xrVoidFunction)x_stop},
        {"xrGetCurrentInteractionProfile", (PFN_xrVoidFunction)x_profile},
    };
    const auto it = calls.find(name);
    *f = it == calls.end() ? nullptr : it->second;
    return it == calls.end() ? XR_ERROR_FUNCTION_UNSUPPORTED : XR_SUCCESS;
}

// The session made once: the Frame's extension listed, the actions made and bound, the profile named
void start() {
    static bool started = false;
    if (started) return;
    started = true;
    std::vector<const char*> names;
    mkwvk::headset::controls::instance_extensions(x_proc, names);
    REQUIRE(names.size() == 1);
    mkwvk::headset::controls::make(x_proc, (XrInstance)(uintptr_t)1, (XrSession)(uintptr_t)1);
    REQUIRE(suggested.count(kFrame));
    mkwvk::headset::controls::profile_changed();
}

// One frame with these paths held: what the export would hand the game
MkwVkHeadsetPad read(std::set<std::string> now) {
    held = std::move(now);
    mkwvk::headset::controls::frame((XrSpace)(uintptr_t)1, 1);
    std::lock_guard lk(mkwvk::headset::controls::mu);
    return mkwvk::headset::controls::shared;
}

}  // namespace

TEST_CASE("each of the Frame's buttons, pressed and let go, is its own bit on its own hand") {
    start();
    // (docs/dev/reference/headset.md, the Steam Frame's table)
    static const struct { const char* path; int hand; uint32_t bit; } presses[] = {
        {"/user/hand/right/input/a/click", 1, MKWVK_HAND_LOWER},
        {"/user/hand/right/input/b/click", 1, MKWVK_HAND_UPPER},
        {"/user/hand/right/input/x/click", 1, MKWVK_HAND_WEST},
        {"/user/hand/right/input/y/click", 1, MKWVK_HAND_NORTH},
        {"/user/hand/right/input/menu/click", 1, MKWVK_HAND_MENU},
        {"/user/hand/right/input/shoulder/click", 1, MKWVK_HAND_SHOULDER},
        {"/user/hand/right/input/thumbstick/click", 1, MKWVK_HAND_STICK},
        {"/user/hand/left/input/dpad_up/click", 0, MKWVK_HAND_UP},
        {"/user/hand/left/input/dpad_right/click", 0, MKWVK_HAND_RIGHT},
        {"/user/hand/left/input/dpad_down/click", 0, MKWVK_HAND_DOWN},
        {"/user/hand/left/input/dpad_left/click", 0, MKWVK_HAND_LEFT},
        {"/user/hand/left/input/view/click", 0, MKWVK_HAND_VIEW},
        {"/user/hand/left/input/shoulder/click", 0, MKWVK_HAND_SHOULDER},
        {"/user/hand/left/input/thumbstick/click", 0, MKWVK_HAND_STICK},
    };
    for (const auto& p : presses) {
        CAPTURE(p.path);
        const MkwVkHeadsetPad down = read({p.path});
        CHECK(down.hand[p.hand].buttons == p.bit);
        CHECK(down.hand[1 - p.hand].buttons == 0);
        const MkwVkHeadsetPad up = read({});
        CHECK(up.hand[0].buttons == 0);
        CHECK(up.hand[1].buttons == 0);
    }
    // (all of a hand's at once: every bit, none twice)
    std::set<std::string> left, right;
    uint32_t want[2] = {};
    for (const auto& p : presses) (p.hand ? right : left).insert(p.path), want[p.hand] |= p.bit;
    CHECK(read(left).hand[0].buttons == want[0]);
    CHECK(read(right).hand[1].buttons == want[1]);
}

TEST_CASE("the Frame's grips press nothing") {
    start();
    const MkwVkHeadsetPad p = read({"/user/hand/left/input/squeeze/click", "/user/hand/right/input/squeeze/click"});
    CHECK(p.hand[0].buttons == 0);
    CHECK(p.hand[1].buttons == 0);
}

TEST_CASE("the Frame's hands read as a gamepad's") {
    start();
    const MkwVkHeadsetPad p = read({});
    for (int h = 0; h < 2; h++) {
        CAPTURE(h);
        CHECK(p.hand[h].active == (MKWVK_ACTIVE_CONTROLLER | MKWVK_ACTIVE_GAMEPAD));
    }
}
