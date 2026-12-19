// The fake OpenXR runtime (scripts/fake_headset/fake_openxr.cpp, docs/dev/reference/fake-headset.md) without a GPU: its
// switches and presses, its poses, the profiles it binds against the specification (openxr_profiles.h), main's own
// controller bindings taken, and the OpenXR rules it holds an app to: the instance's, the session's states, the frame
// loop's order, a frame's layers, the action system's. Its swapchains and dumps on a real device: fake_headset_vulkan.cpp.
#include "check.h"
#include <cstring>
#include <regex>
#include <set>
#include <string>
#include <vector>
#include "cut/fake_openxr.inc"
#include "gpu/vk/headset_controls.h"
#include "openxr_profiles.h"
using namespace fake_xr;

// An out-of-memory on demand, for the checks that the runtime's teardowns give nothing up before their last allocation:
// on this thread, once allocations_left reaches 0 every allocation fails (-1: none fails)
thread_local long allocations_left = -1;
void* operator new(std::size_t n) {
    if (allocations_left == 0) throw std::bad_alloc();
    if (allocations_left > 0) allocations_left--;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

/// The run's FAKE_XR_ switches: exactly these, the rest unset, for the scope
struct Switches {
    explicit Switches(std::initializer_list<std::pair<const char*, const char*>> set = {}) {
        clear();
        for (const auto& [k, v] : set) setenv(k, v, 1);
    }
    ~Switches() { clear(); }
    static void clear() {
        std::vector<std::string> names;
        for (char** e = environ; e && *e; e++)
            if (!strncmp(*e, "FAKE_XR_", 8)) names.emplace_back(*e, strchr(*e, '=') - *e);
        for (const std::string& n : names) unsetenv(n.c_str());
    }
};

XrInstanceCreateInfo create_info(bool vulkan) {
    static const char* const ext[] = {XR_KHR_VULKAN_ENABLE_EXTENSION_NAME};
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    strcpy(ci.applicationInfo.applicationName, "check");
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = vulkan ? 1 : 0;
    ci.enabledExtensionNames = ext;
    return ci;
}
void forget_ring();
/// An instance, and a session on no device in a state: what the calls that need no GPU run against
struct Fake {
    XrInstance instance = XR_NULL_HANDLE;
    explicit Fake(bool vulkan = true) {
        const XrInstanceCreateInfo ci = create_info(vulkan);
        REQUIRE(x_CreateInstance(&ci, &instance) == XR_SUCCESS);
    }
    Session& session(XrSessionState state) {
        std::lock_guard lk(mu);
        sess = std::make_unique<Session>();
        sess->handle = new_handle<XrSession>();   // (each its own, as the runtime's are)
        sess->began = now_ns();
        sess->local.push_back({0, kIdentity});
        sess->blends = {XR_ENVIRONMENT_BLEND_MODE_OPAQUE};
        sess->state = sess->seen = state;
        sess->running = state >= XR_SESSION_STATE_SYNCHRONIZED && state <= XR_SESSION_STATE_STOPPING;
        return *sess;
    }
    ~Fake() {
        {
            std::lock_guard lk(mu);
            sess.reset();   // (no device: x_DestroySession would let its GPU objects go)
        }
        // (a check that left the runtime keeping GPU objects (its fakes' handles) has them let go of, so the instance goes
        // and the next check finds none)
        if (x_DestroyInstance(instance) == XR_ERROR_RUNTIME_FAILURE) forget_ring(), x_DestroyInstance(instance);
    }
    XrPath path(const char* s) {
        XrPath p = XR_NULL_PATH;
        REQUIRE(x_StringToPath(instance, s, &p) == XR_SUCCESS);
        return p;
    }
};

/// The runtime's ring, and what it keeps past a session's end, let go of without destroying it (a check's fakes made it),
/// so no check finds what one before left
void forget_ring() {
    std::lock_guard g(gpu_mu);
    gpu.pool = VK_NULL_HANDLE, gpu.stall = VK_NULL_HANDLE, gpu.device = VK_NULL_HANDLE, gpu.next = 0;
    gpu.kept.clear();
    for (int i = 0; i < kRing; i++)
        gpu.pending[i] = false, gpu.fence[i] = VK_NULL_HANDLE, gpu.cmd[i] = VK_NULL_HANDLE,
        std::vector<std::function<void()>>().swap(gpu.after[i]);   // (its room let go too: a later push allocates)
    std::lock_guard sl(gpu.stall_mu);
    gpu.stall_value = gpu.stall_signalled = 0, gpu.stall_quit = false, gpu.stall_due.clear();
}

/// Until an xrWaitFrame of another thread is in its wait, 2 s at most: whether one is. (frame_waiters, read under mu: that
/// thread raises it and lets mu go only as it waits, so over 0 here means it waits now, never "about to call"; or, once a
/// second, that its wait just timed out and it looks again, still waiting)
bool until_parked() {
    for (const int64_t until = now_ns() + 2000000000; now_ns() < until; std::this_thread::yield()) {
        std::lock_guard lk(mu);
        if (frame_waiters > 0) return true;
    }
    return false;
}

XrResult config_of(std::initializer_list<std::pair<const char*, const char*>> set, Config& c, std::string& why) {
    Switches s(set);
    return read_config(c, why) ? XR_SUCCESS : XR_ERROR_INITIALIZATION_FAILED;
}

}  // namespace

// Each switch read to the value its docs give; a value it cannot read, or a name that is no switch, refuses the instance
// with a line naming the switch, so a test that set one wrong never runs with another value
TEST_CASE("every FAKE_XR_ switch is read as its docs say, and a wrong one fails the instance, naming it") {
    Config c;
    std::string why;
    REQUIRE(config_of({}, c, why) == XR_SUCCESS);
    CHECK(c.hz == 90);
    CHECK(c.profile == Profile::kTouch);
    CHECK(c.fov[0] == -50);

    REQUIRE(config_of({{"FAKE_XR_HZ", "72"}, {"FAKE_XR_FOV", "-52,48,45,-55"}, {"FAKE_XR_CANT", "10"}, {"FAKE_XR_EYE", "1832x1920"},
                       {"FAKE_XR_STOP", "5-8,20-21.5"}, {"FAKE_XR_RECENTER", "3,4"}, {"FAKE_XR_FOV_FIXED", "warn"},
                       {"FAKE_XR_PROFILE", "simple"}, {"FAKE_XR_STAGE", "1"}, {"FAKE_XR_FAIL_ACQUIRE", "2000"}},
                      c, why) == XR_SUCCESS);
    CHECK(c.hz == 72);
    CHECK(c.fov[0] == -52);
    CHECK(c.fov[1] == 48);
    CHECK(c.fov[2] == 45);
    CHECK(c.fov[3] == -55);
    CHECK_MESSAGE(c.cant[1] == 10, "one cant value: both eyes");
    CHECK(c.eye_w == 1832);
    CHECK(c.eye_h == 1920);
    CHECK(c.stops == std::vector<double>{5, 20});
    CHECK(c.starts == std::vector<double>{8, 21.5});
    CHECK(c.recenters == std::vector<double>{3, 4});
    CHECK(c.fov_fixed == 2);
    CHECK(c.profile == Profile::kSimple);
    CHECK(c.stage);
    CHECK(c.fail_acquire == 2000);

    // (each refused, naming the switch: a test that set one wrong runs with no headset, said, never with another value)
    const std::pair<const char*, const char*> bad[] = {
        {"FAKE_XR_HZ", "fast"},          {"FAKE_XR_HZ", "5"},           {"FAKE_XR_HZ", "90hz"},        {"FAKE_XR_FOV", "50,50,50,50"},
        {"FAKE_XR_FOV", "-50,50,50"},    {"FAKE_XR_CANT", "1,2,3"},     {"FAKE_XR_EYE", "1832"},       {"FAKE_XR_EYE", "10x10"},
        {"FAKE_XR_STAGE", "yes"},        {"FAKE_XR_STOP", "8-5"},       {"FAKE_XR_STOP", "5-8,7-9"},   {"FAKE_XR_RECENTER", "4,3"},
        {"FAKE_XR_FAIL_WAIT", "2.5"},    {"FAKE_XR_PROFILE", "index"},  {"FAKE_XR_PRESS", "2:Z"},      {"FAKE_XR_PRESS", "RA"},
        {"FAKE_XR_FOV_FIXED", "maybe"},  {"FAKE_XR_STALL_MS", "0"},     {"FAKE_XR_DUMP_N", "0"},       {"FAKE_XR_TOUCH", "1"},
        {"FAKE_XR_EYE", "+640x640"},     {"FAKE_XR_EYE", " 640x640"},   {"FAKE_XR_EYE", "640x 640"},   {"FAKE_XR_EYE", "640X640"},
    };
    for (const auto& [name, value] : bad) {
        CAPTURE(name);
        CAPTURE(value);
        CHECK(config_of({{name, value}}, c, why) == XR_ERROR_INITIALIZATION_FAILED);
        CHECK(why.find(name) == 0);
    }
    // (and the instance is refused with it)
    Switches s({{"FAKE_XR_HZ", "fast"}});
    const XrInstanceCreateInfo ci = create_info(true);
    XrInstance i = XR_NULL_HANDLE;
    CHECK(x_CreateInstance(&ci, &i) == XR_ERROR_INITIALIZATION_FAILED);
}

