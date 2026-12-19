// (longshot) The headset's controllers (vk_headset_controls.h, docs/dev/reference/headset.md#the-controllers): one action set
// with an action for each input of headset_controls.h, bound in every profile there that the runtime offers, attached to the
// headset's session. The headset's thread reads them each frame (frame) and keeps a copy under a lock; the game side takes it
// as one more controller (mkwvk_headset_pad: host/headset_pad.c) and asks for the vibration (mkwvk_headset_rumble), which the
// same thread plays. The game never waits for the headset, nor it for the game.
#include "vk_headset_controls.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>

#include "headset_controls.h"
#include "vk_api.h"
#include "vk_headset.h"
#include "vk_internal.h"

namespace mkwvk::headset::controls {
namespace {
namespace hc = headset_controls;
static_assert(hc::kOrientationValid == XR_SPACE_LOCATION_ORIENTATION_VALID_BIT &&
                  hc::kOrientationTracked == XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT,
              "headset_controls.h's orientation flags are OpenXR's");

#define XR_CONTROL_CALLS(X)                                                                                                 \
    X(xrStringToPath) X(xrPathToString) X(xrCreateActionSet) X(xrCreateAction) X(xrSuggestInteractionProfileBindings)     \
    X(xrAttachSessionActionSets) X(xrCreateActionSpace) X(xrLocateSpace) X(xrSyncActions) X(xrGetActionStateBoolean)       \
    X(xrGetActionStateFloat) X(xrGetActionStateVector2f) X(xrApplyHapticFeedback) X(xrStopHapticFeedback)                  \
    X(xrGetCurrentInteractionProfile)
#define XR_POINTER(f) PFN_##f f = nullptr;
XR_CONTROL_CALLS(XR_POINTER)
#undef XR_POINTER

constexpr int64_t kStaleNs = 200'000'000;     // (no frame read them for this long: no controllers, the game's own pads only)
constexpr int64_t kRumbleLapseNs = 100'000'000;   // (a vibration not asked again for this long stops)
constexpr int64_t kRumbleAgainNs = 40'000'000;    // (a vibration playing is asked again this often)
constexpr XrDuration kRumbleLength = 80'000'000;  // (each ask plays this long: longer than kRumbleAgainNs, so it never gaps)

int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// (the controller extensions the runtime listed, turned on at the instance's start; set before the session, read after)
std::vector<std::string> extensions_on;

// set by make, on the renderer's start before the headset's thread is made; the thread's from then on
XrInstance inst = XR_NULL_HANDLE;
XrSession session = XR_NULL_HANDLE;
XrActionSet set = XR_NULL_HANDLE;
XrAction actions[hc::kInputs] = {};
XrPath hands[2] = {};
XrSpace aim_space[2] = {};
std::string profile[2];
const hc::Profile* bound[2] = {};   // (each hand's profile, as the runtime last named it; nullptr none or one not in the tables)
bool profiles_due = false;   // (the runtime's event says a controller was bound: then named in the log)
float rumble_playing[2] = {};
int64_t rumble_sent_ns[2] = {};

// what the game side reads
std::mutex mu;
MkwVkHeadsetPad shared{};   // (under mu)
int64_t shared_ns = 0;      // (under mu: when a frame last read them; 0 none since the session stopped)
std::atomic<uint32_t> recentres{0};
// the vibration the game side asks for: each hand's amplitude and when it was asked
std::atomic<float> rumble_amp[2] = {0.0f, 0.0f};
std::atomic<int64_t> rumble_at{0};

XrPath path_of(const char* text) {
    XrPath p = XR_NULL_PATH;
    return XR_SUCCEEDED(xrStringToPath(inst, text, &p)) ? p : XR_NULL_PATH;
}

bool extension_on(const char* extension) {
    for (const std::string& e : extensions_on)
        if (e == extension) return true;
    return false;
}

/// Each profile's bindings suggested; how many the runtime took
int suggest_all() {
    int took = 0;
    for (const hc::Profile& p : hc::kProfiles) {
        if (!hc::offered(p, extension_on)) continue;
        std::vector<XrActionSuggestedBinding> list;
        char text[XR_MAX_PATH_LENGTH];
        for (int h = 0; h < 2; h++)
            for (int in = 0; in < hc::kInputs; in++)
                if (actions[in] && hc::input_path(p, h, (hc::Input)in, text, sizeof text))
                    if (const XrPath where = path_of(text)) list.push_back({actions[in], where});
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = path_of(p.path);
        sb.countSuggestedBindings = (uint32_t)list.size();
        sb.suggestedBindings = list.data();
        const XrResult r = sb.interactionProfile ? xrSuggestInteractionProfileBindings(inst, &sb) : XR_ERROR_PATH_INVALID;
        if (XR_SUCCEEDED(r)) took++;
        else logf_at(log_warn, "vk: headset: controllers: %s refused (%d)", p.path, (int)r);
    }
    return took;
}

void say_profiles() {
    for (int h = 0; h < 2; h++) {
        XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
        if (XR_FAILED(xrGetCurrentInteractionProfile(session, hands[h], &ps))) continue;
        char text[XR_MAX_PATH_LENGTH] = "none";
        uint32_t n = 0;
        if (ps.interactionProfile) xrPathToString(inst, ps.interactionProfile, sizeof text, &n, text);
        if (profile[h] == text) continue;
        profile[h] = text;
        bound[h] = hc::profile_named(text);
        logf("vk: headset: controllers: the %s hand's is %s", h ? "right" : "left", text);
    }
}

float get_float(hc::Input in, int h, bool* active) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = actions[in], gi.subactionPath = hands[h];
    XrActionStateFloat st{XR_TYPE_ACTION_STATE_FLOAT};
    const bool got = actions[in] && XR_SUCCEEDED(xrGetActionStateFloat(session, &gi, &st)) && st.isActive;
    if (got && active) *active = true;
    return got ? st.currentState : 0.0f;
}
bool get_bool(hc::Input in, int h, bool* active) {
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = actions[in], gi.subactionPath = hands[h];
    XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
    const bool got = actions[in] && XR_SUCCEEDED(xrGetActionStateBoolean(session, &gi, &st)) && st.isActive;
    if (got && active) *active = true;
    return got && st.currentState;
}

/// One hand's vibration: asked again while it plays, stopped once it is no more
void rumble(int h, float amp, int64_t now) {
    if (!actions[hc::kHaptic]) return;
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = actions[hc::kHaptic], hi.subactionPath = hands[h];
    if (amp < 0.02f) {
        if (rumble_playing[h] > 0) xrStopHapticFeedback(session, &hi);
        rumble_playing[h] = 0;
        return;
    }
    if (std::fabs(amp - rumble_playing[h]) < 0.05f && now - rumble_sent_ns[h] < kRumbleAgainNs) return;
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
    v.amplitude = amp > 1 ? 1 : amp, v.duration = kRumbleLength, v.frequency = XR_FREQUENCY_UNSPECIFIED;
    xrApplyHapticFeedback(session, &hi, (const XrHapticBaseHeader*)&v);
    rumble_playing[h] = amp, rumble_sent_ns[h] = now;
}

}  // namespace

