// (longshot) A fake OpenXR runtime: the headset's code run and tested with no headset and no OpenXR runtime installed
// (docs/dev/reference/fake-headset.md). Linux. A development tool: never shipped, it holds nothing of the game.
//
// It is one library, `dev.py fake-headset build`'s libfake_openxr.so, reached either way an app finds a runtime:
//   - as a runtime, through a manifest (fake_openxr.json) that XR_RUNTIME_JSON names: an OpenXR loader negotiates with it
//     (xrNegotiateLoaderRuntimeInterface);
//   - as the loader itself, linked as libopenxr_loader.so.1 in a folder LD_LIBRARY_PATH lists first: an app that opens the
//     loader by that name gets its xrGetInstanceProcAddr.
// What runs is the app's own frame loop, swapchains, queue and controllers: swapchain images are real Vulkan images made on
// the app's device, and the runtime uses the app's queue only inside the calls XR_KHR_vulkan_enable lets it: an image barrier
// at each acquire and release (an image's first layout at its first acquire), as an in-process runtime's client does, and
// the readback of a dump at xrEndFrame. Every call is
// held to OpenXR 1.0's rules where a runtime may check them: a call that breaks one is refused with the result the spec
// names, and said in the log. Its switches (FAKE_XR_*) are read once, at xrCreateInstance; one it does not know, or a
// value it cannot read, fails the instance (XR_ERROR_INITIALIZATION_FAILED) with a line that says why.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include <dlfcn.h>
#include <sys/stat.h>
#include <vulkan/vulkan.h>

#define XR_NO_PROTOTYPES
#define XR_USE_GRAPHICS_API_VULKAN
#include "openxr/openxr.h"
#include "openxr/openxr_platform.h"

extern char** environ;

#define FAKE_XR_EXPORT extern "C" __attribute__((visibility("default")))

namespace fake_xr {

// ---- the log: FAKE_XR_LOG's file, else stderr ----
FILE* log_file() {
    static FILE* f = [] {
        const char* path = getenv("FAKE_XR_LOG");
        FILE* opened = path && *path ? fopen(path, "a") : nullptr;
        if (opened) setvbuf(opened, nullptr, _IOLBF, 0);
        return opened ? opened : stderr;
    }();
    return f;
}
__attribute__((format(printf, 1, 2))) void say(const char* fmt, ...) {
    char line[1024];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    fprintf(log_file(), "[fake xr] %s\n", line);
    fflush(log_file());
}

/// What a scope runs as it ends, however it ends, unless dismissed: no allocation (a lambda, held as itself)
template <typename F>
struct OnExit {
    F f;
    bool armed = true;
    ~OnExit() {
        if (armed) f();
    }
};
template <typename F>
OnExit(F) -> OnExit<F>;

int64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// (the results this runtime returns and an app may meet; openxr_reflection.h, which lists them all, is not in third_party)
#define FAKE_XR_RESULTS(X)                                                                                                   \
    X(XR_SUCCESS) X(XR_TIMEOUT_EXPIRED) X(XR_SESSION_LOSS_PENDING) X(XR_EVENT_UNAVAILABLE) X(XR_SPACE_BOUNDS_UNAVAILABLE)     \
    X(XR_SESSION_NOT_FOCUSED) X(XR_FRAME_DISCARDED) X(XR_ERROR_VALIDATION_FAILURE) X(XR_ERROR_RUNTIME_FAILURE)             \
    X(XR_ERROR_OUT_OF_MEMORY) X(XR_ERROR_API_VERSION_UNSUPPORTED) X(XR_ERROR_INITIALIZATION_FAILED)                        \
    X(XR_ERROR_FUNCTION_UNSUPPORTED) X(XR_ERROR_FEATURE_UNSUPPORTED) X(XR_ERROR_EXTENSION_NOT_PRESENT)                     \
    X(XR_ERROR_LIMIT_REACHED) X(XR_ERROR_SIZE_INSUFFICIENT) X(XR_ERROR_HANDLE_INVALID) X(XR_ERROR_INSTANCE_LOST)           \
    X(XR_ERROR_SESSION_RUNNING) X(XR_ERROR_SESSION_NOT_RUNNING) X(XR_ERROR_SESSION_LOST) X(XR_ERROR_SYSTEM_INVALID)        \
    X(XR_ERROR_PATH_INVALID) X(XR_ERROR_PATH_COUNT_EXCEEDED) X(XR_ERROR_PATH_FORMAT_INVALID) X(XR_ERROR_PATH_UNSUPPORTED)  \
    X(XR_ERROR_LAYER_INVALID) X(XR_ERROR_LAYER_LIMIT_EXCEEDED) X(XR_ERROR_SWAPCHAIN_RECT_INVALID)                          \
    X(XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED) X(XR_ERROR_ACTION_TYPE_MISMATCH) X(XR_ERROR_SESSION_NOT_READY)                \
    X(XR_ERROR_SESSION_NOT_STOPPING) X(XR_ERROR_TIME_INVALID) X(XR_ERROR_REFERENCE_SPACE_UNSUPPORTED)                      \
    X(XR_ERROR_FILE_ACCESS_ERROR) X(XR_ERROR_FILE_CONTENTS_INVALID) X(XR_ERROR_FORM_FACTOR_UNSUPPORTED)                    \
    X(XR_ERROR_FORM_FACTOR_UNAVAILABLE) X(XR_ERROR_API_LAYER_NOT_PRESENT) X(XR_ERROR_CALL_ORDER_INVALID)                   \
    X(XR_ERROR_GRAPHICS_DEVICE_INVALID) X(XR_ERROR_POSE_INVALID) X(XR_ERROR_INDEX_OUT_OF_RANGE)                            \
    X(XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED) X(XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED) X(XR_ERROR_NAME_DUPLICATED) \
    X(XR_ERROR_NAME_INVALID) X(XR_ERROR_ACTIONSET_NOT_ATTACHED) X(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED)                    \
    X(XR_ERROR_LOCALIZED_NAME_DUPLICATED) X(XR_ERROR_LOCALIZED_NAME_INVALID) X(XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING) \
    X(XR_ERROR_RUNTIME_UNAVAILABLE)
const char* result_name(XrResult r) {
    switch (r) {
#define FAKE_XR_RESULT(name) \
    case name: return #name;
        FAKE_XR_RESULTS(FAKE_XR_RESULT)
#undef FAKE_XR_RESULT
    default: return nullptr;
    }
}

/// A refused call said (the first 200 of the run; the 10 s line counts them all) and returned
std::atomic<uint64_t> refusals{0};
__attribute__((format(printf, 3, 4))) XrResult refuse(XrResult r, const char* call, const char* fmt, ...) {
    if (refusals.fetch_add(1) < 200) {
        char why[768];
        va_list a;
        va_start(a, fmt);
        vsnprintf(why, sizeof why, fmt, a);
        va_end(a);
        say("xr%s refused: %s: %s", call, result_name(r) ? result_name(r) : "?", why);
    }
    return r;
}
#define REFUSE(r, ...) refuse(r, __func__ + 2, __VA_ARGS__)   // (in x_EndFrame: "EndFrame", said as xrEndFrame)
/// The two-call idiom's second call: an array of cap at least the count, never null (an app's mistake: refused, not
/// written through)
#define ARRAY_OR_REFUSE(p)                                                                                                   \
    if (!(p)) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "%s is null with a capacity of %u", #p, cap)
#define NEED_TYPE(p, t)                                                                                                      \
    do {                                                                                                                     \
        if (!(p)) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "%s is null", #p);                                              \
        if ((p)->type != (t)) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "%s's type is %d, not " #t, #p, (int)(p)->type);  \
    } while (0)

// ---- the switches ----

/// One parsed run of presses: FAKE_XR_PRESS's syntax, as HOS_INPUT_SCRIPT's: <seconds>:<input>[+<input>...][/<ms>], comma-separated
enum PressBit : uint32_t {
    kLower = 1, kUpper = 2, kStickClick = 4, kMenu = 8,   // (the buttons field of FAKE_XR_INPUT's lines: the same bits)
    kTrigger = 16, kGrip = 32, kUp = 64, kDown = 128, kLeft = 256, kRight = 512,
};
struct Press {
    double at = 0, ms = 200;
    uint32_t bits[2] = {0, 0};   // (left, right)
};
struct PressName {
    const char* name;
    int hand;
    uint32_t bit;
};
constexpr PressName kPressNames[] = {
    {"LX", 0, kLower},       {"LY", 0, kUpper},      {"LMENU", 0, kMenu},   {"LSTICK", 0, kStickClick},
    {"LTRIGGER", 0, kTrigger}, {"LGRIP", 0, kGrip},  {"LUP", 0, kUp},       {"LDOWN", 0, kDown},
    {"LLEFT", 0, kLeft},     {"LRIGHT", 0, kRight},  {"RA", 1, kLower},     {"RB", 1, kUpper},
    {"RMENU", 1, kMenu},     {"RSTICK", 1, kStickClick}, {"RTRIGGER", 1, kTrigger}, {"RGRIP", 1, kGrip},
    {"RUP", 1, kUp},         {"RDOWN", 1, kDown},    {"RLEFT", 1, kLeft},   {"RRIGHT", 1, kRight},
};

/// A number: the whole text, finite, from lo to hi
bool read_number(const char* text, double lo, double hi, double& out) {
    // (decimal alone, as 12, -3.5 or .5: no spaces, no +, no hex or exponent that strtod would also take)
    if (!text || !*text || strspn(text, "-.0123456789") != strlen(text)) return false;
    char* end = nullptr;
    const double v = strtod(text, &end);
    if (end == text || *end || !std::isfinite(v) || v < lo || v > hi) return false;
    out = v;
    return true;
}
/// Numbers split at commas, each from lo to hi
bool read_numbers(const char* text, double lo, double hi, std::vector<double>& out) {
    out.clear();
    std::string s = text ? text : "";
    if (s.empty()) return false;
    size_t at = 0;
    for (;;) {
        const size_t comma = s.find(',', at);
        double v;
        if (!read_number(s.substr(at, comma - at).c_str(), lo, hi, v)) return false;
        out.push_back(v);
        if (comma == std::string::npos) return true;
        at = comma + 1;
    }
}
/// FAKE_XR_PRESS's text into presses; false with why
bool read_presses(const char* text, std::vector<Press>& out, std::string& why) {
    out.clear();
    const std::string s = text ? text : "";
    if (s.empty() || s.back() == ',') return why = "\"" + s + "\": <seconds>:<input>[+<input>...][/<ms>], comma-separated", false;
    size_t at = 0;
    while (at < s.size()) {
        size_t comma = s.find(',', at);
        if (comma == std::string::npos) comma = s.size();
        const std::string one = s.substr(at, comma - at);
        at = comma + 1;
        const size_t colon = one.find(':');
        Press p;
        if (colon == std::string::npos || !read_number(one.substr(0, colon).c_str(), 0, 1e6, p.at))
            return why = "\"" + one + "\": <seconds>:<input>[+<input>...][/<ms>]", false;
        std::string inputs = one.substr(colon + 1);
        if (const size_t slash = inputs.find('/'); slash != std::string::npos) {
            if (!read_number(inputs.substr(slash + 1).c_str(), 1, 1e7, p.ms)) return why = "\"" + one + "\": its /<ms> is not a number of ms", false;
            inputs.resize(slash);
        }
        size_t from = 0;
        for (;;) {
            const size_t plus = inputs.find('+', from);
            const std::string name = inputs.substr(from, plus - from);
            const PressName* found = nullptr;
            for (const PressName& n : kPressNames)
                if (name == n.name) found = &n;
            if (!found) return why = "\"" + name + "\" is no input (LX LY LMENU LSTICK LTRIGGER LGRIP LUP LDOWN LLEFT LRIGHT, R the same with RA RB)", false;
            p.bits[found->hand] |= found->bit;
            if (plus == std::string::npos) break;
            from = plus + 1;
        }
        out.push_back(p);
    }
    return true;
}

enum class Profile { kTouch, kSimple };

struct Config {
    double hz = 90, turn = 25, pitch = 0, sway = 0;
    double fov[4] = {-50, 50, 50, -50};   // (the left eye's, degrees: left, right, up, down; the right eye's its mirror image)
    double cant[2] = {0, 0};
    uint32_t eye_w = 2064, eye_h = 2208;
    bool stage = false, alpha = false, layers = false, no_hmd = false;
    int fov_fixed = 0;   // (0 mutable, 1 fixed and held to, 2 fixed and only counted)
    double no_runtime_s = 0, no_hmd_s = 0;
    std::vector<double> stops, starts, recenters;
    double lost_at = 0;
    double fail_acquire = 0, fail_wait = 0, stall_s = 0, stall_ms = 1500;
    std::string inst_exts, dev_exts, gpu;
    Profile profile = Profile::kTouch;
    std::vector<Press> presses;
    std::string input_file, dump_dir;
    double dump_s = 0, dump_n = 3, dump_w = 800;
};

/// Every switch: its name and how it is read (false with why)
struct Switch {
    const char* name;
    bool (*read)(const char* v, Config& c, std::string& why);
};
bool flag(const char* v, bool& out, std::string& why) {
    if (!strcmp(v, "0") || !strcmp(v, "1")) return out = *v == '1', true;
    return why = "0 or 1", false;
}
#define NUM(field, lo, hi, what)                                                                                             \
    [](const char* v, Config& c, std::string& why) {                                                                         \
        return read_number(v, lo, hi, c.field) || (why = what, false);                                                       \
    }
#define WHOLE(field, lo, hi, what)                                                                                           \
    [](const char* v, Config& c, std::string& why) {                                                                         \
        return (read_number(v, lo, hi, c.field) && c.field == std::floor(c.field)) || (why = what, false);                   \
    }
const Switch kSwitches[] = {
    {"FAKE_XR_LOG", [](const char*, Config&, std::string&) { return true; }},   // (log_file reads it)
    {"FAKE_XR_HZ", NUM(hz, 10, 1000, "frames a second, 10 to 1000")},
    {"FAKE_XR_TURN", NUM(turn, 0, 180, "degrees, 0 to 180")},
    {"FAKE_XR_PITCH", NUM(pitch, -89, 89, "degrees, -89 to 89")},
    {"FAKE_XR_SWAY", NUM(sway, 0, 10, "metres, 0 to 10")},
    {"FAKE_XR_FOV", [](const char* v, Config& c, std::string& why) {
         std::vector<double> n;
         if (!read_numbers(v, -89, 89, n) || n.size() != 4 || n[0] >= n[1] || n[3] >= n[2])
             return why = "<left>,<right>,<up>,<down> degrees, each -89 to 89, left under right and down under up", false;
         std::copy(n.begin(), n.end(), c.fov);
         return true;
     }},
    {"FAKE_XR_CANT", [](const char* v, Config& c, std::string& why) {
         std::vector<double> n;
         if (!read_numbers(v, -45, 45, n) || n.size() > 2) return why = "<degrees>[,<degrees>], -45 to 45", false;
         c.cant[0] = n[0], c.cant[1] = n.size() > 1 ? n[1] : n[0];
         return true;
     }},
    {"FAKE_XR_EYE", [](const char* v, Config& c, std::string& why) {
         // (two whole numbers in digits alone round one x: no sign, space or other form sscanf would take)
         const std::string t = v;
         const size_t x = t.find('x');
         const std::string a = x == std::string::npos ? "" : t.substr(0, x), b = x == std::string::npos ? "" : t.substr(x + 1);
         const auto digits = [](const std::string& n) { return !n.empty() && n.size() <= 4 && n.find_first_not_of("0123456789") == std::string::npos; };
         const unsigned w = digits(a) ? (unsigned)std::stoul(a) : 0, h = digits(b) ? (unsigned)std::stoul(b) : 0;
         if (w < 16 || h < 16 || w > 8192 || h > 8192) return why = "<width>x<height>, digits alone, 16 to 8192 each", false;
         c.eye_w = w, c.eye_h = h;
         return true;
     }},
    {"FAKE_XR_STAGE", [](const char* v, Config& c, std::string& why) { return flag(v, c.stage, why); }},
    {"FAKE_XR_ALPHA", [](const char* v, Config& c, std::string& why) { return flag(v, c.alpha, why); }},
    {"FAKE_XR_LAYERS", [](const char* v, Config& c, std::string& why) { return flag(v, c.layers, why); }},
    {"FAKE_XR_NO_HMD", [](const char* v, Config& c, std::string& why) { return flag(v, c.no_hmd, why); }},
    {"FAKE_XR_FOV_FIXED", [](const char* v, Config& c, std::string& why) {
         if (!strcmp(v, "warn")) return c.fov_fixed = 2, true;
         bool on = false;
         if (!flag(v, on, why)) return why = "0, 1 or warn", false;
         return c.fov_fixed = on, true;
     }},
    {"FAKE_XR_NO_RUNTIME_S", NUM(no_runtime_s, 0, 1e6, "seconds")},
    {"FAKE_XR_NO_HMD_S", NUM(no_hmd_s, 0, 1e6, "seconds")},
    {"FAKE_XR_STOP", [](const char* v, Config& c, std::string& why) {
         c.stops.clear(), c.starts.clear();
         if (v[strlen(v) - 1] == ',') return why = "<stop s>-<ready s>[,...], no comma at the end", false;
         for (const char* p = v; *p;) {
             const char* end = strchr(p, ',');
             const std::string one(p, end ? end : p + strlen(p));
             const size_t dash = one.find('-');
             double a, b;
             if (dash == std::string::npos || !read_number(one.substr(0, dash).c_str(), 0, 1e6, a) ||
                 !read_number(one.substr(dash + 1).c_str(), 0, 1e6, b) || b <= a ||
                 (!c.starts.empty() && a <= c.starts.back()))
                 return why = "<stop s>-<ready s>[,...], each ready after its stop and before the next stop", false;
             c.stops.push_back(a), c.starts.push_back(b);
             if (!end) break;
             p = end + 1;
         }
         return true;
     }},
    {"FAKE_XR_LOST", NUM(lost_at, 0.001, 1e6, "seconds, over 0")},
    {"FAKE_XR_RECENTER", [](const char* v, Config& c, std::string& why) {
         if (!read_numbers(v, 0, 1e6, c.recenters) || !std::is_sorted(c.recenters.begin(), c.recenters.end()))
             return why = "<seconds>[,<seconds>...] in order", false;
         return true;
     }},
    {"FAKE_XR_FAIL_ACQUIRE", WHOLE(fail_acquire, 0, 1e9, "every n-th: a whole number")},
    {"FAKE_XR_FAIL_WAIT", WHOLE(fail_wait, 0, 1e9, "every n-th: a whole number")},
    {"FAKE_XR_STALL_S", NUM(stall_s, 0, 1e6, "seconds")},
    {"FAKE_XR_STALL_MS", NUM(stall_ms, 1, 4000, "milliseconds, 1 to 4000 (the runtime's own waits give up at 5 s)")},
    {"FAKE_XR_INST_EXTS", [](const char* v, Config& c, std::string&) { return c.inst_exts = v, true; }},
    {"FAKE_XR_DEV_EXTS", [](const char* v, Config& c, std::string&) { return c.dev_exts = v, true; }},
    {"FAKE_XR_GPU", [](const char* v, Config& c, std::string&) { return c.gpu = v, true; }},
    {"FAKE_XR_PROFILE", [](const char* v, Config& c, std::string& why) {
         if (!strcmp(v, "touch")) return c.profile = Profile::kTouch, true;
         if (!strcmp(v, "simple")) return c.profile = Profile::kSimple, true;
         return why = "touch or simple", false;
     }},
    {"FAKE_XR_PRESS", [](const char* v, Config& c, std::string& why) { return read_presses(v, c.presses, why); }},
    {"FAKE_XR_INPUT", [](const char* v, Config& c, std::string&) { return c.input_file = v, true; }},
    {"FAKE_XR_DUMP", [](const char* v, Config& c, std::string&) { return c.dump_dir = v, true; }},
    {"FAKE_XR_DUMP_S", NUM(dump_s, 0.1, 1e6, "seconds")},
    {"FAKE_XR_DUMP_N", WHOLE(dump_n, 1, 1e6, "a count, 1 or more")},
    {"FAKE_XR_DUMP_W", NUM(dump_w, 16, 8192, "pixels, 16 to 8192")},
};
#undef NUM
#undef WHOLE

/// The environment's FAKE_XR_ switches into c; false with why
bool read_config(Config& c, std::string& why) {
    c = Config{};
    for (char** e = environ; e && *e; e++) {
        if (strncmp(*e, "FAKE_XR_", 8)) continue;
        const char* eq = strchr(*e, '=');
        const std::string name(*e, eq ? (size_t)(eq - *e) : strlen(*e));
        const char* value = eq ? eq + 1 : "";
        const Switch* s = nullptr;
        for (const Switch& k : kSwitches)
            if (name == k.name) s = &k;
        if (!s) return why = name + " is no switch of the fake headset (docs/dev/reference/fake-headset.md)", false;
        std::string what;
        if (*value && !s->read(value, c, what)) return why = name + "=" + value + ": " + what, false;
    }
    return true;
}

// ---- poses ----
XrQuaternionf mul(const XrQuaternionf& p, const XrQuaternionf& q) {
    return {p.w * q.x + p.x * q.w + p.y * q.z - p.z * q.y, p.w * q.y - p.x * q.z + p.y * q.w + p.z * q.x,
            p.w * q.z + p.x * q.y - p.y * q.x + p.z * q.w, p.w * q.w - p.x * q.x - p.y * q.y - p.z * q.z};
}
XrQuaternionf conj(const XrQuaternionf& q) { return {-q.x, -q.y, -q.z, q.w}; }
XrVector3f rotate(const XrQuaternionf& q, const XrVector3f& v) {
    const XrQuaternionf r = mul(mul(q, {v.x, v.y, v.z, 0}), conj(q));
    return {r.x, r.y, r.z};
}
XrPosef compose(const XrPosef& a, const XrPosef& b) {   // (b in a's frame, into a's parent)
    const XrVector3f p = rotate(a.orientation, b.position);
    return {mul(a.orientation, b.orientation), {a.position.x + p.x, a.position.y + p.y, a.position.z + p.z}};
}
XrPosef inverse(const XrPosef& a) {
    const XrQuaternionf q = conj(a.orientation);
    const XrVector3f p = rotate(q, a.position);
    return {q, {-p.x, -p.y, -p.z}};
}
constexpr XrPosef kIdentity{{0, 0, 0, 1}, {0, 0, 0}};
bool unit(const XrQuaternionf& q) {
    const float n = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(n) && std::fabs(n - 1) < 0.01f;
}
bool finite(const XrPosef& p) {
    return std::isfinite(p.position.x) && std::isfinite(p.position.y) && std::isfinite(p.position.z) && unit(p.orientation);
}
XrQuaternionf yaw_pitch(double yaw, double pitch) {
    const double cy = std::cos(yaw / 2), sy = std::sin(yaw / 2), cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
    return {(float)(cy * sp), (float)(sy * cp), (float)(-sy * sp), (float)(cy * cp)};
}
constexpr double kDeg = M_PI / 180.0;
constexpr float kStageHeight = 1.6f;   // (the head's start over the floor: STAGE's origin under it)

// ---- the objects ----
// Handles are numbers that are never used twice in a run; each kind has its map. One lock (mu) guards them all. It is let go
// while a call sleeps (xrWaitFrame's pace and its wait for the frame before) and while an acquire or a release uses the
// queue (under gpu_mu); a dump's readback, in xrEndFrame, holds it: a dump is a debugging aid, not a frame's work.
std::mutex mu;
std::condition_variable frame_begun;   // (with mu: an xrWaitFrame waits on it for the frame before it to be begun)
// (under mu: the xrWaitFrame calls in that wait now. Raised just before the wait, which lets mu go only once it waits,
// so another thread that reads it over 0 under mu knows a wait is under way (or, once a second, one that timed out and
// looks again): the log says so, and a check waits on it)
int frame_waiters = 0;
uint64_t next_handle = 0x1000;
template <class H>
H new_handle() { return (H)(uintptr_t)(next_handle += 0x10); }

struct ActionSet {
    std::string name;
    uint32_t priority = 0;   // (an input bound in two active sets drives the higher priority's actions alone)
    bool attached = false;
};
struct ActionState {
    float v[2] = {0, 0};   // (bool and float in v[0]; a vector's x and y)
    bool active = false, changed = false;
    XrTime last = 0;
};
struct Action {
    XrActionSet set = XR_NULL_HANDLE;
    std::string name;
    XrActionType type = XR_ACTION_TYPE_BOOLEAN_INPUT;
    std::vector<XrPath> subs;
    ActionState state[3];   // (left, right, either: no subaction path)
};
struct Space {
    enum Kind { kView, kLocal, kStage, kAction } kind = kLocal;
    XrPosef offset = kIdentity;
    XrAction action = XR_NULL_HANDLE;
    XrPath sub = XR_NULL_PATH;
};
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    bool laid_out = false;   // (put in its layout: at its first acquire, a call that may use the queue)
};
struct Swapchain {
    uint32_t w = 0, h = 0, layers = 1, faces = 1, mips = 1;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageLayout layout = VK_IMAGE_LAYOUT_GENERAL;   // (the one the app gets each image in and gives it back in)
    std::vector<Image> images;
    std::deque<uint32_t> acquired;   // (in order; the front is the one a wait and a release are for)
    bool waited = false;              // (the front acquired image was waited for)
    uint32_t next = 0;
    int64_t released = -1;            // (the image released last: what a layer shows)
    uint64_t acquires = 0, waits = 0;
    bool fixed = false, acquired_once = false;   // (XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT: one image, acquired once ever)
};
struct Event {
    XrStructureType type;
    XrSession session;   // (whose it is: a session's events go with it)
    XrSessionState state;
    XrReferenceSpaceType space;
    XrTime time;
};