// FAKE_XR_PRESS's form, as HOS_INPUT_SCRIPT's: each press read, held on the hand it names for its time from the press
// clock's start, and let go after
TEST_CASE("FAKE_XR_PRESS: each press held on its hand for its time, then let go") {
    std::vector<Press> p;
    std::string why;
    REQUIRE(read_presses("2:RA,5.5:LUP/1500,9:LTRIGGER+RGRIP+LX", p, why));
    REQUIRE(p.size() == 3);
    CHECK(p[0].at == 2);
    CHECK_MESSAGE(p[0].ms == 200, "held 200 ms when /<ms> does not say");
    CHECK(p[0].bits[0] == 0);
    CHECK_MESSAGE(p[0].bits[1] == kLower, "RA: the right hand's lower button");
    CHECK(p[1].at == 5.5);
    CHECK(p[1].ms == 1500);
    CHECK_MESSAGE(p[1].bits[0] == kUp, "LUP: the left stick up");
    CHECK_MESSAGE(p[2].bits[0] == (kTrigger | kLower), "LTRIGGER+LX on the left hand");
    CHECK_MESSAGE(p[2].bits[1] == kGrip, "RGRIP on the right");
    CHECK_FALSE(read_presses("2:A", p, why));
    CHECK_FALSE(read_presses("x:RA", p, why));
    CHECK_FALSE(read_presses("2:RA/", p, why));

    // (a press holds its hand's input for its time, from FAKE_XR_PRESS's start, and lets it go)
    Switches s({{"FAKE_XR_PRESS", "1:RA+RTRIGGER+LUP/500"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const int64_t t0 = now_ns();
    ss.presses_from = t0;
    const Config& c = inst->cfg;
    const auto at = [&](int h, double secs) { return hand_at(ss, c, h, t0 + (int64_t)(secs * 1e9)); };
    CHECK(at(1, 0.9).buttons == 0);
    CHECK(at(1, 1.1).buttons == kLower);
    CHECK(at(1, 1.1).trigger == 1);
    CHECK(at(0, 1.1).stick[1] == 1);
    CHECK(at(0, 1.1).buttons == 0);
    CHECK(at(1, 1.6).buttons == 0);
    CHECK(at(0, 1.6).stick[1] == 0);
}

// The input file: a hand moves evenly between two keyframes (its velocity told), rests before its first keyframe's time,
// takes the earlier line's buttons; its presses and dump lines are read; a line it cannot read is left out; the same file
// is read once
TEST_CASE("the input file: a hand moves between its keyframes, rests before its first, presses and dumps read, read once") {
    TempDir dir;
    const std::string file = (dir.path / "input.txt").string();
    Switches s({{"FAKE_XR_INPUT", file.c_str()}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const Config& c = inst->cfg;
    {
        FILE* w = fopen(file.c_str(), "w");
        fputs("# a hand raised over a second, A held, a dump\n"
              "0 R 0.2 -0.4 -0.3 0 0 0 1 0 0 0 0 1\n"
              "1 R 0.2 0.0 -0.3 0 0 0 1 0.5 0 0 0 1\n"
              "press 0:LMENU/300\n"
              "5 L -0.2 0.3 -0.3 0 0 0 1 0 0 0 0 2\n"
              "dump\n"
              "2 X nonsense\n",
              w);
        fclose(w);
    }
    read_input(ss, c);
    CHECK(ss.input.keys[1].size() == 2);
    CHECK(ss.input.keys[0].size() == 1);
    CHECK(ss.input.presses.size() == 1);
    CHECK(ss.input.dumps_asked == 1);
    const Hand mid = hand_at(ss, c, 1, ss.input.read_at + 500000000);
    CHECK(mid.pose.position.y == doctest::Approx(-0.2f));
    CHECK(mid.moving);
    CHECK(mid.lin.y == doctest::Approx(0.4f));
    CHECK(mid.buttons == kLower);
    CHECK(mid.trigger == 0);   // (values step at each line: the earlier line's)
    CHECK_MESSAGE(hand_at(ss, c, 0, ss.input.read_at + 100000000).buttons == kMenu, "the left hand at 0.1 s: the press's menu, and not its own keyframe's Y yet (at 5 s)");
    CHECK_MESSAGE(hand_at(ss, c, 0, ss.input.read_at + 100000000).pose.position.y == doctest::Approx(-0.45f), "it rests before its first keyframe");
    CHECK_MESSAGE(hand_at(ss, c, 0, ss.input.read_at + 5100000000).buttons == kUpper, "from 5 s its keyframe's Y");
    CHECK(hand_at(ss, c, 0, ss.input.read_at + 400000000).buttons == 0);
    // (read once: the same file is not read again)
    ss.input.dumps_asked = 0;
    read_input(ss, c);
    CHECK(ss.input.dumps_asked == 0);
}

// The pose maths every location uses: composing with the inverse gives the pose back, yaw turns -z ahead to the left,
// and the eyes are 63 mm apart with the right eye's FOV the left's mirror image
TEST_CASE("poses: a pose and its inverse undo each other, a quarter turn left faces -x, the eyes 63 mm apart and mirrored") {
    const XrPosef a{yaw_pitch(0.7, -0.3), {1, 2, 3}};
    const XrPosef b{yaw_pitch(-1.2, 0.4), {-0.5, 0.25, 4}};
    const XrPosef ab = compose(inverse(a), compose(a, b));
    CHECK(ab.position.x == doctest::Approx(b.position.x).epsilon(1e-5));
    CHECK(ab.position.z == doctest::Approx(b.position.z).epsilon(1e-5));
    CHECK(std::fabs(ab.orientation.w * b.orientation.w + ab.orientation.y * b.orientation.y + ab.orientation.x * b.orientation.x +
                    ab.orientation.z * b.orientation.z) == doctest::Approx(1).epsilon(1e-5));
    CHECK(unit(yaw_pitch(2, 1)));
    // (a quarter turn left: -z ahead becomes -x)
    const XrVector3f ahead = rotate(yaw_pitch(M_PI / 2, 0), {0, 0, -1});
    CHECK(ahead.x == doctest::Approx(-1));
    CHECK(ahead.z == doctest::Approx(0).epsilon(1e-6));

    Config c;
    std::string why;
    REQUIRE(config_of({{"FAKE_XR_FOV", "-52,48,45,-55"}}, c, why) == XR_SUCCESS);
    XrFovf f[2];
    eye_fovs(c, f);
    CHECK(f[1].angleLeft == doctest::Approx(-48 * kDeg));   // (the right eye the left's mirror image)
    CHECK(f[1].angleRight == doctest::Approx(52 * kDeg));
    const XrPosef l = eye_in_head(c, 0), r = eye_in_head(c, 1);
    CHECK(r.position.x - l.position.x == doctest::Approx(0.063f));
}

// The instance's calls: only the three OpenXR allows before an instance, one instance at a time, the Vulkan extension's
// calls only with it on, every call main's headset asks for handed out (read from main's sources), the system's views
TEST_CASE("the instance: made with OpenXR's rules, hands out every call main makes, refuses what OpenXR refuses") {
    Switches s;
    XrInstance i = XR_NULL_HANDLE;
    PFN_xrVoidFunction fn = nullptr;
    // (before an instance: the three calls OpenXR lets an app ask for, no other)
    CHECK(x_GetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance", &fn) == XR_SUCCESS);
    CHECK(x_GetInstanceProcAddr(XR_NULL_HANDLE, "xrEnumerateInstanceExtensionProperties", &fn) == XR_SUCCESS);
    CHECK(x_GetInstanceProcAddr(XR_NULL_HANDLE, "xrGetSystem", &fn) == XR_ERROR_HANDLE_INVALID);
    uint32_t n = 0;
    CHECK(x_EnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr) == XR_SUCCESS);
    CHECK(n == 1);

    XrInstanceCreateInfo ci = create_info(false);
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(2, 0, 0);
    CHECK(x_CreateInstance(&ci, &i) == XR_ERROR_API_VERSION_UNSUPPORTED);
    ci = create_info(false);
    const char* other[] = {"XR_EXT_hand_tracking"};
    ci.enabledExtensionCount = 1, ci.enabledExtensionNames = other;
    CHECK(x_CreateInstance(&ci, &i) == XR_ERROR_EXTENSION_NOT_PRESENT);
    {
        Fake f(false);   // (without XR_KHR_vulkan_enable: its calls are not handed out)
        CHECK(x_GetInstanceProcAddr(f.instance, "xrGetVulkanGraphicsDeviceKHR", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED);
        CHECK(x_GetInstanceProcAddr(f.instance, "xrNotAFunction", &fn) == XR_ERROR_FUNCTION_UNSUPPORTED);
        const XrInstanceCreateInfo again = create_info(true);
        CHECK(x_CreateInstance(&again, &i) == XR_ERROR_LIMIT_REACHED);
    }
    Fake f;
    CHECK(x_GetInstanceProcAddr(f.instance, "xrGetVulkanGraphicsDeviceKHR", &fn) == XR_SUCCESS);
    // (every call main's headset asks for is handed out: read from its sources, vk_headset.cpp's XR_CALLS and
    // vk_headset_controls.cpp's XR_CONTROL_CALLS, so a call main adds is checked here too)
    std::set<std::string> mains;
    for (const char* file : {"gpu/vk/vk_headset.cpp", "gpu/vk/vk_headset_controls.cpp"}) {
        const std::string text = read_repo_file(file);
        static const std::regex call(R"(X\((xr\w+)\))");
        for (std::sregex_iterator it(text.begin(), text.end(), call), end; it != end; ++it) mains.insert((*it)[1]);
    }
    CHECK_MESSAGE(mains.size() >= 40, "main's calls read from its sources: ", mains.size());
    for (const std::string& name : mains) {
        CAPTURE(name);
        CHECK_MESSAGE(x_GetInstanceProcAddr(f.instance, name.c_str(), &fn) == XR_SUCCESS, "a call main's headset makes is handed out");
    }
    XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
    gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId sys = XR_NULL_SYSTEM_ID;
    CHECK(x_GetSystem(f.instance, &gi, &sys) == XR_SUCCESS);
    gi.formFactor = XR_FORM_FACTOR_HANDHELD_DISPLAY;
    CHECK(x_GetSystem(f.instance, &gi, &sys) == XR_ERROR_FORM_FACTOR_UNSUPPORTED);
    XrViewConfigurationView v[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    CHECK(x_EnumerateViewConfigurationViews(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 1, &n, v) == XR_ERROR_SIZE_INSUFFICIENT);
    CHECK(x_EnumerateViewConfigurationViews(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_MONO, 2, &n, v) ==
          XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED);
    CHECK(x_EnumerateViewConfigurationViews(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, v) == XR_SUCCESS);
    CHECK(v[1].recommendedImageRectWidth == 2064);
    XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
    CHECK(x_GetSystemProperties(f.instance, 7, &sp) == XR_ERROR_SYSTEM_INVALID);
    XrGraphicsRequirementsVulkanKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
    CHECK(x_GetVulkanGraphicsRequirementsKHR(f.instance, kSystem, &req) == XR_SUCCESS);
    // (a session asked of no Vulkan binding is refused before any device is touched)
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.systemId = kSystem;
    XrSession session = XR_NULL_HANDLE;
    CHECK(x_CreateSession(f.instance, &sci, &session) == XR_ERROR_GRAPHICS_DEVICE_INVALID);
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    CHECK(x_PollEvent(f.instance, &ev) == XR_EVENT_UNAVAILABLE);
}

// FAKE_XR_NO_HMD makes xrGetSystem fail as a PC with no headset does; FAKE_XR_ALPHA lists ALPHA_BLEND after OPAQUE
TEST_CASE("FAKE_XR_NO_HMD: no headset; FAKE_XR_ALPHA: alpha blend listed after opaque") {
    {
        Switches s({{"FAKE_XR_NO_HMD", "1"}});
        Fake f;
        XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
        gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId sys;
        CHECK(x_GetSystem(f.instance, &gi, &sys) == XR_ERROR_FORM_FACTOR_UNAVAILABLE);
    }
    {
        Switches s({{"FAKE_XR_ALPHA", "1"}});
        Fake f;
        uint32_t n = 0;
        XrEnvironmentBlendMode m[2];
        CHECK(x_EnumerateEnvironmentBlendModes(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, m) == XR_SUCCESS);
        CHECK(n == 2);
        CHECK(m[1] == XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND);
    }
}

// xrStringToPath takes OpenXR's path form (lower case, digits, - _ ., no empty, . or .. part) and refuses the rest;
// a path reads back as its text
TEST_CASE("paths: well-formed ones taken and kept, malformed ones refused") {
    Switches s;
    Fake f;
    for (const char* good : {"/user/hand/left", "/interaction_profiles/oculus/touch_controller", "/a-b_c.d/0"}) {
        CAPTURE(good);
        CHECK(path_well_formed(good));
    }
    for (const char* bad : {"", "/", "user/hand", "/user/hand/", "/user//hand", "/User/hand", "/user/./hand", "/user/../hand", "/user hand"}) {
        CAPTURE(bad);
        CHECK_FALSE(path_well_formed(bad));
    }
    XrPath p;
    CHECK(x_StringToPath(f.instance, "/user/Hand", &p) == XR_ERROR_PATH_FORMAT_INVALID);
    const XrPath left = f.path("/user/hand/left");
    CHECK(f.path("/user/hand/left") == left);
    char text[64];
    uint32_t n = 0;
    CHECK(x_PathToString(f.instance, left, 4, &n, text) == XR_ERROR_SIZE_INSUFFICIENT);
    CHECK(x_PathToString(f.instance, left, sizeof text, &n, text) == XR_SUCCESS);
    CHECK(std::string(text) == "/user/hand/left");
    CHECK(x_PathToString(f.instance, 9999, sizeof text, &n, text) == XR_ERROR_PATH_INVALID);
}

// The two profiles the fake binds, Touch and the simple controller, have exactly the inputs the OpenXR specification
// lists for them (openxr_profiles.h, written from it), and each of those inputs gives a value a press reaches
TEST_CASE("the profiles it binds have the specification's inputs") {
    for (Profile p : {Profile::kTouch, Profile::kSimple}) {
        const openxr_profiles::Profile* spec = nullptr;
        for (const openxr_profiles::Profile& x : openxr_profiles::kProfiles)
            if (!strcmp(x.path, profile_path(p))) spec = &x;
        REQUIRE(spec);
        for (int h = 0; h < 2; h++) {
            std::set<std::string> theirs, ours;
            for (const char* const* x = spec->hand[h]; *x; x++) theirs.insert(*x);
            if (p == Profile::kSimple) ours.insert(std::begin(kSimple), std::end(kSimple));
            else if (h) ours.insert(std::begin(kTouchRight), std::end(kTouchRight));
            else ours.insert(std::begin(kTouchLeft), std::end(kTouchLeft));
            CAPTURE(spec->path);
            CAPTURE(h);
            CHECK(ours == theirs);
            // (and every input gives a value: a press of the input file or FAKE_XR_PRESS reaches it)
            for (const std::string& part : ours) {
                CAPTURE(part);
                const Kind k = kind_of(part, XR_ACTION_TYPE_FLOAT_INPUT);
                CHECK(k != Kind::kNone);
                if (k == Kind::kPose || k == Kind::kHaptic) continue;
                float v[2];
                CHECK(input_value(Hand{}, p, h, part, k == Kind::kVector ? XR_ACTION_TYPE_VECTOR2F_INPUT : XR_ACTION_TYPE_FLOAT_INPUT, v));
            }
        }
    }
    // (the presses reach the inputs they name: value_of is the value an input gives, NAN when it gives none)
    const auto value_of = [](const Hand& h, Profile p, int hand, const char* part, XrActionType t, int i) {
        float v[2];
        return input_value(h, p, hand, part, t, v) ? v[i] : NAN;
    };
    Hand in;
    in.buttons = kLower | kMenu, in.trigger = 0.75f, in.stick[1] = -1;
    CHECK(value_of(in, Profile::kTouch, 1, "input/a/click", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 1);
    CHECK(value_of(in, Profile::kTouch, 0, "input/x/click", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 1);
    CHECK(value_of(in, Profile::kTouch, 0, "input/y/click", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 0);
    CHECK(value_of(in, Profile::kTouch, 0, "input/menu/click", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 1);
    CHECK(value_of(in, Profile::kTouch, 1, "input/trigger/value", XR_ACTION_TYPE_FLOAT_INPUT, 0) == 0.75f);
    CHECK(value_of(in, Profile::kTouch, 1, "input/trigger", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 1);
    CHECK(value_of(in, Profile::kTouch, 0, "input/thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, 1) == -1);
    CHECK(value_of(in, Profile::kSimple, 1, "input/select/click", XR_ACTION_TYPE_BOOLEAN_INPUT, 0) == 1);
}

namespace {
namespace hc = mkwvk::headset_controls;
/// main's action set and actions (vk_headset_controls.cpp make): their names, types and both hands
struct MainActions {
    XrActionSet set = XR_NULL_HANDLE;
    XrAction actions[hc::kInputs] = {};
    XrPath hands[2] = {};
    explicit MainActions(Fake& f) {
        XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
        strcpy(si.actionSetName, "longshot");
        strcpy(si.localizedActionSetName, "Longshot");
        REQUIRE(x_CreateActionSet(f.instance, &si, &set) == XR_SUCCESS);
        hands[0] = f.path("/user/hand/left"), hands[1] = f.path("/user/hand/right");
        static const XrActionType types[hc::kInputs] = {
            XR_ACTION_TYPE_POSE_INPUT,    XR_ACTION_TYPE_FLOAT_INPUT,   XR_ACTION_TYPE_FLOAT_INPUT,
            XR_ACTION_TYPE_VECTOR2F_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
            XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_VIBRATION_OUTPUT,
            XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
            XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT,
            XR_ACTION_TYPE_BOOLEAN_INPUT, XR_ACTION_TYPE_BOOLEAN_INPUT};
        for (int in = 0; in < hc::kInputs; in++) {
            XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
            strcpy(ci.actionName, hc::kActions[in].name);
            strcpy(ci.localizedActionName, hc::kActions[in].label);
            ci.actionType = types[in], ci.countSubactionPaths = 2, ci.subactionPaths = hands;
            REQUIRE(x_CreateAction(set, &ci, &actions[in]) == XR_SUCCESS);
        }
    }
    /// A profile of headset_controls.h suggested as main suggests it
    XrResult suggest(Fake& f, const hc::Profile& p) {
        std::vector<XrActionSuggestedBinding> list;
        char text[XR_MAX_PATH_LENGTH];
        for (int h = 0; h < 2; h++)
            for (int in = 0; in < hc::kInputs; in++)
                if (hc::input_path(p, h, (hc::Input)in, text, sizeof text)) list.push_back({actions[in], f.path(text)});
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = f.path(p.path);
        sb.countSuggestedBindings = (uint32_t)list.size(), sb.suggestedBindings = list.data();
        return x_SuggestInteractionProfileBindings(f.instance, &sb);
    }
};
}  // namespace

// Every controller profile main suggests that OpenXR has itself is taken, one an extension brings refused; names and
// paths held to OpenXR's form; a binding of the wrong kind taken (it drives nothing), a path the profile lacks refused
TEST_CASE("the actions: main's bindings taken, OpenXR's rules held") {
    Switches s;
    Fake f;
    MainActions m(f);
    // (every profile main suggests that is OpenXR's own is taken; one an extension brings is not, this runtime lists none)
    for (const hc::Profile& p : hc::kProfiles) {
        CAPTURE(p.path);
        CHECK(m.suggest(f, p) == (p.extension ? XR_ERROR_PATH_UNSUPPORTED : XR_SUCCESS));
    }
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(si.actionSetName, "longshot");
    strcpy(si.localizedActionSetName, "Again");
    XrActionSet again;
    CHECK(x_CreateActionSet(f.instance, &si, &again) == XR_ERROR_NAME_DUPLICATED);
    strcpy(si.actionSetName, "Not Lower");
    CHECK(x_CreateActionSet(f.instance, &si, &again) == XR_ERROR_PATH_FORMAT_INVALID);
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(ci.actionName, "trigger");
    strcpy(ci.localizedActionName, "Trigger");
    ci.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
    XrAction a;
    CHECK(x_CreateAction(m.set, &ci, &a) == XR_ERROR_NAME_DUPLICATED);
    const XrPath bad_sub = f.path("/user/hand/middle");
    strcpy(ci.actionName, "other");
    ci.countSubactionPaths = 1, ci.subactionPaths = &bad_sub;
    CHECK(x_CreateAction(m.set, &ci, &a) == XR_ERROR_PATH_UNSUPPORTED);

    const auto one = [&](const char* profile, XrAction action, const char* path) {
        const XrActionSuggestedBinding b{action, f.path(path)};
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        sb.interactionProfile = f.path(profile), sb.countSuggestedBindings = 1, sb.suggestedBindings = &b;
        return x_SuggestInteractionProfileBindings(f.instance, &sb);
    };
    const char* touch = "/interaction_profiles/oculus/touch_controller";
    CHECK(one(touch, m.actions[hc::kLower], "/user/hand/left/input/a/click") == XR_ERROR_PATH_UNSUPPORTED);   // (A is the right hand's)
    // (a binding that cannot drive its action is taken, and drives nothing: OpenXR has a runtime take a valid one it does
    // not use; "the controllers read" shows it reads inactive)
    CHECK(one(touch, m.actions[hc::kStick], "/user/hand/left/input/trigger/value") == XR_SUCCESS);   // (a stick from a pull)
    CHECK(one(touch, m.actions[hc::kAim], "/user/hand/left/input/x/click") == XR_SUCCESS);   // (a pose from a button)
    CHECK(one(touch, m.actions[hc::kHaptic], "/user/hand/left/input/x/click") == XR_SUCCESS);
    CHECK(one(touch, m.actions[hc::kAim], "/user/hand/left/input/aim") == XR_SUCCESS);   // (an identifier alone: its pose)
    // (the gamepad's own paths: its sticks and its triggers' haptics)
    const char* xbox = "/interaction_profiles/microsoft/xbox_controller";
    CHECK(one(xbox, m.actions[hc::kStick], "/user/gamepad/input/thumbstick_left") == XR_SUCCESS);
    CHECK(one(xbox, m.actions[hc::kHaptic], "/user/gamepad/output/haptic_left_trigger") == XR_SUCCESS);
    CHECK(one("/interaction_profiles/acme/wand", m.actions[hc::kLower], "/user/hand/left/input/select/click") == XR_ERROR_PATH_UNSUPPORTED);
    CHECK(one(touch, m.actions[hc::kTrigger], "/user/hand/left/input/trigger") == XR_SUCCESS);   // (an identifier alone: its value)
}

// Main's actions attached and synced: nothing while not focused, then Touch bound (its event), the right A and trigger and
// the left stick up from FAKE_XR_PRESS read as pressed, the aim located where the hand rests, vibration counted
TEST_CASE("the controllers read: main's actions after a sync, Touch bound, the presses in them") {
    Switches s({{"FAKE_XR_PRESS", "0:RA+RTRIGGER+LUP/60000"}});
    Fake f;
    MainActions m(f);
    REQUIRE(m.suggest(f, hc::kProfiles[0]) == XR_SUCCESS);   // (Touch: the fake's controller)
    Session& ss = f.session(XR_SESSION_STATE_READY);
    XrInteractionProfileState ps{XR_TYPE_INTERACTION_PROFILE_STATE};
    CHECK(x_GetCurrentInteractionProfile(ss.handle, m.hands[0], &ps) == XR_ERROR_ACTIONSET_NOT_ATTACHED);
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &m.set;
    REQUIRE(x_AttachSessionActionSets(ss.handle, &at) == XR_SUCCESS);
    CHECK(x_AttachSessionActionSets(ss.handle, &at) == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED);
    CHECK(m.suggest(f, hc::kProfiles[0]) == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED);
    XrAction late;
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(ci.actionName, "late");
    strcpy(ci.localizedActionName, "Late");
    ci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    CHECK(x_CreateAction(m.set, &ci, &late) == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED);

    XrSpace aim = XR_NULL_HANDLE, room = XR_NULL_HANDLE;
    XrActionSpaceCreateInfo ai{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    ai.action = m.actions[hc::kAim], ai.subactionPath = m.hands[1], ai.poseInActionSpace.orientation.w = 1;
    REQUIRE(x_CreateActionSpace(ss.handle, &ai, &aim) == XR_SUCCESS);
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL, rs.poseInReferenceSpace.orientation.w = 1;
    REQUIRE(x_CreateReferenceSpace(ss.handle, &rs, &room) == XR_SUCCESS);
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    XrSpace stage;
    CHECK(x_CreateReferenceSpace(ss.handle, &rs, &stage) == XR_ERROR_REFERENCE_SPACE_UNSUPPORTED);   // (FAKE_XR_STAGE off)

    const XrActiveActionSet active{m.set, XR_NULL_PATH};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
    sy.countActiveActionSets = 1, sy.activeActionSets = &active;
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
    // (not focused: the sync says so and every action reads inactive)
    CHECK(x_SyncActions(ss.handle, &sy) == XR_SESSION_NOT_FOCUSED);
    gi.action = m.actions[hc::kLower], gi.subactionPath = m.hands[1];
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK_FALSE(b.isActive);

    ss.state = ss.seen = XR_SESSION_STATE_FOCUSED;
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    CHECK(ss.profile == f.path("/interaction_profiles/oculus/touch_controller"));
    CHECK(x_GetCurrentInteractionProfile(ss.handle, m.hands[1], &ps) == XR_SUCCESS);
    CHECK(ps.interactionProfile == ss.profile);
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    CHECK(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
    CHECK(ev.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED);

    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK(b.isActive);
    CHECK(b.currentState);   // (RA: the right lower, main's A)
    gi.subactionPath = m.hands[0];
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK_FALSE(b.currentState);   // (X: not pressed)
    gi.subactionPath = XR_NULL_PATH;   // (either hand: pressed)
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK(b.currentState);
    XrActionStateFloat fl{XR_TYPE_ACTION_STATE_FLOAT};
    gi.action = m.actions[hc::kTrigger], gi.subactionPath = m.hands[1];
    CHECK(x_GetActionStateFloat(ss.handle, &gi, &fl) == XR_SUCCESS);
    CHECK(fl.currentState == 1);
    XrActionStateVector2f st{XR_TYPE_ACTION_STATE_VECTOR2F};
    gi.action = m.actions[hc::kStick], gi.subactionPath = m.hands[0];
    CHECK(x_GetActionStateVector2f(ss.handle, &gi, &st) == XR_SUCCESS);
    CHECK(st.currentState.y == 1);
    // (OpenXR's own refusals: the wrong type, a subaction path the action lacks)
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_ERROR_ACTION_TYPE_MISMATCH);
    gi.subactionPath = f.path("/user/head");
    CHECK(x_GetActionStateVector2f(ss.handle, &gi, &st) == XR_ERROR_PATH_UNSUPPORTED);
    // (a change is told once: the next sync with the same input is no change)
    gi.action = m.actions[hc::kLower], gi.subactionPath = m.hands[1];
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK_FALSE(b.changedSinceLastSync);

    // (the aim: located, tracked, where the right hand rests)
    XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
    REQUIRE(x_LocateSpace(aim, room, now_ns(), &l) == XR_SUCCESS);
    CHECK(hc::aim_usable(l.locationFlags));
    CHECK(l.pose.position.x == doctest::Approx(0.2f));
    CHECK(x_LocateSpace(aim, room, 0, &l) == XR_ERROR_TIME_INVALID);

    // (the vibration: each pulse counted on its hand; a stop taken)
    XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = m.actions[hc::kHaptic], hi.subactionPath = m.hands[0];
    XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION};
    v.amplitude = 0.5f, v.duration = 80000000, v.frequency = XR_FREQUENCY_UNSPECIFIED;
    CHECK(x_ApplyHapticFeedback(ss.handle, &hi, (const XrHapticBaseHeader*)&v) == XR_SUCCESS);
    CHECK(ss.haptics[0] == 1);
    CHECK(x_StopHapticFeedback(ss.handle, &hi) == XR_SUCCESS);
    hi.action = m.actions[hc::kLower];
    CHECK(x_ApplyHapticFeedback(ss.handle, &hi, (const XrHapticBaseHeader*)&v) == XR_ERROR_ACTION_TYPE_MISMATCH);

    // (after the attach: a suggestion for an action of another set, not attached, is taken, as OpenXR says; one for an
    // attached set's action refused; and the session goes on reading the bindings it had at its attach)
    XrActionSet later;
    XrActionSetCreateInfo lsi{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(lsi.actionSetName, "later"), strcpy(lsi.localizedActionSetName, "Later");
    REQUIRE(x_CreateActionSet(f.instance, &lsi, &later) == XR_SUCCESS);
    XrAction later_a;
    XrActionCreateInfo lci{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(lci.actionName, "later_a"), strcpy(lci.localizedActionName, "Later A"), lci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
    REQUIRE(x_CreateAction(later, &lci, &later_a) == XR_SUCCESS);
    const XrActionSuggestedBinding lb{later_a, f.path("/user/hand/right/input/a/click")};
    XrInteractionProfileSuggestedBinding lsb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    lsb.interactionProfile = f.path("/interaction_profiles/oculus/touch_controller"), lsb.countSuggestedBindings = 1, lsb.suggestedBindings = &lb;
    CHECK_MESSAGE(x_SuggestInteractionProfileBindings(f.instance, &lsb) == XR_SUCCESS, "a suggestion for a set not attached is taken");
    CHECK_MESSAGE(m.suggest(f, hc::kProfiles[0]) == XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "one for an attached set's actions is refused");
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    gi.action = m.actions[hc::kLower], gi.subactionPath = m.hands[1];
    CHECK(x_GetActionStateBoolean(ss.handle, &gi, &b) == XR_SUCCESS);
    CHECK_MESSAGE(b.currentState, "the session still reads A by the bindings it had at its attach");
}

// The session's life as the app sees it: begun only once it polled READY; SYNCHRONIZED, VISIBLE, FOCUSED after the first
// frame waited for; an exit asked goes down to STOPPING, ended then, IDLE and EXITING; lost after LOSS_PENDING
TEST_CASE("the session's states: begun at READY, ended at STOPPING, lost") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    ss.running = false;
    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    {
        std::lock_guard lk(mu);
        queue_state(ss, XR_SESSION_STATE_READY);
    }
    CHECK(x_BeginSession(ss.handle, &bi) == XR_ERROR_SESSION_NOT_READY);   // (READY queued, not polled yet)
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
    CHECK(((XrEventDataSessionStateChanged*)&ev)->state == XR_SESSION_STATE_READY);
    REQUIRE(x_BeginSession(ss.handle, &bi) == XR_SUCCESS);
    CHECK(x_BeginSession(ss.handle, &bi) == XR_ERROR_SESSION_RUNNING);
    // (the first frame waited for: SYNCHRONIZED, VISIBLE, FOCUSED, in order)
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    CHECK_FALSE(fs.shouldRender);   // (READY when it was asked)
    for (XrSessionState want : {XR_SESSION_STATE_SYNCHRONIZED, XR_SESSION_STATE_VISIBLE, XR_SESSION_STATE_FOCUSED}) {
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
        REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
        CHECK(((XrEventDataSessionStateChanged*)&ev)->state == want);
    }
    CHECK(x_EndSession(ss.handle) == XR_ERROR_SESSION_NOT_STOPPING);
    CHECK(x_RequestExitSession(ss.handle) == XR_SUCCESS);
    for (XrSessionState want : {XR_SESSION_STATE_VISIBLE, XR_SESSION_STATE_SYNCHRONIZED, XR_SESSION_STATE_STOPPING}) {
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
        REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
        CHECK(((XrEventDataSessionStateChanged*)&ev)->state == want);
    }
    CHECK(x_EndSession(ss.handle) == XR_SUCCESS);
    for (XrSessionState want : {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_EXITING}) {
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
        REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
        CHECK(((XrEventDataSessionStateChanged*)&ev)->state == want);
    }
    CHECK(x_WaitFrame(ss.handle, nullptr, &fs) == XR_ERROR_SESSION_NOT_RUNNING);
    // (lost: once the app has LOSS_PENDING, its calls are told the session is lost)
    {
        std::lock_guard lk(mu);
        queue_state(ss, XR_SESSION_STATE_LOSS_PENDING);
    }
    ev = {XR_TYPE_EVENT_DATA_BUFFER};
    REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
    CHECK(x_BeginSession(ss.handle, &bi) == XR_ERROR_SESSION_LOST);
}

// FAKE_XR_STOP: the session goes down to STOPPING, and once the app ends it, READY again at the second time;
// FAKE_XR_RECENTER: a change-pending event for LOCAL, from the next frame on
TEST_CASE("FAKE_XR_STOP stops the session and makes it ready again; FAKE_XR_RECENTER tells LOCAL's change") {
    Switches s({{"FAKE_XR_STOP", "0-0.05"}, {"FAKE_XR_RECENTER", "0"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    std::vector<XrSessionState> states;
    bool recentred = false;
    const int64_t before = now_ns();
    for (int i = 0; i < 8 && x_PollEvent(f.instance, &ev) == XR_SUCCESS; i++, ev = {XR_TYPE_EVENT_DATA_BUFFER}) {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) states.push_back(((XrEventDataSessionStateChanged*)&ev)->state);
        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            const auto* e = (const XrEventDataReferenceSpaceChangePending*)&ev;
            CHECK(e->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL);
            CHECK(e->changeTime > before);   // (from the next frame on)
            recentred = true;
        }
    }
    CHECK(recentred);
    CHECK(states == std::vector<XrSessionState>{XR_SESSION_STATE_VISIBLE, XR_SESSION_STATE_SYNCHRONIZED, XR_SESSION_STATE_STOPPING});
    REQUIRE(x_EndSession(ss.handle) == XR_SUCCESS);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    states.clear();
    for (int i = 0; i < 4 && x_PollEvent(f.instance, &ev) == XR_SUCCESS; i++, ev = {XR_TYPE_EVENT_DATA_BUFFER})
        states.push_back(((XrEventDataSessionStateChanged*)&ev)->state);
    CHECK(states == std::vector<XrSessionState>{XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY});
}

// The frame loop's order (begin after wait, end after begin, a second wait waiting for the frame before to be begun,
// displayTime a time) and a frame's layers held to OpenXR's rules (a released image, a rect inside, a unit pose, a space,
// a listed blend mode, two views at the located FOV when it is fixed, 16 layers at most)
TEST_CASE("the frame loop's order, and a frame's layers") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    CHECK(x_BeginFrame(ss.handle, nullptr) == XR_ERROR_CALL_ORDER_INVALID);   // (no wait before it)
    CHECK(x_EndFrame(ss.handle, &ei) == XR_ERROR_CALL_ORDER_INVALID);         // (no begin)
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    CHECK(fs.shouldRender);
    {   // (a second wait before the first one's frame is begun waits for it, as OpenXR says: another thread begins it)
        bool parked = false;
        int64_t begun_at = 0;
        std::thread begins([&] {
            parked = until_parked();   // (begun only once the wait is under way)
            begun_at = now_ns();
            x_BeginFrame(ss.handle, nullptr);
        });
        const XrResult r = x_WaitFrame(ss.handle, nullptr, &fs);
        const int64_t returned_at = now_ns();
        begins.join();
        CHECK_MESSAGE(parked, "expected the second xrWaitFrame to wait until the other thread began the frame");
        CHECK_MESSAGE(returned_at >= begun_at, "expected it to return only once the frame before was begun, saw it ",
                      (begun_at - returned_at) * 1e-6, " ms before");
        CHECK_MESSAGE(r == XR_SUCCESS, "a second xrWaitFrame returns once the frame before is begun");
    }
    CHECK_MESSAGE(x_BeginFrame(ss.handle, nullptr) == XR_FRAME_DISCARDED, "a begin with the frame before begun and not ended discards it");
    ei.displayTime = 0;
    CHECK_MESSAGE(x_EndFrame(ss.handle, &ei) == XR_ERROR_TIME_INVALID, "a displayTime of 0 is no time");
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    REQUIRE(x_BeginFrame(ss.handle, nullptr) == XR_SUCCESS);
    ei.displayTime = fs.predictedDisplayTime + fs.predictedDisplayPeriod;
    CHECK_MESSAGE(x_EndFrame(ss.handle, &ei) == XR_SUCCESS, "another displayTime than the predicted one is taken (OpenXR asks, refuses nothing)");
    CHECK_MESSAGE(ss.other_time == 1, "and counted in the totals");
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    REQUIRE(x_BeginFrame(ss.handle, nullptr) == XR_SUCCESS);
    ei.displayTime = fs.predictedDisplayTime;
    CHECK_MESSAGE(x_EndFrame(ss.handle, &ei) == XR_SUCCESS, "a frame with no layer is a frame still");

    // (a frame's layers, as check_frame holds them: a swapchain with no image on the device)
    const XrSwapchain chain = (XrSwapchain)(uintptr_t)0xc4a1;
    const XrSpace room = (XrSpace)(uintptr_t)0x400;
    ss.spaces[room] = Space{};
    Swapchain& c = ss.chains[chain];
    c.w = 64, c.h = 32, c.layers = 1;
    XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.space = room, q.eyeVisibility = XR_EYE_VISIBILITY_BOTH, q.pose = {{0, 0, 0, 1}, {0, 0, -2}}, q.size = {2, 1};
    q.subImage.swapchain = chain, q.subImage.imageRect = {{0, 0}, {64, 32}};
    const XrCompositionLayerBaseHeader* layers[] = {(const XrCompositionLayerBaseHeader*)&q};
    ei.layerCount = 1, ei.layers = layers;
    ss.begun_time = ei.displayTime;
    std::string why;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_LAYER_INVALID);   // (no image released yet)
    c.released = 0;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_SUCCESS);
    q.subImage.imageRect = {{1, 0}, {64, 32}};
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_SWAPCHAIN_RECT_INVALID);
    q.subImage.imageRect = {{0, 0}, {64, 32}};
    q.pose.orientation = {0, 0, 0, 2};
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_POSE_INVALID);
    q.pose.orientation = {0, 0, 0, 1};
    q.subImage.imageArrayIndex = 1;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_VALIDATION_FAILURE);
    q.subImage.imageArrayIndex = 0;
    q.space = (XrSpace)(uintptr_t)0x401;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_HANDLE_INVALID);
    q.space = room;
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_ADDITIVE;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED);
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    // (a projection layer: two views at the located FOV, unless fovMutable lets the app choose)
    XrFovf located[2];
    eye_fovs(inst->cfg, located);
    XrCompositionLayerProjectionView views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    for (int e = 0; e < 2; e++) views[e].pose.orientation.w = 1, views[e].fov = located[e], views[e].subImage = q.subImage;
    XrCompositionLayerProjection p{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    p.space = room, p.viewCount = 2, p.views = views;
    layers[0] = (const XrCompositionLayerBaseHeader*)&p;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_SUCCESS);
    p.viewCount = 1;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_VALIDATION_FAILURE);
    p.viewCount = 2;
    views[1].fov.angleLeft -= 0.1f;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_SUCCESS);   // (fovMutable: counted only)
    Config fixed = inst->cfg;
    fixed.fov_fixed = 1;
    CHECK(check_frame(ss, fixed, &ei, why) == XR_ERROR_VALIDATION_FAILURE);
    ei.layerCount = 17;
    CHECK(check_frame(ss, inst->cfg, &ei, why) == XR_ERROR_LAYER_LIMIT_EXCEEDED);
    ss.spaces.clear(), ss.chains.clear();
}

// An OpenXR loader negotiating interface version 1 gets the runtime's xrGetInstanceProcAddr; one asking only for
// another version is refused
TEST_CASE("the loader's negotiation: version 1 taken and the runtime's xrGetInstanceProcAddr handed back, another refused") {
    NegotiateLoaderInfo info{kLoaderInfo, 1, sizeof(NegotiateLoaderInfo), 1, 1, XR_MAKE_VERSION(1, 0, 0), XR_MAKE_VERSION(1, 1, 0)};
    NegotiateRuntimeRequest req{kRuntimeRequest, 1, sizeof(NegotiateRuntimeRequest), 0, 0, nullptr};
    REQUIRE(xrNegotiateLoaderRuntimeInterface(&info, &req) == XR_SUCCESS);
    CHECK(req.runtimeInterfaceVersion == 1);
    CHECK(req.getInstanceProcAddr == Guard<"xrGetInstanceProcAddr", x_GetInstanceProcAddr>::call);   // (the call, guarded)
    info.minInterfaceVersion = info.maxInterfaceVersion = 2;
    CHECK(xrNegotiateLoaderRuntimeInterface(&info, &req) == XR_ERROR_INITIALIZATION_FAILED);
}

// What a dump of each eye must look like, worked out from the eyes (FOV 50 degrees each way, 63 mm apart) and a screen:
// the room black; each eye's own picture of a projection layer filling it (the left eye's green, the right's blue); a
// red 1 x 1 m quad 2 m straight ahead over it, in the middle of each eye: 0.21 of its width (atan(0.5 / 2) of tan 50) and
// as high, each eye seeing it 2.6 px further toward its other side at 200 px (the 31.5 mm each eye is off centre).
TEST_CASE("a dump: each eye sees its own picture, and the screen 2 m ahead where it should be") {
    Switches s({{"FAKE_XR_TURN", "0"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const Config& c = inst->cfg;
    const XrSpace room = (XrSpace)(uintptr_t)0x400;
    ss.spaces[room] = Space{};   // (LOCAL: the room as the head started)
    const auto solid = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        Pixels p;
        p.w = p.h = 4;
        for (int i = 0; i < 16; i++) p.rgba.insert(p.rgba.end(), {r, g, b, a});
        return p;
    };
    const Pixels green = solid(0, 255, 0, 255), blue = solid(0, 0, 255, 255), red = solid(255, 0, 0, 255), half_red = solid(128, 0, 0, 128);
    const XrSwapchain eyes_chain = (XrSwapchain)(uintptr_t)0xe1, screen_chain = (XrSwapchain)(uintptr_t)0xe2;
    const Pixels* screen = &red;
    const auto pixels = [&](const XrSwapchainSubImage& sub) -> const Pixels* {
        if (sub.swapchain == screen_chain) return screen;
        return sub.imageArrayIndex ? &blue : &green;
    };
    XrFovf fov[2];
    eye_fovs(c, fov);
    XrCompositionLayerProjectionView views[2] = {{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
    for (uint32_t e = 0; e < 2; e++) {
        views[e].pose = eye_in_head(c, (int)e), views[e].fov = fov[e];
        views[e].subImage.swapchain = eyes_chain, views[e].subImage.imageRect = {{0, 0}, {4, 4}}, views[e].subImage.imageArrayIndex = e;
    }
    XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    proj.space = room, proj.viewCount = 2, proj.views = views;
    XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.space = room, q.eyeVisibility = XR_EYE_VISIBILITY_BOTH, q.pose = {{0, 0, 0, 1}, {0, 0, -2}}, q.size = {1, 1};
    q.subImage.swapchain = screen_chain, q.subImage.imageRect = {{0, 0}, {4, 4}};
    const XrCompositionLayerBaseHeader* layers[] = {(const XrCompositionLayerBaseHeader*)&proj, (const XrCompositionLayerBaseHeader*)&q};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = ss.began, ei.layerCount = 2, ei.layers = layers;
    constexpr uint32_t W = 200, H = 200;
    const auto at = [&](const std::vector<uint8_t>& img, uint32_t x, uint32_t y) {
        const uint8_t* p = &img[((size_t)y * W + x) * 3];
        return std::to_string(p[0]) + "," + std::to_string(p[1]) + "," + std::to_string(p[2]);
    };
    std::vector<Drawn> left_drawn, right_drawn;
    const std::vector<uint8_t> left = compose_eye(ss, c, &ei, 0, W, H, pixels, left_drawn);
    const std::vector<uint8_t> right = compose_eye(ss, c, &ei, 1, W, H, pixels, right_drawn);

    CHECK_MESSAGE(at(left, 5, 5) == "0,255,0", "the left eye: its own picture (green) round the screen (red) in the middle");
    CHECK_MESSAGE(at(left, 100, 100) == "255,0,0", "the left eye: its own picture (green) round the screen (red) in the middle");
    CHECK_MESSAGE(at(right, 194, 194) == "0,0,255", "the right eye: its own picture (blue) round the screen (red)");
    CHECK_MESSAGE(at(right, 100, 100) == "255,0,0", "the right eye: its own picture (blue) round the screen (red)");
    CHECK_MESSAGE(left_drawn[0].pixels == W * H, "the projection layer fills each eye: every pixel drawn");
    CHECK_MESSAGE(left_drawn[1].x0 == doctest::Approx(80).epsilon(0.02), "the screen 0.21 of the eye's width and height, in the middle: the left eye's from x 80 to 122, y 79 to 121");
    CHECK_MESSAGE(left_drawn[1].x1 == doctest::Approx(122).epsilon(0.02), "the screen 0.21 of the eye's width and height, in the middle: the left eye's from x 80 to 122, y 79 to 121");
    CHECK_MESSAGE(left_drawn[1].y0 == doctest::Approx(79).epsilon(0.02), "the screen 0.21 of the eye's width and height, in the middle: the left eye's from x 80 to 122, y 79 to 121");
    CHECK_MESSAGE(left_drawn[1].y1 == doctest::Approx(121).epsilon(0.02), "the screen 0.21 of the eye's width and height, in the middle: the left eye's from x 80 to 122, y 79 to 121");
    CHECK_MESSAGE(left_drawn[1].x0 - right_drawn[1].x0 >= 2, "each eye sees it toward its other side: the right eye's 2 to 3 px left of the left eye's");
    CHECK_MESSAGE(left_drawn[1].x0 - right_drawn[1].x0 <= 3, "each eye sees it toward its other side: the right eye's 2 to 3 px left of the left eye's");
    CHECK_MESSAGE(left_drawn[1].y0 == right_drawn[1].y0, "each eye sees it toward its other side: the right eye's 2 to 3 px left of the left eye's");

    // (a half-clear screen, premultiplied, its bytes light as they are (UNORM): half its red over half the picture's green,
    // blended as light and shown as sRGB: 0.5 of each is 188)
    q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    screen = &half_red;
    const std::vector<uint8_t> blended = compose_eye(ss, c, &ei, 0, W, H, pixels, left_drawn);
    CHECK_MESSAGE(at(blended, 100, 100) == "188,187,0",
                  "a half-clear screen, blended in linear light: half its red over half the green, each half 188 as sRGB");

    // (a screen behind the head, turned to face the eye: its front toward the eye, but behind it, so no eye sees it)
    q.layerFlags = 0, q.pose = {{0, 1, 0, 0}, {0, 0, 2}};
    screen = &red;
    const std::vector<uint8_t> behind = compose_eye(ss, c, &ei, 0, W, H, pixels, left_drawn);
    CHECK_MESSAGE(left_drawn[1].pixels == 0, "a screen 2 m behind the head, facing it, is not drawn: the middle stays the picture's green");
    CHECK_MESSAGE(at(behind, 100, 100) == "0,255,0", "a screen 2 m behind the head, facing it, is not drawn: the middle stays the picture's green");
    ss.spaces.clear();
}

// A quad seen from behind is not drawn: OpenXR has the runtime show a quad's front alone (its +z side, toward the eye)
TEST_CASE("a dump: a screen turned away from the head is not drawn") {
    Switches s({{"FAKE_XR_TURN", "0"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSpace room = (XrSpace)(uintptr_t)0x400;
    ss.spaces[room] = Space{};
    Pixels red;
    red.w = red.h = 1, red.rgba = {255, 0, 0, 255};
    XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.space = room, q.eyeVisibility = XR_EYE_VISIBILITY_BOTH, q.size = {1, 1};
    q.pose = {{0, 1, 0, 0}, {0, 0, -2}};   // (2 m ahead, turned half round: its back to the head)
    q.subImage.swapchain = (XrSwapchain)(uintptr_t)0xe2, q.subImage.imageRect = {{0, 0}, {1, 1}};
    const XrCompositionLayerBaseHeader* layers[] = {(const XrCompositionLayerBaseHeader*)&q};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = ss.began, ei.layerCount = 1, ei.layers = layers;
    std::vector<Drawn> drawn;
    compose_eye(ss, inst->cfg, &ei, 0, 64, 64, [&](const XrSwapchainSubImage&) { return &red; }, drawn);
    CHECK_MESSAGE(drawn[0].pixels == 0, "expected no pixel of a screen whose back faces the eye, saw ", drawn[0].pixels);
    q.pose.orientation = {0, 0, 0, 1};
    compose_eye(ss, inst->cfg, &ei, 0, 64, 64, [&](const XrSwapchainSubImage&) { return &red; }, drawn);
    CHECK_MESSAGE(drawn[0].pixels > 0, "and its front, turned back, is drawn");
    ss.spaces.clear();
}

// What a layer shows of its swapchain, and so what a dump reads back, is the image released last, not another one
TEST_CASE("a layer shows its swapchain's image released last") {
    Swapchain c;
    c.images.resize(3);
    for (int i = 0; i < 3; i++) c.images[i].image = (VkImage)(uintptr_t)(0x100 + i);
    c.released = 2;
    CHECK_MESSAGE(shown_image(c) == (VkImage)(uintptr_t)0x102, "expected image 2, the one released last");
    c.released = 1;
    CHECK_MESSAGE(shown_image(c) == (VkImage)(uintptr_t)0x101, "expected image 1 after the next release");
}

// The swapchain's order (OpenXR: acquire, wait, release, the oldest acquired first, no more than it has) and the faults its
// switches make, with no GPU: each refusal comes before the runtime would use the queue
TEST_CASE("swapchain images are acquired, waited for and released in OpenXR's order; FAKE_XR_FAIL_* fail them") {
    Switches s({{"FAKE_XR_FAIL_WAIT", "2"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSwapchain h = (XrSwapchain)(uintptr_t)0xc4a2;
    Swapchain& c = ss.chains[h];
    c.images.resize(3);
    XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    CHECK_MESSAGE(x_WaitSwapchainImage(h, &wi) == XR_ERROR_CALL_ORDER_INVALID, "a wait with no image acquired is refused");
    CHECK_MESSAGE(x_ReleaseSwapchainImage(h, nullptr) == XR_ERROR_CALL_ORDER_INVALID, "a release with no image waited for is refused");
    c.acquired = {0, 1, 2};   // (all three acquired, as three acquires would leave them)
    uint32_t index;
    CHECK_MESSAGE(x_AcquireSwapchainImage(h, nullptr, &index) == XR_ERROR_CALL_ORDER_INVALID, "a fourth acquire of three images is refused");
    CHECK_MESSAGE(x_ReleaseSwapchainImage(h, nullptr) == XR_ERROR_CALL_ORDER_INVALID, "a release before its wait is refused");
    CHECK_MESSAGE(x_WaitSwapchainImage(h, &wi) == XR_SUCCESS, "the oldest acquired image is waited for");
    CHECK_MESSAGE(x_WaitSwapchainImage(h, &wi) == XR_ERROR_CALL_ORDER_INVALID, "a second wait before its release is refused");
    c.acquired.pop_front(), c.waited = false;   // (as its release leaves it: a release itself uses the GPU)
    CHECK_MESSAGE(x_WaitSwapchainImage(h, &wi) == XR_ERROR_RUNTIME_FAILURE, "FAKE_XR_FAIL_WAIT=2: the second wait fails");
    ss.chains.clear();
    Switches fail({{"FAKE_XR_FAIL_ACQUIRE", "1"}});
    inst->cfg.fail_acquire = 1;   // (the instance read its switches already)
    Swapchain& d = ss.chains[h];
    d.images.resize(3);
    CHECK_MESSAGE(x_AcquireSwapchainImage(h, nullptr, &index) == XR_ERROR_RUNTIME_FAILURE, "FAKE_XR_FAIL_ACQUIRE=1: every acquire fails");
    CHECK_MESSAGE(d.acquired.empty(), "and acquires nothing");
    ss.chains.clear();
}

// FAKE_XR_LOST: the session goes to LOSS_PENDING and its calls are then told it is lost; FAKE_XR_NO_RUNTIME_S and
// FAKE_XR_NO_HMD_S: no runtime, or no headset, until that long after the run first asked
TEST_CASE("the session lost, the runtime and the headset late, from the switches") {
    {
        Switches s({{"FAKE_XR_LOST", "0.001"}});
        Fake f;
        Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
        CHECK_MESSAGE(((XrEventDataSessionStateChanged*)&ev)->state == XR_SESSION_STATE_LOSS_PENDING, "FAKE_XR_LOST: LOSS_PENDING");
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        CHECK_MESSAGE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_ERROR_SESSION_LOST, "and the session's calls are told it is lost");
    }
    {
        Switches s({{"FAKE_XR_NO_RUNTIME_S", "1000000"}});
        const XrInstanceCreateInfo ci = create_info(true);
        XrInstance i;
        CHECK_MESSAGE(x_CreateInstance(&ci, &i) == XR_ERROR_RUNTIME_UNAVAILABLE, "FAKE_XR_NO_RUNTIME_S: no runtime yet");
    }
    {
        Switches s({{"FAKE_XR_NO_HMD_S", "1000000"}});
        Fake f;
        XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
        gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        XrSystemId sys;
        CHECK_MESSAGE(x_GetSystem(f.instance, &gi, &sys) == XR_ERROR_FORM_FACTOR_UNAVAILABLE, "FAKE_XR_NO_HMD_S: no headset yet");
    }
}

// The eyes as xrLocateViews gives them in LOCAL, the head still and straight ahead: 31.5 mm each side, straight, at the FOV
// the switches set; and after a recenter LOCAL is where the head was then: the head located there straight ahead
TEST_CASE("the eyes located, and LOCAL moved by a recenter") {
    Switches s({{"FAKE_XR_TURN", "25"}, {"FAKE_XR_RECENTER", "0"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    ss.began = now_ns() - 2000000000;   // (2 s in: the head turned about 25 degrees left, a quarter of its 8 s)
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.poseInReferenceSpace.orientation.w = 1, rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrSpace local, view;
    REQUIRE(x_CreateReferenceSpace(ss.handle, &rs, &local) == XR_SUCCESS);
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    REQUIRE(x_CreateReferenceSpace(ss.handle, &rs, &view) == XR_SUCCESS);
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, li.displayTime = ss.began, li.space = local;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    XrView v[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t n = 0;
    REQUIRE(x_LocateViews(ss.handle, &li, &vs, 2, &n, v) == XR_SUCCESS);
    CHECK_MESSAGE(v[0].pose.position.x == doctest::Approx(-0.0315f), "the left eye 31.5 mm left of the head's middle");
    CHECK_MESSAGE(v[1].pose.position.x == doctest::Approx(0.0315f), "the right eye 31.5 mm right");
    CHECK_MESSAGE(v[0].pose.orientation.w == doctest::Approx(1), "both straight ahead at the start");
    CHECK_MESSAGE(v[0].fov.angleLeft == doctest::Approx(-50 * kDeg), "at the FOV it says: 50 degrees each way");
    li.displayTime = 0;
    CHECK_MESSAGE(x_LocateViews(ss.handle, &li, &vs, 2, &n, v) == XR_ERROR_TIME_INVALID, "a displayTime of 0 is no time");

    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    XrTime change = 0;
    while (x_PollEvent(f.instance, &ev) == XR_SUCCESS) {
        if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) change = ((XrEventDataReferenceSpaceChangePending*)&ev)->changeTime;
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    REQUIRE(change > 0);
    XrSpaceLocation before{XR_TYPE_SPACE_LOCATION}, after{XR_TYPE_SPACE_LOCATION};
    REQUIRE(x_LocateSpace(view, local, change - 1, &before) == XR_SUCCESS);
    REQUIRE(x_LocateSpace(view, local, change, &after) == XR_SUCCESS);
    const double yaw_before = 2 * std::asin(before.pose.orientation.y) / kDeg, yaw_after = 2 * std::asin(after.pose.orientation.y) / kDeg;
    const double expected = 25 * std::sin((double)(change - 1 - ss.began) * 1e-9 * 2 * M_PI / 8);   // (the head's turn then)
    CHECK_MESSAGE(yaw_before == doctest::Approx(expected).epsilon(0.01), "before the recenter the head is turned ", expected,
                  " degrees in LOCAL (as the head turns), saw ", yaw_before);
    CHECK_MESSAGE(std::fabs(yaw_after) < 0.01, "from the recenter on it is straight ahead in it: ", yaw_after);
}

// A binding that cannot drive its action (a two-axis stick from a trigger's pull) is taken and reads inactive; an action
// that was active and is no more tells no change time (OpenXR: 0 for an inactive action)
TEST_CASE("a binding that cannot drive its action drives nothing; an inactive action's lastChangeTime is 0") {
    Switches s({{"FAKE_XR_PRESS", "0:LTRIGGER/60000"}});
    Fake f;
    XrActionSet set;
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(si.actionSetName, "check"), strcpy(si.localizedActionSetName, "Check");
    REQUIRE(x_CreateActionSet(f.instance, &si, &set) == XR_SUCCESS);
    const XrPath left = f.path("/user/hand/left");
    XrAction stick, pull;
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    ci.countSubactionPaths = 1, ci.subactionPaths = &left;
    strcpy(ci.actionName, "stick"), strcpy(ci.localizedActionName, "Stick"), ci.actionType = XR_ACTION_TYPE_VECTOR2F_INPUT;
    REQUIRE(x_CreateAction(set, &ci, &stick) == XR_SUCCESS);
    strcpy(ci.actionName, "pull"), strcpy(ci.localizedActionName, "Pull"), ci.actionType = XR_ACTION_TYPE_FLOAT_INPUT;
    REQUIRE(x_CreateAction(set, &ci, &pull) == XR_SUCCESS);
    const XrActionSuggestedBinding b[] = {{stick, f.path("/user/hand/left/input/trigger/value")}, {pull, f.path("/user/hand/left/input/trigger/value")}};
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = f.path("/interaction_profiles/oculus/touch_controller"), sb.countSuggestedBindings = 2, sb.suggestedBindings = b;
    REQUIRE(x_SuggestInteractionProfileBindings(f.instance, &sb) == XR_SUCCESS);
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &set;
    REQUIRE(x_AttachSessionActionSets(ss.handle, &at) == XR_SUCCESS);
    const XrActiveActionSet active{set, XR_NULL_PATH};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
    sy.countActiveActionSets = 1, sy.activeActionSets = &active;
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = stick, gi.subactionPath = left;
    XrActionStateVector2f v{XR_TYPE_ACTION_STATE_VECTOR2F};
    REQUIRE(x_GetActionStateVector2f(ss.handle, &gi, &v) == XR_SUCCESS);
    CHECK_MESSAGE(!v.isActive, "a stick bound to a trigger's pull reads inactive");
    gi.action = pull;
    XrActionStateFloat fl{XR_TYPE_ACTION_STATE_FLOAT};
    REQUIRE(x_GetActionStateFloat(ss.handle, &gi, &fl) == XR_SUCCESS);
    CHECK_MESSAGE(fl.isActive, "the pull bound to the same input is active");
    CHECK_MESSAGE(fl.currentState == 1, "and reads the trigger pulled all the way");
    CHECK_MESSAGE(fl.lastChangeTime > 0, "and tells when it changed");
    ss.state = XR_SESSION_STATE_VISIBLE;   // (the focus gone: every action inactive)
    CHECK(x_SyncActions(ss.handle, &sy) == XR_SESSION_NOT_FOCUSED);
    REQUIRE(x_GetActionStateFloat(ss.handle, &gi, &fl) == XR_SUCCESS);
    CHECK_MESSAGE(!fl.isActive, "with no focus the action is inactive");
    CHECK_MESSAGE(fl.lastChangeTime == 0, "and tells no change time (OpenXR: 0 for an inactive action)");
}

// A second xrWaitFrame waiting for the frame before to be begun is let go when the session ends meanwhile (another thread
// ends it): it says the session is not running, and never waits for ever on a session that is over
TEST_CASE("a waiting xrWaitFrame is let go when the session ends") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    bool parked = false;
    int64_t ended_at = 0;
    std::thread ends([&] {
        parked = until_parked();   // (ended only once the wait is under way)
        {
            std::lock_guard lk(mu);
            ss.seen = XR_SESSION_STATE_STOPPING;   // (as the app has it once it polled STOPPING)
        }
        ended_at = now_ns();
        x_EndSession(ss.handle);
    });
    const XrResult r = x_WaitFrame(ss.handle, nullptr, &fs);
    const int64_t returned_at = now_ns();
    ends.join();
    const double after_ms = (returned_at - ended_at) * 1e-6;
    CHECK_MESSAGE(parked, "expected the second xrWaitFrame waiting before the session ended");
    CHECK_MESSAGE(r == XR_ERROR_SESSION_NOT_RUNNING, "expected XR_ERROR_SESSION_NOT_RUNNING once the session ended, saw ", (int)r);
    CHECK_MESSAGE(after_ms < 500, "expected it let go at the end, not at its next one-second look, saw it return ", after_ms, " ms after");
}

// An xrWaitFrame waiting on one thread for the frame before to be begun returns as soon as another thread begins it, not
// at its next one-second look
TEST_CASE("a waiting xrWaitFrame returns as soon as another thread begins the frame before") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);   // (its frame not begun yet: the next wait waits)
    std::atomic<int64_t> returned_at{0};
    XrResult waited = XR_ERROR_RUNTIME_FAILURE;
    std::thread frames([&] {
        XrFrameState next{XR_TYPE_FRAME_STATE};
        waited = x_WaitFrame(ss.handle, nullptr, &next);
        returned_at = now_ns();
    });
    const bool parked = until_parked();   // (acted on only once the wait is under way)
    const int64_t begun_at = now_ns();
    const XrResult begun = x_BeginFrame(ss.handle, nullptr);   // (no REQUIRE while the thread runs)
    frames.join();
    CHECK_MESSAGE(begun == XR_SUCCESS, "expected the frame before begun, saw ", (int)begun);
    const double after_ms = (returned_at - begun_at) * 1e-6;
    CHECK_MESSAGE(parked, "expected the second xrWaitFrame waiting until the frame before was begun");
    CHECK_MESSAGE(returned_at >= begun_at, "expected it to return only once the frame before was begun, saw it ",
                  (begun_at - returned_at) * 1e-6, " ms before");
    CHECK_MESSAGE(waited == XR_SUCCESS, "expected it to go on once the frame before was begun, saw ", (int)waited);
    CHECK_MESSAGE(after_ms < 500, "expected it woken at once, not at its next one-second look, saw it return ", after_ms, " ms after");
}

// An xrWaitFrame waiting on one thread for the frame before to be begun is woken when another thread destroys the
// session: it returns at once (XR_ERROR_HANDLE_INVALID: the session went), not at its next one-second look
TEST_CASE("a waiting xrWaitFrame returns as soon as another thread destroys the session") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSession h = ss.handle;
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(x_WaitFrame(h, nullptr, &fs) == XR_SUCCESS);
    std::atomic<int64_t> returned_at{0};
    XrResult waited = XR_SUCCESS;
    std::thread frames([&] {
        XrFrameState next{XR_TYPE_FRAME_STATE};
        waited = x_WaitFrame(h, nullptr, &next);
        returned_at = now_ns();
    });
    const bool parked = until_parked();   // (acted on only once the wait is under way)
    const int64_t destroyed_at = now_ns();
    const XrResult destroyed = x_DestroySession(h);   // (no device: no GPU work to drain)
    frames.join();
    const double after_ms = (returned_at - destroyed_at) * 1e-6;
    CHECK_MESSAGE(destroyed == XR_SUCCESS, "expected the session destroyed, saw ", (int)destroyed);
    CHECK_MESSAGE(parked, "expected the second xrWaitFrame waiting before the session was destroyed");
    CHECK_MESSAGE(waited == XR_ERROR_HANDLE_INVALID, "expected XR_ERROR_HANDLE_INVALID (the session went), saw ", (int)waited);
    CHECK_MESSAGE(after_ms < 500, "expected it woken at once, not at its next one-second look, saw it return ", after_ms, " ms after");
}

// An xrWaitFrame waiting on one thread for the frame before to be begun is woken when a call on another thread throws
// and the instance is lost: it returns XR_ERROR_INSTANCE_LOST at once, not after its next one-second look, and well
// before the app's teardown, so an app that joins its frame thread first never hangs. (Through xrGetInstanceProcAddr, as
// the app calls; the out-of-memory is the main thread's alone)
TEST_CASE("a waiting xrWaitFrame returns XR_ERROR_INSTANCE_LOST at once when another call loses the instance") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    struct Restore {
        ~Restore() { allocations_left = -1; }
    } restore;
    PFN_xrVoidFunction fn = nullptr;
    REQUIRE(x_GetInstanceProcAddr(f.instance, "xrWaitFrame", &fn) == XR_SUCCESS);
    const auto wait_frame = (PFN_xrWaitFrame)fn;
    REQUIRE(x_GetInstanceProcAddr(f.instance, "xrStringToPath", &fn) == XR_SUCCESS);
    const auto string_to_path = (PFN_xrStringToPath)fn;
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(wait_frame(ss.handle, nullptr, &fs) == XR_SUCCESS);   // (its frame never begun: the next wait waits)
    std::atomic<bool> returned{false};
    std::atomic<int64_t> returned_at{0};
    XrResult waited = XR_SUCCESS;
    std::thread frames([&] {
        XrFrameState next{XR_TYPE_FRAME_STATE};
        waited = wait_frame(ss.handle, nullptr, &next);
        returned_at = now_ns(), returned = true;
    });
    const bool parked = until_parked();   // (acted on only once the wait is under way)
    XrPath path = XR_NULL_PATH;
    const int64_t thrown_at = now_ns();
    allocations_left = 0;   // (a new path's text cannot be kept: the call throws, and the guard loses the instance)
    const XrResult threw = string_to_path(f.instance, "/user/hand/never_seen_before", &path);
    allocations_left = -1;
    for (int i = 0; i < 200 && !returned; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));   // (2 s at most)
    const bool returned_in_time = returned;
    if (!returned) x_BeginFrame(ss.handle, nullptr);   // (a wait that missed it let go, so the check ends, failing)
    frames.join();
    const double after_ms = (returned_at - thrown_at) * 1e-6;
    CHECK_MESSAGE(parked, "expected the xrWaitFrame waiting before the other call threw");
    CHECK_MESSAGE(threw == XR_ERROR_RUNTIME_FAILURE, "expected the throwing call's XR_ERROR_RUNTIME_FAILURE, saw ", (int)threw);
    CHECK_MESSAGE(returned_in_time, "expected the waiting xrWaitFrame to return before teardown, saw it still waiting after 2 s");
    CHECK_MESSAGE(waited == XR_ERROR_INSTANCE_LOST, "expected the waiting xrWaitFrame to return XR_ERROR_INSTANCE_LOST, saw ", (int)waited);
    CHECK_MESSAGE(after_ms < 500, "expected it woken at once, not at its next one-second look, saw it return ", after_ms, " ms after");
}

// A compositor blends in light, not in the bytes: an sRGB image's colour is decoded first, and the eye's picture is shown
// encoded again. A half-clear (unpremultiplied, alpha 128) screen of sRGB 188 red (0.50 as light) over the black room is
// 0.50 x 0.50 = 0.25 of light, sRGB 138; the image taken as light (as a UNORM one) would give 164
TEST_CASE("a dump blends a half-clear sRGB screen in linear light") {
    Switches s({{"FAKE_XR_TURN", "0"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSpace room = (XrSpace)(uintptr_t)0x400;
    ss.spaces[room] = Space{};
    Pixels srgb_red;
    srgb_red.w = srgb_red.h = 1, srgb_red.rgba = {188, 0, 0, 128}, srgb_red.srgb = true;
    XrCompositionLayerQuad q{XR_TYPE_COMPOSITION_LAYER_QUAD};
    q.space = room, q.eyeVisibility = XR_EYE_VISIBILITY_BOTH, q.size = {1, 1}, q.pose = {{0, 0, 0, 1}, {0, 0, -2}};
    q.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT | XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
    q.subImage.swapchain = (XrSwapchain)(uintptr_t)0xe2, q.subImage.imageRect = {{0, 0}, {1, 1}};
    const XrCompositionLayerBaseHeader* layers[] = {(const XrCompositionLayerBaseHeader*)&q};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.displayTime = ss.began, ei.layerCount = 1, ei.layers = layers;
    std::vector<Drawn> drawn;
    const std::vector<uint8_t> img = compose_eye(ss, inst->cfg, &ei, 0, 64, 64, [&](const XrSwapchainSubImage&) { return &srgb_red; }, drawn);
    const int red = img[(32 * 64 + 32) * 3];
    CHECK_MESSAGE(std::abs(red - 138) <= 1, "expected the middle 138 red (0.25 of light as sRGB), saw ", red);
    CHECK_MESSAGE(img[(32 * 64 + 32) * 3 + 1] == 0, "and no green, saw ", (int)img[(32 * 64 + 32) * 3 + 1]);
    ss.spaces.clear();
}

// A dump's size stays within a PC's means whatever the switches: FAKE_XR_EYE 16x8192 and FAKE_XR_DUMP_W 8192 would make
// an eye 8192 x 4,194,304 (96 GB as light); the dump keeps the eye's shape at 4 Mpx at most
TEST_CASE("a dump's size is held to 4 Mpx an eye, its shape kept") {
    Config c;
    std::string why;
    REQUIRE(config_of({{"FAKE_XR_EYE", "16x8192"}, {"FAKE_XR_DUMP_W", "8192"}}, c, why) == XR_SUCCESS);
    uint32_t w, h;
    dump_size(c, w, h);
    CHECK_MESSAGE((double)w * h <= 4.0 * 1024 * 1024, "expected 4 Mpx at most, saw ", w, " x ", h);
    CHECK_MESSAGE((double)h / w == doctest::Approx(8192.0 / 16).epsilon(0.02), "the eye's shape kept: ", w, " x ", h);
    REQUIRE(config_of({}, c, why) == XR_SUCCESS);
    dump_size(c, w, h);
    CHECK_MESSAGE((w == 800 && h == 855), "an ordinary dump as FAKE_XR_DUMP_W says: 800 wide at the eye's shape, saw ", w, " x ", h);
}

// What waits for the runtime's own GPU work goes only once that work is done: a buffer or image its pending submit names is
// kept while its fence is not signalled (a slow GPU), and goes once it is, or once the device is lost (the work never runs)
TEST_CASE("resources the runtime's pending GPU work names go only once it is done") {
    static VkResult fence_answer = VK_TIMEOUT;
    struct Restore {   // (the real call back whatever ends the test: a failed REQUIRE too)
        PFN_vkWaitForFences saved = vk.vkWaitForFences;
        ~Restore() { vk.vkWaitForFences = saved; }
    } restore;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return fence_answer; };
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    CHECK_MESSAGE(newest_pending() == -1, "expected no work pending to be found when none is");
    gpu.pending[2] = true, gpu.seq[2] = 7, gpu.pending[5] = true, gpu.seq[5] = 9;   // (5 sent after 2: it ends last)
    CHECK_MESSAGE(newest_pending() == 5, "expected the newest submit found, which ends after every other, saw slot ", newest_pending());
    bool gone = false;
    gpu.after[5].push_back([&] { gone = true; });
    fence_answer = VK_TIMEOUT;
    CHECK_MESSAGE(wait_slot(VK_NULL_HANDLE, 5) == VK_TIMEOUT, "a wait that times out leaves the work the GPU's");
    CHECK_MESSAGE(!gone, "expected it kept after a wait that timed out, saw it gone");
    fence_answer = VK_SUCCESS;
    CHECK_MESSAGE(wait_slot(VK_NULL_HANDLE, 5) == VK_SUCCESS, "once the fence is signalled the work is done");
    CHECK_MESSAGE(gone, "expected it gone once the fence is signalled, saw it kept");
    gone = false;
    gpu.after[2].push_back([&] { gone = true; });   // (slot 2 still pending)
    fence_answer = VK_ERROR_DEVICE_LOST;
    CHECK_MESSAGE(wait_slot(VK_NULL_HANDLE, 2) == VK_SUCCESS, "a device lost: the work never runs, so it is done");
    CHECK_MESSAGE(gone, "expected it gone once the device is lost, saw it kept");
}

// The runtime paces its frames: xrWaitFrame returns at its rate, FAKE_XR_HZ, however fast the app loops. 20 frames at
// 100 Hz take 19 periods at least (the first is at once), whatever else the PC is doing
TEST_CASE("xrWaitFrame paces the frames at FAKE_XR_HZ") {
    Switches s({{"FAKE_XR_HZ", "100"}});
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    ss.period = period_of(inst->cfg);   // (as xrCreateSession sets it from FAKE_XR_HZ)
    CHECK_MESSAGE(ss.period == 10000000, "expected a 10 ms period at FAKE_XR_HZ=100, saw ", ss.period, " ns");
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
    ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    const int64_t start = now_ns();
    for (int i = 0; i < 20; i++) {
        REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
        REQUIRE(x_BeginFrame(ss.handle, nullptr) == XR_SUCCESS);
        ei.displayTime = fs.predictedDisplayTime;
        REQUIRE(x_EndFrame(ss.handle, &ei) == XR_SUCCESS);
    }
    const double ms = (now_ns() - start) * 1e-6;
    CHECK_MESSAGE(ms >= 190, "expected 20 frames at 100 Hz to take 190 ms or more, saw ", ms, " ms");
    CHECK_MESSAGE(fs.predictedDisplayPeriod == 10000000, "the period it tells: 10 ms, saw ", fs.predictedDisplayPeriod);
}

// A second xrWaitFrame waiting for its frame before to be begun is told the session is lost as soon as the app polls
// LOSS_PENDING on another thread, never left waiting: from then on its frame will never be begun
TEST_CASE("a waiting xrWaitFrame is told at once when the session is lost") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    REQUIRE(x_WaitFrame(ss.handle, nullptr, &fs) == XR_SUCCESS);
    bool parked = false;
    int64_t polled_at = 0;
    std::thread events([&] {
        parked = until_parked();   // (lost only once the wait is under way)
        {
            std::lock_guard lk(mu);
            queue_state(ss, XR_SESSION_STATE_LOSS_PENDING);
        }
        polled_at = now_ns();
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        x_PollEvent(f.instance, &ev);
    });
    const XrResult r = x_WaitFrame(ss.handle, nullptr, &fs);
    const int64_t returned_at = now_ns();
    events.join();
    const double after_ms = (returned_at - polled_at) * 1e-6;
    CHECK_MESSAGE(parked, "expected the second xrWaitFrame waiting before the loss was polled");
    CHECK_MESSAGE(r == XR_ERROR_SESSION_LOST, "expected XR_ERROR_SESSION_LOST, saw ", (int)r);
    CHECK_MESSAGE(after_ms < 500, "expected it told as LOSS_PENDING was polled, not at its next one-second look, saw it return ", after_ms,
                  " ms after");
}

// A session's events are its own: those it left unread go with it, and a session made after never reads them as its own
TEST_CASE("a destroyed session's unread events go with it") {
    Switches s;
    Fake f;
    Session& a = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSession first = a.handle;
    {
        std::lock_guard lk(mu);
        queue_state(a, XR_SESSION_STATE_VISIBLE);
        queue_state(a, XR_SESSION_STATE_SYNCHRONIZED);
    }
    REQUIRE(x_DestroySession(first) == XR_SUCCESS);
    Session& b = f.session(XR_SESSION_STATE_IDLE);
    XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
    const XrResult polled = x_PollEvent(f.instance, &ev);
    CHECK_MESSAGE(polled == XR_EVENT_UNAVAILABLE, "expected no event of the first session left (XR_EVENT_UNAVAILABLE), saw ", (int)polled,
                  " with a state ", (int)((XrEventDataSessionStateChanged*)&ev)->state);
    CHECK_MESSAGE(b.seen == XR_SESSION_STATE_IDLE, "and the new session's state is its own");
    {
        std::lock_guard lk(mu);
        queue_state(b, XR_SESSION_STATE_READY);
    }
    REQUIRE(x_PollEvent(f.instance, &ev) == XR_SUCCESS);
    CHECK_MESSAGE(((XrEventDataSessionStateChanged*)&ev)->session == b.handle, "a new session's event names it");
}

// A static swapchain (XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT) has one image, acquired once in its life: a second acquire is
// refused, even after its release
TEST_CASE("a static swapchain's one image is acquired once") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    const XrSwapchain h = (XrSwapchain)(uintptr_t)0xc4a3;
    Swapchain& c = ss.chains[h];
    // (acquired, waited for and released once already: that an acquire sets acquired_once is the device check's to prove,
    // as the first acquire uses the GPU)
    c.images.resize(1), c.fixed = true, c.acquired_once = true;
    uint32_t index;
    const XrResult again = x_AcquireSwapchainImage(h, nullptr, &index);
    CHECK_MESSAGE(again == XR_ERROR_CALL_ORDER_INVALID, "expected a second acquire refused (XR_ERROR_CALL_ORDER_INVALID), saw ", (int)again);
    ss.chains.clear();
}

// Two active action sets binding one input source: the higher priority set's action takes it, the lower's reads inactive
// and lists no bound source (OpenXR's rule), the same with another component of it (the stick against its click); with
// the higher set not synced active, the lower one's takes it again
TEST_CASE("an input bound in two active sets drives the higher priority's action alone") {
    Switches s({{"FAKE_XR_PRESS", "0:RA+RSTICK/60000"}});
    Fake f;
    const XrPath right = f.path("/user/hand/right");
    XrActionSet sets[2];
    XrAction acts[4];   // (low's A, high's A, low's stick click, high's stick)
    for (int i = 0; i < 2; i++) {
        XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
        strcpy(si.actionSetName, i ? "high" : "low"), strcpy(si.localizedActionSetName, i ? "High" : "Low"), si.priority = (uint32_t)i;
        REQUIRE(x_CreateActionSet(f.instance, &si, &sets[i]) == XR_SUCCESS);
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(ci.actionName, "a"), strcpy(ci.localizedActionName, "A"), ci.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT;
        ci.countSubactionPaths = 1, ci.subactionPaths = &right;
        REQUIRE(x_CreateAction(sets[i], &ci, &acts[i]) == XR_SUCCESS);
    }
    for (int i = 0; i < 2; i++) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        strcpy(ci.actionName, i ? "stick" : "click"), strcpy(ci.localizedActionName, i ? "Stick" : "Click");
        ci.actionType = i ? XR_ACTION_TYPE_VECTOR2F_INPUT : XR_ACTION_TYPE_BOOLEAN_INPUT;
        ci.countSubactionPaths = 1, ci.subactionPaths = &right;
        REQUIRE(x_CreateAction(sets[i], &ci, &acts[2 + i]) == XR_SUCCESS);
    }
    const XrActionSuggestedBinding b[] = {{acts[0], f.path("/user/hand/right/input/a/click")}, {acts[1], f.path("/user/hand/right/input/a/click")},
                                          {acts[2], f.path("/user/hand/right/input/thumbstick/click")}, {acts[3], f.path("/user/hand/right/input/thumbstick")}};
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = f.path("/interaction_profiles/oculus/touch_controller"), sb.countSuggestedBindings = 4, sb.suggestedBindings = b;
    REQUIRE(x_SuggestInteractionProfileBindings(f.instance, &sb) == XR_SUCCESS);
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 2, at.actionSets = sets;
    REQUIRE(x_AttachSessionActionSets(ss.handle, &at) == XR_SUCCESS);
    const auto read = [&](int i) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = acts[i], gi.subactionPath = right;
        XrActionStateBoolean st{XR_TYPE_ACTION_STATE_BOOLEAN};
        REQUIRE(x_GetActionStateBoolean(ss.handle, &gi, &st) == XR_SUCCESS);
        return st;
    };
    const XrActiveActionSet both[] = {{sets[0], XR_NULL_PATH}, {sets[1], XR_NULL_PATH}};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
    sy.countActiveActionSets = 2, sy.activeActionSets = both;
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    const XrActionStateBoolean high = read(1), low = read(0);
    CHECK_MESSAGE(high.currentState, "expected the higher priority set's A pressed, saw active ", high.isActive, " pressed ", high.currentState);
    CHECK_MESSAGE(!low.isActive, "expected the lower priority set's inactive (its one input taken), saw active ", low.isActive);
    CHECK_MESSAGE(!read(2).isActive, "expected the lower set's stick click inactive: the higher set's stick is the same source "
                                     "(input/thumbstick), its component another; saw active ", read(2).isActive);
    XrBoundSourcesForActionEnumerateInfo be{XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO};
    be.action = acts[0];
    uint32_t n = 99;
    REQUIRE(x_EnumerateBoundSourcesForAction(ss.handle, &be, 0, &n, nullptr) == XR_SUCCESS);
    CHECK_MESSAGE(n == 0, "the lower set's A lists no bound source while its input is the higher set's, saw ", n);
    sy.countActiveActionSets = 1;   // (the low set alone)
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    const XrActionStateBoolean alone = read(0);
    CHECK_MESSAGE(alone.currentState, "expected the lower set's A pressed with the higher set not active, saw pressed ", alone.currentState);
}

// An action space made with no subaction path follows the hand whose pose the last sync made active: synced for the right
// hand alone, it is the right hand's (0.2 m right), not the left's though the left is bound too
TEST_CASE("an action space with no subaction path follows the active hand") {
    Switches s;
    Fake f;
    const XrPath hands[2] = {f.path("/user/hand/left"), f.path("/user/hand/right")};
    XrActionSet set;
    XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
    strcpy(si.actionSetName, "poses"), strcpy(si.localizedActionSetName, "Poses");
    REQUIRE(x_CreateActionSet(f.instance, &si, &set) == XR_SUCCESS);
    XrAction aim;
    XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(ci.actionName, "aim"), strcpy(ci.localizedActionName, "Aim"), ci.actionType = XR_ACTION_TYPE_POSE_INPUT;
    ci.countSubactionPaths = 2, ci.subactionPaths = hands;
    REQUIRE(x_CreateAction(set, &ci, &aim) == XR_SUCCESS);
    const XrActionSuggestedBinding b[] = {{aim, f.path("/user/hand/left/input/aim/pose")}, {aim, f.path("/user/hand/right/input/aim/pose")}};
    XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = f.path("/interaction_profiles/oculus/touch_controller"), sb.countSuggestedBindings = 2, sb.suggestedBindings = b;
    REQUIRE(x_SuggestInteractionProfileBindings(f.instance, &sb) == XR_SUCCESS);
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &set;
    REQUIRE(x_AttachSessionActionSets(ss.handle, &at) == XR_SUCCESS);
    XrSpace either, room;
    XrActionSpaceCreateInfo ai{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    ai.action = aim, ai.subactionPath = XR_NULL_PATH, ai.poseInActionSpace.orientation.w = 1;
    REQUIRE(x_CreateActionSpace(ss.handle, &ai, &either) == XR_SUCCESS);
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL, rs.poseInReferenceSpace.orientation.w = 1;
    REQUIRE(x_CreateReferenceSpace(ss.handle, &rs, &room) == XR_SUCCESS);
    const XrActiveActionSet right_only{set, hands[1]};
    XrActionsSyncInfo sy{XR_TYPE_ACTIONS_SYNC_INFO};
    sy.countActiveActionSets = 1, sy.activeActionSets = &right_only;
    REQUIRE(x_SyncActions(ss.handle, &sy) == XR_SUCCESS);
    XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
    REQUIRE(x_LocateSpace(either, room, now_ns(), &l) == XR_SUCCESS);
    CHECK_MESSAGE(l.locationFlags != 0, "expected it located (the right hand active), saw flags ", l.locationFlags);
    CHECK_MESSAGE(l.pose.position.x == doctest::Approx(0.2f), "expected the right hand's place, 0.2 m right, saw x ", l.pose.position.x);
}

// A dump reads an _SRGB swapchain's bytes as sRGB (decoded to light before it blends) and a _UNORM one's as light
TEST_CASE("an _SRGB swapchain is read as sRGB, a _UNORM one as light") {
    for (VkFormat f : {VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_B8G8R8A8_SRGB}) CHECK_MESSAGE(srgb_format(f), "expected sRGB: format ", (int)f);
    for (VkFormat f : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM}) CHECK_MESSAGE(!srgb_format(f), "expected light: format ", (int)f);
}

// xrDestroySwapchain keeps its images while the runtime's work on them is still the GPU's (a fence not signalled in its 5 s
// wait), and lets them go once that work is done: never an image destroyed under a pending barrier
TEST_CASE("xrDestroySwapchain keeps its images until the runtime's pending work on them is done") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    static VkResult fence_answer;
    static int destroyed;
    struct Restore {   // (the real calls back whatever ends the test: a failed REQUIRE too)
        decltype(std::make_tuple(vk.vkWaitForFences, vk.vkDestroyImage, vk.vkFreeMemory)) saved =
            std::make_tuple(vk.vkWaitForFences, vk.vkDestroyImage, vk.vkFreeMemory);
        ~Restore() { std::tie(vk.vkWaitForFences, vk.vkDestroyImage, vk.vkFreeMemory) = saved; }
    } restore;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return fence_answer; };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    destroyed = 0;
    const XrSwapchain h = (XrSwapchain)(uintptr_t)0xc4a4;
    ss.chains[h].images.resize(3);
    gpu.pending[4] = true, gpu.seq[4] = 1;   // (a barrier on its images still the GPU's)
    fence_answer = VK_TIMEOUT;
    REQUIRE(x_DestroySwapchain(h) == XR_SUCCESS);
    CHECK_MESSAGE(destroyed == 0, "expected no image destroyed while the work is pending, saw ", destroyed);
    fence_answer = VK_SUCCESS;
    REQUIRE(wait_slot(VK_NULL_HANDLE, 4) == VK_SUCCESS);
    CHECK_MESSAGE(destroyed == 3, "expected its 3 images destroyed once the work is done, saw ", destroyed);
    destroyed = 0;   // (no work pending: they go at once)
    ss.chains[h].images.resize(2);
    REQUIRE(x_DestroySwapchain(h) == XR_SUCCESS);
    CHECK_MESSAGE(destroyed == 2, "expected its 2 images destroyed at once with no work pending, saw ", destroyed);
}

// xrDestroySession owns the session's Vulkan objects until its own GPU work is done: a fence that times out once and
// then signals still has every object (its fences, pool, images and what its pending work names) destroyed before the
// call returns, so an app may destroy its device right after
TEST_CASE("xrDestroySession drains the runtime's work, through a fence that first times out, and destroys all it made") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static int waits, fences, pools, images, early;   // (early: destroyed while the fence was not yet signalled)
    struct Restore {   // (the real calls back whatever ends the test)
        decltype(std::make_tuple(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool, vk.vkDestroyImage, vk.vkFreeMemory)) saved =
            std::make_tuple(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool, vk.vkDestroyImage, vk.vkFreeMemory);
        ~Restore() {
            std::tie(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool, vk.vkDestroyImage, vk.vkFreeMemory) = saved;
            forget_ring();
        }
    } restore;
    waits = fences = pools = images = early = 0;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return ++waits == 1 ? VK_TIMEOUT : VK_SUCCESS; };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { fences++, early += waits < 2; };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) { pools++, early += waits < 2; };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { images++, early += waits < 2; };
    vk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9001, gpu.stall = VK_NULL_HANDLE;
    ss.chains[(XrSwapchain)(uintptr_t)0xc4a5].images.resize(2);   // (a swapchain the app never destroyed)
    gpu.pending[3] = true, gpu.seq[3] = 1;                         // (a barrier still the GPU's: its fence times out once)
    gpu.after[3].push_back([] { images++; });                      // (an image a destroyed swapchain left to it)
    REQUIRE(x_DestroySession(ss.handle) == XR_SUCCESS);
    CHECK_MESSAGE(waits >= 2, "expected the fence waited for again after it timed out, saw ", waits, " waits");
    CHECK_MESSAGE(images == 3, "expected the pending work's image and the swapchain's 2 destroyed before it returned, saw ", images);
    CHECK_MESSAGE(fences == kRing, "expected all ", kRing, " fences destroyed, saw ", fences);
    CHECK_MESSAGE(pools == 1, "expected the command pool destroyed, saw ", pools);
    CHECK_MESSAGE(early == 0, "expected nothing destroyed while the fence was unsignalled, saw ", early);
    CHECK_MESSAGE(!gpu.pending[3], "expected nothing left pending, saw slot 3 still pending");
}

// A wait that fails (not a timeout: an out-of-memory) leaves the work's state unknown: xrDestroySession says so and
// returns XR_ERROR_RUNTIME_FAILURE at once, destroying nothing the work may use, never waiting for ever. It keeps all of it
// (the ring's objects, the session's images): a new session is refused while a look at the work finds it not done, and
// the first that finds it done destroys every object before it goes on
TEST_CASE("xrDestroySession keeps what a failed wait leaves, refuses new sessions, and destroys it once the work is done") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static int waits, destroyed, cleanups;
    static uint64_t longest;   // (the longest timeout a wait was given)
    static VkResult answer;   // (the fence wait's)
    const Vk saved = vk;
    struct Restore {
        const Vk& saved;
        ~Restore() { vk = saved, forget_ring(); }
    } restore{saved};
    waits = destroyed = cleanups = 0, longest = 0, answer = VK_ERROR_OUT_OF_HOST_MEMORY;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t timeout) {
        longest = std::max(longest, timeout);
        return ++waits, answer;
    };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    forget_ring();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9002, gpu.stall = (VkSemaphore)(uintptr_t)0x5e4;   // (a stall semaphore, none held)
    ss.chains[(XrSwapchain)(uintptr_t)0xc4a6].images.resize(1);
    gpu.pending[1] = true, gpu.seq[1] = 1;
    gpu.after[1].push_back([] { cleanups++; });   // (what the work names: a buffer a dump read into, say)
    const XrResult r = x_DestroySession(ss.handle);
    CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
    CHECK_MESSAGE(waits == 1, "expected it to stop after the one failed wait, saw ", waits, " waits");
    CHECK_MESSAGE(destroyed == 0, "expected nothing destroyed, saw ", destroyed);
    CHECK_MESSAGE(cleanups == 0, "expected what the work names kept, not let go, saw ", cleanups);
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.systemId = kSystem;
    XrSession next = XR_NULL_HANDLE;
    answer = VK_TIMEOUT, longest = 0;   // (the work still the GPU's)
    const XrResult while_busy = x_CreateSession(f.instance, &sci, &next);
    CHECK_MESSAGE(while_busy == XR_ERROR_RUNTIME_FAILURE, "expected a new session refused while the kept work is not done, saw ", (int)while_busy);
    CHECK_MESSAGE(longest == 0u, "expected the create's look at the work not to wait (timeout 0), saw a timeout of ", longest, " ns");
    CHECK_MESSAGE(destroyed == 0, "expected nothing destroyed while the work is not done, saw ", destroyed);
    CHECK_MESSAGE(cleanups == 0, "expected what the work names still kept while it is not done, saw ", cleanups);
    answer = VK_SUCCESS;   // (the work done: this create destroys what was kept, then goes on to its own checks)
    const XrResult once_done = x_CreateSession(f.instance, &sci, &next);
    CHECK_MESSAGE(cleanups == 1, "expected what the work names let go once it was done, saw ", cleanups);
    CHECK_MESSAGE(destroyed == kRing + 3, "expected the image, ", kRing, " fences, the pool and the semaphore destroyed once the work was done, saw ",
                  destroyed);
    CHECK_MESSAGE(once_done == XR_ERROR_GRAPHICS_DEVICE_INVALID,
                  "expected the new session no longer refused for the kept work (here: its missing binding instead), saw ", (int)once_done);
}

// xrDestroySession's waits are bounded: work still not done after kDrainRounds rounds of 5 s waits is kept, as a failed
// wait's is, and the call returns XR_ERROR_RUNTIME_FAILURE rather than waiting for ever
TEST_CASE("xrDestroySession stops waiting after its rounds, keeping what is still the GPU's") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static int waits, destroyed;
    const Vk saved = vk;
    struct Restore {
        const Vk& saved;
        ~Restore() { vk = saved, forget_ring(); }
    } restore{saved};
    waits = destroyed = 0;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return ++waits, VK_TIMEOUT; };   // (never done)
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { destroyed++; };
    forget_ring();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9007;
    gpu.pending[4] = true, gpu.seq[4] = 1;
    const XrResult r = x_DestroySession(ss.handle);
    CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
    CHECK_MESSAGE(waits == kDrainRounds, "expected ", kDrainRounds, " rounds of waits on the one pending command buffer, saw ", waits);
    CHECK_MESSAGE(destroyed == 0, "expected nothing destroyed, saw ", destroyed);
    CHECK_MESSAGE(gpu.pending[4], "expected the work kept pending, its objects with it");
}

// xrDestroyInstance tries a last time to destroy what a session's end kept. Still the GPU's, it fails
// (XR_ERROR_RUNTIME_FAILURE) and keeps the instance and every object, so the app may call it again while its device is
// there; called again once the work is done, it destroys each object exactly once, and the instance with them
TEST_CASE("xrDestroyInstance keeps the instance and what was kept until the work is done, then destroys each once") {
    Switches s;
    static int destroyed, cleanups;
    static VkResult answer;
    const Vk saved = vk;
    struct Restore {
        const Vk& saved;
        ~Restore() { vk = saved, forget_ring(); }
    } restore{saved};
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return answer; };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    const XrInstanceCreateInfo ci = create_info(true);
    XrInstance instance = XR_NULL_HANDLE;
    REQUIRE(x_CreateInstance(&ci, &instance) == XR_SUCCESS);
    forget_ring();
    destroyed = cleanups = 0, answer = VK_TIMEOUT;
    gpu.pool = (VkCommandPool)(uintptr_t)0x9008;   // (kept by a session's end: its work, what the work names, one image)
    gpu.pending[6] = true, gpu.seq[6] = 1;
    gpu.after[6].push_back([] { cleanups++; });
    gpu.kept[(XrSwapchain)(uintptr_t)0xc4a8].images.resize(1);
    const XrResult first = x_DestroyInstance(instance);
    CHECK_MESSAGE(first == XR_ERROR_RUNTIME_FAILURE, "the work still the GPU's: expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)first);
    CHECK_MESSAGE(destroyed == 0, "the work still the GPU's: expected nothing destroyed, saw ", destroyed);
    CHECK_MESSAGE(cleanups == 0, "the work still the GPU's: expected what it names kept, saw ", cleanups, " let go");
    XrInstanceProperties props{XR_TYPE_INSTANCE_PROPERTIES};
    const XrResult still = x_GetInstanceProperties(instance, &props);
    CHECK_MESSAGE(still == XR_SUCCESS, "the work still the GPU's: expected the instance kept, usable, saw ", (int)still);
    answer = VK_SUCCESS;
    const XrResult second = x_DestroyInstance(instance);
    CHECK_MESSAGE(second == XR_SUCCESS, "called again, the work done: expected XR_SUCCESS, saw ", (int)second);
    CHECK_MESSAGE(destroyed == kRing + 2, "called again: expected the image, ", kRing, " fences and the pool destroyed, saw ", destroyed);
    CHECK_MESSAGE(cleanups == 1, "called again: expected what the work names let go once, saw ", cleanups);
    const XrResult third = x_DestroyInstance(instance);
    CHECK_MESSAGE(third == XR_ERROR_HANDLE_INVALID, "a third call: expected the instance gone, saw ", (int)third);
    CHECK_MESSAGE(destroyed == kRing + 2, "a third call: expected nothing destroyed twice, saw ", destroyed);
    CHECK_MESSAGE(cleanups == 1, "a third call: expected nothing let go twice, saw ", cleanups);
}

// A teardown gives nothing up before its last allocation: with allocations failing from the n-th on, for every n,
// xrDestroySwapchain either fails with the swapchain still the session's, its images all there, or succeeds with them
// handed to the pending work; xrDestroySession hands every image of its swapchains to what it keeps, allocating nothing.
// The call the app makes (through xrGetInstanceProcAddr) turns an out-of-memory into XR_ERROR_RUNTIME_FAILURE
TEST_CASE("an out-of-memory at any point of a teardown loses nothing, and no exception reaches the app") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static int destroyed;
    const Vk saved = vk;
    struct Restore {
        const Vk& saved;
        ~Restore() { allocations_left = -1, vk = saved, forget_ring(); }
    } restore{saved};
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return VK_TIMEOUT; };   // (the GPU at it)
    vk.vkDestroyImage = [](VkDevice, VkImage, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkFreeMemory = [](VkDevice, VkDeviceMemory, const VkAllocationCallbacks*) {};
    PFN_xrVoidFunction fn = nullptr;
    REQUIRE(x_GetInstanceProcAddr(f.instance, "xrDestroySwapchain", &fn) == XR_SUCCESS);
    const auto destroy_swapchain = (PFN_xrDestroySwapchain)fn;
    const XrSwapchain h = (XrSwapchain)(uintptr_t)0xc4a9;
    for (long n = 0; n < 8; n++) {
        CAPTURE(n);
        forget_ring();
        gpu.pool = (VkCommandPool)(uintptr_t)0x900a;
        gpu.pending[4] = true, gpu.seq[4] = 1;   // (a barrier on its images still the GPU's)
        ss.chains[h].images.resize(3);
        destroyed = 0;
        allocations_left = n;
        const XrResult r = destroy_swapchain(h);
        allocations_left = -1;
        const bool still_there = ss.chains.count(h) && ss.chains.at(h).images.size() == 3;
        if (r == XR_SUCCESS) {
            CHECK_MESSAGE(!ss.chains.count(h), "succeeded: expected the swapchain gone from the session");
            CHECK_MESSAGE(gpu.after[4].size() == 1u, "succeeded: expected its images handed to the pending work, saw ", gpu.after[4].size());
        } else {
            CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "failed: expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
            CHECK_MESSAGE(still_there, "failed: expected the swapchain still the session's with its 3 images");
            CHECK_MESSAGE(gpu.after[4].empty(), "failed: expected nothing handed to the pending work");
        }
        CHECK_MESSAGE(destroyed == 0, "expected no image destroyed under the pending work, saw ", destroyed);
        ss.chains.erase(h);
    }
    // (an exception made the instance lost: its other calls refused, its teardowns still taken)
    REQUIRE(x_GetInstanceProcAddr(f.instance, "xrEnumerateSwapchainFormats", &fn) == XR_SUCCESS);
    uint32_t formats = 0;
    const XrResult after = ((PFN_xrEnumerateSwapchainFormats)fn)(ss.handle, 0, &formats, nullptr);
    CHECK_MESSAGE(after == XR_ERROR_INSTANCE_LOST, "after an exception: expected the instance lost to other calls, saw ", (int)after);
    // (the session: its two swapchains, every allocation failing; its work not done, so all of it is kept)
    forget_ring();
    gpu.pool = (VkCommandPool)(uintptr_t)0x900b;
    gpu.pending[1] = true, gpu.seq[1] = 1;
    ss.chains[(XrSwapchain)(uintptr_t)0xc4aa].images.resize(2);
    ss.chains[(XrSwapchain)(uintptr_t)0xc4ab].images.resize(1);
    stall_retry = std::chrono::milliseconds(0);
    const XrResult r = [&] {
        allocations_left = 0;
        const XrResult got = x_DestroySession(ss.handle);   // (itself, not through the guard: an exception fails the check)
        allocations_left = -1;
        return got;
    }();
    stall_retry = std::chrono::milliseconds(100);
    size_t kept = 0;
    for (const auto& [handle, chain] : gpu.kept) kept += chain.images.size();
    CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "the session: expected XR_ERROR_RUNTIME_FAILURE (its work not done), saw ", (int)r);
    CHECK_MESSAGE(kept == 3u, "the session: expected all 3 images of its 2 swapchains kept, with no allocation, saw ", kept);
    CHECK_MESSAGE(destroyed == 0, "the session: expected no image destroyed under the pending work, saw ", destroyed);
}