void instance_extensions(PFN_xrGetInstanceProcAddr proc, std::vector<const char*>& names) {
    PFN_xrEnumerateInstanceExtensionProperties list = nullptr;
    uint32_t n = 0;
    if (XR_FAILED(proc(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", (PFN_xrVoidFunction*)&list)) || !list ||
        XR_FAILED(list(nullptr, 0, &n, nullptr)))
        return;
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    if (XR_FAILED(list(nullptr, n, &n, props.data()))) return;
    extensions_on.clear();
    for (const hc::Profile& p : hc::kProfiles)
        for (uint32_t i = 0; p.extension && i < n; i++)
            if (!std::strcmp(props[i].extensionName, p.extension) && !extension_on(p.extension)) extensions_on.emplace_back(p.extension);
    for (const std::string& e : extensions_on) names.push_back(e.c_str());
}

void make(PFN_xrGetInstanceProcAddr proc, XrInstance instance, XrSession s) {
    inst = instance, session = s;
    bool all = true;
#define XR_LOAD(f) all = XR_SUCCEEDED(proc(inst, #f, (PFN_xrVoidFunction*)&f)) && f && all;
    XR_CONTROL_CALLS(XR_LOAD)
#undef XR_LOAD
    const auto give_up = [](const char* why, int r) {
        logf_at(log_warn, "vk: headset: controllers: %s (%d): the headset goes on without them", why, r);
        set = XR_NULL_HANDLE;
    };
    if (!all) return give_up("the OpenXR runtime lacks a function", 0);
    // (a give-up after the set is made leaves it, its actions and spaces to the instance, which destroys them with it)
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(si.actionSetName, "longshot");
    std::strcpy(si.localizedActionSetName, "Longshot");
    if (const XrResult r = xrCreateActionSet(inst, &si, &set); XR_FAILED(r)) return give_up("no action set", (int)r);
    hands[0] = path_of("/user/hand/left"), hands[1] = path_of("/user/hand/right");
    static const XrActionType types[hc::kInputs] = {
        XR_ACTION_TYPE_POSE_INPUT,    XR_ACTION_TYPE_FLOAT_INPUT,   XR_ACTION_TYPE_FLOAT_INPUT,
        XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
        XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_VIBRATION_OUTPUT,
        XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
        XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
        XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT};
    for (int in = 0; in < hc::kInputs; in++) {
        // (an input no offered profile binds has no action: the frames read nothing for it)
        if (!hc::input_offered((hc::Input)in, extension_on)) continue;
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        std::strcpy(ci.actionName, hc::kActions[in].name);
        std::strcpy(ci.localizedActionName, hc::kActions[in].label);
        ci.actionType = types[in];
        ci.countSubactionPaths = 2;
        ci.subactionPaths = hands;
        if (const XrResult r = xrCreateAction(set, &ci, &actions[in]); XR_FAILED(r)) {
            actions[in] = XR_NULL_HANDLE;
            logf_at(log_warn, "vk: headset: controllers: no %s action (%d)", hc::kActions[in].name, (int)r);
        }
    }
    const int took = suggest_all();
    if (!took) return give_up("no controller's bindings taken", 0);
    for (int h = 0; h < 2 && actions[hc::kAim]; h++) {
        XrActionSpaceCreateInfo ai{XR_TYPE_ACTION_SPACE_CREATE_INFO};
        ai.action = actions[hc::kAim], ai.subactionPath = hands[h];
        ai.poseInActionSpace.orientation.w = 1;
        if (XR_FAILED(xrCreateActionSpace(session, &ai, &aim_space[h]))) aim_space[h] = XR_NULL_HANDLE;
    }
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &set;
    if (const XrResult r = xrAttachSessionActionSets(session, &at); XR_FAILED(r)) return give_up("the actions not attached", (int)r);
    logf("vk: headset: controllers: bindings for %d controllers, %zu from extensions", took, extensions_on.size());
}

void frame(XrSpace room, XrTime time) {
    if (!set) return;
    const int64_t now = now_ns();
    const XrActiveActionSet active{set, XR_NULL_PATH};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
    sy.countActiveActionSets = 1, sy.activeActionSets = &active;
    if (XR_FAILED(xrSyncActions(session, &sy))) return;   // (XR_SESSION_NOT_FOCUSED succeeds: each action then reads inactive)
    if (profiles_due) profiles_due = false, say_profiles();
    MkwVkHeadsetPad pad{};
    for (int h = 0; h < 2; h++) {
        MkwVkHeadsetHand& o = pad.hand[h];
        bool live = false;
        o.trigger = get_float(hc::kTrigger, h, &live);
        o.squeeze = get_float(hc::kSqueeze, h, &live);
        {
            XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
            gi.action = actions[hc::kStick], gi.subactionPath = hands[h];
            XrActionStateVector2f st{XR_TYPE_ACTION_STATE_VECTOR2F};
            if (actions[hc::kStick] && XR_SUCCEEDED(xrGetActionStateVector2f(session, &gi, &st)) && st.isActive)
                live = true, o.stick[0] = st.currentState.x, o.stick[1] = st.currentState.y;
        }
        o.buttons = hc::hand_buttons([&](hc::Input in) { return get_bool(in, h, &live); });
        o.active = hc::hand_active(live, bound[h]);
        XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
        if (aim_space[h] && XR_SUCCEEDED(xrLocateSpace(aim_space[h], room, time, &l)) &&
            hc::aim_usable(l.locationFlags)) {
            o.aimed = 1;
            o.aim[0] = l.pose.orientation.x, o.aim[1] = l.pose.orientation.y, o.aim[2] = l.pose.orientation.z,
            o.aim[3] = l.pose.orientation.w;
        }
    }
    pad.recentres = recentres.load(std::memory_order_relaxed);
    pad.time_ns = time;   // (XrTime: nanoseconds)
    {
        std::lock_guard lk(mu);
        pad.seq = shared.seq + 1;
        shared = pad, shared_ns = now;
    }
    const bool asked = now - rumble_at.load(std::memory_order_acquire) < kRumbleLapseNs;
    for (int h = 0; h < 2; h++) rumble(h, asked && pad.hand[h].active ? rumble_amp[h].load(std::memory_order_relaxed) : 0, now);
}

void recentred() { recentres.fetch_add(1, std::memory_order_relaxed); }
void no_extensions() { extensions_on.clear(); }
void profile_changed() { profiles_due = true; }

void stopped() {
    std::lock_guard lk(mu);
    shared_ns = 0;
    rumble_playing[0] = rumble_playing[1] = 0;   // (a session's end stops its vibration)
}

}  // namespace mkwvk::headset::controls

using namespace mkwvk::headset::controls;

// doc: docs/dev/reference/headset.md#the-controllers
extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
int mkwvk_headset_pad(MkwVkHeadsetPad* out) {
    if (!mkwvk::headset::on()) return 0;   // (the row off: one test)
    std::lock_guard lk(mu);
    if (!shared_ns || now_ns() - shared_ns > kStaleNs) return 0;
    *out = shared;
    return 1;
}

extern "C"
#ifdef _WIN32
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
void mkwvk_headset_rumble(float left, float right) {
    if (!mkwvk::headset::on()) return;
    rumble_amp[0].store(left, std::memory_order_relaxed);
    rumble_amp[1].store(right, std::memory_order_relaxed);
    rumble_at.store(now_ns(), std::memory_order_release);
}