struct Hand {   // (one hand's inputs now)
    XrPosef pose = kIdentity;
    XrVector3f lin{}, ang{};
    bool moving = false;
    float trigger = 0, grip = 0, stick[2] = {0, 0};
    uint32_t buttons = 0;
};
struct Key {   // (a line of FAKE_XR_INPUT)
    double t;
    float v[12];   // (x y z, qx qy qz qw, trigger, grip, stick x, stick y, buttons)
};
struct Input {   // (FAKE_XR_INPUT's file as last read, FAKE_XR_PRESS's presses)
    std::vector<Key> keys[2];
    std::vector<Press> presses;   // (the file's: from when it was read)
    int64_t read_at = 0, seen = -1;
    int dumps_asked = 0;
};

struct Instance {
    bool going = false;   // (xrDestroyInstance under way)
    Config cfg;
    std::vector<std::string> paths{""};   // (XrPath n is paths[n]; 0 is XR_NULL_PATH)
    std::map<std::string, XrPath> path_ids;
    std::map<XrActionSet, ActionSet> sets;
    std::map<XrAction, Action> actions;
    std::map<XrPath, std::vector<XrActionSuggestedBinding>> suggested;   // (by profile)
    bool vulkan_enable = false, asked_requirements = false;
    VkPhysicalDevice handed_gpu = VK_NULL_HANDLE;
    std::deque<Event> events;
    int64_t made_at = 0;
};
XrInstance the_instance = XR_NULL_HANDLE;
std::unique_ptr<Instance> inst;   // (under mu)

struct Session {
    XrSession handle = XR_NULL_HANDLE;
    VkInstance vk_instance = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;   // (the runtime's: the last queued)
    XrSessionState seen = XR_SESSION_STATE_UNKNOWN;    // (the app's: the last it polled)
    bool running = false, exit_asked = false, synchronizing = false;
    int64_t began = 0;   // (made: the switches' seconds count from here)
    size_t stops_done = 0, starts_done = 0, recenters_done = 0;
    bool lost_said = false;
    std::vector<std::pair<XrTime, XrPosef>> local;   // (LOCAL in the room from each time on: its start, then each recenter)
    std::map<XrSpace, Space> spaces;
    std::map<XrSwapchain, Swapchain> chains;
    // the frame loop
    int64_t next_frame = 0, period = 11111111;
    uint64_t waited = 0, begun = 0;   // (xrWaitFrame's and xrBeginFrame's count: a begin takes a wait, an end a begin)
    bool in_frame = false;
    XrTime frame_time = 0, begun_time = 0;   // (the last wait's predicted display time; the one the begun frame is for)
    std::vector<XrEnvironmentBlendMode> blends;
    // the controllers
    bool attached = false, bound = false;
    XrPath profile = XR_NULL_PATH;
    std::map<XrPath, std::vector<XrActionSuggestedBinding>> bindings;   // (the suggested bindings as they were at its attach)
    std::set<std::tuple<XrAction, int, std::string>> suppressed;         // (bindings the last sync gave a higher set's source)
    int64_t presses_from = 0;   // (FAKE_XR_PRESS's time 0: the first sync with the session focused)
    Input input;
    // what is said every 10 s, and at the end
    uint64_t frames = 0, layer_count = 0, quads = 0, projections = 0, refused = 0, empty = 0, bad_fov = 0, other_time = 0, haptics[2] = {0, 0};
    uint64_t said_frames = 0;
    int64_t said_at = 0, layers_at = 0;
    // dumps
    int dumps = 0, dump_files = 0;   // (dumps taken, each numbered; the eye pictures of them written whole)
    int64_t dump_at = 0;
};
std::unique_ptr<Session> sess;   // (under mu: one session at a time)
bool ending = false;             // (under mu: xrDestroySession is draining the session before: no new one yet)
std::atomic<bool> lost{false};   // (an exception in a call: the instance lost, till it is destroyed: Guard)

double sess_s(const Session& s) { return (double)(now_ns() - s.began) * 1e-9; }

const char* state_name(XrSessionState s) {
    static const char* const names[] = {"UNKNOWN", "IDLE", "READY", "SYNCHRONIZED", "VISIBLE", "FOCUSED", "STOPPING", "LOSS_PENDING", "EXITING"};
    return s >= 0 && s <= 8 ? names[s] : "?";
}

// ---- paths ----
bool path_well_formed(const char* s) {
    const size_t n = strlen(s);
    if (n < 2 || n >= XR_MAX_PATH_LENGTH || s[0] != '/' || s[n - 1] == '/') return false;
    for (const char* p = s + 1; *p;) {
        const char* end = strchr(p, '/');
        const size_t len = end ? (size_t)(end - p) : strlen(p);
        if (!len || (len == 1 && *p == '.') || (len == 2 && p[0] == '.' && p[1] == '.')) return false;
        for (size_t i = 0; i < len; i++)
            if (!(islower((unsigned char)p[i]) || isdigit((unsigned char)p[i]) || p[i] == '-' || p[i] == '_' || p[i] == '.')) return false;
        if (!end) break;
        p = end + 1;
    }
    return true;
}
XrPath path_id(const std::string& s) {   // (under mu; the path known from now on)
    auto it = inst->path_ids.find(s);
    if (it != inst->path_ids.end()) return it->second;
    inst->paths.push_back(s);
    return inst->path_ids[s] = (XrPath)(inst->paths.size() - 1);
}
const std::string* path_text(XrPath p) { return p && p < inst->paths.size() ? &inst->paths[p] : nullptr; }
/// A subaction path's hand: 0 left, 1 right, 2 another top-level user path (no hand), -1 none OpenXR has
int hand_of(XrPath p) {
    const std::string* s = path_text(p);
    if (!s) return -1;
    if (*s == "/user/hand/left") return 0;
    if (*s == "/user/hand/right") return 1;
    for (const char* other : {"/user/head", "/user/gamepad", "/user/treadmill"})
        if (*s == other) return 2;
    return -1;
}

// ---- the interaction profiles ----
// The profiles OpenXR 1.0 itself has (an extension's are refused: this runtime lists none). The fake binds one, Touch or the
// simple controller (FAKE_XR_PROFILE): the inputs of those two are known one by one; another profile's suggested paths are
// held to the form of an input or output path only.
const char* const kCoreProfiles[] = {
    "/interaction_profiles/khr/simple_controller",  "/interaction_profiles/google/daydream_controller",
    "/interaction_profiles/htc/vive_controller",    "/interaction_profiles/htc/vive_pro",
    "/interaction_profiles/microsoft/motion_controller", "/interaction_profiles/microsoft/xbox_controller",
    "/interaction_profiles/oculus/go_controller",   "/interaction_profiles/oculus/touch_controller",
    "/interaction_profiles/valve/index_controller",
};
const char* profile_path(Profile p) {
    return p == Profile::kTouch ? "/interaction_profiles/oculus/touch_controller" : "/interaction_profiles/khr/simple_controller";
}
const char* const kTouchLeft[] = {"input/x/click", "input/x/touch", "input/y/click", "input/y/touch", "input/menu/click",
                                  "input/squeeze/value", "input/trigger/value", "input/trigger/touch", "input/thumbstick",
                                  "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch",
                                  "input/thumbrest/touch", "input/grip/pose", "input/aim/pose", "output/haptic"};
const char* const kTouchRight[] = {"input/a/click", "input/a/touch", "input/b/click", "input/b/touch", "input/system/click",
                                   "input/squeeze/value", "input/trigger/value", "input/trigger/touch", "input/thumbstick",
                                   "input/thumbstick/x", "input/thumbstick/y", "input/thumbstick/click", "input/thumbstick/touch",
                                   "input/thumbrest/touch", "input/grip/pose", "input/aim/pose", "output/haptic"};
const char* const kSimple[] = {"input/select/click", "input/menu/click", "input/grip/pose", "input/aim/pose", "output/haptic"};

enum class Kind { kBool, kFloat, kVector, kPose, kHaptic, kNone };
/// What an input path gives, from its last part: an identifier alone (trigger, thumbstick) the component OpenXR picks for an action
Kind kind_of(const std::string& part, XrActionType want) {
    const size_t slash = part.rfind('/');
    const std::string last = part.substr(slash + 1);
    if (!part.compare(0, 7, "output/")) return !last.compare(0, 6, "haptic") ? Kind::kHaptic : Kind::kNone;
    if (last == "click" || last == "touch") return Kind::kBool;
    if (last == "value" || last == "force" || last == "x" || last == "y") return Kind::kFloat;
    if (last == "pose") return Kind::kPose;
    if (slash == 5) {   // ("input/<identifier>": the identifier alone, the component OpenXR has the runtime pick)
        if (last == "aim" || last == "grip") return Kind::kPose;
        if (!last.compare(0, 10, "thumbstick") || !last.compare(0, 8, "trackpad"))
            return want == XR_ACTION_TYPE_VECTOR2F_INPUT ? Kind::kVector : Kind::kBool;
        return want == XR_ACTION_TYPE_BOOLEAN_INPUT ? Kind::kBool : Kind::kFloat;
    }
    return Kind::kNone;
}
bool fits(XrActionType t, Kind k) {
    switch (t) {
    case XR_ACTION_TYPE_BOOLEAN_INPUT:
    case XR_ACTION_TYPE_FLOAT_INPUT: return k == Kind::kBool || k == Kind::kFloat;
    case XR_ACTION_TYPE_VECTOR2F_INPUT: return k == Kind::kVector;
    case XR_ACTION_TYPE_POSE_INPUT: return k == Kind::kPose;
    case XR_ACTION_TYPE_VIBRATION_OUTPUT: return k == Kind::kHaptic;
    default: return false;
    }
}
/// A binding path split: its hand (0, 1; -1 another user path) and the rest after /user/hand/<side>/; false: not a binding path
bool split_binding(const std::string& path, int& hand, std::string& part) {
    for (int h = 0; h < 2; h++) {
        const std::string top = h ? "/user/hand/right/" : "/user/hand/left/";
        if (!path.compare(0, top.size(), top)) return hand = h, part = path.substr(top.size()), true;
    }
    for (const char* top : {"/user/head/", "/user/gamepad/"})
        if (!path.compare(0, strlen(top), top)) return hand = -1, part = path.substr(strlen(top)), true;
    return false;
}
/// Whether a profile the fake binds has that input on that hand: its path, or an identifier of it alone (input/trigger)
bool known_input(Profile p, int hand, const std::string& part) {
    const auto in = [&](const auto& list) {
        for (const char* x : list)
            if (part == x || (!strncmp(x, part.c_str(), part.size()) && x[part.size()] == '/' && part.rfind('/') == 5)) return true;
        return false;
    };
    if (p == Profile::kSimple) return in(kSimple);
    return hand ? in(kTouchRight) : in(kTouchLeft);
}

// ---- Vulkan: the runtime's own calls, on the app's device ----
struct Vk {
    PFN_vkGetInstanceProcAddr gipa = nullptr;
#define FAKE_XR_VK_INSTANCE(X) X(vkGetDeviceProcAddr) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties)
#define FAKE_XR_VK_DEVICE(X)                                                                                                 \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) \
    X(vkGetDeviceQueue) X(vkQueueSubmit) X(vkCreateCommandPool) X(vkDestroyCommandPool)                    \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkCmdPipelineBarrier) \
    X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore)          \
    X(vkDestroySemaphore) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements)          \
    X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory) X(vkCmdCopyImageToBuffer)
#define FAKE_XR_VK_POINTER(f) PFN_##f f = nullptr;
    FAKE_XR_VK_INSTANCE(FAKE_XR_VK_POINTER)
    FAKE_XR_VK_DEVICE(FAKE_XR_VK_POINTER)
    FAKE_XR_VK_POINTER(vkSignalSemaphore)   // (Vulkan 1.2's, FAKE_XR_STALL_S's alone: a device without it has no stalls)
#undef FAKE_XR_VK_POINTER
} vk;

bool load_vulkan(VkInstance instance) {
    if (!vk.gipa) {
        void* m = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
        if (m) vk.gipa = (PFN_vkGetInstanceProcAddr)dlsym(m, "vkGetInstanceProcAddr");
    }
    if (!vk.gipa || !instance) return false;
    bool all = true;
#define FAKE_XR_LOAD(f) all = (vk.f = (PFN_##f)vk.gipa(instance, #f)) && all;
    FAKE_XR_VK_INSTANCE(FAKE_XR_LOAD)
#undef FAKE_XR_LOAD
    return all;
}
bool load_device(VkDevice device) {
    bool all = true;
#define FAKE_XR_LOAD(f) all = (vk.f = (PFN_##f)vk.vkGetDeviceProcAddr(device, #f)) && all;
    FAKE_XR_VK_DEVICE(FAKE_XR_LOAD)
#undef FAKE_XR_LOAD
    vk.vkSignalSemaphore = (PFN_vkSignalSemaphore)vk.vkGetDeviceProcAddr(device, "vkSignalSemaphore");
    return all;
}

// The runtime's command buffers: a ring, each with its fence. gpu_mu guards them and the runtime's use of the queue; it may
// be taken with mu held, never mu with it held.
std::mutex gpu_mu;
constexpr int kRing = 8;
struct Gpu {
    VkDevice device = VK_NULL_HANDLE;   // (the device its objects are on: the session's, kept with them past its end)
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd[kRing] = {};
    VkFence fence[kRing] = {};
    bool pending[kRing] = {};
    int next = 0;
    VkSemaphore stall = VK_NULL_HANDLE;   // (FAKE_XR_STALL_S: a timeline the queue waits on, signalled from the CPU later)
    uint64_t stall_value = 0, stall_signalled = 0;
    int64_t stall_next = 0;
    std::thread stall_thread;
    std::mutex stall_mu;
    std::condition_variable stall_cv;
    bool stall_quit = false;
    // (when each stall asked and not let go yet is let go, in order. A vector: its room is made before a stall's submit,
    // so taking a stall in allocates nothing once the queue waits on it)
    std::vector<int64_t> stall_due;
    // (each slot's submit's order, and what may go only once that submit's work is done: a buffer or image it names)
    uint64_t sent = 0, seq[kRing] = {};
    std::vector<std::function<void()>> after[kRing];
    // (the swapchains of a session that has ended, destroyed with the ring's objects (let_go): taken whole from the session,
    // its map's nodes spliced in (merge), so the teardown that hands them over allocates nothing)
    std::map<XrSwapchain, Swapchain> kept;
};
Gpu& gpu = *new Gpu;   // (never destroyed: a joinable thread's destructor at exit would call std::terminate)

// ---- waits ----
// Two waits, each on its condition variable: xrWaitFrame's on frame_begun (with mu), for the frame before to be begun,
// ended too by the session going, not running or lost (once the app polled LOSS_PENDING) and by the instance lost; the
// stall thread's on stall_cv (with stall_mu), for a stall asked or due, ended by stall_quit (set by xrDestroySession,
// which then lets every stall go itself: an instance lost does not end it). Every change that can end a wait is followed
// by wake_waiters, so no wait sleeps past one; xrWaitFrame's also looks each second, the stall thread's timed one at its
// next stall.
/// Every waiting thread told a state it waits on changed (changed first: under the wait's mutex, or, `lost`, with the
/// mutex taken after: lose_instance)
void wake_waiters() {
    frame_begun.notify_all();
    gpu.stall_cv.notify_all();
}
/// The instance lost (an exception in a call: Guard): the state set, then each wait's mutex taken and let go, so a wait
/// that read the state before it changed is in its wait by now and is woken, never missing it; then every wait woken
/// (the stall thread's too, which reads no `lost`: woken all the same, so a later wait that does is never forgotten)
void lose_instance() {
    lost = true;
    { std::lock_guard lk(mu); }
    { std::lock_guard sl(gpu.stall_mu); }
    wake_waiters();
}

constexpr uint64_t kWaitNs = 5000000000ull;   // (the runtime's waits on its own work: 5 s at most each)
/// A slot's submit waited for, timeout_ns at most: VK_SUCCESS once its work is done (or the device lost: it never runs),
/// and then what waited for it goes; VK_TIMEOUT while it is still the GPU's; another result: the wait itself failed (an
/// out-of-memory), the work's state not known, the slot still pending
VkResult wait_slot(VkDevice device, int i, uint64_t timeout_ns = kWaitNs) {
    if (!gpu.pending[i]) return VK_SUCCESS;
    const VkResult r = vk.vkWaitForFences(device, 1, &gpu.fence[i], VK_TRUE, timeout_ns);
    if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST) return r;
    gpu.pending[i] = false;
    for (auto& go : gpu.after[i]) go();
    gpu.after[i].clear();
    return VK_SUCCESS;
}
/// The slot submitted last of those still pending, -1 none: its work ends after every other's (one queue, in order)
int newest_pending() {
    int n = -1;
    for (int i = 0; i < kRing; i++)
        if (gpu.pending[i] && (n < 0 || gpu.seq[i] > gpu.seq[n])) n = i;
    return n;
}
/// The next command buffer of the ring, begun; null (said) when its last use did not end in 5 s, or it could not be reset
/// or begun (an out-of-memory)
VkCommandBuffer gpu_begin(VkDevice device) {
    if (!gpu.pool) return say("the runtime's command buffers are gone: the session has ended"), VK_NULL_HANDLE;
    const int i = gpu.next;
    if (const VkResult r = wait_slot(device, i); r != VK_SUCCESS) {
        if (r == VK_TIMEOUT) say("the runtime's own work on the queue did not end in 5 s");
        else say("waiting for the runtime's own work on the queue failed (%d)", (int)r);
        return VK_NULL_HANDLE;
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VkResult r = vk.vkResetCommandBuffer(gpu.cmd[i], 0);
    if (r == VK_SUCCESS) r = vk.vkBeginCommandBuffer(gpu.cmd[i], &bi);
    if (r != VK_SUCCESS) return say("the runtime's command buffer could not be begun (%d)", (int)r), VK_NULL_HANDLE;
    return gpu.cmd[i];
}
/// Every command buffer of the ring waited for (timeout_ns each at most): VK_SUCCESS once all are done, VK_TIMEOUT while
/// one is still the GPU's, or the first failed wait's result
VkResult gpu_wait_all(VkDevice device, uint64_t timeout_ns = kWaitNs) {
    VkResult all = VK_SUCCESS;
    for (int i = 0; i < kRing; i++) {
        const VkResult r = wait_slot(device, i, timeout_ns);
        if (r != VK_SUCCESS && (all == VK_SUCCESS || all == VK_TIMEOUT)) all = r;
    }
    return all;
}
/// What a submit came to: not sent (nothing of it on the GPU), done, or sent and still the GPU's after the wait
enum class Sent { kFailed, kDone, kPending };
/// A submit with the fence of the ring's next slot, which is not pending (waited for): kFailed leaves the slot as it was,
/// nothing of it on the GPU; else the slot is pending and the ring moves on. wait: until it is done (5 s at most)
Sent submit_slot(VkDevice device, VkQueue queue, const VkSubmitInfo& si, bool wait) {
    const int i = gpu.next;
    // (each counted only once it took: a fence not reset is still signalled, and would end a wait for this submit at once)
    if (vk.vkResetFences(device, 1, &gpu.fence[i]) != VK_SUCCESS) return Sent::kFailed;
    if (vk.vkQueueSubmit(queue, 1, &si, gpu.fence[i]) != VK_SUCCESS) return Sent::kFailed;
    gpu.pending[i] = true, gpu.seq[i] = ++gpu.sent, gpu.next = (i + 1) % kRing;
    if (!wait) return Sent::kPending;
    return wait_slot(device, i) == VK_SUCCESS ? Sent::kDone : Sent::kPending;
}
/// The command buffer gpu_begin gave ended and submitted to the queue; wait: until it is done (5 s at most)
Sent gpu_submit(VkDevice device, VkQueue queue, bool wait) {
    const int i = gpu.next;
    if (vk.vkEndCommandBuffer(gpu.cmd[i]) != VK_SUCCESS) return Sent::kFailed;   // (an out-of-memory: no recording to submit)
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1, si.pCommandBuffers = &gpu.cmd[i];
    return submit_slot(device, queue, si, wait);
}
void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkImageAspectFlags aspect, uint32_t layers,
             uint32_t mips) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from, b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {aspect, 0, mips, 0, layers};
    vk.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}