// ---- an out-of-memory in each call that makes Vulkan objects ----

namespace {
/// A Vulkan device faked whole: every object made and destroyed counted, so a check sees none lost
struct FakeDevice {
    static inline int made, destroyed, submits;
    static inline uint8_t mapped[4 * 4 * 4];
    static inline Vk fakes;   // (what the faked loader hands out, by name)
    static inline VkResult fence_answer = VK_SUCCESS;
    const Vk saved = vk;
    FakeDevice() {
        made = destroyed = submits = 0, fence_answer = VK_SUCCESS;
        vk.vkCreateImage = [](VkDevice, const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* o) {
            return *o = (VkImage)(uintptr_t)(0x1000 + ++made), VK_SUCCESS;
        };
        vk.vkDestroyImage = [](VkDevice, VkImage x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkGetImageMemoryRequirements = [](VkDevice, VkImage, VkMemoryRequirements* r) { *r = {64, 16, 1}; };
        vk.vkGetBufferMemoryRequirements = [](VkDevice, VkBuffer, VkMemoryRequirements* r) { *r = {64, 16, 1}; };
        vk.vkGetPhysicalDeviceMemoryProperties = [](VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* p) {
            *p = {};
            p->memoryTypeCount = 1;
            p->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        };
        vk.vkAllocateMemory = [](VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory* o) {
            return *o = (VkDeviceMemory)(uintptr_t)(0x2000 + ++made), VK_SUCCESS;
        };
        vk.vkFreeMemory = [](VkDevice, VkDeviceMemory x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkBindImageMemory = [](VkDevice, VkImage, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; };
        vk.vkBindBufferMemory = [](VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; };
        vk.vkCreateBuffer = [](VkDevice, const VkBufferCreateInfo*, const VkAllocationCallbacks*, VkBuffer* o) {
            return *o = (VkBuffer)(uintptr_t)(0x3000 + ++made), VK_SUCCESS;
        };
        vk.vkDestroyBuffer = [](VkDevice, VkBuffer x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkMapMemory = [](VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** p) { return *p = mapped, VK_SUCCESS; };
        vk.vkUnmapMemory = [](VkDevice, VkDeviceMemory) {};
        vk.vkCreateCommandPool = [](VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* o) {
            return *o = (VkCommandPool)(uintptr_t)(0x4000 + ++made), VK_SUCCESS;
        };
        vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkAllocateCommandBuffers = [](VkDevice, const VkCommandBufferAllocateInfo* ai, VkCommandBuffer* o) {
            for (uint32_t i = 0; i < ai->commandBufferCount; i++) o[i] = (VkCommandBuffer)(uintptr_t)(0x5000 + i);
            return VK_SUCCESS;   // (the pool's: they go with it)
        };
        vk.vkCreateFence = [](VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* o) {
            return *o = (VkFence)(uintptr_t)(0x6000 + ++made), VK_SUCCESS;
        };
        vk.vkDestroyFence = [](VkDevice, VkFence x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* o) {
            return *o = (VkSemaphore)(uintptr_t)(0x7000 + ++made), VK_SUCCESS;
        };
        vk.vkDestroySemaphore = [](VkDevice, VkSemaphore x, const VkAllocationCallbacks*) { destroyed += x != VK_NULL_HANDLE; };
        vk.vkSignalSemaphore = [](VkDevice, const VkSemaphoreSignalInfo*) { return VK_SUCCESS; };
        vk.vkGetDeviceQueue = [](VkDevice, uint32_t, uint32_t, VkQueue* q) { *q = (VkQueue)(uintptr_t)0x8000; };
        vk.vkResetCommandBuffer = [](VkCommandBuffer, VkCommandBufferResetFlags) { return VK_SUCCESS; };
        vk.vkBeginCommandBuffer = [](VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; };
        vk.vkEndCommandBuffer = [](VkCommandBuffer) { return VK_SUCCESS; };
        vk.vkCmdPipelineBarrier = [](VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t,
                                     const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t, const VkImageMemoryBarrier*) {};
        vk.vkCmdCopyImageToBuffer = [](VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, uint32_t, const VkBufferImageCopy*) {};
        vk.vkResetFences = [](VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; };
        vk.vkQueueSubmit = [](VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { return submits++, VK_SUCCESS; };
        vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return fence_answer; };
        vk.vkGetPhysicalDeviceQueueFamilyProperties = [](VkPhysicalDevice, uint32_t* n, VkQueueFamilyProperties* p) {
            if (p) *p = {VK_QUEUE_GRAPHICS_BIT, 1, 0, {1, 1, 1}};
            *n = 1;
        };
        vk.vkEnumeratePhysicalDevices = [](VkInstance, uint32_t* n, VkPhysicalDevice* list) {   // (one GPU)
            if (list) *list = (VkPhysicalDevice)(uintptr_t)0x9a3;
            return *n = 1, VK_SUCCESS;
        };
        vk.vkGetPhysicalDeviceProperties = [](VkPhysicalDevice, VkPhysicalDeviceProperties* p) { *p = {}; };
        fakes = vk;
        // (the loader faked too, for xrCreateSession, which loads the device's functions itself: these, by name)
        vk.gipa = [](VkInstance, const char* n) -> PFN_vkVoidFunction {
            if (!strcmp(n, "vkGetDeviceProcAddr"))
                return (PFN_vkVoidFunction) + [](VkDevice, const char* n) -> PFN_vkVoidFunction {
#define FAKE_XR_BY_NAME(f) \
    if (!strcmp(n, #f)) return (PFN_vkVoidFunction)fakes.f;
                    FAKE_XR_VK_DEVICE(FAKE_XR_BY_NAME)
                    FAKE_XR_BY_NAME(vkSignalSemaphore)
                    return nullptr;
                };
            FAKE_XR_VK_INSTANCE(FAKE_XR_BY_NAME)
#undef FAKE_XR_BY_NAME
            return (PFN_vkVoidFunction) + [] {};
        };
    }
    ~FakeDevice() { vk = saved; }
};
}  // namespace

// xrCreateSwapchain with allocations failing from the n-th on, for every n: it either makes the swapchain, its 3 images
// and their memory the session's, or fails having destroyed every one it made: none is lost
TEST_CASE("an out-of-memory while xrCreateSwapchain makes its images loses none") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    FakeDevice d;
    struct Restore {
        ~Restore() { allocations_left = -1; }
    } restore;
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT, ci.format = VK_FORMAT_R8G8B8A8_SRGB, ci.sampleCount = 1;
    ci.width = ci.height = 64, ci.faceCount = ci.arraySize = ci.mipCount = 1;
    bool made_one = false;
    for (long n = 0; n < 16; n++) {
        CAPTURE(n);
        FakeDevice::made = FakeDevice::destroyed = 0;
        XrSwapchain h = XR_NULL_HANDLE;
        XrResult r = XR_ERROR_RUNTIME_FAILURE;
        allocations_left = n;
        try {
            r = x_CreateSwapchain(ss.handle, &ci, &h);
        } catch (const std::bad_alloc&) {
        }
        allocations_left = -1;
        if (r == XR_SUCCESS) {
            made_one = true;
            CHECK_MESSAGE(ss.chains.count(h), "made: expected the swapchain the session's");
            CHECK_MESSAGE(FakeDevice::made == 6, "made: expected 3 images and their 3 memories, saw ", FakeDevice::made, " objects");
            CHECK_MESSAGE(FakeDevice::destroyed == 0, "made: expected none destroyed, saw ", FakeDevice::destroyed);
        } else {
            CHECK_MESSAGE(FakeDevice::destroyed == FakeDevice::made, "failed: expected every object it made destroyed, saw ",
                          FakeDevice::made, " made and ", FakeDevice::destroyed, " destroyed");
        }
        ss.chains.clear();
    }
    CHECK_MESSAGE(made_one, "expected a swapchain made once allocations no longer failed");
}

// A dump's readback with allocations failing from the n-th on, for every n: its buffer and memory are destroyed however
// it ends (a picture, none, or an out-of-memory), and a copy still the GPU's after the wait keeps them until it is done
TEST_CASE("an out-of-memory in a dump's readback loses no buffer") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_FOCUSED);
    FakeDevice d;
    struct Restore {
        ~Restore() { allocations_left = -1, forget_ring(); }
    } restore;
    Swapchain c;
    c.format = VK_FORMAT_R8G8B8A8_UNORM, c.w = c.h = 4, c.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, c.released = 0;
    c.images.resize(1);
    c.images[0].image = (VkImage)(uintptr_t)0x9100;
    bool read_one = false;
    for (long n = 0; n < 12; n++) {
        CAPTURE(n);
        forget_ring();
        gpu.pool = (VkCommandPool)(uintptr_t)0x900c;
        for (int i = 0; i < kRing; i++) gpu.cmd[i] = (VkCommandBuffer)(uintptr_t)(0xc0 + i);
        FakeDevice::made = FakeDevice::destroyed = 0;
        Pixels px;
        bool ok = false, threw = false;
        allocations_left = n;
        try {
            ok = read_back(ss, c, 0, px);
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        allocations_left = -1;
        read_one = read_one || ok;
        CHECK_MESSAGE(FakeDevice::destroyed == FakeDevice::made, "expected its buffer and memory destroyed however it ended, saw ",
                      FakeDevice::made, " made and ", FakeDevice::destroyed, " destroyed");
        if (!threw) CHECK_MESSAGE(px.rgba.size() == (ok ? 64u : 0u), "expected a picture's 64 bytes, or none when it failed, saw ", px.rgba.size());
    }
    CHECK_MESSAGE(read_one, "expected a picture read once allocations no longer failed");
    // (the copy still the GPU's after its wait: kept with that work, destroyed once it is done)
    forget_ring();
    gpu.pool = (VkCommandPool)(uintptr_t)0x900c;
    for (int i = 0; i < kRing; i++) gpu.cmd[i] = (VkCommandBuffer)(uintptr_t)(0xc0 + i);
    FakeDevice::made = FakeDevice::destroyed = 0, FakeDevice::fence_answer = VK_TIMEOUT;
    Pixels px;
    CHECK_MESSAGE(!read_back(ss, c, 0, px), "the copy still the GPU's: expected no picture");
    CHECK_MESSAGE(FakeDevice::made == 2, "the copy still the GPU's: expected a buffer and its memory made, saw ", FakeDevice::made);
    CHECK_MESSAGE(FakeDevice::destroyed == 0, "the copy still the GPU's: expected them kept, saw ", FakeDevice::destroyed, " destroyed");
    FakeDevice::fence_answer = VK_SUCCESS;
    REQUIRE(gpu_wait_all(VK_NULL_HANDLE) == VK_SUCCESS);
    CHECK_MESSAGE(FakeDevice::destroyed == 2, "the copy done: expected the buffer and its memory destroyed, saw ", FakeDevice::destroyed);
}

// xrCreateSession with allocations failing from the n-th on, for every n: every allocation comes before its Vulkan
// objects, so it either makes the session, its ring and its first two events, or fails having made none of them and
// queued nothing; a session made is destroyed whole
TEST_CASE("an out-of-memory while xrCreateSession makes its ring loses nothing and leaves no half-made session") {
    Switches s;
    Fake f;
    FakeDevice d;
    struct Restore {
        ~Restore() { allocations_left = -1, forget_ring(); }
    } restore;
    const VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)0x9a2;
    XrGraphicsBindingVulkanKHR gb{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    gb.instance = (VkInstance)(uintptr_t)0x1a58, gb.physicalDevice = physical, gb.device = (VkDevice)(uintptr_t)0xde6;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb, sci.systemId = kSystem;
    bool made_one = false;
    for (long n = 0; n < 40 && !made_one; n++) {
        CAPTURE(n);
        {
            std::lock_guard lk(mu);
            inst->asked_requirements = true, inst->handed_gpu = physical;
            sess.reset();
            inst->events.clear();
        }
        forget_ring();
        FakeDevice::made = FakeDevice::destroyed = 0;
        XrSession h = XR_NULL_HANDLE;
        XrResult r = XR_ERROR_RUNTIME_FAILURE;
        allocations_left = n;
        try {
            r = x_CreateSession(f.instance, &sci, &h);
        } catch (const std::bad_alloc&) {
        }
        allocations_left = -1;
        if (r != XR_SUCCESS) {
            CHECK_MESSAGE(!sess, "failed: expected no session");
            CHECK_MESSAGE(gpu.pool == VK_NULL_HANDLE, "failed: expected no ring left");
            CHECK_MESSAGE(FakeDevice::destroyed == FakeDevice::made, "failed: expected every object it made destroyed, saw ", FakeDevice::made,
                          " made and ", FakeDevice::destroyed, " destroyed");
            CHECK_MESSAGE(inst->events.empty(), "failed: expected no event queued, saw ", inst->events.size());
            CHECK_MESSAGE((r == XR_ERROR_RUNTIME_FAILURE), "failed: expected only an out-of-memory to stop it, saw ", (int)r);
            continue;
        }
        made_one = true;
        CHECK_MESSAGE((sess && sess->handle == h), "made: expected the session the app's");
        CHECK_MESSAGE(gpu.pool != VK_NULL_HANDLE, "made: expected its ring");
        CHECK_MESSAGE(inst->events.size() == 2u, "made: expected its IDLE and READY events, saw ", inst->events.size());
        REQUIRE(x_DestroySession(h) == XR_SUCCESS);
        CHECK_MESSAGE(FakeDevice::destroyed == FakeDevice::made, "destroyed: expected every object destroyed, saw ", FakeDevice::made,
                      " made and ", FakeDevice::destroyed, " destroyed");
    }
    CHECK_MESSAGE(made_one, "expected a session made once allocations no longer failed");
}

// An xrCreateInstance that fails on an out-of-memory makes the runtime's state lost, as any call's does; the next
// xrCreateInstance starts whole, and its instance answers its calls
TEST_CASE("an instance made after a failed xrCreateInstance is not lost") {
    Switches s;
    struct Restore {
        ~Restore() { allocations_left = -1; }
    } restore;
    PFN_xrVoidFunction fn = nullptr;
    REQUIRE(x_GetInstanceProcAddr(XR_NULL_HANDLE, "xrCreateInstance", &fn) == XR_SUCCESS);
    const auto create = (PFN_xrCreateInstance)fn;
    const XrInstanceCreateInfo ci = create_info(true);
    XrInstance instance = XR_NULL_HANDLE;
    allocations_left = 0;
    const XrResult failed = create(&ci, &instance);
    allocations_left = -1;
    CHECK_MESSAGE(failed == XR_ERROR_RUNTIME_FAILURE, "an out-of-memory: expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)failed);
    REQUIRE(create(&ci, &instance) == XR_SUCCESS);
    REQUIRE(x_GetInstanceProcAddr(instance, "xrGetSystem", &fn) == XR_SUCCESS);
    XrSystemGetInfo gi{XR_TYPE_SYSTEM_GET_INFO};
    gi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    const XrResult got = ((PFN_xrGetSystem)fn)(instance, &gi, &system);
    CHECK_MESSAGE(got == XR_SUCCESS, "the instance made after it: expected its calls answered, saw ", (int)got);
    x_DestroyInstance(instance);
}

// XR_KHR_vulkan_enable's calls are the app's calls too: an out-of-memory in one (xrGetVulkanGraphicsDeviceKHR's list of
// GPUs) reaches the app as XR_ERROR_RUNTIME_FAILURE, never as an exception
TEST_CASE("an out-of-memory in an XR_KHR_vulkan_enable call reaches the app as XR_ERROR_RUNTIME_FAILURE") {
    Switches s;
    Fake f;
    FakeDevice d;
    struct Restore {
        ~Restore() { allocations_left = -1; }
    } restore;
    PFN_xrVoidFunction fn = nullptr;
    REQUIRE(x_GetInstanceProcAddr(f.instance, "xrGetVulkanGraphicsDeviceKHR", &fn) == XR_SUCCESS);
    VkPhysicalDevice got = VK_NULL_HANDLE;
    allocations_left = 0;
    const XrResult r = ((PFN_xrGetVulkanGraphicsDeviceKHR)fn)(f.instance, kSystem, (VkInstance)(uintptr_t)0x1a59, &got);
    allocations_left = -1;
    CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
}

// FAKE_XR_STALL_S's thread not made (an out-of-memory for its state): no stall, its semaphore given back, nothing
// submitted, and no exception into the acquire that asked for it; the next due stall is made
TEST_CASE("a stall whose thread cannot be made is none, its semaphore given back") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    FakeDevice d;
    struct Restore {
        ~Restore() {
            allocations_left = -1;
            if (gpu.stall_thread.joinable()) {
                {
                    std::lock_guard sl(gpu.stall_mu);
                    gpu.stall_quit = true;
                }
                gpu.stall_cv.notify_all();
                gpu.stall_thread.join();
            }
            forget_ring();
        }
    } restore;
    forget_ring();
    gpu.pool = (VkCommandPool)(uintptr_t)0x900d, gpu.stall = VK_NULL_HANDLE, gpu.stall_next = 0;
    std::lock_guard g(gpu_mu);
    maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (the first call: a stall due in 1 ms)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    allocations_left = 0;
    maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (due: no thread can be made)
    allocations_left = -1;
    CHECK_MESSAGE(!gpu.stall_thread.joinable(), "expected no stall thread");
    CHECK_MESSAGE(gpu.stall == VK_NULL_HANDLE, "expected no stall semaphore kept");
    CHECK_MESSAGE(FakeDevice::made == 1, "expected the one semaphore made, saw ", FakeDevice::made, " objects");
    CHECK_MESSAGE(FakeDevice::destroyed == 1, "expected it given back, saw ", FakeDevice::destroyed, " destroyed");
    CHECK_MESSAGE(FakeDevice::submits == 0, "expected nothing submitted, saw ", FakeDevice::submits);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (due again, allocations as they come: made)
    CHECK_MESSAGE(gpu.stall_thread.joinable(), "expected the next due stall's thread made");
    CHECK_MESSAGE(FakeDevice::submits == 1, "expected the next due stall submitted, saw ", FakeDevice::submits);
}

// The two-call idiom: an app's array null with a capacity it says it has is refused (XR_ERROR_VALIDATION_FAILURE), never
// written through; Vulkan's two calls, the count and then the list, never make the second with a count of 0, which would
// be another count
TEST_CASE("an array null with a capacity is refused, and a GPU list of none asks no second call") {
    Switches sw;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    uint32_t n = 0;
    const auto refused = [](XrResult r) { return r == XR_ERROR_VALIDATION_FAILURE; };
    CHECK_MESSAGE(refused(x_EnumerateInstanceExtensionProperties(nullptr, 1, &n, nullptr)), "xrEnumerateInstanceExtensionProperties");
    CHECK_MESSAGE(refused(x_EnumerateViewConfigurations(f.instance, kSystem, 1, &n, nullptr)), "xrEnumerateViewConfigurations");
    CHECK_MESSAGE(refused(x_EnumerateViewConfigurationViews(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, nullptr)),
                  "xrEnumerateViewConfigurationViews");
    CHECK_MESSAGE(refused(x_EnumerateEnvironmentBlendModes(f.instance, kSystem, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, nullptr)),
                  "xrEnumerateEnvironmentBlendModes");
    CHECK_MESSAGE(refused(x_GetVulkanInstanceExtensionsKHR(f.instance, kSystem, 1000, &n, nullptr)), "xrGetVulkanInstanceExtensionsKHR");
    CHECK_MESSAGE(refused(x_EnumerateReferenceSpaces(ss.handle, 3, &n, nullptr)), "xrEnumerateReferenceSpaces");
    CHECK_MESSAGE(refused(x_EnumerateSwapchainFormats(ss.handle, 16, &n, nullptr)), "xrEnumerateSwapchainFormats");
    {
        std::lock_guard lk(mu);
        ss.chains[(XrSwapchain)(uintptr_t)0xc4a7].images.resize(1);
    }
    CHECK_MESSAGE(refused(x_EnumerateSwapchainImages((XrSwapchain)(uintptr_t)0xc4a7, 3, &n, nullptr)), "xrEnumerateSwapchainImages");
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL, rs.poseInReferenceSpace.orientation.w = 1;
    XrSpace room = XR_NULL_HANDLE;
    REQUIRE(x_CreateReferenceSpace(ss.handle, &rs, &room) == XR_SUCCESS);
    XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, li.displayTime = now_ns(), li.space = room;
    XrViewState vs{XR_TYPE_VIEW_STATE};
    CHECK_MESSAGE(refused(x_LocateViews(ss.handle, &li, &vs, 2, &n, nullptr)), "xrLocateViews");
    // (the GPU list: Vulkan's loader faked, listing none)
    static int lists;
    const Vk saved = vk;
    struct Restore {
        const Vk& saved;
        ~Restore() { vk = saved; }
    } restore{saved};
    lists = 0;
    vk.gipa = [](VkInstance, const char* name) -> PFN_vkVoidFunction {
        if (!strcmp(name, "vkEnumeratePhysicalDevices"))
            return (PFN_vkVoidFunction) + [](VkInstance, uint32_t* count, VkPhysicalDevice*) { return lists++, *count = 0, VK_SUCCESS; };
        return (PFN_vkVoidFunction) + [] {};   // (the rest: loaded, never called here)
    };
    VkPhysicalDevice gpu_out = VK_NULL_HANDLE;
    const XrResult r = x_GetVulkanGraphicsDeviceKHR(f.instance, kSystem, (VkInstance)(uintptr_t)0x1a57, &gpu_out);
    CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, "a GPU list of none: expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
    CHECK_MESSAGE(lists == 1, "a GPU list of none: expected the count asked once and no second call, saw ", lists, " calls");
    // (a session on a GPU that lists no queue family: its device's functions faked too)
    static int families;
    families = 0;
    vk.gipa = [](VkInstance, const char* name) -> PFN_vkVoidFunction {
        if (!strcmp(name, "vkGetDeviceProcAddr"))
            return (PFN_vkVoidFunction) + [](VkDevice, const char*) { return (PFN_vkVoidFunction) + [] {}; };
        if (!strcmp(name, "vkGetPhysicalDeviceQueueFamilyProperties"))
            return (PFN_vkVoidFunction) + [](VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties*) { families++, *count = 0; };
        return (PFN_vkVoidFunction) + [] {};
    };
    const VkPhysicalDevice physical = (VkPhysicalDevice)(uintptr_t)0x9a1;
    {
        std::lock_guard lk(mu);
        inst->asked_requirements = true, inst->handed_gpu = physical;
        sess.reset();   // (one session at a time: the one above goes, never begun on a device)
    }
    XrGraphicsBindingVulkanKHR gb{XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR};
    gb.instance = (VkInstance)(uintptr_t)0x1a57, gb.physicalDevice = physical, gb.device = (VkDevice)(uintptr_t)0xde5;
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb, sci.systemId = kSystem;
    XrSession made = XR_NULL_HANDLE;
    const XrResult sr = x_CreateSession(f.instance, &sci, &made);
    CHECK_MESSAGE(sr == XR_ERROR_GRAPHICS_DEVICE_INVALID, "a GPU of no queue family: expected XR_ERROR_GRAPHICS_DEVICE_INVALID, saw ", (int)sr);
    CHECK_MESSAGE(families == 1, "a GPU of no queue family: expected the count asked once and no second call, saw ", families, " calls");
}

// While xrDestroySession drains the session before, a new session is refused (XR_ERROR_LIMIT_REACHED) rather than taking
// the runtime's ring, and its GPU objects, from under it; once the destroy returns, a new one may come
TEST_CASE("no new session takes the ring while the one before is ending") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static std::atomic<bool> draining, asked;   // (a handshake, no sleeps: the drain is under way until the create was asked)
    struct Restore {
        decltype(std::make_tuple(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool)) saved =
            std::make_tuple(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool);
        ~Restore() {
            std::tie(vk.vkWaitForFences, vk.vkDestroyFence, vk.vkDestroyCommandPool) = saved;
            forget_ring();
        }
    } restore;
    draining = asked = false;
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {   // (the GPU at it until the create was asked)
        draining = true;
        if (asked) return VK_SUCCESS;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return VK_TIMEOUT;
    };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) {};
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) {};
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9003;
    gpu.pending[0] = true, gpu.seq[0] = 1;
    std::thread destroying([&] { x_DestroySession(ss.handle); });
    while (!draining) std::this_thread::yield();   // (the destroy is in its drain: the session handed over, `ending` set)
    XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
    sci.systemId = kSystem;
    XrSession next = XR_NULL_HANDLE;
    std::atomic<bool> answered{false};
    XrResult during = XR_SUCCESS;
    std::thread creating([&] { during = x_CreateSession(f.instance, &sci, &next), answered = true; });
    for (int i = 0; i < 200 && !answered; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));   // (2 s at most)
    const bool answered_while_draining = answered;
    asked = true;   // (the drain ends: a create that waited for it goes on)
    creating.join();
    destroying.join();
    CHECK_MESSAGE(answered_while_draining, "expected the new session answered at once while the one before drains, not after the drain");
    CHECK_MESSAGE(during == XR_ERROR_LIMIT_REACHED, "expected a new session refused while the one before drains, saw ", (int)during);
    // (after it, a create gets past that check to its own: this one has no Vulkan binding, so that is its refusal)
    const XrResult after = x_CreateSession(f.instance, &sci, &next);
    CHECK_MESSAGE(after == XR_ERROR_GRAPHICS_DEVICE_INVALID,
                  "expected a new session no longer refused for the one before (here: its missing binding instead), saw ", (int)after);
}