uint32_t memory_type(VkPhysicalDevice physical, uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags rather) {
    VkPhysicalDeviceMemoryProperties mp;
    vk.vkGetPhysicalDeviceMemoryProperties(physical, &mp);
    for (VkMemoryPropertyFlags w : {want | rather, want})
        for (uint32_t t = 0; t < mp.memoryTypeCount; t++)
            if ((bits & (1u << t)) && (mp.memoryTypes[t].propertyFlags & w) == w) return t;
    return UINT32_MAX;
}
VkImageAspectFlags aspect_of(VkFormat f) { return f == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT; }

/// The stall's timeline signalled to value from the CPU (stall_mu held). stall_signalled counts it only once the signal
/// took: one that failed (an out-of-memory) leaves the queue held and the count as it was, so it is tried again
VkResult stall_signal(VkDevice device, uint64_t value) {
    VkSemaphoreSignalInfo sg{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
    sg.semaphore = gpu.stall, sg.value = value;
    const VkResult r = vk.vkSignalSemaphore(device, &sg);
    if (r == VK_SUCCESS) gpu.stall_signalled = value;
    return r;
}
// (a stall whose signal failed: tried again this often; at the session's end 50 times, 5 s, as the runtime's other waits.
// A check makes it shorter, only while no stall thread runs)
std::chrono::milliseconds stall_retry{100};
constexpr int kStallTries = 50;
constexpr int kDrainRounds = 12;   // (xrDestroySession's rounds of waits for its work: a minute at least)
/// FAKE_XR_STALL_S: once due, the headset's queue held for FAKE_XR_STALL_MS behind a wait the CPU ends later (gpu_mu held)
void maybe_stall(VkDevice device, VkQueue queue, double stall_s, double stall_ms, double secs) {
    if (stall_s <= 0) return;
    if (!vk.vkSignalSemaphore) {
        static bool told;
        if (!told) told = true, say("FAKE_XR_STALL_S: the device has no vkSignalSemaphore (Vulkan 1.2): no stalls");
        return;
    }
    const int64_t now = now_ns();
    if (!gpu.stall_next) gpu.stall_next = now + (int64_t)(stall_s * 1e9);
    if (now < gpu.stall_next) return;
    gpu.stall_next = now + (int64_t)(stall_s * 1e9);
    if (!gpu.stall) {
        VkSemaphoreTypeCreateInfo tt{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        tt.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo ci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        ci.pNext = &tt;
        if (const VkResult r = vk.vkCreateSemaphore(device, &ci, nullptr, &gpu.stall); r != VK_SUCCESS) {
            gpu.stall = VK_NULL_HANDLE;   // (Vulkan leaves it undefined on a failure)
            return say("%.1f s: FAKE_XR_STALL_S: the stall's semaphore could not be made (%d): none this time", secs, (int)r);
        }
        try {   // (a thread the system will not make: no stall, the semaphore given back; never an exception into the app)
            gpu.stall_thread = std::thread([device] {
                std::unique_lock lk(gpu.stall_mu);
                bool told = false;   // (of the stall at the front failing: said once)
                for (;;) {   // (each stall let go at its own time, in order. At the session's end xrDestroySession lets the rest go)
                    gpu.stall_cv.wait(lk, [] { return gpu.stall_quit || !gpu.stall_due.empty(); });
                    if (gpu.stall_quit) return;
                    const int64_t wait = gpu.stall_due.front() - now_ns();
                    if (wait > 0 && gpu.stall_cv.wait_for(lk, std::chrono::nanoseconds(wait), [] { return gpu.stall_quit; })) continue;
                    const uint64_t value = gpu.stall_signalled + 1;
                    if (const VkResult r = stall_signal(device, value); r != VK_SUCCESS) {   // (kept: the queue held until it takes)
                        if (!told) told = true, say("FAKE_XR_STALL_S: letting stall %llu go failed (%d): tried again each %lld ms", (unsigned long long)value,
                                                      (int)r, (long long)stall_retry.count());
                        gpu.stall_due.front() = now_ns() + std::chrono::nanoseconds(stall_retry).count();
                        continue;
                    }
                    told = false;
                    gpu.stall_due.erase(gpu.stall_due.begin());
                }
            });
        } catch (const std::exception& e) {   // (std::system_error, or an out-of-memory for its state)
            vk.vkDestroySemaphore(device, gpu.stall, nullptr), gpu.stall = VK_NULL_HANDLE;
            return say("%.1f s: FAKE_XR_STALL_S: no thread for the stalls (%s): none this time", secs, e.what());
        }
    }
    uint64_t value;   // (the next; counted once it is submitted: gpu_mu, held, is what changes it)
    {
        // (room for it in the stall thread's list made now, so nothing allocates once the queue waits on it. The thread only
        // ever takes entries out, so the room stays)
        std::lock_guard lk(gpu.stall_mu);
        value = gpu.stall_value + 1;
        try {
            gpu.stall_due.reserve(gpu.stall_due.size() + 1);
        } catch (const std::exception& e) {   // (a stall is a test's aid: an out-of-memory makes none, said)
            return say("%.1f s: FAKE_XR_STALL_S: no room for the stall (%s): none this time", secs, e.what());
        }
    }
    VkTimelineSemaphoreSubmitInfo ts{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    ts.waitSemaphoreValueCount = 1, ts.pWaitSemaphoreValues = &value;
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.pNext = &ts, si.waitSemaphoreCount = 1, si.pWaitSemaphores = &gpu.stall, si.pWaitDstStageMask = &stage;
    // (with a fence of the ring, so the session's end waits for the wait before the semaphore goes)
    if (wait_slot(device, gpu.next) != VK_SUCCESS || submit_slot(device, queue, si, false) == Sent::kFailed)
        return say("%.1f s: FAKE_XR_STALL_S: the stall could not be submitted: none this time", secs);
    {
        std::lock_guard lk(gpu.stall_mu);
        gpu.stall_value = value;
        gpu.stall_due.push_back(now + (int64_t)(stall_ms * 1e6));   // (in the room made above)
    }
    wake_waiters();
    say("%.1f s: the headset's queue held %.0f ms (stall %llu)", secs, stall_ms, (unsigned long long)value);
}

/// The ring's objects and the images kept with them (gpu.kept: an ended session's), destroyed once the GPU is done with
/// them: first any stall still held let go (tries signals, stall_retry apart; a lost device lets it go too), then the
/// ring's work waited for (timeout_ns a command buffer; a lost device ends it), then all of it destroyed. VK_SUCCESS once
/// they are gone (or there were none); else what stopped it, every object kept for a later try (gpu_mu held, the stall
/// thread gone)
VkResult let_go(uint64_t timeout_ns, int tries) {
    if (!gpu.pool) return VK_SUCCESS;
    if (gpu.stall) {
        std::lock_guard sl(gpu.stall_mu);
        for (int t = 1; gpu.stall_signalled < gpu.stall_value; t++) {
            const VkResult r = stall_signal(gpu.device, gpu.stall_value);
            if (r == VK_SUCCESS || r == VK_ERROR_DEVICE_LOST) break;
            if (t >= tries) return r;
            std::this_thread::sleep_for(stall_retry);
        }
    }
    if (const VkResult r = gpu_wait_all(gpu.device, timeout_ns); r != VK_SUCCESS) return r;
    for (const auto& [handle, chain] : gpu.kept)
        for (const Image& im : chain.images) vk.vkDestroyImage(gpu.device, im.image, nullptr), vk.vkFreeMemory(gpu.device, im.memory, nullptr);
    gpu.kept.clear();
    for (int i = 0; i < kRing; i++) vk.vkDestroyFence(gpu.device, gpu.fence[i], nullptr);
    vk.vkDestroyCommandPool(gpu.device, gpu.pool, nullptr);
    if (gpu.stall) vk.vkDestroySemaphore(gpu.device, gpu.stall, nullptr);
    gpu.pool = VK_NULL_HANDLE, gpu.stall = VK_NULL_HANDLE, gpu.device = VK_NULL_HANDLE;
    return VK_SUCCESS;
}

/// The runtime's barrier on an image, its layout kept, submitted to the queue from the calling thread: what an in-process
/// runtime's client does at each acquire and release
struct Touch {   // (what touch needs, taken under mu)
    VkDevice device;
    VkQueue queue;
    VkImage image;
    VkImageLayout from, layout;   // (from UNDEFINED at an image's first acquire, else its layout kept)
    VkImageAspectFlags aspect;
    uint32_t layers, mips;
};
bool touch(const Touch& t) {
    const VkCommandBuffer cmd = gpu_begin(t.device);
    if (!cmd) return false;
    barrier(cmd, t.image, t.from, t.layout, t.aspect, t.layers, t.mips);
    return gpu_submit(t.device, t.queue, false) != Sent::kFailed;
}

// ---- the head, the hands and the room ----
// The room is the space the tracking runs in: its origin is where the head started, -z ahead, +y up. STAGE is the room's
// floor under it (kStageHeight down), LOCAL the room until a recenter moves it to the head's place and heading then.

struct Head {
    double yaw, pitch;
    XrVector3f at;
};
Head head_at(const Session& s, const Config& c, XrTime t) {
    const double secs = (double)(t - s.began) * 1e-9;
    Head h;
    h.yaw = c.turn * kDeg * std::sin(secs * 2.0 * M_PI / 8.0);
    h.pitch = c.pitch * kDeg;
    const double sway = c.sway, a = secs * 2.0 * M_PI / 5.0;
    h.at = {(float)(sway * std::sin(a)), (float)(sway * (std::cos(a) - 1)), (float)(0.5 * sway * std::sin(2 * a))};
    return h;
}
XrPosef head_pose(const Session& s, const Config& c, XrTime t) {
    const Head h = head_at(s, c, t);
    return {yaw_pitch(h.yaw, h.pitch), h.at};
}
XrPosef local_at(const Session& s, XrTime t) {
    XrPosef p = kIdentity;
    for (const auto& [from, pose] : s.local)
        if (t >= from) p = pose;
    return p;
}

/// FAKE_XR_INPUT's file read again when it was replaced (rename a whole new one over it): its keyframes, presses and dumps
void read_input(Session& s, const Config& c) {
    if (c.input_file.empty()) return;
    struct stat st;
    // (the file opened first, and its identity taken from what was opened: one renamed over it meanwhile is the next read's)
    FILE* f = fopen(c.input_file.c_str(), "r");
    if (!f) return;
    OnExit closed{[f] { fclose(f); }};   // (however this ends: an out-of-memory reading it too)
    if (fstat(fileno(f), &st) != 0) return;
    const int64_t id = (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec + (int64_t)st.st_ino * 7919;
    if (id == s.input.seen) return;
    Input in;
    in.seen = id;
    in.read_at = now_ns();
    char line[1024];
    int n = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        n++;
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '\n' || *p == '#') continue;
        p[strcspn(p, "\r\n")] = 0;
        for (size_t e = strlen(p); e && (p[e - 1] == ' ' || p[e - 1] == '\t');) p[--e] = 0;
        if (!strncmp(p, "press", 5) && (p[5] == ' ' || p[5] == '\t')) {
            std::vector<Press> more;
            std::string why;
            if (!read_presses(p + 6 + strspn(p + 6, " \t"), more, why)) {
                if (bad++ < 5) say("%s line %d: %s", c.input_file.c_str(), n, why.c_str());
                continue;
            }
            in.presses.insert(in.presses.end(), more.begin(), more.end());
            continue;
        }
        if (!strcmp(p, "dump")) {
            in.dumps_asked++;
            continue;
        }
        Key k{};
        char hand = 0, extra = 0;
        float* v = k.v;
        const bool read = sscanf(p, "%lf %c %f %f %f %f %f %f %f %f %f %f %f %f %c", &k.t, &hand, v, v + 1, v + 2, v + 3, v + 4, v + 5,
                                 v + 6, v + 7, v + 8, v + 9, v + 10, v + 11, &extra) == 14 && (hand == 'L' || hand == 'R');
        if (!read) {
            if (bad++ < 5) say("%s line %d is none of: <t> <L|R> x y z qx qy qz qw trigger grip stick_x stick_y buttons, press ..., dump", c.input_file.c_str(), n);
            continue;
        }
        // (each value one a controller gives: a time and a place, a unit turn, trigger and grip 0 to 1, a stick -1 to 1
        // each way, the buttons a whole number of the four bits)
        bool sane = std::isfinite(k.t) && k.t >= 0 && unit({v[3], v[4], v[5], v[6]});
        for (int j = 0; j < 3; j++) sane = sane && std::isfinite(v[j]) && std::fabs(v[j]) < 100;
        for (int j = 7; j < 9; j++) sane = sane && v[j] >= 0 && v[j] <= 1;
        for (int j = 9; j < 11; j++) sane = sane && v[j] >= -1 && v[j] <= 1;
        sane = sane && v[11] >= 0 && v[11] <= 15 && v[11] == std::floor(v[11]);
        if (!sane) {
            if (bad++ < 5) say("%s line %d: a value out of its range (t 0 or more, x y z within 100 m, a unit turn, trigger and grip 0 to 1, "
                               "the stick -1 to 1, buttons 0 to 15)", c.input_file.c_str(), n);
            continue;
        }
        std::vector<Key>& list = in.keys[hand == 'R'];
        if (!list.empty() && k.t < list.back().t) {
            if (bad++ < 5) say("%s line %d: its time is before the line before it of that hand", c.input_file.c_str(), n);
            continue;
        }
        list.push_back(k);
    }
    say("%.1f s: %s read: %zu and %zu keyframes, %zu presses%s, %d lines refused", sess_s(s), c.input_file.c_str(), in.keys[0].size(),
        in.keys[1].size(), in.presses.size(), in.dumps_asked ? ", a dump asked" : "", bad);
    s.input = std::move(in);
}

/// One hand at time t: its rest pose, FAKE_XR_INPUT's keyframes over it, then the presses of FAKE_XR_PRESS and the file
Hand hand_at(const Session& s, const Config& c, int h, XrTime t) {
    Hand o;
    o.pose = {{0, 0, 0, 1}, {h ? 0.2f : -0.2f, -0.45f, -0.3f}};
    const std::vector<Key>& k = s.input.keys[h];
    if (!k.empty() && (double)(t - s.input.read_at) * 1e-9 >= k[0].t) {   // (before its first line's time, the hand rests)
        const double secs = (double)(t - s.input.read_at) * 1e-9;
        size_t i = 0;
        while (i + 1 < k.size() && k[i + 1].t <= secs) i++;
        Key now = k[i];
        if (i + 1 < k.size() && secs > k[i].t && k[i + 1].t > k[i].t) {   // (the pose between two lines moves evenly: its velocities told)
            const Key &a = k[i], &b = k[i + 1];
            const double d = b.t - a.t;
            const float f = (float)((secs - a.t) / d);
            float dot = 0, n = 0;
            for (int j = 3; j < 7; j++) dot += a.v[j] * b.v[j];
            const float sign = dot < 0 ? -1.0f : 1.0f;
            float lin[3];
            for (int j = 0; j < 3; j++) now.v[j] = a.v[j] + (b.v[j] - a.v[j]) * f, lin[j] = (float)((b.v[j] - a.v[j]) / d);
            for (int j = 3; j < 7; j++) now.v[j] = a.v[j] * (1 - f) + sign * b.v[j] * f, n += now.v[j] * now.v[j];
            for (int j = 3; j < 7; j++) now.v[j] /= std::sqrt(std::max(n, 1e-9f));
            const XrQuaternionf qa{a.v[3], a.v[4], a.v[5], a.v[6]};
            XrQuaternionf qb{b.v[3], b.v[4], b.v[5], b.v[6]};
            if (sign < 0) qb = {-qb.x, -qb.y, -qb.z, -qb.w};
            const XrQuaternionf turn = mul(qb, conj(qa));   // (b times a's inverse: the turn between them, an axis and an angle over d)
            const float l = std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z);
            const float angle = 2 * std::atan2(l, turn.w);
            o.lin = {lin[0], lin[1], lin[2]};
            if (l > 1e-6f) o.ang = {(float)(turn.x / l * angle / d), (float)(turn.y / l * angle / d), (float)(turn.z / l * angle / d)};
            o.moving = true;
        }
        o.pose = {{now.v[3], now.v[4], now.v[5], now.v[6]}, {now.v[0], now.v[1], now.v[2]}};
        o.trigger = now.v[7], o.grip = now.v[8], o.stick[0] = now.v[9], o.stick[1] = now.v[10];
        o.buttons = (uint32_t)now.v[11];   // (0 to 15, read_input held it to that)
    }
    const auto apply = [&](const std::vector<Press>& list, int64_t from) {
        if (!from) return;
        const double secs = (double)(t - from) * 1e-9;
        for (const Press& p : list) {
            if (secs < p.at || secs >= p.at + p.ms * 1e-3) continue;
            const uint32_t b = p.bits[h];
            o.buttons |= b & 15u;
            if (b & kTrigger) o.trigger = 1;
            if (b & kGrip) o.grip = 1;
            if (b & kUp) o.stick[1] = 1;
            if (b & kDown) o.stick[1] = -1;
            if (b & kRight) o.stick[0] = 1;
            if (b & kLeft) o.stick[0] = -1;
        }
    };
    apply(c.presses, s.presses_from);
    apply(s.input.presses, s.input.read_at);
    return o;
}

/// The value an input of the bound profile gives now (bool and float in v[0], a vector in v[0], v[1]); false: none
bool input_value(const Hand& in, Profile p, int hand, const std::string& part, XrActionType type, float v[2]) {
    v[0] = v[1] = 0;
    const bool stick_touched = (in.buttons & kStickClick) || in.stick[0] != 0 || in.stick[1] != 0;
    const bool b = type == XR_ACTION_TYPE_BOOLEAN_INPUT;
    struct Row {
        const char* part;
        float value;
    };
    const Row touch[] = {
        {hand ? "input/a/click" : "input/x/click", (float)!!(in.buttons & kLower)},
        {hand ? "input/a/touch" : "input/x/touch", (float)!!(in.buttons & kLower)},
        {hand ? "input/a" : "input/x", (float)!!(in.buttons & kLower)},
        {hand ? "input/b/click" : "input/y/click", (float)!!(in.buttons & kUpper)},
        {hand ? "input/b/touch" : "input/y/touch", (float)!!(in.buttons & kUpper)},
        {hand ? "input/b" : "input/y", (float)!!(in.buttons & kUpper)},
        {hand ? "input/system/click" : "input/menu/click", (float)!!(in.buttons & kMenu)},
        {hand ? "input/system" : "input/menu", (float)!!(in.buttons & kMenu)},
        {"input/trigger/value", in.trigger},
        {"input/trigger", b ? (float)(in.trigger > 0.5f) : in.trigger},
        {"input/trigger/touch", (float)(in.trigger > 0)},
        {"input/squeeze/value", in.grip},
        {"input/squeeze", b ? (float)(in.grip > 0.5f) : in.grip},
        {"input/thumbstick/x", in.stick[0]},
        {"input/thumbstick/y", in.stick[1]},
        {"input/thumbstick/click", (float)!!(in.buttons & kStickClick)},
        {"input/thumbstick/touch", (float)stick_touched},
        {"input/thumbrest/touch", 0},
    };
    const Row simple[] = {
        {"input/select/click", (float)!!(in.buttons & kLower)},
        {"input/select", (float)!!(in.buttons & kLower)},
        {"input/menu/click", (float)!!(in.buttons & kMenu)},
        {"input/menu", (float)!!(in.buttons & kMenu)},
    };
    if (p == Profile::kTouch && part == "input/thumbstick") {
        if (type == XR_ACTION_TYPE_VECTOR2F_INPUT) return v[0] = in.stick[0], v[1] = in.stick[1], true;
        return v[0] = (float)!!(in.buttons & kStickClick), true;
    }
    const Row* rows = p == Profile::kTouch ? touch : simple;
    const size_t n = p == Profile::kTouch ? std::size(touch) : std::size(simple);
    for (size_t i = 0; i < n; i++)
        if (part == rows[i].part) {
            v[0] = rows[i].value;
            if (b) v[0] = v[0] > 0.5f ? 1.0f : 0.0f;
            return true;
        }
    return false;
}

/// Whether a subaction (hand: 0, 1, or 2 either) of an action is one the action has
bool action_has(const Action& a, int hand) {
    if (hand == 2) return true;
    for (XrPath p : a.subs)
        if (hand_of(p) == hand) return true;
    return a.subs.empty();
}
/// A binding path's input source: "input/<identifier>", its component left off (input/thumbstick/click: input/thumbstick)
std::string input_source(const std::string& part) {
    const size_t first = part.find('/'), second = first == std::string::npos ? first : part.find('/', first + 1);
    return second == std::string::npos ? part : part.substr(0, second);
}
/// The bound profile's bindings of an action that drive it for a hand: their paths after /user/hand/<side>/ (a binding of
/// an input that cannot drive the action, or on a hand it has no subaction path for, drives nothing)
std::vector<std::string> bound_parts(const Session& s, XrAction a, int hand) {
    std::vector<std::string> out;
    auto act = inst->actions.find(a);
    if (!s.bound || !s.profile || act == inst->actions.end() || !action_has(act->second, hand)) return out;
    auto it = s.bindings.find(s.profile);
    if (it == s.bindings.end()) return out;
    for (const XrActionSuggestedBinding& b : it->second) {
        int h;
        std::string part;
        if (b.action == a && split_binding(*path_text(b.binding), h, part) && h == hand && fits(act->second.type, kind_of(part, act->second.type)))
            out.push_back(part);
    }
    return out;
}

/// A space in the room at time t: its pose and whether it is located (tracked)
bool space_in_room(const Session& s, const Config& c, const Space& sp, XrTime t, XrPosef& out, XrSpaceVelocity* vel) {
    if (vel) vel->velocityFlags = 0;
    switch (sp.kind) {
    case Space::kView: out = compose(head_pose(s, c, t), sp.offset); return true;
    case Space::kLocal: out = compose(local_at(s, t), sp.offset); return true;
    case Space::kStage: out = compose({{0, 0, 0, 1}, {0, -kStageHeight, 0}}, sp.offset); return true;
    case Space::kAction: {
        auto it = inst->actions.find(sp.action);
        if (it == inst->actions.end()) return false;
        // (its hand: the subaction path's; with none, the hand whose state is active, the left before the right)
        const ActionState* per = it->second.state;
        const int hand = sp.sub ? hand_of(sp.sub) : per[0].active ? 0 : per[1].active ? 1 : -1;
        if (hand != 0 && hand != 1) return false;
        if (!per[hand].active || bound_parts(s, sp.action, hand).empty()) return false;
        const Hand in = hand_at(s, c, hand, t);
        out = compose(in.pose, sp.offset);
        if (vel && in.moving) {
            vel->velocityFlags = XR_SPACE_VELOCITY_LINEAR_VALID_BIT | XR_SPACE_VELOCITY_ANGULAR_VALID_BIT;
            vel->linearVelocity = in.lin, vel->angularVelocity = in.ang;
        }
        return true;
    }
    }
    return false;
}

/// The eyes' FOV: FAKE_XR_FOV's, the right eye's the left's mirror image
void eye_fovs(const Config& c, XrFovf out[2]) {
    const float k = (float)kDeg;
    const float l = (float)c.fov[0] * k, r = (float)c.fov[1] * k, u = (float)c.fov[2] * k, d = (float)c.fov[3] * k;
    out[0] = {l, r, u, d};
    out[1] = {-r, -l, u, d};
}
/// Each eye in the view space: 63 mm apart, turned out by FAKE_XR_CANT
XrPosef eye_in_head(const Config& c, int e) {
    const double cant = c.cant[e] * kDeg / 2;
    return {{0, (float)(e ? -std::sin(cant) : std::sin(cant)), 0, (float)std::cos(cant)}, {e ? 0.0315f : -0.0315f, 0, 0}};
}

/// A frame's period: FAKE_XR_HZ's
int64_t period_of(const Config& c) { return (int64_t)(1e9 / c.hz); }

// ---- the session's life ----
void queue_state(Session& s, XrSessionState st) {
    s.state = st;
    inst->events.push_back({XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED, s.handle, st, XR_REFERENCE_SPACE_TYPE_LOCAL, now_ns()});
}
/// Down from where the session is to STOPPING
void queue_stop(Session& s) {
    if (s.state == XR_SESSION_STATE_FOCUSED) queue_state(s, XR_SESSION_STATE_VISIBLE);
    if (s.state == XR_SESSION_STATE_VISIBLE) queue_state(s, XR_SESSION_STATE_SYNCHRONIZED);
    if (s.state == XR_SESSION_STATE_SYNCHRONIZED || s.state == XR_SESSION_STATE_READY) queue_state(s, XR_SESSION_STATE_STOPPING);
}
/// The switches' events due by now: FAKE_XR_STOP, _LOST, _RECENTER (under mu)
void life(Session& s, const Config& c) {
    const double t = sess_s(s);
    if (s.lost_said) return;   // (lost: nothing more happens to it)
    if (s.stops_done < c.stops.size() && t >= c.stops[s.stops_done] && s.running && s.state != XR_SESSION_STATE_STOPPING) {
        s.stops_done++;
        say("%.1f s: the session stops (FAKE_XR_STOP)", t);
        queue_stop(s);
    }
    if (s.starts_done < s.stops_done && t >= c.starts[s.starts_done] && !s.running && s.state == XR_SESSION_STATE_IDLE && !s.exit_asked) {
        s.starts_done++;
        say("%.1f s: the session is ready again (FAKE_XR_STOP)", t);
        queue_state(s, XR_SESSION_STATE_READY);
    }
    if (c.lost_at > 0 && t >= c.lost_at && !s.lost_said) {
        s.lost_said = true;
        say("%.1f s: the session is lost (FAKE_XR_LOST)", t);
        queue_state(s, XR_SESSION_STATE_LOSS_PENDING);
    }
    if (s.recenters_done < c.recenters.size() && t >= c.recenters[s.recenters_done]) {
        s.recenters_done++;
        const XrTime at = now_ns() + s.period;   // (from the next frame on)
        const Head h = head_at(s, c, at);
        s.local.push_back({at, {yaw_pitch(h.yaw, 0), h.at}});
        inst->events.push_back({XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING, s.handle, XR_SESSION_STATE_UNKNOWN, XR_REFERENCE_SPACE_TYPE_LOCAL, at});
        say("%.1f s: recentred (FAKE_XR_RECENTER): LOCAL turned %.1f degrees, from the next frame", t, h.yaw / kDeg);
    }
}

// The checks every session call makes first: the handle, and a session lost (after LOSS_PENDING reached the app)
#define SESSION_OR_REFUSE(h)                                                                                                 \
    if (!sess || sess->handle != (h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such session");                             \
    Session& s = *sess;                                                                                                     \
    const Config& c = inst->cfg;                                                                                            \
    (void)c;                                                                                                                \
    if (s.seen == XR_SESSION_STATE_LOSS_PENDING) return XR_ERROR_SESSION_LOST

// ---- the functions: the instance ----

XrResult XRAPI_CALL x_GetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* fn);

XrResult XRAPI_CALL x_EnumerateApiLayerProperties(uint32_t cap, uint32_t* n, XrApiLayerProperties*) {
    if (!n) return XR_ERROR_VALIDATION_FAILURE;
    *n = 0;
    (void)cap;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateInstanceExtensionProperties(const char* layer, uint32_t cap, uint32_t* n, XrExtensionProperties* p) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    if (layer) return XR_ERROR_API_LAYER_NOT_PRESENT;
    *n = 1;
    if (!cap) return XR_SUCCESS;
    if (cap < 1) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(p);
    if (p[0].type != XR_TYPE_EXTENSION_PROPERTIES) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "p[0]'s type");
    snprintf(p[0].extensionName, sizeof p[0].extensionName, "%s", XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
    p[0].extensionVersion = XR_KHR_vulkan_enable_SPEC_VERSION;
    return XR_SUCCESS;
}
double since_first_ask() {
    static const int64_t first = now_ns();
    return (double)(now_ns() - first) * 1e-9;
}
XrResult XRAPI_CALL x_CreateInstance(const XrInstanceCreateInfo* ci, XrInstance* out) {
    NEED_TYPE(ci, XR_TYPE_INSTANCE_CREATE_INFO);
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "no handle to write");
    std::lock_guard lk(mu);
    auto made = std::make_unique<Instance>();
    std::string why;
    if (!read_config(made->cfg, why)) return say("%s", why.c_str()), XR_ERROR_INITIALIZATION_FAILED;
    if (since_first_ask() < made->cfg.no_runtime_s) return XR_ERROR_RUNTIME_UNAVAILABLE;
    if (inst) return REFUSE(XR_ERROR_LIMIT_REACHED, "one instance at a time");
    if (XR_VERSION_MAJOR(ci->applicationInfo.apiVersion) != 1)
        return REFUSE(XR_ERROR_API_VERSION_UNSUPPORTED, "OpenXR %u asked, this runtime is 1.0", (unsigned)XR_VERSION_MAJOR(ci->applicationInfo.apiVersion));
    if (!ci->applicationInfo.applicationName[0]) return REFUSE(XR_ERROR_NAME_INVALID, "the application's name is empty");
    if (ci->enabledExtensionCount && !ci->enabledExtensionNames)
        return REFUSE(XR_ERROR_VALIDATION_FAILURE, "enabledExtensionNames is null with a count of %u", ci->enabledExtensionCount);
    // (enabledApiLayerNames: a loader passes the app's on, the layers its own; this runtime has none of its own to find)
    for (uint32_t i = 0; i < ci->enabledExtensionCount; i++) {
        const char* e = ci->enabledExtensionNames[i];
        if (!e || strcmp(e, XR_KHR_VULKAN_ENABLE_EXTENSION_NAME))
            return REFUSE(XR_ERROR_EXTENSION_NOT_PRESENT, "%s is not listed (XR_KHR_vulkan_enable is the one extension)", e ? e : "(null)");
        made->vulkan_enable = true;
    }
    made->made_at = now_ns();
    lost = false;   // (a new instance starts whole, whatever a call before it threw: one failed xrCreateInstance too)
    inst = std::move(made);
    *out = the_instance = new_handle<XrInstance>();
    say("instance made for %s, %s; switches read", ci->applicationInfo.applicationName,
        inst->vulkan_enable ? "XR_KHR_vulkan_enable on" : "no extension");
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_DestroySession(XrSession h);
XrResult XRAPI_CALL x_DestroyInstance(XrInstance h) {
    XrSession left = XR_NULL_HANDLE;
    {
        std::lock_guard lk(mu);
        if (!inst || h != the_instance || inst->going) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such instance");
        inst->going = true;   // (its calls refused from now: none makes a session the destroy would then let go of)
        if (sess) left = sess->handle;
    }
    OnExit back{[] {   // (any way out but success, an exception too: the instance the app's again, to call this again)
        std::lock_guard lk(mu);
        if (inst) inst->going = false;
    }};
    if (left) x_DestroySession(left);   // (its children go with it)
    VkResult r;
    {
        // (a session's objects kept past its end: a last try, 5 s a command buffer. Still the GPU's after it, the
        // instance stays, and so does every object, and the call fails: the app may call it again while its device is
        // there, and nothing is ever let go of without being destroyed)
        std::lock_guard g(gpu_mu);
        r = let_go(kWaitNs, kStallTries);
    }
    std::lock_guard lk(mu);
    if (r != VK_SUCCESS) {
        say("xrDestroyInstance: the runtime's objects of the session before are still the GPU's (%d): kept, and the instance "
            "with them; call it again once the work is done", (int)r);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    back.armed = false;
    lost = false;   // (a new instance starts whole)
    inst.reset();
    the_instance = XR_NULL_HANDLE;
    say("instance destroyed");
    return XR_SUCCESS;
}
#define INSTANCE_OR_REFUSE(h)                                                                                                \
    if (!inst || (h) != the_instance || inst->going) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such instance")

XrResult XRAPI_CALL x_GetInstanceProperties(XrInstance h, XrInstanceProperties* p) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(p, XR_TYPE_INSTANCE_PROPERTIES);
    p->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    snprintf(p->runtimeName, sizeof p->runtimeName, "Longshot fake headset");
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_ResultToString(XrInstance h, XrResult r, char out[XR_MAX_RESULT_STRING_SIZE]) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    if (const char* name = result_name(r)) snprintf(out, XR_MAX_RESULT_STRING_SIZE, "%s", name);
    else snprintf(out, XR_MAX_RESULT_STRING_SIZE, "XR_UNKNOWN_%s_%d", r < 0 ? "FAILURE" : "SUCCESS", (int)r);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_StructureTypeToString(XrInstance h, XrStructureType t, char out[XR_MAX_STRUCTURE_NAME_SIZE]) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    // (by number: the names are openxr_reflection.h's, which third_party/openxr leaves out)
    snprintf(out, XR_MAX_STRUCTURE_NAME_SIZE, "XR_UNKNOWN_STRUCTURE_TYPE_%d", (int)t);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_PollEvent(XrInstance h, XrEventDataBuffer* ev) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(ev, XR_TYPE_EVENT_DATA_BUFFER);
    if (sess) life(*sess, inst->cfg);
    if (inst->events.empty()) return XR_EVENT_UNAVAILABLE;
    const Event e = inst->events.front();
    inst->events.pop_front();
    Session* const of = sess && sess->handle == e.session ? sess.get() : nullptr;   // (xrDestroySession took its own events)
    if (e.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
        auto* o = (XrEventDataSessionStateChanged*)ev;
        *o = {XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED};
        o->session = e.session, o->state = e.state, o->time = e.time;
        if (of) {
            of->seen = e.state;
            say("%.1f s: session state %s", sess_s(*of), state_name(e.state));
            // (lost: an xrWaitFrame waiting for a frame to be begun is told now, as every call of it is from here on)
            if (e.state == XR_SESSION_STATE_LOSS_PENDING) wake_waiters();
        }
    } else if (e.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
        auto* o = (XrEventDataReferenceSpaceChangePending*)ev;
        *o = {XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING};
        o->session = e.session, o->referenceSpaceType = e.space, o->changeTime = e.time;
        o->poseValid = XR_TRUE;
        o->poseInPreviousSpace = of ? compose(inverse(local_at(*of, e.time - 1)), local_at(*of, e.time)) : kIdentity;
    } else {
        auto* o = (XrEventDataInteractionProfileChanged*)ev;
        *o = {XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED};
        o->session = e.session;
    }
    return XR_SUCCESS;
}

// ---- the system ----
constexpr XrSystemId kSystem = 1;
#define SYSTEM_OR_REFUSE(id)                                                                                                 \
    if ((id) != kSystem) return REFUSE(XR_ERROR_SYSTEM_INVALID, "no such system")
#define VIEWS_OR_REFUSE(t)                                                                                                   \
    if ((t) != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)                                                                    \
    return REFUSE(XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED, "view configuration %d: PRIMARY_STEREO alone", (int)(t))

XrResult XRAPI_CALL x_GetSystem(XrInstance h, const XrSystemGetInfo* gi, XrSystemId* id) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(gi, XR_TYPE_SYSTEM_GET_INFO);
    if (!id) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "systemId is null");
    if (gi->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY) return REFUSE(XR_ERROR_FORM_FACTOR_UNSUPPORTED, "form factor %d: a headset alone", (int)gi->formFactor);
    if (inst->cfg.no_hmd || since_first_ask() < inst->cfg.no_hmd_s) return XR_ERROR_FORM_FACTOR_UNAVAILABLE;
    *id = kSystem;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetSystemProperties(XrInstance h, XrSystemId id, XrSystemProperties* p) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    NEED_TYPE(p, XR_TYPE_SYSTEM_PROPERTIES);
    p->systemId = id;
    p->vendorId = 0;
    snprintf(p->systemName, sizeof p->systemName, "fake headset");
    p->graphicsProperties = {8192, 8192, XR_MIN_COMPOSITION_LAYERS_SUPPORTED};
    p->trackingProperties = {XR_TRUE, XR_TRUE};
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateViewConfigurations(XrInstance h, XrSystemId id, uint32_t cap, uint32_t* n, XrViewConfigurationType* t) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    *n = 1;
    if (!cap) return XR_SUCCESS;
    ARRAY_OR_REFUSE(t);
    t[0] = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetViewConfigurationProperties(XrInstance h, XrSystemId id, XrViewConfigurationType t, XrViewConfigurationProperties* p) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    VIEWS_OR_REFUSE(t);
    NEED_TYPE(p, XR_TYPE_VIEW_CONFIGURATION_PROPERTIES);
    p->viewConfigurationType = t;
    p->fovMutable = inst->cfg.fov_fixed ? XR_FALSE : XR_TRUE;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateViewConfigurationViews(XrInstance h, XrSystemId id, XrViewConfigurationType t, uint32_t cap, uint32_t* n,
                                                     XrViewConfigurationView* v) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    VIEWS_OR_REFUSE(t);
    *n = 2;
    if (!cap) return XR_SUCCESS;
    if (cap < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(v);
    for (uint32_t e = 0; e < 2; e++) {
        NEED_TYPE(&v[e], XR_TYPE_VIEW_CONFIGURATION_VIEW);
        v[e].recommendedImageRectWidth = v[e].maxImageRectWidth = inst->cfg.eye_w;
        v[e].recommendedImageRectHeight = v[e].maxImageRectHeight = inst->cfg.eye_h;
        v[e].recommendedSwapchainSampleCount = v[e].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateEnvironmentBlendModes(XrInstance h, XrSystemId id, XrViewConfigurationType t, uint32_t cap, uint32_t* n,
                                                    XrEnvironmentBlendMode* m) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    VIEWS_OR_REFUSE(t);
    *n = inst->cfg.alpha ? 2 : 1;
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(m);
    m[0] = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (inst->cfg.alpha) m[1] = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND;
    return XR_SUCCESS;
}

// ---- XR_KHR_vulkan_enable ----
/// A string's two calls, for the call named (said in a refusal)
XrResult words_out(const char* call, const std::string& text, uint32_t cap, uint32_t* n, char* buf) {
    *n = (uint32_t)text.size() + 1;
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!buf) return refuse(XR_ERROR_VALIDATION_FAILURE, call, "buf is null with a capacity of %u", cap);
    memcpy(buf, text.c_str(), *n);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetVulkanInstanceExtensionsKHR(XrInstance h, XrSystemId id, uint32_t cap, uint32_t* n, char* buf) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    return words_out(__func__ + 2, inst->cfg.inst_exts, cap, n, buf);
}
XrResult XRAPI_CALL x_GetVulkanDeviceExtensionsKHR(XrInstance h, XrSystemId id, uint32_t cap, uint32_t* n, char* buf) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    return words_out(__func__ + 2, inst->cfg.dev_exts, cap, n, buf);
}
XrResult XRAPI_CALL x_GetVulkanGraphicsDeviceKHR(XrInstance h, XrSystemId id, VkInstance instance, VkPhysicalDevice* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    if (!load_vulkan(instance)) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "the Vulkan loader or the instance's functions");
    // (Vulkan's two calls: the count, then the list. A count of 0 asks no list, which a null array would make another count)
    uint32_t n = 0;
    VkResult er = vk.vkEnumeratePhysicalDevices(instance, &n, nullptr);
    if (er != VK_SUCCESS) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "vkEnumeratePhysicalDevices failed (%d)", (int)er);
    if (!n) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "no GPU: Vulkan lists none");
    std::vector<VkPhysicalDevice> list(n);
    er = vk.vkEnumeratePhysicalDevices(instance, &n, list.data());   // (n: those it wrote, fewer if some went meanwhile)
    if (er != VK_SUCCESS && er != VK_INCOMPLETE) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "vkEnumeratePhysicalDevices failed (%d)", (int)er);
    // (FAKE_XR_GPU's, the first whose name holds it; else the one Longshot's renderer takes by itself (vk_main.cpp):
    // RX_VK_DEVICE's number in this list, else among the Vulkan 1.3 GPUs a discrete one before an integrated one before
    // the rest, the newest driver between two alike. The Insert menu's GPU device is not read: with it set, set this too)
    VkPhysicalDevice pick = VK_NULL_HANDLE;
    const std::string& want = inst->cfg.gpu;
    const char* number = getenv("RX_VK_DEVICE");
    int best_score = -1;
    uint32_t best_driver = 0;
    const auto vulkan_13 = [](const VkPhysicalDeviceProperties& pr) {
        return VK_API_VERSION_MAJOR(pr.apiVersion) > 1 || VK_API_VERSION_MINOR(pr.apiVersion) >= 3;
    };
    for (uint32_t i = 0; i < n && (!want.empty() || (number && *number)); i++) {
        VkPhysicalDeviceProperties pr;
        vk.vkGetPhysicalDeviceProperties(list[i], &pr);
        if (!want.empty() ? !pick && strstr(pr.deviceName, want.c_str()) : (uint32_t)atoi(number) == i && vulkan_13(pr)) pick = list[i];
    }
    const bool named = pick != VK_NULL_HANDLE;
    for (uint32_t i = 0; i < n && !named && want.empty(); i++) {   // (by itself: RX_VK_DEVICE unset, or none of the 1.3 GPUs)
        VkPhysicalDeviceProperties pr;
        vk.vkGetPhysicalDeviceProperties(list[i], &pr);
        if (!vulkan_13(pr)) continue;
        const int score = pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1 : 0;
        if (score > best_score || (score == best_score && pr.driverVersion > best_driver))
            pick = list[i], best_score = score, best_driver = pr.driverVersion;
    }
    if (!pick && want.empty() && n) pick = list[0];   // (no Vulkan 1.3 GPU, or RX_VK_DEVICE none of them: the first)
    if (!pick) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "no GPU%s%s", want.empty() ? "" : " whose name holds ", want.c_str());
    VkPhysicalDeviceProperties pr;
    vk.vkGetPhysicalDeviceProperties(pick, &pr);
    say("the headset's GPU: %s", pr.deviceName);
    *out = inst->handed_gpu = pick;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetVulkanGraphicsRequirementsKHR(XrInstance h, XrSystemId id, XrGraphicsRequirementsVulkanKHR* r) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    SYSTEM_OR_REFUSE(id);
    NEED_TYPE(r, XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR);
    r->minApiVersionSupported = XR_MAKE_VERSION(1, 0, 0);
    r->maxApiVersionSupported = XR_MAKE_VERSION(1, 4, 0);
    inst->asked_requirements = true;
    return XR_SUCCESS;
}

// ---- the session ----
XrResult XRAPI_CALL x_CreateSession(XrInstance h, const XrSessionCreateInfo* ci, XrSession* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(ci, XR_TYPE_SESSION_CREATE_INFO);
    SYSTEM_OR_REFUSE(ci->systemId);
    if (sess) return REFUSE(XR_ERROR_LIMIT_REACHED, "one session at a time");
    if (ending) return REFUSE(XR_ERROR_LIMIT_REACHED, "the session before is still ending: its GPU work is drained first");
    {
        // (the session before's objects, when xrDestroySession had to keep them (its work not done, or a wait or its stall's
        // release failed), go now if the GPU is done with them, a look that does not wait. Until then no new session: its
        // work would come after theirs on the queue, and the ring is theirs)
        std::lock_guard g(gpu_mu);
        if (const VkResult r = let_go(0, 1); r != VK_SUCCESS)
            return REFUSE(XR_ERROR_RUNTIME_FAILURE, "the session before's GPU work is not done (%d): its objects are kept until it is", (int)r);
    }
    const XrGraphicsBindingVulkanKHR* gb = nullptr;
    for (auto* n = (const XrBaseInStructure*)ci->next; n && !gb; n = n->next)
        if (n->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR) gb = (const XrGraphicsBindingVulkanKHR*)n;
    if (!gb || !inst->vulkan_enable)
        return REFUSE(XR_ERROR_GRAPHICS_DEVICE_INVALID, "no XrGraphicsBindingVulkanKHR (or XR_KHR_vulkan_enable not on)");
    if (!inst->asked_requirements) return REFUSE(XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING, "xrGetVulkanGraphicsRequirementsKHR first");
    if (!gb->instance || !gb->device || !gb->physicalDevice) return REFUSE(XR_ERROR_GRAPHICS_DEVICE_INVALID, "a null Vulkan handle");
    if (gb->physicalDevice != inst->handed_gpu)
        return REFUSE(XR_ERROR_GRAPHICS_DEVICE_INVALID, "not the GPU xrGetVulkanGraphicsDeviceKHR handed out");
    if (!load_vulkan(gb->instance) || !load_device(gb->device)) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "the device's functions");
    uint32_t families = 0;   // (the two calls; with none, no second, which a null array would make another count)
    vk.vkGetPhysicalDeviceQueueFamilyProperties(gb->physicalDevice, &families, nullptr);
    if (!families) return REFUSE(XR_ERROR_GRAPHICS_DEVICE_INVALID, "the GPU lists no queue family");
    std::vector<VkQueueFamilyProperties> fam(families);
    vk.vkGetPhysicalDeviceQueueFamilyProperties(gb->physicalDevice, &families, fam.data());   // (families: those it wrote)
    if (gb->queueFamilyIndex >= families || gb->queueIndex >= fam[gb->queueFamilyIndex].queueCount)
        return REFUSE(XR_ERROR_GRAPHICS_DEVICE_INVALID, "queue %u.%u is none of the GPU's", gb->queueFamilyIndex, gb->queueIndex);
    // (all that allocates first, the session whole and its first two events queued: an out-of-memory then makes none of
    // its Vulkan objects; those are made last, and given back on any failure, the events taken out again)
    const Config& c = inst->cfg;
    auto s = std::make_unique<Session>();
    s->vk_instance = gb->instance, s->physical = gb->physicalDevice, s->device = gb->device, s->family = gb->queueFamilyIndex;
    s->period = period_of(c);
    s->began = now_ns();
    s->local.push_back({0, kIdentity});
    s->blends = {XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
    if (c.alpha) s->blends.push_back(XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND);
    s->handle = new_handle<XrSession>();
    queue_state(*s, XR_SESSION_STATE_IDLE);
    OnExit unqueue{[&, handle = s->handle] { std::erase_if(inst->events, [&](const Event& e) { return e.session == handle; }); }};
    queue_state(*s, XR_SESSION_STATE_READY);
    vk.vkGetDeviceQueue(gb->device, gb->queueFamilyIndex, gb->queueIndex, &s->queue);
    {
        std::lock_guard g(gpu_mu);   // (the ring empty: checked above, and only xrDestroySession, refused meanwhile by mu, fills it)
        gpu.device = gb->device, gpu.pool = VK_NULL_HANDLE, gpu.next = 0, gpu.stall = VK_NULL_HANDLE, gpu.stall_next = 0;
        {
            std::lock_guard sl(gpu.stall_mu);   // (the stall thread before is joined: taken anyway, as its fields are)
            gpu.stall_value = gpu.stall_signalled = 0, gpu.stall_quit = false, gpu.stall_due.clear();
        }
        for (int i = 0; i < kRing; i++)
            gpu.cmd[i] = VK_NULL_HANDLE, gpu.fence[i] = VK_NULL_HANDLE, gpu.pending[i] = false, gpu.seq[i] = 0, gpu.after[i].clear();
        VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pc.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pc.queueFamilyIndex = gb->queueFamilyIndex;
        if (vk.vkCreateCommandPool(gb->device, &pc, nullptr, &gpu.pool) != VK_SUCCESS) {
            gpu.pool = VK_NULL_HANDLE;   // (Vulkan leaves it undefined on a failure)
            return REFUSE(XR_ERROR_RUNTIME_FAILURE, "no command pool");
        }
        VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ca.commandPool = gpu.pool, ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, ca.commandBufferCount = kRing;
        VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        // (each handle kept only once made: Vulkan leaves a failed call's undefined)
        bool ok = vk.vkAllocateCommandBuffers(gb->device, &ca, gpu.cmd) == VK_SUCCESS;
        for (int i = 0; i < kRing && ok; i++) {
            VkFence made = VK_NULL_HANDLE;
            ok = vk.vkCreateFence(gb->device, &fc, nullptr, &made) == VK_SUCCESS;
            if (ok) gpu.fence[i] = made;
        }
        if (!ok) {   // (what was made let go: the pool takes its command buffers with it)
            for (int i = 0; i < kRing; i++) gpu.cmd[i] = VK_NULL_HANDLE;
            for (int i = 0; i < kRing; i++)
                if (gpu.fence[i]) vk.vkDestroyFence(gb->device, gpu.fence[i], nullptr), gpu.fence[i] = VK_NULL_HANDLE;
            vk.vkDestroyCommandPool(gb->device, gpu.pool, nullptr);
            gpu.pool = VK_NULL_HANDLE;
            return REFUSE(XR_ERROR_RUNTIME_FAILURE, "no command buffers or fences");
        }
    }
    unqueue.armed = false;   // (from here nothing allocates: the session is the app's)
    sess = std::move(s);
    *out = sess->handle;
    XrFovf f[2];
    eye_fovs(c, f);
    say("session made on queue %u.%u, %.0f Hz, eyes %ux%u, FOV %.1f %.1f %.1f %.1f degrees (the left eye's), %s controllers",
        gb->queueFamilyIndex, gb->queueIndex, c.hz, c.eye_w, c.eye_h, f[0].angleLeft / kDeg, f[0].angleRight / kDeg,
        f[0].angleUp / kDeg, f[0].angleDown / kDeg, c.profile == Profile::kTouch ? "Touch" : "simple");
    return XR_SUCCESS;
}
void say_totals(const Session& s, const char* when) {
    say("%s: %llu frames ended (%llu layers: %llu quad, %llu projection), %llu frames refused, %llu with no layer, %llu views "
        "at another FOV than the located one, %llu frames at another displayTime than the predicted one, haptics left %llu "
        "right %llu, %d dumps taken (%d eye pictures written), %llu calls refused in all",
        when, (unsigned long long)s.frames, (unsigned long long)s.layer_count, (unsigned long long)s.quads,
        (unsigned long long)s.projections, (unsigned long long)s.refused, (unsigned long long)s.empty,
        (unsigned long long)s.bad_fov, (unsigned long long)s.other_time, (unsigned long long)s.haptics[0], (unsigned long long)s.haptics[1], s.dumps,
        s.dump_files, (unsigned long long)refusals.load());
}
XrResult XRAPI_CALL x_DestroySession(XrSession h) {
    std::unique_ptr<Session> s;
    {
        std::lock_guard lk(mu);
        if (!sess || sess->handle != h) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such session");
        s = std::move(sess);
        ending = true;   // (no new session takes the ring until this one's objects are gone)
        wake_waiters();
        std::erase_if(inst->events, [&](const Event& e) { return e.session == h; });   // (its events go with it)
        say_totals(*s, "the session ends");   // (its action sets stay attached: OpenXR has them so for good)
    }
    struct Ended {   // (whatever way it returns: a new session may come)
        ~Ended() {
            std::lock_guard lk(mu);
            ending = false;
        }
    } ended;
    std::lock_guard g(gpu_mu);
    if (gpu.stall_thread.joinable()) {   // (a stall let go at once, so the runtime's work below ends)
        {
            std::lock_guard sl(gpu.stall_mu);
            gpu.stall_quit = true;
        }
        wake_waiters();
        gpu.stall_thread.join();
    }
    if (!gpu.pool) return XR_SUCCESS;   // (no GPU object was made for it)
    // (its swapchains' images kept with the ring's objects, which go once the GPU is done with all of them: any stall still
    // held let go first (tried for 5 s; a lost device lets it go), so the runtime's work waits on nothing else of its own,
    // then that work waited for, kDrainRounds rounds at most, each round 5 s a command buffer, said each time; a lost
    // device ends it. So an app's vkDestroyDevice after this finds none of them. What stops it (a stall's release or a
    // wait that fails, work still not done) keeps every object, never destroyed under that work: xrCreateSession tries
    // again, and refuses a new session until they are gone; xrDestroyInstance tries a last time)
    gpu.kept.merge(s->chains);   // (nodes moved, none made: nothing past the session's hand-over allocates)
    VkResult r;
    for (int round = 1; (r = let_go(kWaitNs, round == 1 ? kStallTries : 1)) == VK_TIMEOUT && round < kDrainRounds; round++)
        say("xrDestroySession: the runtime's own work on the queue is not done after %d rounds of waits (5 s a command "
            "buffer): still waiting", round);
    if (r != VK_SUCCESS) {
        say("xrDestroySession: the runtime's own work could not be seen done (%d): its objects are kept, not destroyed under it, "
            "until it is; no new session is made till then", (int)r);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_BeginSession(XrSession h, const XrSessionBeginInfo* bi) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(bi, XR_TYPE_SESSION_BEGIN_INFO);
    VIEWS_OR_REFUSE(bi->primaryViewConfigurationType);
    if (s.running) return REFUSE(XR_ERROR_SESSION_RUNNING, "begun already");
    if (s.seen != XR_SESSION_STATE_READY) return REFUSE(XR_ERROR_SESSION_NOT_READY, "the session is %s to the app, not READY", state_name(s.seen));
    s.running = true, s.synchronizing = true;
    s.waited = s.begun = 0, s.in_frame = false;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EndSession(XrSession h) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "not begun");
    if (s.seen != XR_SESSION_STATE_STOPPING) return REFUSE(XR_ERROR_SESSION_NOT_STOPPING, "the session is %s to the app, not STOPPING", state_name(s.seen));
    s.running = false, s.in_frame = false;
    wake_waiters();   // (a wait of another thread's: the session is not running)
    queue_state(s, XR_SESSION_STATE_IDLE);
    if (s.exit_asked) queue_state(s, XR_SESSION_STATE_EXITING);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_RequestExitSession(XrSession h) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "not begun");
    s.exit_asked = true;
    queue_stop(s);
    return XR_SUCCESS;
}