// FAKE_XR_STALL_S holds the headset's queue behind a timeline value that the runtime's own thread signals later. A signal
// that fails (an out-of-memory) is not counted as done: the same value is signalled again until it takes, so the queue is
// let go, and the session's end finds nothing left to let go
TEST_CASE("a stall whose signal fails is signalled again until it takes, and counted only then") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static std::atomic<int> signals;
    static std::atomic<uint64_t> counted_at_retry, released;   // (the count when it was tried again; the value that took)
    struct Restore {   // (the real calls back, and the stall thread ended, whatever ends the test)
        decltype(std::make_tuple(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences,
                                 vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool)) saved =
            std::make_tuple(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences,
                            vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool);
        ~Restore() {
            if (gpu.stall_thread.joinable()) {
                {
                    std::lock_guard sl(gpu.stall_mu);
                    gpu.stall_quit = true;
                }
                gpu.stall_cv.notify_all();
                gpu.stall_thread.join();
            }
            std::tie(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences,
                     vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool) = saved;
            forget_ring();
        }
    } restore;
    signals = 0, counted_at_retry = 99, released = 0;
    vk.vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* out) {
        *out = (VkSemaphore)(uintptr_t)0x5e1;
        return VK_SUCCESS;
    };
    vk.vkSignalSemaphore = [](VkDevice, const VkSemaphoreSignalInfo* si) {   // (the first signal fails, the rest take)
        if (++signals == 1) return VK_ERROR_OUT_OF_HOST_MEMORY;
        if (signals == 2) counted_at_retry = gpu.stall_signalled;
        released = si->value;
        return VK_SUCCESS;
    };
    vk.vkQueueSubmit = [](VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { return VK_SUCCESS; };
    vk.vkResetFences = [](VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; };
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return released ? VK_SUCCESS : VK_TIMEOUT; };
    vk.vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) {};
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) {};
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) {};
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9004, gpu.stall = VK_NULL_HANDLE, gpu.next = 0, gpu.stall_next = 0;
    {
        std::lock_guard sl(gpu.stall_mu);
        gpu.stall_value = gpu.stall_signalled = 0, gpu.stall_quit = false, gpu.stall_due.clear();
    }
    {
        std::lock_guard g(gpu_mu);
        maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (the first call: a stall due in 1 ms)
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (due: the queue held 1 ms behind value 1)
    }
    for (int i = 0; i < 300 && !released; i++) std::this_thread::sleep_for(std::chrono::milliseconds(10));   // (3 s at most)
    CHECK_MESSAGE(released == 1u, "expected the stall's value 1 signalled in the end, saw ", released.load());
    CHECK_MESSAGE(signals == 2, "expected one failed signal and one that took, saw ", signals.load(), " signals");
    CHECK_MESSAGE(counted_at_retry == 0u, "expected the failed signal not counted (0 when tried again), saw ", counted_at_retry.load());
    REQUIRE(x_DestroySession(ss.handle) == XR_SUCCESS);
    CHECK_MESSAGE(signals == 2, "expected the session's end to find no stall left to let go, saw ", signals.load(), " signals");
}