// ---- spaces ----
XrResult XRAPI_CALL x_EnumerateReferenceSpaces(XrSession h, uint32_t cap, uint32_t* n, XrReferenceSpaceType* t) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    *n = c.stage ? 3 : 2;
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(t);
    t[0] = XR_REFERENCE_SPACE_TYPE_VIEW, t[1] = XR_REFERENCE_SPACE_TYPE_LOCAL;
    if (c.stage) t[2] = XR_REFERENCE_SPACE_TYPE_STAGE;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_CreateReferenceSpace(XrSession h, const XrReferenceSpaceCreateInfo* ci, XrSpace* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ci, XR_TYPE_REFERENCE_SPACE_CREATE_INFO);
    Space sp;
    switch (ci->referenceSpaceType) {
    case XR_REFERENCE_SPACE_TYPE_VIEW: sp.kind = Space::kView; break;
    case XR_REFERENCE_SPACE_TYPE_LOCAL: sp.kind = Space::kLocal; break;
    case XR_REFERENCE_SPACE_TYPE_STAGE:
        if (c.stage) {
            sp.kind = Space::kStage;
            break;
        }
        [[fallthrough]];
    default: return REFUSE(XR_ERROR_REFERENCE_SPACE_UNSUPPORTED, "reference space %d is not listed", (int)ci->referenceSpaceType);
    }
    if (!finite(ci->poseInReferenceSpace)) return REFUSE(XR_ERROR_POSE_INVALID, "poseInReferenceSpace is not a unit pose");
    sp.offset = ci->poseInReferenceSpace;
    *out = new_handle<XrSpace>();
    s.spaces[*out] = sp;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetReferenceSpaceBoundsRect(XrSession h, XrReferenceSpaceType t, XrExtent2Df* bounds) {
    if (!bounds) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "bounds is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    if (t != XR_REFERENCE_SPACE_TYPE_VIEW && t != XR_REFERENCE_SPACE_TYPE_LOCAL && !(t == XR_REFERENCE_SPACE_TYPE_STAGE && c.stage))
        return REFUSE(XR_ERROR_REFERENCE_SPACE_UNSUPPORTED, "reference space %d is not listed", (int)t);
    *bounds = {0, 0};
    return XR_SPACE_BOUNDS_UNAVAILABLE;
}
XrResult XRAPI_CALL x_CreateActionSpace(XrSession h, const XrActionSpaceCreateInfo* ci, XrSpace* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ci, XR_TYPE_ACTION_SPACE_CREATE_INFO);
    auto it = inst->actions.find(ci->action);
    if (it == inst->actions.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action");
    if (it->second.type != XR_ACTION_TYPE_POSE_INPUT) return REFUSE(XR_ERROR_ACTION_TYPE_MISMATCH, "%s is no pose action", it->second.name.c_str());
    if (ci->subactionPath && (hand_of(ci->subactionPath) < 0 || !action_has(it->second, hand_of(ci->subactionPath))))
        return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "%s has no subaction path %llu", it->second.name.c_str(), (unsigned long long)ci->subactionPath);
    if (!finite(ci->poseInActionSpace)) return REFUSE(XR_ERROR_POSE_INVALID, "poseInActionSpace is not a unit pose");
    Space sp;
    sp.kind = Space::kAction, sp.action = ci->action, sp.sub = ci->subactionPath, sp.offset = ci->poseInActionSpace;
    *out = new_handle<XrSpace>();
    s.spaces[*out] = sp;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_DestroySpace(XrSpace h) {
    std::lock_guard lk(mu);
    if (!sess || !sess->spaces.erase(h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such space");
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_LocateSpace(XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* loc) {
    std::lock_guard lk(mu);
    if (!sess) return REFUSE(XR_ERROR_HANDLE_INVALID, "no session");
    Session& s = *sess;
    NEED_TYPE(loc, XR_TYPE_SPACE_LOCATION);
    auto a = s.spaces.find(space), b = s.spaces.find(base);
    if (a == s.spaces.end() || b == s.spaces.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such space");
    if (time <= 0) return REFUSE(XR_ERROR_TIME_INVALID, "time %lld", (long long)time);
    XrSpaceVelocity* vel = nullptr;
    for (auto* n = (XrBaseOutStructure*)loc->next; n; n = n->next)
        if (n->type == XR_TYPE_SPACE_VELOCITY) vel = (XrSpaceVelocity*)n;
    XrPosef pa, pb;
    XrSpaceVelocity va{XR_TYPE_SPACE_VELOCITY};
    const bool got = space_in_room(s, inst->cfg, a->second, time, pa, vel ? &va : nullptr) &&
                     space_in_room(s, inst->cfg, b->second, time, pb, nullptr);
    if (vel) vel->velocityFlags = 0;
    if (!got) {
        loc->locationFlags = 0;
        loc->pose = kIdentity;
        return XR_SUCCESS;
    }
    loc->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT |
                         XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT | XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    loc->pose = compose(inverse(pb), pa);
    // (a velocity is told in a base that does not move: VIEW's moves with the head)
    if (vel && va.velocityFlags && b->second.kind != Space::kView) {
        const XrQuaternionf q = conj(pb.orientation);
        vel->velocityFlags = va.velocityFlags;
        vel->linearVelocity = rotate(q, va.linearVelocity), vel->angularVelocity = rotate(q, va.angularVelocity);
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_LocateViews(XrSession h, const XrViewLocateInfo* li, XrViewState* vs, uint32_t cap, uint32_t* n, XrView* v) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(li, XR_TYPE_VIEW_LOCATE_INFO);
    NEED_TYPE(vs, XR_TYPE_VIEW_STATE);
    VIEWS_OR_REFUSE(li->viewConfigurationType);
    if (li->displayTime <= 0) return REFUSE(XR_ERROR_TIME_INVALID, "displayTime %lld", (long long)li->displayTime);
    auto sp = s.spaces.find(li->space);
    if (sp == s.spaces.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such space");
    *n = 2;
    if (!cap) return XR_SUCCESS;
    if (cap < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(v);
    XrPosef in;
    if (!space_in_room(s, c, sp->second, li->displayTime, in, nullptr)) {
        vs->viewStateFlags = 0;
        return XR_SUCCESS;
    }
    vs->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT |
                         XR_VIEW_STATE_POSITION_TRACKED_BIT;
    XrFovf f[2];
    eye_fovs(c, f);
    const XrPosef head = head_pose(s, c, li->displayTime), from = inverse(in);
    for (int e = 0; e < 2; e++) {
        NEED_TYPE(&v[e], XR_TYPE_VIEW);
        v[e].pose = compose(from, compose(head, eye_in_head(c, e)));
        v[e].fov = f[e];
    }
    return XR_SUCCESS;
}

// ---- swapchains ----
constexpr VkFormat kFormats[] = {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM,
                                 VK_FORMAT_D32_SFLOAT};
XrResult XRAPI_CALL x_EnumerateSwapchainFormats(XrSession h, uint32_t cap, uint32_t* n, int64_t* out) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    *n = (uint32_t)std::size(kFormats);
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(out);
    for (uint32_t i = 0; i < *n; i++) out[i] = kFormats[i];
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_CreateSwapchain(XrSession h, const XrSwapchainCreateInfo* ci, XrSwapchain* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    Swapchain sc;
    VkDevice device;
    VkPhysicalDevice physical;
    {
        std::lock_guard lk(mu);
        SESSION_OR_REFUSE(h);
        NEED_TYPE(ci, XR_TYPE_SWAPCHAIN_CREATE_INFO);
        if (std::find(std::begin(kFormats), std::end(kFormats), (VkFormat)ci->format) == std::end(kFormats))
            return REFUSE(XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED, "format %lld is not listed", (long long)ci->format);
        const bool depth = ci->format == VK_FORMAT_D32_SFLOAT;
        if (!ci->width || !ci->height || ci->width > 8192 || ci->height > 8192 || !ci->arraySize || !ci->mipCount || ci->sampleCount != 1 ||
            (ci->faceCount != 1 && ci->faceCount != 6))
            return REFUSE(XR_ERROR_VALIDATION_FAILURE, "%ux%u, %u layers, %u mips, %u samples, %u faces", ci->width, ci->height, ci->arraySize,
                          ci->mipCount, ci->sampleCount, ci->faceCount);
        if (depth ? (ci->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT) : (ci->usageFlags & XR_SWAPCHAIN_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT))
            return REFUSE(XR_ERROR_FEATURE_UNSUPPORTED, "an attachment usage another format's");
        sc.w = ci->width, sc.h = ci->height, sc.layers = ci->arraySize * ci->faceCount, sc.faces = ci->faceCount, sc.mips = ci->mipCount;
        sc.format = (VkFormat)ci->format;
        // (XR_KHR_vulkan_enable: a colour image is the app's in COLOR_ATTACHMENT_OPTIMAL, a depth one in
        // DEPTH_STENCIL_ATTACHMENT_OPTIMAL, from its wait to its release, whatever usage was asked)
        sc.layout = depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        device = s.device, physical = s.physical;
    }
    // (the runtime reads them, the dumps; each is in its attachment layout, so has that usage)
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                              (sc.format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT) usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_SRC_BIT) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (ci->usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT) usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    const auto give_back = [&] {
        for (Image& im : sc.images) vk.vkDestroyImage(device, im.image, nullptr), vk.vkFreeMemory(device, im.memory, nullptr);
    };
    sc.fixed = ci->createFlags & XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT;
    sc.images.reserve(3);   // (room first: no image made is ever lost to an out-of-memory)
    for (int i = 0; i < (sc.fixed ? 1 : 3); i++) {
        VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ic.flags = (ci->usageFlags & XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0) |
                   (sc.faces == 6 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0);
        ic.imageType = VK_IMAGE_TYPE_2D, ic.format = sc.format, ic.extent = {sc.w, sc.h, 1};
        ic.mipLevels = sc.mips, ic.arrayLayers = sc.layers, ic.samples = VK_SAMPLE_COUNT_1_BIT;
        ic.tiling = VK_IMAGE_TILING_OPTIMAL, ic.usage = usage;
        Image im;
        if (vk.vkCreateImage(device, &ic, nullptr, &im.image) != VK_SUCCESS) return give_back(), REFUSE(XR_ERROR_RUNTIME_FAILURE, "vkCreateImage");
        VkMemoryRequirements mr;
        vk.vkGetImageMemoryRequirements(device, im.image, &mr);
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = mr.size;
        ai.memoryTypeIndex = memory_type(physical, mr.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (ai.memoryTypeIndex == UINT32_MAX || vk.vkAllocateMemory(device, &ai, nullptr, &im.memory) != VK_SUCCESS) {
            vk.vkDestroyImage(device, im.image, nullptr);
            return give_back(), REFUSE(XR_ERROR_RUNTIME_FAILURE, "no memory for an image");
        }
        sc.images.push_back(im);
        if (vk.vkBindImageMemory(device, im.image, im.memory, 0) != VK_SUCCESS) return give_back(), REFUSE(XR_ERROR_RUNTIME_FAILURE, "vkBindImageMemory");
    }
    // (no queue use here, which XR_KHR_vulkan_enable does not let xrCreateSwapchain make: each image is put in its layout
    // at its first acquire)
    std::lock_guard lk(mu);
    if (!sess || sess->handle != h) return give_back(), REFUSE(XR_ERROR_HANDLE_INVALID, "the session went");
    const XrSwapchain made = new_handle<XrSwapchain>();
    // (the map's entry made first, whole (its deque allocates as it is made, and as it is moved into): an out-of-memory
    // there gives the images back, the call failing. Then sc moved over it, which allocates nothing)
    std::map<XrSwapchain, Swapchain>::iterator at;
    try {
        at = sess->chains.try_emplace(made).first;
    } catch (...) {
        give_back();
        throw;
    }
    at->second = std::move(sc);
    *out = made;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_DestroySwapchain(XrSwapchain h) {
    std::lock_guard lk(mu);   // (then gpu_mu: the order allowed. Neither held long: the look below does not wait)
    if (!sess) return REFUSE(XR_ERROR_HANDLE_INVALID, "no session");
    auto it = sess->chains.find(h);
    if (it == sess->chains.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such swapchain");
    const VkDevice device = sess->device;
    std::lock_guard g(gpu_mu);
    // (the runtime's own work looked at, its fences, never the queue, which it may not use here: what is done goes now.
    // Its images go now if no work is pending, else with the newest pending work, which ends after every other)
    if (const VkResult r = gpu_wait_all(device, 0); r != VK_SUCCESS && r != VK_TIMEOUT)
        say("xrDestroySwapchain: looking at the runtime's own work failed (%d): its images go once that work is seen done", (int)r);
    const int i = newest_pending();
    if (i < 0) {
        for (const Image& im : it->second.images) vk.vkDestroyImage(device, im.image, nullptr), vk.vkFreeMemory(device, im.memory, nullptr);
        sess->chains.erase(it);
        return XR_SUCCESS;
    }
    // (all that allocates first, while the swapchain is still the session's: an out-of-memory here leaves it as it was,
    // the call failing (the guard). From the move on nothing allocates)
    auto images = std::make_shared<std::vector<Image>>();
    std::function<void()> go = [device, images] {
        for (const Image& im : *images) vk.vkDestroyImage(device, im.image, nullptr), vk.vkFreeMemory(device, im.memory, nullptr);
    };
    gpu.after[i].reserve(gpu.after[i].size() + 1);
    *images = std::move(it->second.images);
    sess->chains.erase(it);
    gpu.after[i].push_back(std::move(go));
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateSwapchainImages(XrSwapchain h, uint32_t cap, uint32_t* n, XrSwapchainImageBaseHeader* out) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    if (!sess) return REFUSE(XR_ERROR_HANDLE_INVALID, "no session");
    auto it = sess->chains.find(h);
    if (it == sess->chains.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such swapchain");
    *n = (uint32_t)it->second.images.size();
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(out);
    auto* images = (XrSwapchainImageVulkanKHR*)out;
    for (uint32_t i = 0; i < *n; i++) {
        NEED_TYPE(&images[i], XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR);
        images[i].image = it->second.images[i].image;
    }
    return XR_SUCCESS;
}
#define CHAIN_OR_REFUSE(h)                                                                                                   \
    if (!sess) return REFUSE(XR_ERROR_HANDLE_INVALID, "no session");                                                        \
    auto chain_it = sess->chains.find(h);                                                                                   \
    if (chain_it == sess->chains.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such swapchain");                        \
    Swapchain& c = chain_it->second;                                                                                        \
    if (sess->seen == XR_SESSION_STATE_LOSS_PENDING) return XR_ERROR_SESSION_LOST

XrResult XRAPI_CALL x_AcquireSwapchainImage(XrSwapchain h, const XrSwapchainImageAcquireInfo* ai, uint32_t* index) {
    Touch t;
    double stall_s, stall_ms, secs;
    {
        std::lock_guard lk(mu);
        CHAIN_OR_REFUSE(h);
        if (ai && ai->type != XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "acquireInfo's type");
        if (!index) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "index is null");
        if (c.fixed && c.acquired_once) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "a static swapchain's one image is acquired once only");
        if (c.acquired.size() == c.images.size()) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "every image is acquired and not released");
        const double n = inst->cfg.fail_acquire;
        if (n > 0 && ++c.acquires % (uint64_t)n == 0) {
            say("acquire %llu failed (FAKE_XR_FAIL_ACQUIRE)", (unsigned long long)c.acquires);
            return XR_ERROR_RUNTIME_FAILURE;
        }
        *index = c.next;
        c.acquired.push_back(c.next), c.acquired_once = true;
        c.next = (c.next + 1) % (uint32_t)c.images.size();
        Image& im = c.images[*index];
        t = {sess->device, sess->queue, im.image, im.laid_out ? c.layout : VK_IMAGE_LAYOUT_UNDEFINED, c.layout, aspect_of(c.format), c.layers, c.mips};
        stall_s = inst->cfg.stall_s, stall_ms = inst->cfg.stall_ms, secs = sess_s(*sess);
    }
    bool ok;
    {
        std::lock_guard g(gpu_mu);   // (the session ends with gpu_mu held, after its swapchains' last calls: the device is there)
        ok = touch(t);
        if (ok) maybe_stall(t.device, t.queue, stall_s, stall_ms, secs);
    }
    std::lock_guard lk(mu);
    if (!sess || !sess->chains.count(h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "the swapchain went while it was acquired");
    Swapchain& c = sess->chains.at(h);
    if (!ok) {   // (the runtime's own work did not go: the image given back, its layout as it was)
        c.acquired.pop_back(), c.next = *index, c.acquired_once = false;
        return REFUSE(XR_ERROR_RUNTIME_FAILURE, "the runtime's barrier on the image could not be submitted");
    }
    c.images[*index].laid_out = true;   // (in its layout once that barrier is done, before the app's work after it)
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_WaitSwapchainImage(XrSwapchain h, const XrSwapchainImageWaitInfo* wi) {
    std::lock_guard lk(mu);
    CHAIN_OR_REFUSE(h);
    NEED_TYPE(wi, XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO);
    if (c.acquired.empty()) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "no image acquired");
    if (c.waited) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "the image acquired first is waited for already, and not released");
    const double n = inst->cfg.fail_wait;
    if (n > 0 && ++c.waits % (uint64_t)n == 0) {
        say("wait %llu failed (FAKE_XR_FAIL_WAIT)", (unsigned long long)c.waits);
        return XR_ERROR_RUNTIME_FAILURE;
    }
    c.waited = true;   // (the runtime reads no image after its release but a dump's, done within xrEndFrame: always ready)
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_ReleaseSwapchainImage(XrSwapchain h, const XrSwapchainImageReleaseInfo* ri) {
    Touch t;
    {
        std::lock_guard lk(mu);
        CHAIN_OR_REFUSE(h);
        if (ri && ri->type != XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "releaseInfo's type");
        if (c.acquired.empty() || !c.waited) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "no image waited for");
        t = {sess->device, sess->queue, c.images[c.acquired.front()].image, c.layout, c.layout, aspect_of(c.format), c.layers, c.mips};
    }
    bool ok;
    {
        std::lock_guard g(gpu_mu);
        ok = touch(t);
    }
    std::lock_guard lk(mu);
    if (!sess || !sess->chains.count(h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "the swapchain went while it was released");
    if (!ok) return REFUSE(XR_ERROR_RUNTIME_FAILURE, "the runtime's barrier on the image could not be submitted: still the app's");
    Swapchain& c = sess->chains.at(h);   // (released once its barrier went: a failed release leaves the image waited for)
    c.released = c.acquired.front();
    c.acquired.pop_front();
    c.waited = false;
    return XR_SUCCESS;
}

// ---- the frame loop ----
XrResult XRAPI_CALL x_WaitFrame(XrSession h, const XrFrameWaitInfo* wi, XrFrameState* fs) {
    int64_t sleep_to;
    {
        std::unique_lock lk(mu);
        SESSION_OR_REFUSE(h);
        if (wi && wi->type != XR_TYPE_FRAME_WAIT_INFO) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "frameWaitInfo's type");
        NEED_TYPE(fs, XR_TYPE_FRAME_STATE);
        if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "not begun");
        // (OpenXR: it blocks until the frame waited for before it is begun, by another thread: said each second it waits.
        // An app that does it from the thread that begins its frames waits for ever, as with a real runtime)
        for (int waited_s = 1; s.waited > s.begun; waited_s++) {
            frame_waiters++;
            const bool ended = frame_begun.wait_for(lk, std::chrono::seconds(1), [&] {
                return lost || !sess || sess->handle != h || !sess->running || sess->seen == XR_SESSION_STATE_LOSS_PENDING ||
                       sess->waited <= sess->begun;
            });
            frame_waiters--;
            if (ended) break;
            say("xrWaitFrame has waited %d s for the frame waited for before it to be begun (xrBeginFrame), %d calls of it waiting",
                waited_s, frame_waiters + 1);
        }
        if (lost) return XR_ERROR_INSTANCE_LOST;   // (another call threw while it waited: Guard)
        if (!sess || sess->handle != h) return REFUSE(XR_ERROR_HANDLE_INVALID, "the session went while it waited");
        if (s.seen == XR_SESSION_STATE_LOSS_PENDING) return XR_ERROR_SESSION_LOST;
        if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "the session ended while it waited");
        const int64_t t = now_ns();
        if (!s.next_frame || t > s.next_frame + 4 * s.period) s.next_frame = t;   // (a late app: its frames from now)
        sleep_to = s.next_frame;
        s.next_frame += s.period;
        s.frame_time = sleep_to + 2 * s.period;
        fs->predictedDisplayTime = s.frame_time;
        fs->predictedDisplayPeriod = s.period;
        fs->shouldRender = s.state == XR_SESSION_STATE_VISIBLE || s.state == XR_SESSION_STATE_FOCUSED ? XR_TRUE : XR_FALSE;
        if (s.synchronizing && s.state == XR_SESSION_STATE_READY) {   // (the first frame of a begun session: it runs)
            s.synchronizing = false;
            if (!s.exit_asked) {
                queue_state(s, XR_SESSION_STATE_SYNCHRONIZED);
                queue_state(s, XR_SESSION_STATE_VISIBLE);
                queue_state(s, XR_SESSION_STATE_FOCUSED);
            }
        }
        life(s, c);
        s.waited++;   // (counted last, once all that allocates went: a second xrWaitFrame waits for this one's frame)
    }
    const int64_t t = now_ns();
    if (sleep_to > t) std::this_thread::sleep_for(std::chrono::nanoseconds(sleep_to - t));
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_BeginFrame(XrSession h, const XrFrameBeginInfo* bi) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    if (bi && bi->type != XR_TYPE_FRAME_BEGIN_INFO) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "frameBeginInfo's type");
    if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "not begun");
    if (s.begun == s.waited) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "no xrWaitFrame before it");
    s.begun++;
    wake_waiters();
    const bool discarded = s.in_frame;
    s.in_frame = true;
    s.begun_time = s.frame_time;
    return discarded ? XR_FRAME_DISCARDED : XR_SUCCESS;
}

/// A layer's swapchain and image rect against OpenXR's rules: XR_SUCCESS, or the result to refuse the frame with (why said)
XrResult check_sub_image(const Session& s, const XrSwapchainSubImage& sub, std::string& why) {
    auto it = s.chains.find(sub.swapchain);
    if (it == s.chains.end()) return why = "no such swapchain", XR_ERROR_HANDLE_INVALID;
    const Swapchain& c = it->second;
    if (c.released < 0) return why = "its swapchain has no image released yet", XR_ERROR_LAYER_INVALID;
    if (sub.imageArrayIndex >= c.layers) return why = "imageArrayIndex " + std::to_string(sub.imageArrayIndex) + " of " + std::to_string(c.layers) + " layers", XR_ERROR_VALIDATION_FAILURE;
    const XrRect2Di& r = sub.imageRect;
    if (r.offset.x < 0 || r.offset.y < 0 || r.extent.width <= 0 || r.extent.height <= 0 || (int64_t)r.offset.x + r.extent.width > c.w ||
        (int64_t)r.offset.y + r.extent.height > c.h) {
        char b[160];
        snprintf(b, sizeof b, "imageRect %d,%d %dx%d of %ux%u", r.offset.x, r.offset.y, r.extent.width, r.extent.height, c.w, c.h);
        return why = b, XR_ERROR_SWAPCHAIN_RECT_INVALID;
    }
    return XR_SUCCESS;
}
XrResult check_frame(Session& s, const Config& c, const XrFrameEndInfo* ei, std::string& why) {
    if (ei->displayTime <= 0) return why = "displayTime " + std::to_string(ei->displayTime), XR_ERROR_TIME_INVALID;
    if (std::find(s.blends.begin(), s.blends.end(), ei->environmentBlendMode) == s.blends.end())
        return why = "environment blend mode " + std::to_string(ei->environmentBlendMode) + " is not listed", XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED;
    if (ei->layerCount > XR_MIN_COMPOSITION_LAYERS_SUPPORTED) return why = std::to_string(ei->layerCount) + " layers, 16 at most", XR_ERROR_LAYER_LIMIT_EXCEEDED;
    if (ei->layerCount && !ei->layers) return why = "layers is null", XR_ERROR_VALIDATION_FAILURE;
    XrFovf located[2];
    eye_fovs(c, located);
    for (uint32_t i = 0; i < ei->layerCount; i++) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        const std::string at = "layer " + std::to_string(i) + ": ";
        if (!l) return why = at + "null", XR_ERROR_LAYER_INVALID;
        if (!s.spaces.count(l->space)) return why = at + "no such space", XR_ERROR_HANDLE_INVALID;
        if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const auto* q = (const XrCompositionLayerQuad*)l;
            if (!finite(q->pose)) return why = at + "its pose is not a unit pose", XR_ERROR_POSE_INVALID;
            if (q->eyeVisibility > XR_EYE_VISIBILITY_RIGHT) return why = at + "eyeVisibility " + std::to_string(q->eyeVisibility), XR_ERROR_VALIDATION_FAILURE;
            if (!(q->size.width > 0) || !(q->size.height > 0)) return why = at + "its size is not positive", XR_ERROR_VALIDATION_FAILURE;
            if (const XrResult r = check_sub_image(s, q->subImage, why); r != XR_SUCCESS) return why = at + why, r;
        } else if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            const auto* p = (const XrCompositionLayerProjection*)l;
            if (p->viewCount != 2 || !p->views) return why = at + std::to_string(p->viewCount) + " views, PRIMARY_STEREO has 2", XR_ERROR_VALIDATION_FAILURE;
            for (uint32_t v = 0; v < 2; v++) {
                const XrCompositionLayerProjectionView& pv = p->views[v];
                const std::string view = at + "view " + std::to_string(v) + ": ";
                if (pv.type != XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW) return why = view + "its type", XR_ERROR_VALIDATION_FAILURE;
                if (!finite(pv.pose)) return why = view + "its pose is not a unit pose", XR_ERROR_POSE_INVALID;
                if (const XrResult r = check_sub_image(s, pv.subImage, why); r != XR_SUCCESS) return why = view + why, r;
                const XrFovf &a = pv.fov, &b = located[v];
                const float off = std::max({std::fabs(a.angleLeft - b.angleLeft), std::fabs(a.angleRight - b.angleRight),
                                            std::fabs(a.angleUp - b.angleUp), std::fabs(a.angleDown - b.angleDown)});
                if (off >= 1e-6f) {
                    s.bad_fov++;
                    if (c.fov_fixed == 1) return why = view + "its FOV is not the located one, and fovMutable is false (FAKE_XR_FOV_FIXED)", XR_ERROR_VALIDATION_FAILURE;
                }
            }
        } else {
            return why = at + "type " + std::to_string(l->type) + " (no extension brings it here)", XR_ERROR_LAYER_INVALID;
        }
    }
    return XR_SUCCESS;
}

// ---- dumps: what each eye sees, composed from the frame's layers ----
struct Pixels {   // (a layer's image read back: RGBA8, its rect)
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;
    bool srgb = false;   // (its colour bytes sRGB-encoded, as an _SRGB format's are; alpha always linear)
};
/// The image of a swapchain a layer shows: the one released last (what a dump reads back)
VkImage shown_image(const Swapchain& c) { return c.images[(size_t)c.released].image; }
/// Whether a format's colour bytes are sRGB-encoded (its texels decoded to light when read)
bool srgb_format(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB; }
bool rgba8(VkFormat f) {
    return f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_R8G8B8A8_UNORM;
}
/// One layer of a swapchain's released image read back on the queue (in xrEndFrame: the runtime's queue use it may make)
bool read_back(const Session& s, const Swapchain& c, uint32_t layer, Pixels& out) {
    const bool bgra = c.format == VK_FORMAT_B8G8R8A8_SRGB || c.format == VK_FORMAT_B8G8R8A8_UNORM;
    if (!rgba8(c.format)) return false;   // (colour, 8 bits)
    const VkImage image = shown_image(c);
    VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bc.size = (VkDeviceSize)c.w * c.h * 4, bc.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    // (all that allocates first: the picture's bytes, and what lets the buffer go if its copy is still the GPU's after the
    // wait (its handles filled in once made). Then the buffer, given back however this ends but that one way)
    out.rgba.resize((size_t)bc.size);
    const VkDevice device = s.device;
    auto held = std::make_shared<std::pair<VkBuffer, VkDeviceMemory>>(VK_NULL_HANDLE, VK_NULL_HANDLE);
    std::function<void()> give_back = [device, held] {
        vk.vkDestroyBuffer(device, held->first, nullptr);
        if (held->second) vk.vkFreeMemory(device, held->second, nullptr);
    };
    VkBuffer buf = VK_NULL_HANDLE;
    if (vk.vkCreateBuffer(s.device, &bc, nullptr, &buf) != VK_SUCCESS) return out.rgba.clear(), false;
    VkDeviceMemory m = VK_NULL_HANDLE;
    OnExit gone{[&] {
        vk.vkDestroyBuffer(device, buf, nullptr);
        if (m) vk.vkFreeMemory(device, m, nullptr);
    }};
    VkMemoryRequirements mr;
    vk.vkGetBufferMemoryRequirements(s.device, buf, &mr);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = memory_type(s.physical, mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 0);
    VkDeviceMemory made = VK_NULL_HANDLE;   // (m only once made: Vulkan leaves a failed call's undefined)
    if (ai.memoryTypeIndex != UINT32_MAX && vk.vkAllocateMemory(s.device, &ai, nullptr, &made) == VK_SUCCESS) m = made;
    bool ok = m && vk.vkBindBufferMemory(s.device, buf, m, 0) == VK_SUCCESS;
    if (ok) {
        std::lock_guard g(gpu_mu);
        const int slot = gpu.next;   // (room in its slot's list too: nothing allocates once the copy may be the GPU's)
        gpu.after[slot].reserve(gpu.after[slot].size() + 1);
        *held = {buf, m};
        const VkCommandBuffer cmd = gpu_begin(s.device);
        ok = cmd != VK_NULL_HANDLE;
        if (ok) {
            barrier(cmd, image, c.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, c.layers, c.mips);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
            copy.imageExtent = {c.w, c.h, 1};
            vk.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &copy);
            barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c.layout, VK_IMAGE_ASPECT_COLOR_BIT, c.layers, c.mips);
            const Sent sent = gpu_submit(s.device, s.queue, true);
            if (sent == Sent::kPending) {   // (still the GPU's after 5 s: the buffer and its memory go once its copy is done)
                gpu.after[slot].push_back(std::move(give_back));   // (its own slot: the newest, ending after every other)
                gone.armed = false;
                out.rgba.clear();
                return false;
            }
            ok = sent == Sent::kDone;
        }
    }
    void* p = nullptr;
    if (ok && vk.vkMapMemory(s.device, m, 0, bc.size, 0, &p) == VK_SUCCESS && p) {
        out.w = c.w, out.h = c.h;
        out.srgb = srgb_format(c.format);
        memcpy(out.rgba.data(), p, (size_t)bc.size);   // (into the room made above)
        if (bgra)
            for (size_t i = 0; i < out.rgba.size(); i += 4) std::swap(out.rgba[i], out.rgba[i + 2]);
        vk.vkUnmapMemory(s.device, m);
    } else {
        ok = false;
    }
    if (!ok) out.rgba.clear();   // (no picture: the layer is left out. The buffer goes as this ends: gone)
    return ok;
}
/// A layer's pixel at (u, v) of its rect, 0 to 1 each: false outside it
bool sample(const Pixels& px, const XrRect2Di& r, float u, float v, uint8_t out[4]) {
    if (!(u >= 0 && u < 1 && v >= 0 && v < 1)) return false;
    const uint32_t x = std::min<uint32_t>(px.w - 1, (uint32_t)(r.offset.x + u * r.extent.width));
    const uint32_t y = std::min<uint32_t>(px.h - 1, (uint32_t)(r.offset.y + v * r.extent.height));
    memcpy(out, &px.rgba[((size_t)y * px.w + x) * 4], 4);
    return true;
}
/// A colour byte as light (0 to 1): an sRGB-encoded one decoded, a UNORM one as it is (its value is light already)
float to_linear(uint8_t v, bool srgb) {
    const float f = v / 255.0f;
    return !srgb ? f : f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f);
}
/// Light (0 to 1) as an sRGB-encoded byte: what a dump's PPM holds, as a display shows it
uint8_t to_srgb(float f) {
    f = std::clamp(f, 0.0f, 1.0f);
    const float e = f <= 0.0031308f ? f * 12.92f : 1.055f * std::pow(f, 1 / 2.4f) - 0.055f;
    return (uint8_t)(e * 255 + 0.5f);
}
/// A layer's texel over what is under it (dst, light), as a compositor blends: in linear light, the texel's colour decoded
/// first; alpha as the layer's flags say (premultiplied unless UNPREMULTIPLIED_ALPHA)
void blend(float* dst, const uint8_t src[4], bool srgb, XrCompositionLayerFlags flags) {
    float c[3];
    for (int i = 0; i < 3; i++) c[i] = to_linear(src[i], srgb);
    if (!(flags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT)) return (void)std::copy(c, c + 3, dst);
    const float a = src[3] / 255.0f;
    const bool premultiplied = !(flags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT);
    for (int i = 0; i < 3; i++) dst[i] = std::min(1.0f, (premultiplied ? c[i] : c[i] * a) + dst[i] * (1 - a));   // (as a target holds it)
}
/// Where a layer landed in an eye's picture: the pixels it drew and their bounding rectangle (x0 > x1: none)
struct Drawn {
    uint64_t pixels = 0;
    uint32_t x0 = UINT32_MAX, y0 = UINT32_MAX, x1 = 0, y1 = 0;
    float u0 = 1, v0 = 1, u1 = 0, v1 = 0;   // (the part of its image those pixels show, 0 to 1 each way: a screen cut by the eye's edge)
};
/// One eye as the headset would show the frame, w x h RGB over black: its layers in order, a projection view turned to the
/// eye (no shift for where it was rendered from), a quad where the eye's rays meet it, alpha as each layer's flags say.
/// pixels(sub) is a layer's image (null: left out); drawn gets each layer's Drawn. The CPU's alone: checked with no GPU
template <class Get>
std::vector<uint8_t> compose_eye(const Session& s, const Config& c, const XrFrameEndInfo* ei, int e, uint32_t w, uint32_t h, Get pixels,
                                 std::vector<Drawn>& drawn) {
    std::vector<float> light((size_t)w * h * 3, 0.0f);   // (blended in linear light; encoded at the end)
    drawn.assign(ei->layerCount, Drawn{});
    XrFovf fov[2];
    eye_fovs(c, fov);
    const XrPosef eye = compose(head_pose(s, c, ei->displayTime), eye_in_head(c, e));
    const float tl = std::tan(fov[e].angleLeft), tr = std::tan(fov[e].angleRight), tu = std::tan(fov[e].angleUp),
                td = std::tan(fov[e].angleDown);
    for (uint32_t i = 0; i < ei->layerCount; i++) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        XrPosef space;
        if (!space_in_room(s, c, s.spaces.at(l->space), ei->displayTime, space, nullptr)) continue;
        const XrSwapchainSubImage* sub = nullptr;
        XrPosef at;
        XrFovf view_fov{};
        XrExtent2Df size{};
        if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const auto* q = (const XrCompositionLayerQuad*)l;
            if (q->eyeVisibility != XR_EYE_VISIBILITY_BOTH && (int)q->eyeVisibility != e + 1) continue;
            sub = &q->subImage, at = compose(space, q->pose), size = q->size;
        } else {
            const auto& pv = ((const XrCompositionLayerProjection*)l)->views[e];
            sub = &pv.subImage, at = compose(space, pv.pose), view_fov = pv.fov;
        }
        const Pixels* px = pixels(*sub);
        if (!px) continue;
        const XrQuaternionf into = conj(at.orientation);
        const XrVector3f from = rotate(into, {eye.position.x - at.position.x, eye.position.y - at.position.y, eye.position.z - at.position.z});
        if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD && from.z <= 0) continue;   // (its back: OpenXR's runtime draws none)
        const float vl = std::tan(view_fov.angleLeft), vr = std::tan(view_fov.angleRight), vu = std::tan(view_fov.angleUp),
                    vd = std::tan(view_fov.angleDown);
        Drawn& d_out = drawn[i];
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                const XrVector3f ray{tl + (x + 0.5f) / w * (tr - tl), tu - (y + 0.5f) / h * (tu - td), -1};
                const XrVector3f d = rotate(into, rotate(eye.orientation, ray));
                float u, v;
                if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {   // (where the ray meets the quad's plane, in front of the eye)
                    if (std::fabs(d.z) < 1e-9f) continue;
                    const float k = -from.z / d.z;
                    if (k <= 0) continue;
                    u = (from.x + k * d.x) / size.width + 0.5f, v = 0.5f - (from.y + k * d.y) / size.height;
                } else {   // (the direction in the projection view's own FOV)
                    if (d.z >= 0) continue;
                    u = (d.x / -d.z - vl) / (vr - vl), v = (vu - d.y / -d.z) / (vu - vd);
                }
                uint8_t texel[4];
                if (!sample(*px, sub->imageRect, u, v, texel)) continue;
                blend(&light[((size_t)y * w + x) * 3], texel, px->srgb, l->layerFlags);
                d_out.pixels++;
                d_out.x0 = std::min(d_out.x0, x), d_out.y0 = std::min(d_out.y0, y);
                d_out.x1 = std::max(d_out.x1, x), d_out.y1 = std::max(d_out.y1, y);
                d_out.u0 = std::min(d_out.u0, u), d_out.v0 = std::min(d_out.v0, v), d_out.u1 = std::max(d_out.u1, u), d_out.v1 = std::max(d_out.v1, v);
            }
    }
    std::vector<uint8_t> out(light.size());
    for (size_t k = 0; k < light.size(); k++) out[k] = to_srgb(light[k]);
    return out;
}
/// A dump's size: FAKE_XR_DUMP_W wide at the eye's shape, both made smaller (the shape kept) to kDumpPixels at most, so
/// no switches' mix makes an eye's picture past what a PC holds easily (4 Mpx: 48 MB as light, 12 MB as bytes)
constexpr double kDumpPixels = 4.0 * 1024 * 1024;
void dump_size(const Config& c, uint32_t& w, uint32_t& h) {
    const double dw = c.dump_w, dh = c.dump_w * (double)c.eye_h / c.eye_w;
    const double k = std::sqrt(std::min(1.0, kDumpPixels / (dw * dh)));
    w = std::max<uint32_t>(1, (uint32_t)(dw * k)), h = std::max<uint32_t>(1, (uint32_t)(dh * k));
}
/// A dump: each eye composed (compose_eye) from the layers' released images read back, written as
/// <dir>/dump<n>-<left|right>.ppm, and a line for each eye saying where each layer landed in it (what a test checks the
/// picture against: docs/dev/reference/fake-headset.md#dumps)
void dump(Session& s, const Config& c, const XrFrameEndInfo* ei) {
    s.dumps++;
    std::map<std::pair<XrSwapchain, uint32_t>, Pixels> read;
    const auto pixels = [&](const XrSwapchainSubImage& sub) -> const Pixels* {
        const auto key = std::make_pair(sub.swapchain, sub.imageArrayIndex);
        auto it = read.find(key);
        if (it == read.end()) {
            Pixels px;
            const Swapchain& chain = s.chains.at(sub.swapchain);
            if (!read_back(s, chain, sub.imageArrayIndex, px))
                say("dump %d: a layer left out: %s", s.dumps, rgba8(chain.format) ? "its image could not be read back in 5 s" : "its swapchain is not 8-bit RGBA");
            it = read.emplace(key, std::move(px)).first;
        }
        return it->second.rgba.empty() ? nullptr : &it->second;
    };
    uint32_t w, h;
    dump_size(c, w, h);
    for (int e = 0; e < 2; e++) {
        std::vector<Drawn> drawn;
        const std::vector<uint8_t> out = compose_eye(s, c, ei, e, w, h, pixels, drawn);
        const std::string file = c.dump_dir + "/dump" + std::to_string(s.dumps) + (e ? "-right.ppm" : "-left.ppm");
        FILE* f = fopen(file.c_str(), "wb");
        if (!f) {
            say("dump %d: %s cannot be written", s.dumps, file.c_str());
            continue;
        }
        const bool written = fprintf(f, "P6\n%u %u\n255\n", w, h) > 0 && fwrite(out.data(), 1, out.size(), f) == out.size();
        if (fclose(f) != 0 || !written) {   // (a full disk: no part-written picture left for a test to read)
            say("dump %d: %s could not be written whole", s.dumps, file.c_str());
            remove(file.c_str());
            continue;
        }
        s.dump_files++;
        std::string layers;
        for (uint32_t i = 0; i < ei->layerCount; i++) {
            char b[200];
            const Drawn& d = drawn[i];
            snprintf(b, sizeof b, "; layer %u %s: %llu pixels in x %u..%u, y %u..%u, its image u %.3f..%.3f, v %.3f..%.3f", i,
                     ei->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_QUAD ? "quad" : "projection", (unsigned long long)d.pixels,
                     d.pixels ? d.x0 : 0, d.pixels ? d.x1 : 0, d.pixels ? d.y0 : 0, d.pixels ? d.y1 : 0, d.pixels ? d.u0 : 0,
                     d.pixels ? d.u1 : 0, d.pixels ? d.v0 : 0, d.pixels ? d.v1 : 0);
            layers += b;
        }
        say("%.1f s: dump %d, the %s eye: %s (%ux%u), head turned %.1f degrees%s", sess_s(s), s.dumps, e ? "right" : "left",
            file.c_str(), w, h, head_at(s, c, ei->displayTime).yaw / kDeg, layers.c_str());
    }
}