// At the session's end the runtime lets every stall go itself, whatever its thread managed, and checks that it took, before
// it drains: a stall asked and not let go (its thread's signal failed) is signalled there, so the drain ends at once. A
// signal that fails is tried again (5 s in all); a lost device lets it go too. One that never takes leaves the queue held
// for good: xrDestroySession returns XR_ERROR_RUNTIME_FAILURE without waiting for work that cannot end, destroys nothing
// that work uses, and keeps it, so a new session (whose work would wait behind it for ever) is refused
TEST_CASE("xrDestroySession lets a stall still held go itself, tries again, and keeps a queue held for good") {
    static int signals, fails, waits, timeouts, destroyed;
    static bool lost;
    static uint64_t released;
    struct Restore {
        decltype(std::make_tuple(vk.vkSignalSemaphore, vk.vkWaitForFences, vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool)) saved =
            std::make_tuple(vk.vkSignalSemaphore, vk.vkWaitForFences, vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool);
        ~Restore() {
            std::tie(vk.vkSignalSemaphore, vk.vkWaitForFences, vk.vkDestroySemaphore, vk.vkDestroyFence, vk.vkDestroyCommandPool) = saved;
            forget_ring();   // (a queue held for good kept: let go of, for the checks after)
            stall_retry = std::chrono::milliseconds(100);
        }
    } restore;
    stall_retry = std::chrono::milliseconds(1);   // (the 50 tries in 50 ms)
    vk.vkSignalSemaphore = [](VkDevice, const VkSemaphoreSignalInfo* si) {
        if (++signals, lost) return VK_ERROR_DEVICE_LOST;
        if (signals <= fails) return VK_ERROR_OUT_OF_HOST_MEMORY;
        released = si->value;
        return VK_SUCCESS;
    };
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) {   // (the queue's stall wait on value 1)
        waits++;
        if (lost) return VK_ERROR_DEVICE_LOST;
        if (released >= 1) return VK_SUCCESS;
        return ++timeouts > 2 ? VK_ERROR_DEVICE_LOST : VK_TIMEOUT;   // (held for good: ended as lost, so a check fails, not hangs)
    };
    vk.vkDestroySemaphore = [](VkDevice, VkSemaphore, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyFence = [](VkDevice, VkFence, const VkAllocationCallbacks*) { destroyed++; };
    vk.vkDestroyCommandPool = [](VkDevice, VkCommandPool, const VkAllocationCallbacks*) { destroyed++; };
    struct Case {
        const char* what;
        int fails;    // (signals that fail before one takes)
        bool lost;    // (the device lost: every signal says so)
        bool held;    // (expected: the queue held for good)
        int signals;  // (expected)
    };
    for (const Case& c : {Case{"the release takes", 0, false, false, 1}, Case{"the release fails twice, then takes", 2, false, false, 3},
                          Case{"the device is lost", 0, true, false, 1}, Case{"the release never takes", 1000, false, true, kStallTries}}) {
        Switches s;
        Fake f;
        Session& ss = f.session(XR_SESSION_STATE_IDLE);
        signals = waits = timeouts = destroyed = 0, released = 0, fails = c.fails, lost = c.lost;
        for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
        gpu.pool = (VkCommandPool)(uintptr_t)0x9005, gpu.stall = (VkSemaphore)(uintptr_t)0x5e2;
        gpu.pending[2] = true, gpu.seq[2] = 1;   // (the stall's submit, waiting on value 1)
        {
            std::lock_guard sl(gpu.stall_mu);
            gpu.stall_value = 1, gpu.stall_signalled = 0, gpu.stall_quit = false, gpu.stall_due.clear();   // (its thread's signal failed)
        }
        const XrResult r = x_DestroySession(ss.handle);
        CHECK_MESSAGE(signals == c.signals, c.what, ": expected ", c.signals, " signals, saw ", signals);
        if (!c.held) {
            CHECK_MESSAGE(r == XR_SUCCESS, c.what, ": expected XR_SUCCESS, saw ", (int)r);
            CHECK_MESSAGE(timeouts == 0, c.what, ": expected the drain to end at its first wait, saw ", timeouts, " timeouts");
            CHECK_MESSAGE(destroyed == kRing + 2, c.what, ": expected ", kRing, " fences, the pool and the semaphore destroyed, saw ", destroyed);
            continue;
        }
        CHECK_MESSAGE(r == XR_ERROR_RUNTIME_FAILURE, c.what, ": expected XR_ERROR_RUNTIME_FAILURE, saw ", (int)r);
        CHECK_MESSAGE(waits == 0, c.what, ": expected no wait for work that cannot end, saw ", waits);
        CHECK_MESSAGE(destroyed == 0, c.what, ": expected nothing destroyed, saw ", destroyed);
        XrSessionCreateInfo sci{XR_TYPE_SESSION_CREATE_INFO};
        sci.systemId = kSystem;
        XrSession next = XR_NULL_HANDLE;
        const XrResult again = x_CreateSession(f.instance, &sci, &next);
        CHECK_MESSAGE(again == XR_ERROR_RUNTIME_FAILURE, c.what, ": expected a new session refused for the held queue, saw ", (int)again);
    }
}