void say_layers(const Session& s, const XrFrameEndInfo* ei) {
    for (uint32_t i = 0; i < ei->layerCount; i++) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            const auto* q = (const XrCompositionLayerQuad*)l;
            const Swapchain& c = s.chains.at(q->subImage.swapchain);
            say("layer %u of %u: quad at %.3f %.3f %.3f, turned %.3f %.3f %.3f %.3f, %.3f x %.3f m, %ux%u swapchain, eyes %d", i, ei->layerCount,
                q->pose.position.x, q->pose.position.y, q->pose.position.z, q->pose.orientation.x, q->pose.orientation.y,
                q->pose.orientation.z, q->pose.orientation.w, q->size.width, q->size.height, c.w, c.h, (int)q->eyeVisibility);
        } else {
            const auto* p = (const XrCompositionLayerProjection*)l;
            for (uint32_t v = 0; v < 2; v++) {
                const XrCompositionLayerProjectionView& pv = p->views[v];
                say("layer %u of %u: projection view %u at %.4f %.4f %.4f, FOV %.2f %.2f %.2f %.2f degrees, rect %d,%d %dx%d", i, ei->layerCount, v,
                    pv.pose.position.x, pv.pose.position.y, pv.pose.position.z, pv.fov.angleLeft / kDeg, pv.fov.angleRight / kDeg,
                    pv.fov.angleUp / kDeg, pv.fov.angleDown / kDeg, pv.subImage.imageRect.offset.x, pv.subImage.imageRect.offset.y,
                    pv.subImage.imageRect.extent.width, pv.subImage.imageRect.extent.height);
            }
        }
    }
}

XrResult XRAPI_CALL x_EndFrame(XrSession h, const XrFrameEndInfo* ei) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ei, XR_TYPE_FRAME_END_INFO);
    if (!s.running) return REFUSE(XR_ERROR_SESSION_NOT_RUNNING, "not begun");
    if (!s.in_frame) return REFUSE(XR_ERROR_CALL_ORDER_INVALID, "no xrBeginFrame before it");
    s.in_frame = false;
    std::string why;
    if (const XrResult r = check_frame(s, c, ei, why); r != XR_SUCCESS) {
        s.refused++;
        return REFUSE(r, "%s", why.c_str());
    }
    if (!s.frames) say("%.1f s: the first frame ended", sess_s(s));
    s.frames++;
    s.other_time += ei->displayTime != s.begun_time;   // (OpenXR asks for the predicted one, refuses no other: counted)
    s.layer_count += ei->layerCount;
    if (!ei->layerCount) s.empty++;
    for (uint32_t i = 0; i < ei->layerCount; i++) (ei->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_QUAD ? s.quads : s.projections)++;
    const int64_t t = now_ns();
    read_input(s, c);   // (an app that reads no controllers still gets its dumps)
    if (c.layers && t - s.layers_at >= 1000000000) s.layers_at = t, say_layers(s, ei);
    // (a dump: one the input file asked for, else each FAKE_XR_DUMP_S seconds from the first frame with a layer)
    if (!c.dump_dir.empty() && ei->layerCount) {
        bool now = false;
        if (s.input.dumps_asked) s.input.dumps_asked--, now = true;
        if (c.dump_s > 0 && s.dumps < (int)c.dump_n) {
            if (!s.dump_at) s.dump_at = t + (int64_t)(c.dump_s * 1e9);
            else if (t >= s.dump_at) now = true, s.dump_at = t + (int64_t)(c.dump_s * 1e9);
        }
        if (now) {
            try {   // (a dump is a debugging aid: an out-of-memory in one loses it, said, and the frame ends all the same)
                dump(s, c, ei);
            } catch (const std::exception& e) {
                say("dump %d: not made (%s)", s.dumps, e.what());
            }
        }
    }
    if (!s.said_at) s.said_at = t;
    if (t - s.said_at >= 10000000000LL) {
        say("%.0f s: %llu frames ended in the last 10 s", sess_s(s), (unsigned long long)(s.frames - s.said_frames));
        say_totals(s, "so far");
        s.said_at = t, s.said_frames = s.frames;
    }
    return XR_SUCCESS;
}