// A stall whose submit fails is no stall: nothing counted, nothing for the stall thread to let go, the ring where it was
TEST_CASE("a stall that cannot be submitted is not counted") {
    Switches s;
    Fake f;
    Session& ss = f.session(XR_SESSION_STATE_IDLE);
    static int signals;
    struct Restore {
        decltype(std::make_tuple(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences)) saved =
            std::make_tuple(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences);
        ~Restore() {
            if (gpu.stall_thread.joinable()) {
                {
                    std::lock_guard sl(gpu.stall_mu);
                    gpu.stall_quit = true;
                }
                gpu.stall_cv.notify_all();
                gpu.stall_thread.join();
            }
            std::tie(vk.vkCreateSemaphore, vk.vkSignalSemaphore, vk.vkQueueSubmit, vk.vkResetFences, vk.vkWaitForFences) = saved;
            forget_ring();
        }
    } restore;
    signals = 0;
    vk.vkCreateSemaphore = [](VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* out) {
        *out = (VkSemaphore)(uintptr_t)0x5e3;
        return VK_SUCCESS;
    };
    vk.vkSignalSemaphore = [](VkDevice, const VkSemaphoreSignalInfo*) { return signals++, VK_SUCCESS; };
    vk.vkQueueSubmit = [](VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { return VK_ERROR_OUT_OF_DEVICE_MEMORY; };
    vk.vkResetFences = [](VkDevice, uint32_t, const VkFence*) { return VK_SUCCESS; };
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return VK_SUCCESS; };
    for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.after[i].clear();
    gpu.pool = (VkCommandPool)(uintptr_t)0x9006, gpu.stall = VK_NULL_HANDLE, gpu.next = 0, gpu.stall_next = 0;
    {
        std::lock_guard sl(gpu.stall_mu);
        gpu.stall_value = gpu.stall_signalled = 0, gpu.stall_quit = false, gpu.stall_due.clear();
    }
    {
        std::lock_guard g(gpu_mu);
        maybe_stall(ss.device, ss.queue, 0.001, 1, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        maybe_stall(ss.device, ss.queue, 0.001, 1, 0);   // (due: its submit fails)
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));   // (a stall wrongly counted would be let go by now: 1 ms)
    std::lock_guard g(gpu_mu);
    std::lock_guard sl(gpu.stall_mu);
    CHECK_MESSAGE(gpu.stall_value == 0u, "expected no stall counted, saw stall ", gpu.stall_value);
    CHECK_MESSAGE(gpu.stall_due.empty(), "expected no stall for the thread to let go, saw ", gpu.stall_due.size());
    CHECK_MESSAGE(signals == 0, "expected nothing signalled, saw ", signals, " signals");
    const bool ring_as_it_was = !gpu.pending[0] && gpu.next == 0;
    CHECK_MESSAGE(ring_as_it_was, "expected the ring where it was: slot 0 not pending, the next slot 0, saw next ", gpu.next);
}