// ---- paths and actions ----
XrResult XRAPI_CALL x_StringToPath(XrInstance h, const char* text, XrPath* out) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "path is null");
    if (!text || !path_well_formed(text)) return REFUSE(XR_ERROR_PATH_FORMAT_INVALID, "\"%s\"", text ? text : "(null)");
    *out = path_id(text);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_PathToString(XrInstance h, XrPath p, uint32_t cap, uint32_t* n, char* buf) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    const std::string* s = path_text(p);
    if (!s) return REFUSE(XR_ERROR_PATH_INVALID, "path %llu", (unsigned long long)p);
    return words_out(__func__ + 2, *s, cap, n, buf);
}
bool name_ok(const char* s, size_t cap) {
    const size_t n = strnlen(s, cap);
    if (!n || n == cap) return false;
    for (size_t i = 0; i < n; i++)
        if (!(islower((unsigned char)s[i]) || isdigit((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || s[i] == '.')) return false;
    return true;
}
XrResult XRAPI_CALL x_CreateActionSet(XrInstance h, const XrActionSetCreateInfo* ci, XrActionSet* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(ci, XR_TYPE_ACTION_SET_CREATE_INFO);
    if (!name_ok(ci->actionSetName, XR_MAX_ACTION_SET_NAME_SIZE)) return REFUSE(XR_ERROR_PATH_FORMAT_INVALID, "action set name \"%.64s\"", ci->actionSetName);
    if (!ci->localizedActionSetName[0]) return REFUSE(XR_ERROR_LOCALIZED_NAME_INVALID, "an empty localized name");
    for (const auto& [handle, set] : inst->sets)
        if (set.name == ci->actionSetName) return REFUSE(XR_ERROR_NAME_DUPLICATED, "action set %s", ci->actionSetName);
    *out = new_handle<XrActionSet>();
    inst->sets[*out].name = ci->actionSetName;
    inst->sets[*out].priority = ci->priority;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_DestroyActionSet(XrActionSet h) {
    std::lock_guard lk(mu);
    if (!inst || !inst->sets.erase(h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action set");
    for (auto it = inst->actions.begin(); it != inst->actions.end();) it = it->second.set == h ? inst->actions.erase(it) : std::next(it);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_CreateAction(XrActionSet set, const XrActionCreateInfo* ci, XrAction* out) {
    if (!out) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "out is null");
    std::lock_guard lk(mu);
    if (!inst || !inst->sets.count(set)) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action set");
    NEED_TYPE(ci, XR_TYPE_ACTION_CREATE_INFO);
    if (inst->sets.at(set).attached) return REFUSE(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "its set is attached");
    if (!name_ok(ci->actionName, XR_MAX_ACTION_NAME_SIZE)) return REFUSE(XR_ERROR_PATH_FORMAT_INVALID, "action name \"%.64s\"", ci->actionName);
    if (!ci->localizedActionName[0]) return REFUSE(XR_ERROR_LOCALIZED_NAME_INVALID, "an empty localized name");
    switch (ci->actionType) {
    case XR_ACTION_TYPE_BOOLEAN_INPUT: case XR_ACTION_TYPE_FLOAT_INPUT: case XR_ACTION_TYPE_VECTOR2F_INPUT:
    case XR_ACTION_TYPE_POSE_INPUT: case XR_ACTION_TYPE_VIBRATION_OUTPUT: break;
    default: return REFUSE(XR_ERROR_VALIDATION_FAILURE, "action type %d", (int)ci->actionType);
    }
    for (const auto& [handle, a] : inst->actions)
        if (a.set == set && a.name == ci->actionName) return REFUSE(XR_ERROR_NAME_DUPLICATED, "action %s", ci->actionName);
    Action a;
    a.set = set, a.name = ci->actionName, a.type = ci->actionType;
    if (ci->countSubactionPaths && !ci->subactionPaths)
        return REFUSE(XR_ERROR_VALIDATION_FAILURE, "subactionPaths is null with a count of %u", ci->countSubactionPaths);
    for (uint32_t i = 0; i < ci->countSubactionPaths; i++) {
        const XrPath p = ci->subactionPaths[i];
        if (hand_of(p) < 0) return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "subaction path %llu is no top-level user path", (unsigned long long)p);
        if (std::find(a.subs.begin(), a.subs.end(), p) != a.subs.end()) return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "a subaction path twice");
        a.subs.push_back(p);
    }
    *out = new_handle<XrAction>();
    inst->actions[*out] = std::move(a);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_DestroyAction(XrAction h) {
    std::lock_guard lk(mu);
    if (!inst || !inst->actions.erase(h)) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action");
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_SuggestInteractionProfileBindings(XrInstance h, const XrInteractionProfileSuggestedBinding* sb) {
    std::lock_guard lk(mu);
    INSTANCE_OR_REFUSE(h);
    NEED_TYPE(sb, XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING);
    const std::string* profile = path_text(sb->interactionProfile);
    if (!profile || std::none_of(std::begin(kCoreProfiles), std::end(kCoreProfiles), [&](const char* p) { return *profile == p; }))
        return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "%s is no interaction profile this runtime has", profile ? profile->c_str() : "(no path)");
    if (!sb->countSuggestedBindings || !sb->suggestedBindings) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "no bindings");
    const bool ours_touch = *profile == profile_path(Profile::kTouch), ours_simple = *profile == profile_path(Profile::kSimple);
    for (uint32_t i = 0; i < sb->countSuggestedBindings; i++) {
        const XrActionSuggestedBinding& b = sb->suggestedBindings[i];
        auto a = inst->actions.find(b.action);
        if (a == inst->actions.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "binding %u: no such action", i);
        if (inst->sets.at(a->second.set).attached)   // (OpenXR: an action of a set already attached to a session)
            return REFUSE(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "binding %u: %s's set is attached", i, a->second.name.c_str());
        const std::string* path = path_text(b.binding);
        int hand;
        std::string part;
        if (!path || !split_binding(*path, hand, part))
            return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "binding %u: %s is no input or output path", i, path ? path->c_str() : "(no path)");
        if ((ours_touch && (hand < 0 || !known_input(Profile::kTouch, hand, part))) || (ours_simple && (hand < 0 || !known_input(Profile::kSimple, hand, part))))
            return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "binding %u: %s has no %s", i, profile->c_str(), path->c_str());
        // (a binding whose input cannot drive its action, or on a hand the action has no subaction path for, is taken
        // and drives nothing: OpenXR has a runtime accept a valid binding it chooses not to use)
    }
    inst->suggested[sb->interactionProfile].assign(sb->suggestedBindings, sb->suggestedBindings + sb->countSuggestedBindings);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_AttachSessionActionSets(XrSession h, const XrSessionActionSetsAttachInfo* ai) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ai, XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO);
    if (s.attached) return REFUSE(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "attached already");
    if (!ai->countActionSets || !ai->actionSets) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "no action sets");
    for (uint32_t i = 0; i < ai->countActionSets; i++)
        if (!inst->sets.count(ai->actionSets[i])) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action set");
    for (uint32_t i = 0; i < ai->countActionSets; i++) inst->sets[ai->actionSets[i]].attached = true;
    s.attached = true;
    s.bindings = inst->suggested;   // (OpenXR: the bindings the session reads are those suggested by its attach)
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetCurrentInteractionProfile(XrSession h, XrPath top, XrInteractionProfileState* ps) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ps, XR_TYPE_INTERACTION_PROFILE_STATE);
    if (!s.attached) return REFUSE(XR_ERROR_ACTIONSET_NOT_ATTACHED, "no action set attached");
    if (top != XR_NULL_PATH && hand_of(top) < 0) return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "path %llu is no top-level user path", (unsigned long long)top);
    ps->interactionProfile = s.bound && (top == XR_NULL_PATH || hand_of(top) < 2) ? s.profile : XR_NULL_PATH;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_SyncActions(XrSession h, const XrActionsSyncInfo* si) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(si, XR_TYPE_ACTIONS_SYNC_INFO);
    if (si->countActiveActionSets && !si->activeActionSets) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "no activeActionSets");
    for (uint32_t i = 0; i < si->countActiveActionSets; i++) {
        auto it = inst->sets.find(si->activeActionSets[i].actionSet);
        if (it == inst->sets.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action set");
        if (!it->second.attached) return REFUSE(XR_ERROR_ACTIONSET_NOT_ATTACHED, "%s is not attached", it->second.name.c_str());
        const XrPath sub = si->activeActionSets[i].subactionPath;
        if (sub && hand_of(sub) < 0) return REFUSE(XR_ERROR_PATH_UNSUPPORTED, "subaction path %llu", (unsigned long long)sub);
    }
    const bool focused = s.state == XR_SESSION_STATE_FOCUSED;
    if (focused && !s.bound) {   // (the first sync with focus: the runtime binds its controller, if the app suggested its profile)
        s.bound = true;
        const XrPath ours = path_id(profile_path(c.profile));
        s.profile = s.bindings.count(ours) ? ours : XR_NULL_PATH;
        inst->events.push_back({XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED, s.handle, XR_SESSION_STATE_UNKNOWN, XR_REFERENCE_SPACE_TYPE_LOCAL, 0});
        say("%.1f s: controllers bound: %s", sess_s(s), s.profile ? profile_path(c.profile) : "none (the app suggested no bindings for the fake's profile)");
    }
    if (focused && !s.presses_from) {
        s.presses_from = now_ns();
        if (!c.presses.empty()) say("%.1f s: FAKE_XR_PRESS's time starts (%zu presses)", sess_s(s), c.presses.size());
    }
    read_input(s, c);
    const XrTime now = now_ns();
    Hand hands[2] = {hand_at(s, c, 0, now), hand_at(s, c, 1, now)};
    // (each hand an action set is synced active for: a set listed with no subaction path, or with that hand's)
    const auto active_for = [&](XrActionSet set, bool hand_active[2]) {
        bool any = false;
        hand_active[0] = hand_active[1] = false;
        for (uint32_t i = 0; i < si->countActiveActionSets; i++)
            if (si->activeActionSets[i].actionSet == set) {
                const int sh = hand_of(si->activeActionSets[i].subactionPath);
                any = true;
                for (int x = 0; x < 2; x++) hand_active[x] = hand_active[x] || !si->activeActionSets[i].subactionPath || sh == x;
            }
        return any;
    };
    // (OpenXR: an input bound to actions of two active sets of different priority drives the higher priority's alone:
    // each input's highest priority among the active sets whose actions it drives)
    // (an input source: its hand and identifier, the component left off: OpenXR has actions bound to the thumbstick and
    // to its click, or to the trigger's value and its touch, share one)
    std::map<std::pair<int, std::string>, uint32_t> top;
    for (auto& [handle, a] : inst->actions) {
        bool on[2];
        if (a.type == XR_ACTION_TYPE_VIBRATION_OUTPUT || !active_for(a.set, on)) continue;
        for (int x = 0; x < 2; x++)
            for (const std::string& part : on[x] ? bound_parts(s, handle, x) : std::vector<std::string>{}) {
                uint32_t& t = top[{x, input_source(part)}];
                t = std::max(t, inst->sets.at(a.set).priority);
            }
    }
    s.suppressed.clear();
    for (auto& [handle, a] : inst->actions) {
        bool hand_active[2];
        const bool set_active = active_for(a.set, hand_active);
        float any[2] = {0, 0};
        bool any_active = false;
        for (int x = 0; x < 2; x++) {
            float v[2] = {0, 0};
            bool active = false;
            if (focused && set_active && hand_active[x] && inst->sets.at(a.set).attached && a.type != XR_ACTION_TYPE_VIBRATION_OUTPUT)
                for (const std::string& part : bound_parts(s, handle, x)) {
                    float w[2];
                    if (inst->sets.at(a.set).priority < top[{x, input_source(part)}]) {   // (a higher priority set's source)
                        s.suppressed.insert({handle, x, part});
                        continue;
                    }
                    if (a.type == XR_ACTION_TYPE_POSE_INPUT) {
                        active = true;
                        continue;
                    }
                    if (!input_value(hands[x], c.profile, x, part, a.type, w)) continue;
                    active = true;
                    // (more than one binding: a bool's any, a float's and a vector's largest)
                    if (a.type == XR_ACTION_TYPE_VECTOR2F_INPUT ? w[0] * w[0] + w[1] * w[1] > v[0] * v[0] + v[1] * v[1] : std::fabs(w[0]) > std::fabs(v[0]))
                        v[0] = w[0], v[1] = w[1];
                }
            ActionState& st = a.state[x];
            st.changed = st.active && active && (st.v[0] != v[0] || st.v[1] != v[1]);
            if (st.changed || active != st.active) st.last = now;
            st.active = active, st.v[0] = v[0], st.v[1] = v[1];
            if (active) {
                any_active = true;
                if (a.type == XR_ACTION_TYPE_VECTOR2F_INPUT ? v[0] * v[0] + v[1] * v[1] > any[0] * any[0] + any[1] * any[1] : std::fabs(v[0]) > std::fabs(any[0]))
                    any[0] = v[0], any[1] = v[1];
            }
        }
        ActionState& st = a.state[2];
        st.changed = st.active && any_active && (st.v[0] != any[0] || st.v[1] != any[1]);
        if (st.changed || any_active != st.active) st.last = now;
        st.active = any_active, st.v[0] = any[0], st.v[1] = any[1];
    }
    return focused ? XR_SUCCESS : XR_SESSION_NOT_FOCUSED;
}
/// The state an action's get reads: its action and subaction checked (XR_SUCCESS), the state into *out
XrResult action_state(const XrActionStateGetInfo* gi, XrActionType want, const ActionState** out, const char* call) {
    if (!gi || gi->type != XR_TYPE_ACTION_STATE_GET_INFO) return refuse(XR_ERROR_VALIDATION_FAILURE, call, "getInfo's type");
    auto it = inst->actions.find(gi->action);
    if (it == inst->actions.end()) return refuse(XR_ERROR_HANDLE_INVALID, call, "no such action");
    const Action& a = it->second;
    if (!inst->sets.at(a.set).attached) return refuse(XR_ERROR_ACTIONSET_NOT_ATTACHED, call, "%s's set is not attached", a.name.c_str());
    if (a.type != want) return refuse(XR_ERROR_ACTION_TYPE_MISMATCH, call, "%s is a type %d action", a.name.c_str(), (int)a.type);
    const int hand = gi->subactionPath ? hand_of(gi->subactionPath) : 2;
    if (gi->subactionPath && (hand < 0 || std::find(a.subs.begin(), a.subs.end(), gi->subactionPath) == a.subs.end()))
        return refuse(XR_ERROR_PATH_UNSUPPORTED, call, "%s has no subaction path %llu", a.name.c_str(), (unsigned long long)gi->subactionPath);
    static const ActionState none;
    *out = hand == 2 && gi->subactionPath ? &none : &a.state[hand];   // (/user/head and the like: nothing bound there)
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetActionStateBoolean(XrSession h, const XrActionStateGetInfo* gi, XrActionStateBoolean* st) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(st, XR_TYPE_ACTION_STATE_BOOLEAN);
    const ActionState* a;
    if (const XrResult r = action_state(gi, XR_ACTION_TYPE_BOOLEAN_INPUT, &a, "GetActionStateBoolean"); r != XR_SUCCESS) return r;
    st->currentState = a->active && a->v[0] > 0.5f, st->changedSinceLastSync = a->changed, st->lastChangeTime = a->active ? a->last : 0;
    st->isActive = a->active;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetActionStateFloat(XrSession h, const XrActionStateGetInfo* gi, XrActionStateFloat* st) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(st, XR_TYPE_ACTION_STATE_FLOAT);
    const ActionState* a;
    if (const XrResult r = action_state(gi, XR_ACTION_TYPE_FLOAT_INPUT, &a, "GetActionStateFloat"); r != XR_SUCCESS) return r;
    st->currentState = a->active ? a->v[0] : 0, st->changedSinceLastSync = a->changed, st->lastChangeTime = a->active ? a->last : 0;
    st->isActive = a->active;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetActionStateVector2f(XrSession h, const XrActionStateGetInfo* gi, XrActionStateVector2f* st) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(st, XR_TYPE_ACTION_STATE_VECTOR2F);
    const ActionState* a;
    if (const XrResult r = action_state(gi, XR_ACTION_TYPE_VECTOR2F_INPUT, &a, "GetActionStateVector2f"); r != XR_SUCCESS) return r;
    st->currentState = {a->active ? a->v[0] : 0, a->active ? a->v[1] : 0};
    st->changedSinceLastSync = a->changed, st->lastChangeTime = a->active ? a->last : 0, st->isActive = a->active;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetActionStatePose(XrSession h, const XrActionStateGetInfo* gi, XrActionStatePose* st) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(st, XR_TYPE_ACTION_STATE_POSE);
    const ActionState* a;
    if (const XrResult r = action_state(gi, XR_ACTION_TYPE_POSE_INPUT, &a, "GetActionStatePose"); r != XR_SUCCESS) return r;
    st->isActive = a->active;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_EnumerateBoundSourcesForAction(XrSession h, const XrBoundSourcesForActionEnumerateInfo* ei, uint32_t cap, uint32_t* n, XrPath* out) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(ei, XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO);
    auto it = inst->actions.find(ei->action);
    if (it == inst->actions.end()) return REFUSE(XR_ERROR_HANDLE_INVALID, "no such action");
    if (!inst->sets.at(it->second.set).attached) return REFUSE(XR_ERROR_ACTIONSET_NOT_ATTACHED, "its set is not attached");
    std::vector<XrPath> list;
    for (int x = 0; x < 2; x++)
        for (const std::string& part : bound_parts(s, ei->action, x))
            if (!s.suppressed.count({ei->action, x, part})) list.push_back(path_id((x ? "/user/hand/right/" : "/user/hand/left/") + part));
    *n = (uint32_t)list.size();
    if (!cap) return XR_SUCCESS;
    if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT;
    ARRAY_OR_REFUSE(out);
    std::copy(list.begin(), list.end(), out);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_GetInputSourceLocalizedName(XrSession h, const XrInputSourceLocalizedNameGetInfo* gi, uint32_t cap, uint32_t* n, char* buf) {
    if (!n) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "the count is null");
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    NEED_TYPE(gi, XR_TYPE_INPUT_SOURCE_LOCALIZED_NAME_GET_INFO);
    const std::string* p = path_text(gi->sourcePath);
    if (!p) return REFUSE(XR_ERROR_PATH_INVALID, "path %llu", (unsigned long long)gi->sourcePath);
    if (!gi->whichComponents) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "whichComponents is 0");
    return words_out(__func__ + 2, "fake " + *p, cap, n, buf);
}
XrResult haptic_check(const Session& s, const XrHapticActionInfo* hi, int& hand, const char* call) {
    if (!hi || hi->type != XR_TYPE_HAPTIC_ACTION_INFO) return refuse(XR_ERROR_VALIDATION_FAILURE, call, "hapticActionInfo's type");
    auto it = inst->actions.find(hi->action);
    if (it == inst->actions.end()) return refuse(XR_ERROR_HANDLE_INVALID, call, "no such action");
    if (!inst->sets.at(it->second.set).attached) return refuse(XR_ERROR_ACTIONSET_NOT_ATTACHED, call, "its set is not attached");
    if (it->second.type != XR_ACTION_TYPE_VIBRATION_OUTPUT) return refuse(XR_ERROR_ACTION_TYPE_MISMATCH, call, "%s is no vibration", it->second.name.c_str());
    hand = hi->subactionPath ? hand_of(hi->subactionPath) : 2;
    if (hi->subactionPath && std::find(it->second.subs.begin(), it->second.subs.end(), hi->subactionPath) == it->second.subs.end())
        return refuse(XR_ERROR_PATH_UNSUPPORTED, call, "%s has no subaction path %llu", it->second.name.c_str(), (unsigned long long)hi->subactionPath);
    (void)s;
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_ApplyHapticFeedback(XrSession h, const XrHapticActionInfo* hi, const XrHapticBaseHeader* fb) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    int hand;
    if (const XrResult r = haptic_check(s, hi, hand, "ApplyHapticFeedback"); r != XR_SUCCESS) return r;
    if (!fb || fb->type != XR_TYPE_HAPTIC_VIBRATION) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "no XrHapticVibration");
    const auto* v = (const XrHapticVibration*)fb;
    if (!(v->amplitude >= 0 && v->amplitude <= 1)) return REFUSE(XR_ERROR_VALIDATION_FAILURE, "amplitude %.3f", v->amplitude);
    if (s.state != XR_SESSION_STATE_FOCUSED) return XR_SESSION_NOT_FOCUSED;
    for (int x = 0; x < 2; x++)
        if (hand == x || hand == 2) s.haptics[x]++;
    if (s.haptics[0] + s.haptics[1] <= 20)
        say("%.3f s: haptic %s, amplitude %.2f, %.0f ms (the first 20 said, the rest counted)", sess_s(s),
            hand == 0 ? "left" : hand == 1 ? "right" : "both", v->amplitude, (double)v->duration * 1e-6);
    return XR_SUCCESS;
}
XrResult XRAPI_CALL x_StopHapticFeedback(XrSession h, const XrHapticActionInfo* hi) {
    std::lock_guard lk(mu);
    SESSION_OR_REFUSE(h);
    int hand;
    if (const XrResult r = haptic_check(s, hi, hand, "StopHapticFeedback"); r != XR_SUCCESS) return r;
    return s.state == XR_SESSION_STATE_FOCUSED ? XR_SUCCESS : XR_SESSION_NOT_FOCUSED;
}

// ---- the table ----
/// A name as a template's argument
template <size_t N>
struct Name {
    char text[N];
    constexpr Name(const char (&s)[N]) { std::copy_n(s, N, text); }
};
/// The calls an instance lost still takes: its teardowns (each destroys what it owns, and gives nothing up before its last
/// allocation: xrDestroySwapchain, with work pending, may fail with the swapchain kept, which the session's destroy then
/// takes), and those before an instance
constexpr bool after_loss(const char* n) {
    const auto is = [n](const char* w) {
        int i = 0;
        for (; w[i]; i++)
            if (n[i] != w[i]) return false;
        return true;
    };
    return is("xrDestroy") || is("xrGetInstanceProcAddr") || is("xrCreateInstance") || is("xrEnumerateApiLayerProperties") ||
           is("xrEnumerateInstanceExtensionProperties");
}
/// What the app calls: the call itself, no C++ exception let out into the app. One (an out-of-memory in the runtime's
/// own lists, say) is said, the call returns XR_ERROR_RUNTIME_FAILURE, and the instance is lost, as OpenXR has it
/// (XR_ERROR_INSTANCE_LOST from every call but its teardowns): what the call had changed may be half done, so nothing
/// reads it again; the app destroys the instance, which destroys all it owns, and makes a new one. No Vulkan object is
/// lost on the way: each is made only after what allocates, or given back as its call ends
template <Name name, auto f>
struct Guard;
template <Name name, typename... A, XrResult (*f)(A...)>
struct Guard<name, f> {
    // (`lost` is read before the call takes mu and set after the throwing call let it go: a call on another thread
    // already waiting on mu then runs once more on what the throw left. Each container is whole, only stale, so that is
    // memory-safe; the call after it sees the instance lost)
    static XrResult XRAPI_CALL call(A... a) noexcept {
        if (lost && !after_loss(name.text)) return XR_ERROR_INSTANCE_LOST;
        try {
            return f(a...);
        } catch (const std::exception& e) {
            say("%s: %s: XR_ERROR_RUNTIME_FAILURE; the instance is lost: destroy it", name.text, e.what());
        } catch (...) {
            say("%s: an exception: XR_ERROR_RUNTIME_FAILURE; the instance is lost: destroy it", name.text);
        }
        lose_instance();
        return XR_ERROR_RUNTIME_FAILURE;
    }
};
struct Entry {
    const char* name;
    PFN_xrVoidFunction fn;
    bool vulkan;   // (XR_KHR_vulkan_enable's: only with it on)
};
#define F(f) {"xr" #f, (PFN_xrVoidFunction)Guard<"xr" #f, x_##f>::call, false}
#define K(f) {"xr" #f, (PFN_xrVoidFunction)Guard<"xr" #f, x_##f>::call, true}
const Entry kEntries[] = {
    F(GetInstanceProcAddr), F(EnumerateApiLayerProperties), F(EnumerateInstanceExtensionProperties), F(CreateInstance),
    F(DestroyInstance), F(GetInstanceProperties), F(PollEvent), F(ResultToString), F(StructureTypeToString), F(GetSystem),
    F(GetSystemProperties), F(EnumerateEnvironmentBlendModes), F(CreateSession), F(DestroySession), F(EnumerateReferenceSpaces),
    F(CreateReferenceSpace), F(GetReferenceSpaceBoundsRect), F(CreateActionSpace), F(LocateSpace), F(DestroySpace),
    F(EnumerateViewConfigurations), F(GetViewConfigurationProperties), F(EnumerateViewConfigurationViews),
    F(EnumerateSwapchainFormats), F(CreateSwapchain), F(DestroySwapchain), F(EnumerateSwapchainImages), F(AcquireSwapchainImage),
    F(WaitSwapchainImage), F(ReleaseSwapchainImage), F(BeginSession), F(EndSession), F(RequestExitSession), F(WaitFrame),
    F(BeginFrame), F(EndFrame), F(LocateViews), F(StringToPath), F(PathToString), F(CreateActionSet), F(DestroyActionSet),
    F(CreateAction), F(DestroyAction), F(SuggestInteractionProfileBindings), F(AttachSessionActionSets),
    F(GetCurrentInteractionProfile), F(GetActionStateBoolean), F(GetActionStateFloat), F(GetActionStateVector2f),
    F(GetActionStatePose), F(SyncActions), F(EnumerateBoundSourcesForAction), F(GetInputSourceLocalizedName),
    F(ApplyHapticFeedback), F(StopHapticFeedback),
    K(GetVulkanInstanceExtensionsKHR), K(GetVulkanDeviceExtensionsKHR), K(GetVulkanGraphicsDeviceKHR), K(GetVulkanGraphicsRequirementsKHR),
};
#undef F
#undef K

XrResult XRAPI_CALL x_GetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* fn) {
    if (!name || !fn) return XR_ERROR_VALIDATION_FAILURE;
    *fn = nullptr;
    const bool pre = !strcmp(name, "xrEnumerateInstanceExtensionProperties") || !strcmp(name, "xrEnumerateApiLayerProperties") ||
                     !strcmp(name, "xrCreateInstance");
    bool vulkan_on;
    {
        std::lock_guard lk(mu);
        if (instance == XR_NULL_HANDLE) {
            if (!pre && strcmp(name, "xrGetInstanceProcAddr")) return XR_ERROR_HANDLE_INVALID;
        } else if (!inst || instance != the_instance) {
            return XR_ERROR_HANDLE_INVALID;
        }
        vulkan_on = inst && inst->vulkan_enable;
    }
    for (const Entry& e : kEntries)
        if (!strcmp(e.name, name)) {
            if (e.vulkan && !vulkan_on) return XR_ERROR_FUNCTION_UNSUPPORTED;
            *fn = e.fn;
            return XR_SUCCESS;
        }
    static std::atomic<int> told{0};   // (a loader asks for every extension's: the first few said)
    if (told.fetch_add(1) < 10) say("not provided: %s", name);
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

}  // namespace fake_xr

// ---- the library's two faces ----

/// As the loader: what an app that opens libopenxr_loader.so.1 by name asks first
FAKE_XR_EXPORT XrResult XRAPI_CALL xrGetInstanceProcAddr(XrInstance instance, const char* name, PFN_xrVoidFunction* fn) {
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) fake_xr::say("reached as the OpenXR loader (libopenxr_loader.so.1)");
    return fake_xr::Guard<"xrGetInstanceProcAddr", fake_xr::x_GetInstanceProcAddr>::call(instance, name, fn);
}

// As a runtime: the loader's negotiation (the OpenXR loader's runtime interface, version 1; its structures as
// openxr_loader_negotiation.h has them, which third_party/openxr leaves out)
namespace fake_xr {
enum LoaderStruct { kLoaderInfo = 1, kRuntimeRequest = 3 };
struct NegotiateLoaderInfo {
    int structType;
    uint32_t structVersion;
    size_t structSize;
    uint32_t minInterfaceVersion, maxInterfaceVersion;
    XrVersion minApiVersion, maxApiVersion;
};
struct NegotiateRuntimeRequest {
    int structType;
    uint32_t structVersion;
    size_t structSize;
    uint32_t runtimeInterfaceVersion;
    XrVersion runtimeApiVersion;
    PFN_xrGetInstanceProcAddr getInstanceProcAddr;
};
}  // namespace fake_xr
FAKE_XR_EXPORT XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const fake_xr::NegotiateLoaderInfo* info,
                                                                     fake_xr::NegotiateRuntimeRequest* request) {
    using namespace fake_xr;
    if (!info || !request || info->structType != kLoaderInfo || info->structVersion != 1 || info->structSize != sizeof *info ||
        request->structType != kRuntimeRequest || request->structVersion != 1 || request->structSize != sizeof *request ||
        info->minInterfaceVersion > 1 || info->maxInterfaceVersion < 1 || XR_VERSION_MAJOR(info->minApiVersion) > 1 ||
        XR_VERSION_MAJOR(info->maxApiVersion) < 1)
        return XR_ERROR_INITIALIZATION_FAILED;
    say("reached as a runtime: an OpenXR loader negotiated with it (its manifest)");
    request->runtimeInterfaceVersion = 1;
    request->runtimeApiVersion = XR_MAKE_VERSION(1, 0, 0);
    request->getInstanceProcAddr = Guard<"xrGetInstanceProcAddr", x_GetInstanceProcAddr>::call;
    return XR_SUCCESS;
}