// Input arrays: a count over 0 with a null array is refused (XR_ERROR_VALIDATION_FAILURE), never read through; and the
// one output array of the action system (xrEnumerateBoundSourcesForAction), null with a capacity, is refused too
TEST_CASE("an input array null with a count is refused, and so is a null bound-sources list") {
    Switches sw;
    XrInstanceCreateInfo ci = create_info(true);
    ci.enabledExtensionCount = 1, ci.enabledExtensionNames = nullptr;
    XrInstance none = XR_NULL_HANDLE;
    const XrResult made = x_CreateInstance(&ci, &none);
    CHECK_MESSAGE(made == XR_ERROR_VALIDATION_FAILURE, "xrCreateInstance with 1 extension and no names: expected refused, saw ", (int)made);
    Fake f;
    MainActions m(f);
    XrActionCreateInfo ai{XR_TYPE_ACTION_CREATE_INFO};
    strcpy(ai.actionName, "nulls");
    strcpy(ai.localizedActionName, "Nulls");
    ai.actionType = XR_ACTION_TYPE_BOOLEAN_INPUT, ai.countSubactionPaths = 1, ai.subactionPaths = nullptr;
    XrAction a = XR_NULL_HANDLE;
    const XrResult action = x_CreateAction(m.set, &ai, &a);
    CHECK_MESSAGE(action == XR_ERROR_VALIDATION_FAILURE, "xrCreateAction with 1 subaction path and no paths: expected refused, saw ", (int)action);
    Session& ss = f.session(XR_SESSION_STATE_READY);
    XrSessionActionSetsAttachInfo at{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    at.countActionSets = 1, at.actionSets = &m.set;
    REQUIRE(x_AttachSessionActionSets(ss.handle, &at) == XR_SUCCESS);
    XrBoundSourcesForActionEnumerateInfo ei{XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO};
    ei.action = m.actions[0];
    uint32_t n = 0;
    const XrResult bound = x_EnumerateBoundSourcesForAction(ss.handle, &ei, 64, &n, nullptr);
    CHECK_MESSAGE(bound == XR_ERROR_VALIDATION_FAILURE, "xrEnumerateBoundSourcesForAction, null with a capacity: expected refused, saw ", (int)bound);
}

// The runtime's command buffers: one that cannot be reset or begun, or ended, or whose fence cannot be reset (an
// out-of-memory each) is never submitted, and the ring stays where it was: no slot counted pending for work that is not on
// the GPU, and no submit whose fence, still signalled from its last use, would end a wait for it at once
TEST_CASE("a command buffer that fails to begin or end, or whose fence fails to reset, is never submitted") {
    static VkResult cmd_reset_r, begin_r, end_r, reset_r, submit_r;
    static int submits;
    struct Restore {
        decltype(std::make_tuple(vk.vkResetCommandBuffer, vk.vkBeginCommandBuffer, vk.vkEndCommandBuffer, vk.vkResetFences, vk.vkQueueSubmit,
                                 vk.vkWaitForFences)) saved = std::make_tuple(vk.vkResetCommandBuffer, vk.vkBeginCommandBuffer, vk.vkEndCommandBuffer,
                                                                              vk.vkResetFences, vk.vkQueueSubmit, vk.vkWaitForFences);
        ~Restore() {
            std::tie(vk.vkResetCommandBuffer, vk.vkBeginCommandBuffer, vk.vkEndCommandBuffer, vk.vkResetFences, vk.vkQueueSubmit,
                     vk.vkWaitForFences) = saved;
            for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.cmd[i] = VK_NULL_HANDLE;
            gpu.next = 0;
        }
    } restore;
    vk.vkResetCommandBuffer = [](VkCommandBuffer, VkCommandBufferResetFlags) { return cmd_reset_r; };
    vk.vkBeginCommandBuffer = [](VkCommandBuffer, const VkCommandBufferBeginInfo*) { return begin_r; };
    vk.vkEndCommandBuffer = [](VkCommandBuffer) { return end_r; };
    vk.vkResetFences = [](VkDevice, uint32_t, const VkFence*) { return reset_r; };
    vk.vkQueueSubmit = [](VkQueue, uint32_t, const VkSubmitInfo*, VkFence) { return submits++, submit_r; };
    vk.vkWaitForFences = [](VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t) { return VK_SUCCESS; };
    struct Case {
        const char* what;
        VkResult cmd_reset, begin, end, reset, submit;
    };
    constexpr VkResult kOk = VK_SUCCESS, kOom = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    {
        std::lock_guard g(gpu_mu);   // (no ring: its session ended, and a late acquire or release finds none to record in)
        gpu.pool = VK_NULL_HANDLE, gpu.next = 0, gpu.pending[0] = false, cmd_reset_r = begin_r = kOk;
        gpu.cmd[0] = (VkCommandBuffer)(uintptr_t)0xc0;   // (a handle left from the ring before: never given out)
        CHECK_MESSAGE(gpu_begin(VK_NULL_HANDLE) == VK_NULL_HANDLE, "no ring: expected no command buffer given");
        gpu.pool = (VkCommandPool)(uintptr_t)0x9009;
    }
    for (const Case& c : {Case{"the command buffer's reset fails", kOom, kOk, kOk, kOk, kOk}, Case{"begin fails", kOk, kOom, kOk, kOk, kOk},
                          Case{"end fails", kOk, kOk, kOom, kOk, kOk}, Case{"the fence's reset fails", kOk, kOk, kOk, kOom, kOk},
                          Case{"the submit fails", kOk, kOk, kOk, kOk, kOom}, Case{"all take", kOk, kOk, kOk, kOk, kOk}}) {
        std::lock_guard g(gpu_mu);
        for (int i = 0; i < kRing; i++) gpu.pending[i] = false, gpu.cmd[i] = (VkCommandBuffer)(uintptr_t)(0xc0 + i);
        gpu.next = 0, submits = 0, cmd_reset_r = c.cmd_reset, begin_r = c.begin, end_r = c.end, reset_r = c.reset, submit_r = c.submit;
        const VkCommandBuffer cmd = gpu_begin(VK_NULL_HANDLE);
        const Sent sent = cmd ? gpu_submit(VK_NULL_HANDLE, VK_NULL_HANDLE, false) : Sent::kFailed;
        const bool begun = c.cmd_reset == kOk && c.begin == kOk;
        const bool asked = begun && c.end == kOk && c.reset == kOk;   // (the submit called)
        const bool took = asked && c.submit == kOk;
        CHECK_MESSAGE((cmd != VK_NULL_HANDLE) == begun, c.what, ": expected a command buffer ", begun ? "given" : "refused");
        CHECK_MESSAGE(submits == (asked ? 1 : 0), c.what, ": expected ", asked ? 1 : 0, " submits asked, saw ", submits);
        CHECK_MESSAGE((sent == Sent::kPending) == took, c.what, ": expected the submit ", took ? "pending" : "failed", ", saw ", (int)sent);
        CHECK_MESSAGE(gpu.pending[0] == took, c.what, ": expected slot 0 ", took ? "pending" : "not pending");
        CHECK_MESSAGE(gpu.next == (took ? 1 : 0), c.what, ": expected the ring's next slot ", took ? 1 : 0, ", saw ", gpu.next);
    }
}
