// The GPU clock's device code (gpu/vk/vk_gpu_clock.cpp, cut whole) against a made-up system: each system call it makes is
// linked to a recorder here (--wrap, tests.cmake) and checked call by call in each branch: the render node opened read-write
// and close-on-exec, checked before use, closed once; amdgpu's context and state asked with the kernel's numbers; the level
// read and closed once; nothing opened where the setting or the device says no. OLD_DRM: built after a pre-5.18 amdgpu_drm.h.
#ifdef OLD_DRM
#include <drm/amdgpu_drm.h>
#undef AMDGPU_CTX_OP_GET_STABLE_PSTATE
#undef AMDGPU_CTX_OP_SET_STABLE_PSTATE
#undef AMDGPU_CTX_STABLE_PSTATE_FLAGS_MASK
#undef AMDGPU_CTX_STABLE_PSTATE_NONE
#undef AMDGPU_CTX_STABLE_PSTATE_STANDARD
#undef AMDGPU_CTX_STABLE_PSTATE_MIN_SCLK
#undef AMDGPU_CTX_STABLE_PSTATE_MIN_MCLK
#undef AMDGPU_CTX_STABLE_PSTATE_PEAK
#endif
#include <cstdint>

// (what vk_gpu_clock.cpp reads of the renderer, made up: the few Vulkan types, the device, the log, the gpu_clock setting)
typedef struct VkPhysicalDevice_T* VkPhysicalDevice;
typedef uint32_t VkBool32;
enum VkStructureType {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 = 1000059001,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT = 1000353000,
};
enum VkPhysicalDeviceType {
    VK_PHYSICAL_DEVICE_TYPE_OTHER = 0,
    VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1,
    VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2,
};
struct VkPhysicalDeviceProperties {
    uint32_t apiVersion, driverVersion, vendorID, deviceID;
    VkPhysicalDeviceType deviceType;
    char deviceName[256];
};
struct VkPhysicalDeviceProperties2 {
    VkStructureType sType;
    void* pNext;
    VkPhysicalDeviceProperties properties;
};
struct VkPhysicalDeviceDrmPropertiesEXT {
    VkStructureType sType;
    void* pNext;
    VkBool32 hasPrimary, hasRender;
    int64_t primaryMajor, primaryMinor, renderMajor, renderMinor;
};
void vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical, VkPhysicalDeviceProperties2* p);
namespace mkwvk {
struct Settings {
    int32_t gpu_clock = 0;   // (0 Auto, 1 Off, 2 Peak, 3 legacy Standard, 4 legacy Adaptive, 5 Maximum)
};
const Settings& settings_start();
struct DevicePolicy {
    bool gpu_clock_adapt = false;
};
struct Device {
    VkPhysicalDevice physical = nullptr;
    VkPhysicalDeviceProperties props{};
    DevicePolicy policy;
};
extern Device dev;
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
bool replay_render_thread_on();
} // namespace mkwvk

#include <cstddef>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <algorithm>
#include <time.h>
#include <unistd.h>
#include <sys/sysmacros.h>

#include "cut/gpu_clock_device.inc"
#include "gpu_clock_mutant.h"   // (a mutant's run: the line that proves its own check failed)

namespace {

// (the made-up system: the render node's file and its checks, amdgpu's answers, the power level's file)
constexpr int kFd = 900;   // (the render node's descriptor)
constexpr unsigned long kCtxIoctl = 0xC0106442UL;   // (DRM_IOCTL_AMDGPU_CTX: _IOWR('d', 0x42, 16 bytes), as the kernel has it)
constexpr unsigned long kVersionIoctl = 0xC0406400UL;   // (DRM_IOCTL_VERSION: _IOWR('d', 0x00, 64 bytes) on a 64-bit system)
constexpr unsigned long kInfoIoctl = 0x40206445UL;   // (DRM_IOCTL_AMDGPU_INFO: _IOW('d', 0x45, 32 bytes), as the kernel has it)
static_assert(mkwvk::kIoctlAmdgpuInfo == kInfoIoctl, "vk_gpu_clock.cpp's DRM_IOCTL_AMDGPU_INFO");
// (struct drm_amdgpu_info's layout and the device info's offsets as the kernel's uapi gives them, checked where its header
// is missing too: return_pointer at 0, return_size at 8, query at 12, 32 bytes; cu_active_number 48, ids_flags 136,
// vram_bit_width 180; AMDGPU_INFO_DEV_INFO 0x16, AMDGPU_IDS_FLAGS_FUSION 1)
static_assert(sizeof(mkwvk::Info) == 32 && offsetof(mkwvk::Info, pointer) == 0 && offsetof(mkwvk::Info, size) == 8 &&
                  offsetof(mkwvk::Info, query) == 12 && mkwvk::kCusAt == 48 && mkwvk::kFlagsAt == 136 && mkwvk::kBusAt == 180 &&
                  mkwvk::kInfoDevice == 0x16 && mkwvk::kFusion == 1,
              "vk_gpu_clock.cpp's device-info query is the kernel's uapi");
#if __has_include(<drm/amdgpu_drm.h>)
#include <drm/amdgpu_drm.h>
static_assert(DRM_IOCTL_AMDGPU_INFO == mkwvk::kIoctlAmdgpuInfo && sizeof(struct drm_amdgpu_info) == sizeof(mkwvk::Info) &&
                  offsetof(struct drm_amdgpu_info, return_pointer) == offsetof(mkwvk::Info, pointer) &&
                  offsetof(struct drm_amdgpu_info, return_size) == offsetof(mkwvk::Info, size) &&
                  offsetof(struct drm_amdgpu_info, query) == offsetof(mkwvk::Info, query) &&
                  AMDGPU_INFO_DEV_INFO == mkwvk::kInfoDevice && AMDGPU_IDS_FLAGS_FUSION == mkwvk::kFusion &&
                  offsetof(struct drm_amdgpu_info_device, cu_active_number) == mkwvk::kCusAt &&
                  offsetof(struct drm_amdgpu_info_device, ids_flags) == mkwvk::kFlagsAt &&
                  offsetof(struct drm_amdgpu_info_device, vram_bit_width) == mkwvk::kBusAt,
              "vk_gpu_clock.cpp's device-info query is the kernel's");
#endif
static_assert(sizeof(void*) != 8 || mkwvk::kIoctlVersion == kVersionIoctl, "vk_gpu_clock.cpp's DRM_IOCTL_VERSION");
#if __has_include(<drm/drm.h>)
#include <drm/drm.h>
#include <cstddef>
static_assert(DRM_IOCTL_VERSION == mkwvk::kIoctlVersion && sizeof(struct drm_version) == sizeof(mkwvk::Version) &&
                  offsetof(struct drm_version, name_len) == offsetof(mkwvk::Version, name_len) &&
                  offsetof(struct drm_version, name) == offsetof(mkwvk::Version, name),
              "vk_gpu_clock.cpp's Version is the kernel's struct drm_version");
#endif
const char* const kLevelPath = "/sys/dev/char/226:128/device/power_dpm_force_performance_level";
const char* const kNodePath = "/dev/dri/renderD128";
const char* const kSysVendor = "/sys/devices/virtual/dmi/id/sys_vendor";
const char* const kBoardVendor = "/sys/devices/virtual/dmi/id/board_vendor";
const char* const kProductName = "/sys/devices/virtual/dmi/id/product_name";
struct System {
    int lock_error = ENOENT;
    int fd = kFd;                   // (the render node's descriptor: 0 is one too)
    int refusal = EPERM;            // (the errno amdgpu's refusals give)
    bool refuse_peak = false;       // (the peak alone refused)
    bool no_thread = false;         // (pthread_create refuses: a task limit)
    bool has_render = true;
    int64_t major = 226, minor = 128;   // (the render node's numbers VK_EXT_physical_device_drm gives, and its file's)
    uint32_t ctx_id = 7;                // (the context amdgpu makes)
    bool open_fails = false, fstat_fails = false, is_char = true, wrong_device = false, wrong_major = false;
    mode_t mode = 0666;                 // (the render node's permissions: 0660 where a group gives the access)
    bool ctx_refused = false, state_refused = false;
    std::string driver = "amdgpu";      // (the node's driver's name, as DRM_IOCTL_VERSION gives it; empty: the call refused)
    bool level_file = true, level_empty = false;
    std::string level = "auto";
    bool has_primary = true;            // (the primary node too, 226:0, as the Deck's GPU has it)
    std::vector<std::string> reads;     // (the level file's next reads, in turn, before `level`: "(none)" no file, "" empty,
                                        // "(torn)<text>": fgets copies <text> and then fails, as an I/O error after a part)
    // (adaptive off the Deck: amdgpu's device info, as DRM_IOCTL_AMDGPU_INFO answers it, and the files and folders the
    // handheld APU check reads; by default an APU, 12 units, 128 bits, no battery and no power file: not handheld-class)
    bool info_refused = false;
    uint64_t ids_flags = 0x7;   // (AMDGPU_IDS_FLAGS_FUSION | PREEMPTION | TMZ, as amdgpu_kms.c sets them on an APU)
    std::map<std::string, int> reads_left;   // (a handheld check's file opened that many times, then gone: unplugged)
    std::map<std::string, int> open_errors, read_errors;   // (a file whose fopen, or whose fgets, fails with this errno)
    std::map<std::string, int> absent_for;   // (a file not there for that many opens, then there: a supply being added)
    int fds_open = 0, dirs_open = 0;          // (the node's descriptors and the folders open now)
    uint32_t cus = 12, bus_bits = 128;
    std::map<std::string, std::string> files;               // (a file's one line)
    std::map<std::string, std::vector<std::string>> dirs;   // (a folder's entries, in readdir's order)
    std::map<std::string, int> dir_errors, list_errors;   // (a folder whose opendir fails, or whose readdir fails after its
                                                         // entries, with this errno)
};
System sys;
std::mutex mu;
std::vector<std::string> calls, logs;
int opened = 0;                 // (the streams opened so far: each by its number in the trace, from 1)
// (the clock's skew when the standard was first asked after a peak, in this case: the time at the peak its log says; -1
// before. A later try's skew is not the logged one's)
std::atomic<int64_t> skew_at_standard{-1};
std::atomic<bool> peak_asked{false};
std::map<FILE*, std::unique_ptr<std::string>> stream_bytes;   // (a made-up stream's bytes, freed at its fclose)
std::map<FILE*, int> streams;   // (the streams open now, by their numbers; a closed one's address may come back for another)
std::map<FILE*, int> gone;      // (the streams closed, by their numbers, until the address comes back)
std::map<FILE*, std::string> torn;   // (a stream whose fgets copies this and fails)
std::map<FILE*, int> read_fails;      // (a stream whose fgets fails with this errno: System::read_errors)
std::string level_text;         // (the level file's bytes as the last fopen gave them)

void record(const std::string& s) {
    std::lock_guard lk(mu);
    calls.push_back(s);
}
std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[512];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}
int folders_left = 0;   // (cases that left a folder open: each case's opendir closed again before the next starts)
void reset(const System& s = System()) {
    std::lock_guard lk(mu);
    if (sys.dirs_open) folders_left++;
    sys = s;
    calls.clear(), logs.clear();
    skew_at_standard.store(-1), peak_asked.store(false);
}

} // namespace

// (the renderer's pieces vk_gpu_clock.cpp reads, declared above)
namespace mkwvk {
Device dev;
Settings the_settings;
bool render_thread = false;
const Settings& settings_start() { return the_settings; }
bool replay_render_thread_on() { return render_thread; }
void logf(const char* f, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, f);
    vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    std::lock_guard lk(mu);
    logs.push_back(b);
}
} // namespace mkwvk

void vkGetPhysicalDeviceProperties2(VkPhysicalDevice physical, VkPhysicalDeviceProperties2* p) {
    record(fmt("vkGetPhysicalDeviceProperties2 %p sType %d", (void*)physical, (int)p->sType));
    if (p->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2) return;   // (not the structure the call takes)
    for (auto* n = (VkPhysicalDeviceDrmPropertiesEXT*)p->pNext; n; n = (VkPhysicalDeviceDrmPropertiesEXT*)n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT) {
            n->hasRender = sys.has_render;
            n->hasPrimary = sys.has_primary;
            n->primaryMajor = 226, n->primaryMinor = 0;
            n->renderMajor = sys.major, n->renderMinor = sys.minor;
        }
}

// (the system's calls, wrapped: tests.cmake links with --wrap=<each>)
// (threads: the code's own recorded and followed to their return; the test's own made with own_thread)
std::atomic<bool> making_own{false};   // (the test making a thread of its own: not recorded, not followed)
std::atomic<int> code_threads_ended{0};
thread_local bool code_thread = false;   // (this thread is one the code under test made)
// (the rule's tick, as the cut sets it (cuts.toml gpu_clock_device: the code's 500 ms, scaled by 1/20 so the check runs in
// seconds), and the game's timed waits scaled alike (40 ms in 500): each tick holds as many waits as in the game, so the
// rule's looks read the same shares. Its times in ns (the settling, the hold) are the code's own)
constexpr int kTickMs = 25;
constexpr int kWaitMs = 2;
std::mutex events_mu;
std::string events;   // (the code's threads' sleeps and clock reads in order: 'S' a sleep of a tick (kTickMs), 's' another, 'C' a read)
void event(char c) {
    std::lock_guard lk(events_mu);
    if (!(c == 'C' && !events.empty() && events.back() == 'C')) events.push_back(c);
}
struct Start {
    void* (*f)(void*);
    void* arg;
};
void* code_thread_main(void* p) {
    const Start s = *(Start*)p;
    delete (Start*)p;
    code_thread = true;
    void* r = s.f(s.arg);
    code_threads_ended.fetch_add(1);   // (after its last statement, std::thread's state gone with it)
    return r;
}
template <class F>
std::thread own_thread(F f) {
    making_own.store(true);
    std::thread th(std::move(f));
    making_own.store(false);
    return th;
}

extern "C" {
char* __real_fgets(char* s, int n, FILE* f);
int __real_fclose(FILE* f);
size_t __real_fread(void* ptr, size_t size, size_t count, FILE* f);

int __wrap_open(const char* path, int flags, ...) {
    record(fmt("open %s %#x", path, flags));
    if (sys.open_fails || path != fmt("/dev/dri/renderD%lld", (long long)sys.minor)) {
        errno = EACCES;
        return -1;
    }
    sys.fds_open++;
    return sys.fd;
}
int __wrap_fstat(int fd, struct stat* st) {
    record(fmt("fstat %d", fd));
    if (fd != sys.fd || sys.fstat_fails) {
        errno = EBADF;
        return -1;
    }
    memset(st, 0, sizeof *st);
    st->st_mode = sys.is_char ? S_IFCHR | sys.mode : S_IFREG | 0644;
    const unsigned major = (unsigned)sys.major, minor = (unsigned)sys.minor;
    st->st_rdev = sys.wrong_device ? makedev(major, minor + 1) : sys.wrong_major ? makedev(major + 1, minor) : makedev(major, minor);
    return 0;
}
int ioctl_answer(int fd, unsigned long req, const uint32_t* in, unsigned char* arg);
extern std::atomic<int64_t> skew;
int __wrap_ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    unsigned char* arg = (unsigned char*)va_arg(ap, void*);   // (as glibc's ioctl reads it: the request's pointer)
    va_end(ap);
    uint32_t in[4] = {};
    if (req == kInfoIoctl) {   // (amdgpu's device info: its size and query recorded, the answer written as the kernel does)
        uint32_t size, query;   // (at struct drm_amdgpu_info's offsets, not through the renderer's struct)
        memcpy(&size, arg + 8, 4), memcpy(&query, arg + 12, 4);
        const int r = ioctl_answer(fd, req, in, arg);
        const int e = errno;
        record(fmt("ioctl %d %#lx info size=%u query=%#x", fd, req, size, query));
        errno = e;
        return r;
    }
    if (req == kCtxIoctl) memcpy(in, arg, sizeof in);
    if (req == kCtxIoctl && in[0] == 6 && in[1] == 4) peak_asked.store(true);
    if (req == kCtxIoctl && in[0] == 6 && in[1] == 1 && peak_asked.load()) {
        int64_t unset = -1;
        skew_at_standard.compare_exchange_strong(unset, skew.load());
    }
    const int r = ioctl_answer(fd, req, in, arg);
    const int e = errno;
    record(fmt("ioctl %d %#lx op=%u flags=%u ctx=%u prio=%d", fd, req, in[0], in[1], in[2], (int32_t)in[3]));
    errno = e;
    return r;
}
// (the made-up driver: its answer, and its level changed by a state asked)
int ioctl_answer(int fd, unsigned long req, const uint32_t* in, unsigned char* arg) {
    if (fd == sys.fd && req == kVersionIoctl) {   // (DRM's own: the driver's name, as much as the caller made room for)
        if (sys.driver.empty()) return errno = EINVAL, -1;
        mkwvk::Version* v = (mkwvk::Version*)(void*)arg;
        memcpy(v->name, sys.driver.data(), std::min(v->name_len, sys.driver.size()));
        v->name_len = sys.driver.size();
        return 0;
    }
    if (fd == sys.fd && req == kInfoIoctl) {   // (the fields read, each where the caller made room for it)
        uint64_t pointer;
        uint32_t size, query;   // (struct drm_amdgpu_info: return_pointer at 0, return_size at 8, query at 12)
        memcpy(&pointer, arg, 8), memcpy(&size, arg + 8, 4), memcpy(&query, arg + 12, 4);
        if (sys.info_refused || query != 0x16) return errno = EINVAL, -1;
        unsigned char* out = (unsigned char*)(uintptr_t)pointer;
        if (size >= 48 + 4) memcpy(out + 48, &sys.cus, 4);
        if (size >= 136 + 8) memcpy(out + 136, &sys.ids_flags, 8);
        if (size >= 180 + 4) memcpy(out + 180, &sys.bus_bits, 4);
        return 0;
    }
    if (fd != sys.fd || req != kCtxIoctl) {
        errno = ENOTTY;
        return -1;
    }
    if (in[0] == 1) {   // (AMDGPU_CTX_OP_ALLOC_CTX: out.alloc.ctx_id)
        if (sys.ctx_refused) return errno = sys.refusal, -1;
        const uint32_t out[2] = {sys.ctx_id, 0};
        memcpy(arg, out, sizeof out);
        return 0;
    }
    if (in[0] == 6) {   // (AMDGPU_CTX_OP_SET_STABLE_PSTATE: the driver's level follows the state)
        if (sys.state_refused || (sys.refuse_peak && in[1] == 4)) return errno = sys.refusal, -1;
        std::lock_guard lk(mu);
        sys.level = in[1] == 4 ? "profile_peak" : in[1] == 1 ? "profile_standard" : "auto";
        return 0;
    }
    return errno = EINVAL, -1;
}
std::mutex slept_mu;
std::atomic<int> sampling_at_sleep{0};   // (the code's threads' sleeps with the game's waits sampled, gpu_clock_adapting)
std::vector<int64_t> slept;   // (each sleep asked, in ms: the test's threads' and the rule's)
int __real_nanosleep(const struct timespec* req, struct timespec* rem);
int __wrap_nanosleep(const struct timespec* req, struct timespec* rem) {
    const int64_t ms = int64_t(req->tv_sec) * 1000 + req->tv_nsec / 1000000;
    {
        std::lock_guard lk(slept_mu);
        slept.push_back(ms);
    }
    if (code_thread) {
        event(ms == kTickMs ? 'S' : 's');
        if (mkwvk::gpu_clock_adapting.load()) sampling_at_sleep.fetch_add(1);
    }
    return __real_nanosleep(req, rem);
}
std::atomic<int64_t> skew{0};   // (ns added to the monotonic clock: the rule's time moved on)
int __real_clock_gettime(clockid_t c, struct timespec* ts);
int __wrap_clock_gettime(clockid_t c, struct timespec* ts) {
    const int r = __real_clock_gettime(c, ts);
    if (code_thread) event('C');
    if (r == 0 && c == CLOCK_MONOTONIC) {
        const int64_t ns = int64_t(ts->tv_sec) * 1000000000 + ts->tv_nsec + skew.load();
        ts->tv_sec = ns / 1000000000, ts->tv_nsec = ns % 1000000000;
    }
    return r;
}
int __wrap_close(int fd) {
    record(fmt("close %d", fd));
    if (fd == sys.fd) sys.fds_open--;
    return fd == sys.fd ? 0 : (errno = EBADF, -1);
}
FILE* __wrap_fopen(const char* path, const char* mode) {
    std::lock_guard lk(mu);
    if (const auto a = sys.absent_for.find(path); a != sys.absent_for.end() && a->second > 0) {   // (not there yet)
        a->second--;
        calls.push_back(fmt("fopen %s %s (none)", path, mode));
        errno = ENOENT;
        return nullptr;
    }
    if (const auto e = sys.open_errors.find(path); e != sys.open_errors.end()) {   // (there, but not to be opened)
        calls.push_back(fmt("fopen %s %s (errno %d)", path, mode, e->second));
        errno = e->second;
        return nullptr;
    }
    const bool level_path = path == fmt("/sys/dev/char/%lld:%lld/device/power_dpm_force_performance_level",
                                        (long long)sys.major, (long long)sys.minor);
    std::string text = sys.level;
    bool file = sys.level_file, empty = sys.level_empty;
    if (level_path && !sys.reads.empty()) {   // (a scripted read)
        text = sys.reads.front();
        sys.reads.erase(sys.reads.begin());
        file = text != "(none)", empty = text.empty();
    }
    const bool tear = level_path && text.rfind("(torn)", 0) == 0;
    if (tear) text = text.substr(6);
    auto other = sys.files.find(path);   // (a file of the handheld APU check)
    if (other != sys.files.end() && sys.reads_left.count(path) && sys.reads_left[path]-- <= 0) other = sys.files.end();
    if (!level_path && other != sys.files.end()) text = other->second, file = true, empty = false;
    const bool ours = (level_path && file) || other != sys.files.end();
    FILE* f = nullptr;
    std::unique_ptr<std::string> bytes;
    if (ours) {
        bytes = std::make_unique<std::string>(empty ? "" : text + "\n");   // (the stream's bytes, alive until its fclose)
        f = fmemopen(bytes->data(), bytes->size(), "r");   // (a zero-length stream for the empty file: glibc's since 2.22)
    }
    if (f && bytes) stream_bytes[f] = std::move(bytes);
    const int n = f ? ++opened : 0;
    if (f) streams[f] = n, gone.erase(f);
    if (f && tear) torn[f] = text;
    if (f) read_fails.erase(f);
    if (f && sys.read_errors.count(path)) read_fails[f] = sys.read_errors[path];
    calls.push_back(f ? fmt("fopen %s %s #%d", path, mode, n) : fmt("fopen %s %s (none)", path, mode));
    if (!f) errno = ENOENT;
    return f;
}
char* __wrap_fgets(char* s, int n, FILE* f) {
    {
        std::lock_guard lk(mu);
        if (!streams.count(f)) {
            calls.push_back(gone.count(f) ? fmt("fgets #%d after its fclose", gone[f]) : fmt("fgets (not opened) %d", n));
            return nullptr;
        }
        calls.push_back(fmt("fgets #%d %d", streams[f], n));
        if (read_fails.count(f)) return errno = read_fails[f], nullptr;   // (the read refused: a device going away)
        if (torn.count(f) && n > 0) {   // (the part copied, then the error: the buffer's bytes not a line)
            const std::string& part = torn[f];
            const size_t k = std::min(part.size(), (size_t)n - 1);
            memcpy(s, part.data(), k);
            s[k] = 0;
            errno = EIO;
            return nullptr;
        }
    }
    return __real_fgets(s, n, f);
}
// (a stream read with fread: the Deck identity (host/deck_identity.h) reads its DMI files so; recorded like fgets)
size_t __wrap_fread(void* ptr, size_t size, size_t count, FILE* f) {
    {
        std::lock_guard lk(mu);
        if (!streams.count(f)) {
            calls.push_back(gone.count(f) ? fmt("fread #%d after its fclose", gone[f]) : "fread (not opened)");
            return 0;
        }
        calls.push_back(fmt("fread #%d %zu %zu", streams[f], size, count));
        if (read_fails.count(f)) return errno = read_fails[f], 0;
    }
    return __real_fread(ptr, size, count, f);
}
int __wrap_fclose(FILE* f) {
    {
        std::lock_guard lk(mu);
        if (!streams.count(f)) {
            calls.push_back(gone.count(f) ? fmt("fclose #%d again", gone[f]) : "fclose (not opened)");
            return EOF;
        }
        calls.push_back(fmt("fclose #%d", streams[f]));
        gone[f] = streams[f];
        streams.erase(f);
        torn.erase(f);
    }
    const int r = __real_fclose(f);
    std::lock_guard lk(mu);
    stream_bytes.erase(f);   // (after the stream is closed: its bytes no longer read)
    return r;
}
// (a thread: the harness's own, and the rule's unless the case has none to give)
int __real_pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg);
int __wrap_pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg) {
    if (sys.no_thread) {
        record("pthread_create refused");
        return EAGAIN;
    }
    if (making_own.load()) return __real_pthread_create(t, a, f, arg);
    record("pthread_create");
    Start* start = new Start{f, arg};
    const int r = __real_pthread_create(t, a, code_thread_main, start);
    if (r != 0) delete start;   // (no thread made: none to take it)
    return r;
}
// (the other ways to the same files and descriptors: none is the code's)
#define NOT_OURS(ret, name, args, fail)                                                                                    \
    ret __wrap_##name args {                                                                                               \
        record("unexpected " #name);                                                                                       \
        return fail;                                                                                                       \
    }
int __wrap_openat(int dir, const char* path, int flags, ...) {
    if (dir != AT_FDCWD || path != fmt("/run/user/%lu/longshot-deck-gpu.lock", (unsigned long)getuid()) ||
        flags != (O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK))
        record("unexpected openat");
    errno = sys.lock_error;
    return -1;
}
NOT_OURS(int, open64, (const char*, int, ...), -1)
NOT_OURS(int, creat, (const char*, mode_t), -1)
NOT_OURS(int, access, (const char*, int), -1)
NOT_OURS(int, faccessat, (int, const char*, int, int), -1)
NOT_OURS(int, euidaccess, (const char*, int), -1)
NOT_OURS(int, eaccess, (const char*, int), -1)
NOT_OURS(int, statx, (int, const char*, int, unsigned, void*), -1)
NOT_OURS(ssize_t, readlink, (const char*, char*, size_t), -1)
NOT_OURS(ssize_t, readlinkat, (int, const char*, char*, size_t), -1)
// (the folders the handheld APU check lists: opened and closed recorded, the entries from sys.dirs)
struct FakeDir {
    std::string path;
    std::vector<std::string> names;
    size_t at = 0;
    dirent entry{};
    int fail = 0;   // (readdir's errno after the entries: System::list_errors)
};
DIR* __wrap_opendir(const char* path) {
    std::lock_guard lk(mu);
    const auto it = sys.dirs.find(path);
    const auto refused = sys.dir_errors.find(path);
    if (refused != sys.dir_errors.end()) {
        calls.push_back(fmt("opendir %s (refused)", path));
        return errno = refused->second, nullptr;
    }
    calls.push_back(fmt("opendir %s%s", path, it == sys.dirs.end() ? " (none)" : ""));
    if (it == sys.dirs.end()) return errno = ENOENT, nullptr;
    sys.dirs_open++;
    const auto cut = sys.list_errors.find(path);
    return (DIR*)(void*)new FakeDir{path, it->second, 0, dirent{}, cut == sys.list_errors.end() ? 0 : cut->second};
}
dirent* __wrap_readdir(DIR* dir) {
    FakeDir* d = (FakeDir*)(void*)dir;
    if (d->at >= d->names.size()) {
        if (d->fail) errno = d->fail;   // (the real readdir leaves errno as it was at its end, and sets it on a failure)
        return nullptr;
    }
    d->entry = dirent{};
    snprintf(d->entry.d_name, sizeof d->entry.d_name, "%s", d->names[d->at++].c_str());
    return &d->entry;
}
int __wrap_closedir(DIR* dir) {
    FakeDir* d = (FakeDir*)(void*)dir;
    record("closedir " + d->path);
    sys.dirs_open--;
    delete d;
    return 0;
}
NOT_OURS(DIR*, fdopendir, (int), nullptr)
NOT_OURS(void*, readdir64, (DIR*), nullptr)
NOT_OURS(int, scandir, (const char*, void*, void*, void*), -1)
NOT_OURS(char*, realpath, (const char*, char*), nullptr)
NOT_OURS(int, stat64, (const char*, void*), -1)
NOT_OURS(int, lstat64, (const char*, void*), -1)
NOT_OURS(int, fstat64, (int, void*), -1)
NOT_OURS(int, fstatat64, (int, const char*, void*, int), -1)
NOT_OURS(int, __xstat, (int, const char*, void*), -1)
NOT_OURS(int, __xstat64, (int, const char*, void*), -1)
NOT_OURS(int, __lxstat, (int, const char*, void*), -1)
NOT_OURS(int, __lxstat64, (int, const char*, void*), -1)
NOT_OURS(int, __fxstat, (int, int, void*), -1)
NOT_OURS(int, __fxstat64, (int, int, void*), -1)
NOT_OURS(int, __fxstatat, (int, int, const char*, void*, int), -1)
NOT_OURS(int, __fxstatat64, (int, int, const char*, void*, int), -1)
NOT_OURS(int, clock_nanosleep, (clockid_t, int, const void*, void*), -1)
NOT_OURS(int, usleep, (unsigned), -1)
NOT_OURS(unsigned, sleep, (unsigned), 0)
NOT_OURS(off_t, lseek, (int, off_t, int), -1)
NOT_OURS(off_t, lseek64, (int, off_t, int), -1)
NOT_OURS(int, fsync, (int), -1)
NOT_OURS(int, fdatasync, (int), -1)
NOT_OURS(int, ftruncate, (int, off_t), -1)
NOT_OURS(ssize_t, readv, (int, const void*, int), -1)
NOT_OURS(ssize_t, writev, (int, const void*, int), -1)
NOT_OURS(int, flock, (int, int), -1)
NOT_OURS(ssize_t, read, (int, void*, size_t), -1)
NOT_OURS(ssize_t, write, (int, const void*, size_t), -1)
NOT_OURS(ssize_t, pread, (int, void*, size_t, off_t), -1)
NOT_OURS(ssize_t, pwrite, (int, const void*, size_t, off_t), -1)
NOT_OURS(int, dup, (int), -1)
NOT_OURS(int, dup2, (int, int), -1)
NOT_OURS(int, dup3, (int, int, int), -1)
NOT_OURS(int, fcntl, (int, int, ...), -1)
NOT_OURS(long, syscall, (long, ...), -1)
NOT_OURS(FILE*, fopen64, (const char*, const char*), nullptr)
NOT_OURS(FILE*, fdopen, (int, const char*), nullptr)
NOT_OURS(FILE*, freopen, (const char*, const char*, FILE*), nullptr)
NOT_OURS(int, fgetc, (FILE*), EOF)
NOT_OURS(int, getc, (FILE*), EOF)
NOT_OURS(ssize_t, getline, (char**, size_t*, FILE*), -1)
NOT_OURS(int, fstatat, (int, const char*, struct stat*, int), -1)
NOT_OURS(int, stat, (const char*, struct stat*), -1)
NOT_OURS(int, lstat, (const char*, struct stat*), -1)
} // extern "C"

namespace {

int failures = 0;
// (GPU_CLOCK_DEVICE_FIRST_FAILURE=1, to run a negative control (cuts.toml's mutants) by hand: the run ends at the first check
// that fails, as a failure there is all a control needs; a run without it checks every case)
const bool first_failure_ends = [] {
    const char* v = getenv("GPU_CLOCK_DEVICE_FIRST_FAILURE");
    return v && !strcmp(v, "1");
}();
// (a negative control that names the check meant to catch it, its GPU_CLOCK_MUTANT_CATCH (cuts.toml): the run ends at its
// first failure, which prints the line the mutant's `output` asks for only where that failure's line holds the text
// (gpu_clock_mutant.h); a failure at another check, a crash or any other end comes without it: reported not caught)
// (a check failed, its FAIL line printed: counted, and the run ended there under first_failure_ends or a mutant's catch)
void failed(const std::string& line) {
    failures++;
#ifdef GPU_CLOCK_MUTANT_CATCH
    if (line.find(GPU_CLOCK_MUTANT_CATCH) != std::string::npos) gpu_clock_mutant::caught();
    printf("NOT CAUGHT HERE: the first failure is not the check meant to catch this mutant (%s)\n", GPU_CLOCK_MUTANT_CATCH);
    fflush(nullptr);
    _exit(1);
#endif
    if (first_failure_ends) {
        fflush(stdout);
        fflush(stderr);
        _exit(1);
    }
}
void check(bool ok, const std::string& what) {
    if (!ok) {
        printf("FAIL  %s\n", what.c_str());
        failed("FAIL  " + what);
    }
}
// (a rule's thread that missed its deadline may still run: the test stops here, before another case or the teardown
// can meet it)
void must(bool ok, const std::string& what) {
    if (ok) return;
    printf("FAIL  %s (stopped here: the rule's thread may still run)\n", what.c_str());
    failed("FAIL  " + what + " (stopped here: the rule's thread may still run)");
    fflush(stdout);
    fflush(stderr);
    _exit(1);
}
std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += "\n        " + x;
    return s;
}
// (the calls since the last reset, exactly these, in this order; #n: the n-th stream opened in the whole run)
void calls_are(const std::string& what, const std::vector<std::string>& want) {
    std::lock_guard lk(mu);
    if (calls != want) {
        printf("FAIL  %s: the calls were%s\n      not%s\n", what.c_str(), joined(calls).c_str(), joined(want).c_str());
        failed("FAIL  " + what + ": the calls were");
    }
}
bool logged(const char* part);
// (the code's threads ended `count` times, up to `ms`)
bool code_threads_end(int count, int ms) {
    for (int i = 0; i < ms / 50 && code_threads_ended.load() < count; i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return code_threads_ended.load() >= count;
}
// (a line another thread writes after the call the test saw: looked for until it comes, up to 5 s)
bool logged_soon(const char* part, int ms = 5000) {
    for (int i = 0; i < ms / 50 && !logged(part); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return logged(part);
}
// (the calls end with `last`, up to `ms`)
bool calls_reach(const std::string& last, int ms) {   // (the call anywhere in the trace: a thread may go on past it)
    for (int i = 0;; i++) {
        {
            std::lock_guard lk(mu);
            if (std::find(calls.begin(), calls.end(), last) != calls.end()) return true;
        }
        if (i >= ms / 50) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
// (the trace after the first `first`, up to and with the first `last` after it)
void calls_between_are(const std::string& what, const std::string& first, const std::string& last,
                       const std::vector<std::string>& want) {
    std::lock_guard lk(mu);
    auto from = std::find(calls.begin(), calls.end(), first);
    if (from != calls.end()) from++;
    const auto end = std::find(from, calls.end(), last);
    const std::vector<std::string> got(from, end == calls.end() ? end : end + 1);
    if (got != want) {
        printf("FAIL  %s: the calls were%s\n      not%s\n", what.c_str(), joined(got).c_str(), joined(want).c_str());
        failed("FAIL  " + what + ": the calls were");
    }
}
// (the trace up to and with the first `last`: what a thread did after it is the next check's)
void calls_through_are(const std::string& what, const std::string& last, const std::vector<std::string>& want) {
    std::lock_guard lk(mu);
    const auto end = std::find(calls.begin(), calls.end(), last);
    const std::vector<std::string> got(calls.begin(), end == calls.end() ? end : end + 1);
    if (got != want) {
        printf("FAIL  %s: the calls were%s\n      not%s\n", what.c_str(), joined(got).c_str(), joined(want).c_str());
        failed("FAIL  " + what + ": the calls were");
    }
}
bool logged(const char* part) {
    std::lock_guard lk(mu);
    for (const auto& l : logs)
        if (l.find(part) != std::string::npos) return true;
    return false;
}
// (the number a log line gives right after `part`, -1 where none)
long logged_number(const char* part) {
    std::lock_guard lk(mu);
    for (const auto& l : logs) {
        const size_t at = l.find(part);
        if (at != std::string::npos) return strtol(l.c_str() + at + strlen(part), nullptr, 10);
    }
    return -1;
}
int stream() { return opened + 1; }   // (the number the next stream opened gets)
std::string level_read(int n, int size, const char* path = kLevelPath) {
    return fmt("fopen %s r #%d", path, n) + "|" + fmt("fgets #%d %d", n, size) + "|" + fmt("fclose #%d", n);
}
std::vector<std::string> seq(std::initializer_list<std::string> parts) {   // (each part's | split into calls)
    std::vector<std::string> v;
    for (const auto& p : parts)
        for (size_t at = 0;;) {
            const size_t bar = p.find('|', at);
            v.push_back(p.substr(at, bar == std::string::npos ? bar : bar - at));
            if (bar == std::string::npos) break;
            at = bar + 1;
        }
    return v;
}
const std::string kOpen = fmt("open %s %#x", kNodePath, O_RDWR | O_CLOEXEC), kFstat = fmt("fstat %d", kFd),
                  kClose = fmt("close %d", kFd), kAlloc = fmt("ioctl %d %#lx op=1 flags=0 ctx=0 prio=0", kFd, kCtxIoctl),
                  kVersion = fmt("ioctl %d %#lx op=0 flags=0 ctx=0 prio=0", kFd, kVersionIoctl);
std::string pstate(unsigned flags, int fd = kFd, uint32_t ctx = 7) {
    return fmt("ioctl %d %#lx op=6 flags=%u ctx=%u prio=0", fd, kCtxIoctl, flags, ctx);
}
std::string alloc_on(int fd) { return fmt("ioctl %d %#lx op=1 flags=0 ctx=0 prio=0", fd, kCtxIoctl); }
std::string version_on(int fd) { return fmt("ioctl %d %#lx op=0 flags=0 ctx=0 prio=0", fd, kVersionIoctl); }
std::string vk_props() {
    return fmt("vkGetPhysicalDeviceProperties2 %p sType %d", (void*)mkwvk::dev.physical, (int)VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
}
// (adaptive off the Deck, the handheld APU check: the node opened and checked as for the context, amdgpu's device info
// asked for its first 184 bytes (to vram_bit_width) and the node closed; then the batteries' folder and the card's hwmon
// folder, each as the case gives them)
const char* const kSupplies = "/sys/class/power_supply";
const char* const kHwmon = "/sys/dev/char/226:128/device/hwmon";
const std::string kInfo = fmt("ioctl %d %#lx info size=184 query=0x16", kFd, kInfoIoctl);
std::string none_in(const char* dir) { return fmt("opendir %s (none)", dir); }
std::string probe(const std::string& supplies = none_in(kSupplies), const std::string& hwmon = none_in(kHwmon)) {
    return kOpen + "|" + kFstat + "|" + kVersion + "|" + kInfo + "|" + kClose + "|" + supplies + "|" + hwmon;
}
std::string line_read(const std::string& path, int n, int size) {   // (a file's line: opened, read, closed)
    return fmt("fopen %s r #%d|fgets #%d %d|fclose #%d", path.c_str(), n, n, size, n);
}
std::string no_file(const std::string& path) { return fmt("fopen %s r (none)", path.c_str()); }
// (a file the Deck identity reads with fread: opened, read (63 bytes at most), closed)
std::string file_read(const std::string& path, int n) {
    return fmt("fopen %s r #%d", path.c_str(), n) + "|" + fmt("fread #%d 1 63", n) + "|" + fmt("fclose #%d", n);
}
// (the Deck identity's read where the DMI folder is not there (Windows, most containers and VMs): no model name)
std::string no_dmi() { return no_file(kSysVendor) + "|" + no_file(kBoardVendor) + "|" + no_file(kProductName); }
std::string supply(const char* name, const char* file) { return fmt("%s/%s/%s", kSupplies, name, file); }
std::string power_dir(const char* name) {   // (a supply's power folder: opened, closed)
    return fmt("opendir %s|closedir %s", supply(name, "power").c_str(), supply(name, "power").c_str());
}

// (a DrmStart whose node() found the render node: its paths filled)
mkwvk::DrmStart started() {
    mkwvk::DrmStart s{true};
    s.node();
    return s;
}

// (the harness itself: std::thread makes its thread inside libstdc++, where --wrap reaches only with libstdc++ linked into
// the test (tests.cmake links it statically). Unwrapped, the no-thread cases would make real threads)
void harness_cases() {
    System none;
    none.no_thread = true;
    reset(none);
    bool refused = false;
    try {
        std::thread th([] {});
        th.join();
    } catch (const std::system_error&) {
        refused = true;
    }
    check(refused, "the harness: std::thread's pthread_create wrapped (libstdc++ linked into the test)");
    calls_are("the harness: a thread refused", {"pthread_create refused"});
    // (one reading of the waits' clock against the real clock read right after it, both from the same origin: an hour
    // ahead with the wrap's skew; no more than 0 without it, the real reading being the later one. Only an hour's pause
    // between the two would fail it wrapped; nothing passes it unwrapped)
    skew.store(3600000000000);
    const int64_t wrapped = mkwvk::gpu_clock_now();
    timespec r{};
    __real_clock_gettime(CLOCK_MONOTONIC, &r);
    skew.store(0);
    const int64_t real = int64_t(r.tv_sec) * 1000000000 + r.tv_nsec -
                         (int64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                             mkwvk::gpu_clock_origin.time_since_epoch()).count();
    check(wrapped - real > 0, "the harness: the waits' clock moved by the wrap of clock_gettime (libstdc++ linked into the test)");
    {
        std::lock_guard lk(slept_mu);
        slept.clear();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    {
        std::lock_guard lk(slept_mu);
        check(slept.size() == 1 && slept[0] == 3, "the harness: a sleep seen by the wrap of nanosleep");
    }
    reset();
}

void read_line_cases() {
    char out[48];
    System s;
    s.level_file = false;
    reset(s);
    int n = stream();
    check(!mkwvk::read_line(kLevelPath, out, sizeof out), "read_line: no file, no line");
    calls_are("read_line, no file", {fmt("fopen %s r (none)", kLevelPath)});
    (void)n;
    s = System();
    s.level_empty = true;
    reset(s);
    n = stream();
    check(!mkwvk::read_line(kLevelPath, out, sizeof out), "read_line: an empty file, no line");
    calls_are("read_line, an empty file", seq({level_read(n, 48)}));
    reset();
    n = stream();
    check(mkwvk::read_line(kLevelPath, out, sizeof out) && !strcmp(out, "auto"), "read_line: the line, its newline cut");
    calls_are("read_line", seq({level_read(n, 48)}));
}

void node_cases() {
    reset();
    mkwvk::DrmStart s{false};
    check(!s.node(), "node: no VK_EXT_physical_device_drm, no node");
    calls_are("node, no VK_EXT_physical_device_drm", {});
    check(logged("render node is not known: no VK_EXT_physical_device_drm"), "node: logged");
    System no;
    no.has_render = false;
    reset(no);
    mkwvk::DrmStart t{true};
    check(!t.node(), "node: no render node, no node");
    calls_are("node, no render node", {vk_props()});
    check(logged("render node is not known: its driver reports none") && !logged("no VK_EXT_physical_device_drm"),
          "node, no render node: logged as the driver's answer, not as the extension missing");
    reset();
    mkwvk::DrmStart u{true};
    check(u.node(), "node: the render node");
    calls_are("node", {vk_props()});
    check(!strcmp(u.path, kLevelPath) && !strcmp(u.node_path, kNodePath), fmt("node: the paths (%s, %s)", u.path, u.node_path));
    // (the largest numbers a device can have (32 bits each, as the kernel's dev_t keeps them): both paths whole, in the
    // start's room and in the thread's copy, which reads the level from it)
    System big;
    big.major = big.minor = 4294967295LL;
    reset(big);
    mkwvk::DrmStart b{true};
    check(b.node(), "node, the largest numbers: the render node");
    const char* const big_level = "/sys/dev/char/4294967295:4294967295/device/power_dpm_force_performance_level";
    check(!strcmp(b.path, big_level) && !strcmp(b.node_path, "/dev/dri/renderD4294967295"),
          fmt("node, the largest numbers: the paths whole (%s, %s)", b.path, b.node_path));
    mkwvk::DrmIo io{kFd, 7, {}};
    snprintf(io.path.data(), io.path.size(), "%s", b.path);
    check(!strcmp(io.path.data(), big_level), fmt("node, the largest numbers: the thread's copy whole (%s)", io.path.data()));
}

void open_cases() {
    struct Case {
        const char* what;
        void (*set)(System&);
        bool ok;
        std::vector<std::string> want;
    };
    const Case cases[] = {
        {"open refused", [](System& s) { s.open_fails = true; }, false, {kOpen}},
        {"fstat refused", [](System& s) { s.fstat_fails = true; }, false, {kOpen, kFstat, kClose}},
        {"not a character device", [](System& s) { s.is_char = false; }, false, {kOpen, kFstat, kClose}},
        {"another device", [](System& s) { s.wrong_device = true; }, false, {kOpen, kFstat, kClose}},
        {"another major number, the same minor", [](System& s) { s.wrong_major = true; }, false, {kOpen, kFstat, kClose}},
        {"another driver's node (virtio-gpu)", [](System& s) { s.driver = "virtio_gpu"; }, false, {kOpen, kFstat, kVersion, kClose}},
        {"a driver's name longer than the room", [](System& s) { s.driver = "amdgpu_but_longer_than_sixteen"; }, false,
         {kOpen, kFstat, kVersion, kClose}},
        {"its name refused", [](System& s) { s.driver = ""; }, false, {kOpen, kFstat, kVersion, kClose}},
        {"the render node", [](System&) {}, true, {kOpen, kFstat, kVersion}},
    };
    for (const auto& c : cases) {
        System s;
        c.set(s);
        reset(s);
        const mkwvk::DrmStart d = started();
        reset(s);
        const int fd = d.open();
        check(c.ok ? fd == kFd : fd == -1, fmt("open, %s: answered %d", c.what, fd));
        calls_are(fmt("open, %s", c.what), c.want);
        // (the node refused before its driver is asked, or its driver not amdgpu: each said)
        const bool by_driver = c.want.size() > 2 && c.want[2] == kVersion, unsaid = !strcmp(c.what, "its name refused");
        if (!c.ok)
            check(logged(unsaid      ? "did not say its driver (Invalid argument)"
                         : by_driver ? "is not amdgpu's node (its driver: "
                                     : "is not usable as the device's render node"),
                  fmt("open, %s: logged", c.what));
        if (c.ok) check(logs.empty(), "open: nothing logged");
    }
    for (const auto& c : cases) {
        if (!strcmp(c.what, "open refused")) continue;
        System s;
        c.set(s);
        s.fd = 0;
        reset(s);
        const mkwvk::DrmStart d = started();
        reset(s);
        const int fd = d.open();
        check(c.ok ? fd == 0 : fd == -1, fmt("open on descriptor 0, %s: answered %d", c.what, fd));
        std::vector<std::string> want;   // (the same calls, on descriptor 0)
        for (const auto& w : c.want)
            want.push_back(w == kFstat     ? "fstat 0"
                           : w == kVersion ? version_on(0)
                           : w == kClose   ? "close 0"
                                           : w);
        calls_are(fmt("open on descriptor 0, %s", c.what), want);
    }
    System second;
    second.minor = 129;
    reset(second);
    const mkwvk::DrmStart d129 = started();
    reset(second);
    check(d129.open() == kFd, "open, a second render node (226:129): the node");
    calls_are("open, a second render node (226:129)", {fmt("open /dev/dri/renderD129 %#x", O_RDWR | O_CLOEXEC), kFstat, kVersion});
    System group;
    group.mode = 0660;
    reset(group);
    const mkwvk::DrmStart dg = started();
    reset(group);
    check(dg.open() == kFd, "open, a render node of mode 0660 (a group's access): the node");
    calls_are("open, a render node of mode 0660", {kOpen, kFstat, kVersion});
    System s;
    s.open_fails = true;
    reset(s);
    const mkwvk::DrmStart d = started();
    reset(s);
    d.open();
    check(logged(strerror(EACCES)), "open refused: its errno logged");
    System zero;
    zero.fd = 0;
    reset(zero);
    mkwvk::DrmStart::close(0);
    calls_are("close of descriptor 0", {"close 0"});
}

void request_cases() {
    reset();
    const mkwvk::DrmStart d = started();
    reset();
    uint32_t id = 0;
    check(d.context(kFd, id) && id == 7, fmt("context: made, its id 7 (%u)", id));
    calls_are("context", {kAlloc});
    System s;
    s.ctx_refused = true;
    s.refusal = EIO;
    reset(s);
    id = 0;
    check(!d.context(kFd, id), "context refused: false");
    calls_are("context refused", {kAlloc});
    check(logged("no amdgpu context"), "context refused: logged");
    for (unsigned p : {(unsigned)gpu_clock::STANDARD, (unsigned)gpu_clock::PEAK}) {
        reset();
        check(mkwvk::DrmStart::state(kFd, 7, p), fmt("state %u: held", p));
        calls_are(fmt("state %u", p), {pstate(p)});
        for (int e : {EPERM, EIO, EINVAL, EBUSY, EINTR}) {
            s = System();
            s.state_refused = true;
            s.refusal = e;
            reset(s);
            check(!mkwvk::DrmStart::state(kFd, 7, p), fmt("state %u refused (%s): false", p, strerror(e)));
            calls_are(fmt("state %u refused (%s)", p, strerror(e)), {pstate(p)});
            check(logged(strerror(e)), fmt("state %u refused (%s): logged", p, strerror(e)));
        }
    }
    reset();
    mkwvk::DrmStart::close(kFd);
    calls_are("close", {kClose});
    System peak_now;
    peak_now.level = "profile_peak";
    reset(peak_now);
    int n = stream();
    d.held(gpu_clock::Choice{gpu_clock::PEAK, "test", false}, "auto");
    calls_are("held: the level read again", seq({level_read(n, 48)}));
    check(logged("asked while the game runs") && logged("auto -> profile_peak"), "held: logged");
    System manual_now;
    manual_now.level = "manual";   // (set elsewhere between the state's request and the read)
    reset(manual_now);
    n = stream();
    d.held(gpu_clock::Choice{gpu_clock::STANDARD, "test", false}, "auto");
    calls_are("held, the level set elsewhere meanwhile: the level read again", seq({level_read(n, 48)}));
    check(logged("now reads manual (set elsewhere meanwhile, or the driver did not take it): it stays as it is") &&
              !logged("asked while the game runs"),
          "held, the level set elsewhere meanwhile: logged so");
}

void drm_io_cases() {
    mkwvk::DrmIo io{kFd, 7, {}};
    snprintf(io.path.data(), io.path.size(), "%s", kLevelPath);
    for (unsigned p : {(unsigned)gpu_clock::STANDARD, (unsigned)gpu_clock::PEAK}) {
        reset();
        check(io.set(p), fmt("DrmIo::set %u: made", p));
        calls_are(fmt("DrmIo::set %u", p), {pstate(p)});
        for (int e : {EPERM, EIO, EINVAL, EBUSY, EINTR, EAGAIN, ENODEV}) {
            System s;
            s.state_refused = true;
            s.refusal = e;
            reset(s);
            io.err = 0;
            check(!io.set(p) && io.err == e, fmt("DrmIo::set %u refused (%s): false, its errno kept (%d)", p, strerror(e), io.err));
            calls_are(fmt("DrmIo::set %u refused (%s)", p, strerror(e)), {pstate(p)});
        }
    }
    mkwvk::DrmIo zero{0, 7, {}};
    System z;
    z.fd = 0;
    reset(z);
    check(zero.set(gpu_clock::PEAK), "DrmIo::set on descriptor 0: made");
    calls_are("DrmIo::set on descriptor 0", {pstate(gpu_clock::PEAK, 0)});
    reset();
    char out[48];
    const int n = stream();
    check(io.level(out, sizeof out) && !strcmp(out, "auto"), "DrmIo::level: the level");
    calls_are("DrmIo::level", seq({level_read(n, 48)}));
    // (the waits' total and the clock as the rule reads them: whole, in ns, 64 bits. A game's waits pass 2^32 ns within
    // seconds; the total stays there for the rule's thread below, as in a game that has run a while)
    mkwvk::gpu_clock_waits.total.store(5000000007LL);
    check(mkwvk::DrmIo::waited() == 5000000007LL, fmt("DrmIo::waited: the total whole (%lld)", (long long)mkwvk::DrmIo::waited()));
    const int64_t before = mkwvk::gpu_clock_now(), now = mkwvk::DrmIo::now(), after = mkwvk::gpu_clock_now();
    check(before <= now && now <= after, fmt("DrmIo::now: the waits' clock (%lld in [%lld, %lld])", (long long)now,
                                             (long long)before, (long long)after));
}

// (the whole: gpu_clock_device_created, with the device, the setting and the system as each case has them)
void device(uint32_t vendor, const char* name, bool integrated, bool adapt_policy, int32_t setting) {
    mkwvk::dev.physical = (VkPhysicalDevice)0x1234;
    mkwvk::dev.props.vendorID = vendor;
    mkwvk::dev.props.deviceID = 0;   // (the Deck's own by its name in these cases; by its PCI device in one)
    snprintf(mkwvk::dev.props.deviceName, sizeof mkwvk::dev.props.deviceName, "%s", name);
    mkwvk::dev.props.deviceType = integrated ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    mkwvk::dev.policy.gpu_clock_adapt = adapt_policy;
    mkwvk::the_settings.gpu_clock = setting;
}
const char* const kDeck = "AMD Custom GPU 0405 (RADV VANGOGH)";
enum { kAuto = 0, kOff = 1, kPeak = 2, kAdaptive = 4, kMaximum = 5 };

// (RX_VK_GPU_CLOCK=adaptive off the Deck: gpu_clock.h Apu, as the device code reads it)
void handheld_cases() {
    const char* const kPhoenix = "AMD Radeon 780M (RADV PHOENIX)";
    // (a Phoenix handheld: an APU, 12 units, 128 bits, a battery beside the charger, no power file. Adapt's start as on the
    // Deck, with no thread to be had: the standard, then the peak)
    System ally;
    ally.no_thread = true;
    ally.dirs[kSupplies] = {".", "..", "ADP0", "BAT0"};
    ally.files[supply("ADP0", "type")] = "Mains";
    ally.files[supply("BAT0", "type")] = "Battery";
    ally.dirs[supply("BAT0", "power")] = {".", "..", "autosuspend_delay_ms", "control"};
    device(0x1002, kPhoenix, true, false, kAdaptive);
    reset(ally);
    int n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("a Phoenix handheld, Adaptive: checked, then Adapt's start",
              seq({vk_props(),
                   probe(fmt("opendir %s", kSupplies) + "|" + line_read(supply("ADP0", "type"), n, 32) + "|" +
                         line_read(supply("BAT0", "type"), n + 1, 32) + "|" + no_file(supply("BAT0", "scope")) + "|" +
                         power_dir("BAT0") + "|" + no_file(supply("BAT0", "scope")) + "|" + line_read(supply("BAT0", "type"), n + 2, 32) + "|" + fmt("closedir %s", kSupplies)),
                   level_read(n + 3, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD), level_read(n + 4, 48),
                   "pthread_create refused", level_read(n + 5, 48), pstate(gpu_clock::PEAK)}));
    check(logged("vk: GPU clock: RX_VK_GPU_CLOCK=adaptive off the Steam Deck: a handheld-class AMD APU (amdgpu's device info: "
                 "an APU, 12 compute units, memory bus 128 bits; a battery: yes; the power limit: no power file)"),
          "a Phoenix handheld: the check's line, each fact as read");
    check(logged("RX_VK_GPU_CLOCK=adaptive on a handheld-class AMD APU"), "a Phoenix handheld: the start says why");

    // (the Deck's power file, where the card has one: read for the log, the first hwmon folder's, as a number)
    System with_power = ally;
    with_power.dirs[kHwmon] = {".", "..", "hwmon7"};   // (as sysfs lists it: the dots first)
    with_power.files[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = "15000000";
    reset(with_power);
    mkwvk::gpu_clock_device_created(true);
    check(logged("a battery: yes; the power limit: 15.0 W by default)"), "a power file: its limit in the log");
    check(std::find(calls.begin(), calls.end(), fmt("closedir %s", kHwmon)) != calls.end() && sys.dirs_open == 0,
          "a power file: its folder closed");
    with_power.files[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = "15 W";
    reset(with_power);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: unavailable)"), "a power file that is not a number: unavailable");
    check(sys.dirs_open == 0, "a power file that is not a number: its folder closed");
    with_power.files[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = "15000000";
    // (a power file there but refused at its open, or at its read: unavailable, not none)
    System power_refused = with_power;
    power_refused.open_errors[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = EACCES;
    reset(power_refused);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: unavailable)") && sys.dirs_open == 0, "a power file that cannot be opened: unavailable");
    System power_unread = with_power;
    power_unread.read_errors[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = EIO;
    reset(power_unread);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: unavailable)") && sys.dirs_open == 0, "a power file that cannot be read: unavailable");
    // (the hwmon folder refused at its open, or its listing failing before a power file: unavailable, not none)
    System hwmon_refused = with_power;
    hwmon_refused.dir_errors[kHwmon] = EACCES;
    reset(hwmon_refused);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: unavailable)") && sys.dirs_open == 0, "a hwmon folder that cannot be opened: unavailable");
    System hwmon_cut = with_power;
    hwmon_cut.dirs[kHwmon] = {".", ".."};   // (the listing fails after the dots, before hwmon7)
    hwmon_cut.list_errors[kHwmon] = EIO;
    reset(hwmon_cut);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: unavailable)") && sys.dirs_open == 0, "a hwmon folder whose listing fails: unavailable");
    with_power.files.erase(std::string(kHwmon) + "/hwmon7/power1_cap_default");
    reset(with_power);
    mkwvk::gpu_clock_device_created(true);
    check(logged("the power limit: no power file)") && sys.dirs_open == 0, "a hwmon folder with no power file: closed");
    // (the power file of the render node the device has: renderD129's, though renderD128's says another limit)
    System second_node = ally;
    second_node.minor = 129;
    second_node.dirs[kHwmon] = {".", "..", "hwmon7"};
    second_node.files[std::string(kHwmon) + "/hwmon7/power1_cap_default"] = "15000000";
    const std::string hwmon129 = "/sys/dev/char/226:129/device/hwmon";
    second_node.dirs[hwmon129] = {".", "..", "hwmon3"};
    second_node.files[hwmon129 + "/hwmon3/power1_cap_default"] = "25000000";
    reset(second_node);
    mkwvk::gpu_clock_device_created(true);
    check(logged("a battery: yes; the power limit: 25.0 W by default)"), "a second render node (226:129): its own power file read");
    check(!logged("the power limit: 15.0 W by default)") && sys.dirs_open == 0,
          "a second render node (226:129): not renderD128's power file, its folder closed");

    // (only a controller's battery, scope Device, on a desktop with the same APU: not handheld-class, the driver's own)
    System desk;
    desk.dirs[kSupplies] = {"ps-controller-battery-aa:bb"};
    desk.files[supply("ps-controller-battery-aa:bb", "type")] = "Battery";
    desk.files[supply("ps-controller-battery-aa:bb", "scope")] = "Device";
    device(0x1002, kPhoenix, true, false, kAdaptive);
    reset(desk);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("an APU on a desktop, a controller's battery: checked, nothing opened for a state",
              seq({vk_props(),
                   probe(fmt("opendir %s", kSupplies) + "|" + line_read(supply("ps-controller-battery-aa:bb", "type"), n, 32) +
                         "|" + line_read(supply("ps-controller-battery-aa:bb", "scope"), n + 1, 32) + "|" +
                         fmt("closedir %s", kSupplies)),
                   level_read(n + 2, 48)}));
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"), "a controller's battery: not the system's");
    check(sys.fds_open == 0 && sys.dirs_open == 0, "a controller's battery: the node closed, no folder left open");
    check(logged("RX_VK_GPU_CLOCK=adaptive is taken on the Steam Deck and on handheld-class AMD APUs only"),
          "not handheld-class: the driver's own, said");

    // (Strix Halo's 16-unit part in a laptop: 256 bits, kept out by its bus; the 40-unit one by its units)
    System halo = ally;
    halo.cus = 16, halo.bus_bits = 256;
    reset(halo);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: a memory bus of 256 bits or more") && logged("16 compute units, memory bus 256 bits"),
          "a 16-unit Strix Halo: not handheld-class, by its bus as read");
    check(std::find(calls.begin(), calls.end(), kAlloc) == calls.end(), "a 16-unit Strix Halo: no context made");
    halo.cus = 40;
    reset(halo);
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: more than 16 compute units"), "a 40-unit Strix Halo: not handheld-class");

    // (amdgpu's device info refused, or the node another driver's: nothing read of it, the files still listed, not handheld)
    System refused = ally;
    refused.info_refused = true;
    reset(refused);
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: amdgpu's device info was not read") && logged("device info: not read"),
          "the device info refused: not handheld-class");
    check(sys.fds_open == 0 && sys.dirs_open == 0, "the device info refused: the node closed, no folder left open");
    {
        const auto info = std::find(calls.begin(), calls.end(), kInfo);
        check(info != calls.end() && info + 1 != calls.end() && info[1] == kClose, "the device info refused: closed right after");
    }

    // (a controller unplugged during the check: its type read as Battery, then its files gone; not the system's battery)
    System unplugged;
    unplugged.dirs[kSupplies] = {"ps-controller-battery-aa:bb"};
    unplugged.files[supply("ps-controller-battery-aa:bb", "type")] = "Battery";
    unplugged.reads_left[supply("ps-controller-battery-aa:bb", "type")] = 1;
    unplugged.dirs[supply("ps-controller-battery-aa:bb", "power")] = {};   // (still there: the type's second read refuses it)
    device(0x1002, kPhoenix, true, false, kAdaptive);
    reset(unplugged);
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a controller unplugged between its type and its scope: not the system's battery");
    check(sys.fds_open == 0 && sys.dirs_open == 0, "not handheld-class: the node closed, no folder left open");

    // (a controller going away: its type still Battery, its scope there but its read refused (ENODEV); not the system's)
    System going = unplugged;
    going.reads_left.clear();
    going.files[supply("ps-controller-battery-aa:bb", "scope")] = "Device";
    going.read_errors[supply("ps-controller-battery-aa:bb", "scope")] = ENODEV;
    reset(going);
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a scope whose read is refused (a device going away): not the system's battery");
    // (and one whose scope file cannot be opened but is not missing: not the system's either, its type not asked again)
    System unopened = unplugged;
    unopened.reads_left.clear();
    unopened.open_errors[supply("ps-controller-battery-aa:bb", "scope")] = ENODEV;
    reset(unopened);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a scope that cannot be opened (ENODEV): not the system's battery");
    calls_through_are("a scope that cannot be opened: the type read once", fmt("closedir %s", kSupplies),
                      seq({vk_props(), kOpen, kFstat, kVersion, kInfo, kClose,
                           fmt("opendir %s", kSupplies) + "|" + line_read(supply("ps-controller-battery-aa:bb", "type"), n, 32) +
                               "|" +
                               fmt("fopen %s r (errno %d)", supply("ps-controller-battery-aa:bb", "scope").c_str(), ENODEV) +
                               "|" + fmt("closedir %s", kSupplies)}));

    // (a controller being added: its type there, its scope not yet, nor its power folder: not the system's battery, its
    // type not read again)
    System adding;
    adding.dirs[kSupplies] = {"ps-controller-battery-aa:bb"};
    adding.files[supply("ps-controller-battery-aa:bb", "type")] = "Battery";
    reset(adding);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a controller being added (no scope, no power folder yet): not the system's battery");
    calls_through_are("a controller being added: its power folder asked, its type read once", fmt("closedir %s", kSupplies),
                      seq({vk_props(), kOpen, kFstat, kVersion, kInfo, kClose,
                           fmt("opendir %s", kSupplies) + "|" + line_read(supply("ps-controller-battery-aa:bb", "type"), n, 32) +
                               "|" + no_file(supply("ps-controller-battery-aa:bb", "scope")) + "|" +
                               fmt("opendir %s (none)", supply("ps-controller-battery-aa:bb", "power").c_str()) + "|" +
                               fmt("closedir %s", kSupplies)}));

    // (a controller that finished being added between its scope's first ask and its power folder's: its scope, there
    // now, asked again and saying Device: not the system's battery)
    System registered;
    registered.dirs[kSupplies] = {"ps-controller-battery-aa:bb"};
    registered.files[supply("ps-controller-battery-aa:bb", "type")] = "Battery";
    registered.files[supply("ps-controller-battery-aa:bb", "scope")] = "Device";
    registered.absent_for[supply("ps-controller-battery-aa:bb", "scope")] = 1;
    registered.dirs[supply("ps-controller-battery-aa:bb", "power")] = {};
    reset(registered);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a controller added during the check: its scope asked again, not the system's battery");
    calls_through_are("a controller added during the check: the scope asked again, the type read once", fmt("closedir %s", kSupplies),
                      seq({vk_props(), kOpen, kFstat, kVersion, kInfo, kClose,
                           fmt("opendir %s", kSupplies) + "|" + line_read(supply("ps-controller-battery-aa:bb", "type"), n, 32) +
                               "|" + no_file(supply("ps-controller-battery-aa:bb", "scope")) + "|" +
                               power_dir("ps-controller-battery-aa:bb") + "|" +
                               line_read(supply("ps-controller-battery-aa:bb", "scope"), n + 1, 32) + "|" +
                               fmt("closedir %s", kSupplies)}));

    // (and one whose scope, there on the second ask, cannot be read yet (EAGAIN): not the system's, its type not
    // read again)
    System registering = registered;
    registering.read_errors[supply("ps-controller-battery-aa:bb", "scope")] = EAGAIN;
    reset(registering);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: no battery") && logged("a battery: no"),
          "a scope there on the second ask but not readable yet: not the system's battery");
    calls_through_are("a scope there on the second ask but not readable yet: read once more, the type not again",
                      fmt("closedir %s", kSupplies),
                      seq({vk_props(), kOpen, kFstat, kVersion, kInfo, kClose,
                           fmt("opendir %s", kSupplies) + "|" + line_read(supply("ps-controller-battery-aa:bb", "type"), n, 32) +
                               "|" + no_file(supply("ps-controller-battery-aa:bb", "scope")) + "|" +
                               power_dir("ps-controller-battery-aa:bb") + "|" +
                               line_read(supply("ps-controller-battery-aa:bb", "scope"), n + 1, 32) + "|" +
                               fmt("closedir %s", kSupplies)}));
    check(sys.dirs_open == 0, "a scope there on the second ask but not readable yet: no folder left open");

    // (a controller listed before the handheld's battery: the controller's refused, the battery still found)
    System pad_first = ally;
    pad_first.dirs[kSupplies] = {".", "..", "ps-controller-battery-aa:bb", "BAT0"};
    pad_first.files[supply("ps-controller-battery-aa:bb", "type")] = "Battery";
    pad_first.files[supply("ps-controller-battery-aa:bb", "scope")] = "Device";
    reset(pad_first);
    mkwvk::gpu_clock_device_created(true);
    check(logged("off the Steam Deck: a handheld-class AMD APU (") && logged("a battery: yes"),
          "a controller listed before the battery: the battery still found");

    // (a battery that says scope System: the system's)
    System system_scope = ally;
    system_scope.files[supply("BAT0", "scope")] = "System";
    reset(system_scope);
    mkwvk::gpu_clock_device_created(true);
    check(logged("off the Steam Deck: a handheld-class AMD APU (") && logged("a battery: yes"),
          "a battery of scope System: handheld");

    // (the render node opened as descriptor 0: asked and closed as any other)
    System fd0 = ally;
    fd0.fd = 0;
    reset(fd0);
    mkwvk::gpu_clock_device_created(true);
    check(logged("off the Steam Deck: a handheld-class AMD APU (amdgpu's device info: an APU"),
          "the node as descriptor 0: its device info read");
    {
        const auto info = std::find(calls.begin(), calls.end(), fmt("ioctl 0 %#lx info size=184 query=0x16", kInfoIoctl));
        check(info != calls.end() && info + 1 != calls.end() && info[1] == "close 0",
              "the node as descriptor 0: closed right after its device info");
    }
    System other = ally;
    other.driver = "virtio_gpu";
    reset(other);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_through_are("another driver's node: closed after its name, no device info asked", fmt("closedir %s", kSupplies),
                      seq({vk_props(), kOpen, kFstat, kVersion, kClose,
                           fmt("opendir %s", kSupplies) + "|" + line_read(supply("ADP0", "type"), n, 32) + "|" +
                               line_read(supply("BAT0", "type"), n + 1, 32) + "|" + no_file(supply("BAT0", "scope")) + "|" +
                               power_dir("BAT0") + "|" + no_file(supply("BAT0", "scope")) + "|" + line_read(supply("BAT0", "type"), n + 2, 32) + "|" + fmt("closedir %s", kSupplies)}));
    check(std::find(calls.begin(), calls.end(), kInfo) == calls.end(), "another driver's node: amdgpu's query not asked");

    // (not an APU, a laptop's discrete card: not handheld-class)
    System dgpu = ally;
    dgpu.ids_flags = 0x6;   // (PREEMPTION | TMZ: no FUSION)
    device(0x1002, "AMD Radeon RX 7600S (RADV NAVI33)", false, false, kAdaptive);
    reset(dgpu);
    mkwvk::gpu_clock_device_created(true);
    check(logged("not a handheld-class AMD APU: not an APU (amdgpu's FUSION flag unset)"), "a discrete card: not an APU");
    // (an APU whose flags are FUSION alone: handheld-class all the same)
    System fusion_only = ally;
    fusion_only.ids_flags = 0x1;
    device(0x1002, kPhoenix, true, false, kAdaptive);
    reset(fusion_only);
    mkwvk::gpu_clock_device_created(true);
    check(logged("off the Steam Deck: a handheld-class AMD APU ("), "FUSION alone: an APU");

    // (the Deck itself, Adaptive: no APU check, its own start as before)
    device(0x1002, kDeck, true, true, kAdaptive);
    reset(ally);
    mkwvk::gpu_clock_device_created(true);
    check(std::find(calls.begin(), calls.end(), kInfo) == calls.end() &&
              std::find(calls.begin(), calls.end(), fmt("opendir %s", kSupplies)) == calls.end() && !logged("off the Steam Deck"),
          "the Deck, Adaptive: no APU check");
    // (a handheld-class APU, Auto: nothing read, as before; the default stays the Deck's)
    device(0x1002, kPhoenix, true, false, kAuto);
    reset(ally);
    mkwvk::gpu_clock_device_created(true);
    calls_are("a Phoenix handheld, Auto: nothing", {});
}

void whole_cases() {
    unsetenv("SteamDeck");
    mkwvk::render_thread = false;
    device(0x10de, "NVIDIA GeForce RTX 3090", false, false, kPeak);
    reset();
    mkwvk::gpu_clock_device_created(true);
    calls_are("another vendor, Peak: nothing", {});
    device(0x1002, kDeck, true, true, kOff);
    reset();
    mkwvk::gpu_clock_device_created(true);
    calls_are("the Deck, Off: nothing", {});
    device(0x1002, "AMD Radeon RX 6600 (RADV NAVI23)", false, false, kAuto);
    reset();
    mkwvk::gpu_clock_device_created(true);
    calls_are("another AMD GPU, Auto: nothing", {});

    device(0x1002, "AMD Radeon RX 6600 (RADV NAVI23)", false, false, kPeak);
    reset();
    int n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("an AMD GPU, Peak: held", seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::PEAK),
                                              level_read(n + 1, 48)}));
    check(logged("(RX_VK_GPU_CLOCK=peak; the power level auto -> profile_peak)"), "Peak: the held log, the level before and after");
    check(!mkwvk::gpu_clock_adapting.load(), "Peak: no rule's thread");
    System refused;
    refused.ctx_refused = true;
    reset(refused);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("Peak, no context: the file closed", seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, kClose}));
    refused = System();
    refused.state_refused = true;
    reset(refused);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("Peak, the state refused: the file closed",
              seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::PEAK), kClose}));
    refused = System();
    refused.wrong_device = true;
    reset(refused);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("Peak, another device's node: closed, nothing asked",
              seq({vk_props(), level_read(n, 48), kOpen, kFstat, kClose}));
    device(0x1002, "AMD Radeon RX 6600 (RADV NAVI23)", false, false, kMaximum);
    reset();
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("an AMD GPU, Maximum: peak fallback held", seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc,
                                                  pstate(gpu_clock::PEAK), level_read(n + 1, 48)}));

    device(0x1002, kDeck, true, true, kMaximum);
    reset();
    check(!mkwvk::gpu_clock_probe(false), "the clock row locks without the DRM extension");
    calls_are("no DRM extension: nothing opened", {});
    System other;
    other.driver = "virtio_gpu";
    reset(other);
    check(!mkwvk::gpu_clock_probe(true), "the clock row locks on another driver");
    calls_are("wrong driver: no power context", seq({no_dmi(), vk_props(), kOpen, kFstat, kVersion, kClose}));
    reset();
    check(mkwvk::gpu_clock_probe(true), "the clock row is available on amdgpu");
    calls_are("clock probe alone: no power context", seq({no_dmi(), vk_props(), kOpen, kFstat, kVersion, kClose}));
    // (the clock row is for the Steam Deck's own APU only: every other machine keeps the driver's clocks)
    device(0x1002, "AMD Ryzen Z1 Extreme (RADV PHOENIX)", true, false, kPeak);
    reset();
    check(!mkwvk::gpu_clock_probe(true), "the clock row locks on a Ryzen Z1 Extreme, not the Steam Deck");
    calls_are("a Ryzen Z1 Extreme: the identity checked, no power context", seq({no_dmi()}));
    System lenovo;
    lenovo.files[kSysVendor] = "LENOVO";
    reset(lenovo);
    int l = stream();
    check(!mkwvk::gpu_clock_probe(true), "the clock row locks on a Legion Go (LENOVO firmware)");
    calls_are("LENOVO firmware: the vendor read, no power context", seq({file_read(kSysVendor, l)}));
    System jupiter;
    jupiter.files[kSysVendor] = "Valve";
    jupiter.files[kProductName] = "Jupiter";
    reset(jupiter);
    device(0x1002, "AMD Radeon Graphics (RADV PHOENIX)", true, false, kPeak);
    int j = stream();
    check(!mkwvk::gpu_clock_probe(true), "the clock row locks on a non-Deck GPU in a Jupiter-named machine");
    calls_are("DMI Jupiter, not the Deck's APU: the identity read, no power context",
              seq({file_read(kSysVendor, j), no_file(kBoardVendor), file_read(kProductName, j + 1)}));
    System galileo;
    galileo.files[kSysVendor] = "Valve";
    galileo.files[kProductName] = "Galileo";
    reset(galileo);
    device(0x1002, "AMD Radeon Graphics (RADV PHOENIX)", true, false, kPeak);
    int o = stream();
    check(!mkwvk::gpu_clock_probe(true), "the clock row locks on a non-Deck GPU in a Galileo-named machine");
    calls_are("DMI Galileo, not the Deck's APU: the identity read, no power context",
              seq({file_read(kSysVendor, o), no_file(kBoardVendor), file_read(kProductName, o + 1)}));
    System deck_oled;
    deck_oled.files[kSysVendor] = "Valve";
    deck_oled.files[kProductName] = "Galileo";
    reset(deck_oled);
    device(0x1002, "AMD Custom GPU 0932 (RADV VANGOGH)", true, false, kPeak);
    int oo = stream();
    check(mkwvk::gpu_clock_probe(true), "the clock row is available on the Steam Deck OLED with its DMI");
    calls_are("DMI Galileo and the Deck APU's name: the identity read, no power context",
              seq({file_read(kSysVendor, oo), no_file(kBoardVendor), file_read(kProductName, oo + 1), vk_props(), kOpen, kFstat, kVersion, kClose}));
    System discrete;
    discrete.files[kSysVendor] = "Valve";
    discrete.files[kProductName] = "Galileo";
    reset(discrete);
    device(0x1002, "AMD Radeon RX 7900 XTX (RADV NAVI31)", false, false, kMaximum);
    check(!mkwvk::gpu_clock_probe(true), "a discrete GPU is not the Steam Deck's integrated GPU");
    calls_are("a discrete GPU: nothing read", {});
    System near;
    near.files[kSysVendor] = "Valve";
    near.files[kProductName] = "Jupiter X300";
    reset(near);
    device(0x1002, "AMD Custom GPU 0405 (RADV VANGOGH)", true, false, kPeak);
    int nm = stream();
    check(!mkwvk::gpu_clock_probe(true), "a board named 'Jupiter X300' is not the Steam Deck");
    calls_are("a board named Jupiter X300: the identity read, no power context",
              seq({file_read(kSysVendor, nm), no_file(kBoardVendor), file_read(kProductName, nm + 1)}));
    System mixed_sys;
    mixed_sys.files[kSysVendor] = "LENOVO";
    mixed_sys.files[kBoardVendor] = "Valve";
    mixed_sys.files[kProductName] = "Jupiter";
    reset(mixed_sys);
    device(0x1002, kDeck, true, false, kPeak);
    int mx = stream();
    check(!mkwvk::gpu_clock_probe(true), "mixed vendors (LENOVO system, Valve board) on a Deck-named GPU: locked");
    calls_are("mixed vendors, the system vendor named: the vendor read, no power context", seq({file_read(kSysVendor, mx)}));
    System mixed_board;
    mixed_board.files[kSysVendor] = "Valve";
    mixed_board.files[kBoardVendor] = "LENOVO";
    mixed_board.files[kProductName] = "Jupiter";
    reset(mixed_board);
    device(0x1002, kDeck, true, false, kPeak);
    int mb = stream();
    check(!mkwvk::gpu_clock_probe(true), "mixed vendors (Valve system, LENOVO board) on a Deck-named GPU: locked");
    calls_are("mixed vendors, the board vendor named: both vendors read, no power context",
              seq({file_read(kSysVendor, mb), file_read(kBoardVendor, mb + 1)}));

    for (int setting : {kPeak, kMaximum}) {
        device(0x1002, kDeck, true, true, setting);
        System confined;
        confined.lock_error = EACCES;
        reset(confined);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are("confined Deck: inaccessible lock falls back to peak",
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::PEAK),
                       level_read(n + 1, 48)}));
        confined.level = "manual";
        reset(confined);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are("confined Deck: preserve a manual level", seq({vk_props(), level_read(n, 48)}));
    }

    // (All menu choices respect a level someone chose)
    System theirs;
    theirs.level = "manual";
    for (int32_t setting : {(int32_t)kAuto, (int32_t)kAdaptive, (int32_t)kPeak, (int32_t)kMaximum}) {
        device(0x1002, kDeck, true, true, setting);
        reset(theirs);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are(fmt("the Deck, setting %d, a level someone chose: left alone", setting), seq({vk_props(), level_read(n, 48)}));
        check(logged("it stays"), fmt("the Deck, setting %d, a level someone chose: logged", setting));
    }
    // (the Deck's level not read, Auto: nothing opened, nothing asked)
    device(0x1002, kDeck, true, true, kAuto);
    System unread;
    unread.level_file = false;
    reset(unread);
    mkwvk::gpu_clock_device_created(true);
    calls_are("the Deck, Auto, the level not read: nothing opened", {vk_props(), fmt("fopen %s r (none)", kLevelPath)});
    // (no VK_EXT_physical_device_drm, Peak on an AMD GPU: no query, nothing opened)
    device(0x1002, "AMD Radeon RX 6600 (RADV NAVI23)", false, false, kPeak);
    reset();
    mkwvk::gpu_clock_device_created(false);
    calls_are("an AMD GPU, Peak, no VK_EXT_physical_device_drm: nothing", {});
    // (the Deck, Adaptive, the render node on descriptor 0 and no thread to be had: the rule's start on it, then the peak)
    device(0x1002, kDeck, true, true, kAdaptive);
    System zero_fd;
    zero_fd.fd = 0;
    zero_fd.no_thread = true;
    reset(zero_fd);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("the Deck, Adaptive, descriptor 0: the rule's start on it",
              seq({vk_props(), level_read(n, 48), kOpen, "fstat 0", version_on(0), alloc_on(0), pstate(gpu_clock::STANDARD, 0),
                   level_read(n + 1, 48), "pthread_create refused", level_read(n + 2, 48), pstate(gpu_clock::PEAK, 0)}));

    for (const char* name : {kDeck, "AMD Custom GPU 0932 (RADV VANGOGH)"}) {
        device(0x1002, name, true, true, kAuto);
        reset();
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are("Auto without the render thread holds peak on both Decks",
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::PEAK), level_read(n + 1, 48)}));
    }
    // (the Deck with the render thread, Auto or Adaptive: the peak held, no rule's thread (its waits are not the GPU's alone))
    for (int32_t setting : {(int32_t)kAuto, (int32_t)kAdaptive}) {
        const char* what = setting == kAuto ? "Auto" : "Adaptive";
        device(0x1002, kDeck, true, true, setting);
        mkwvk::render_thread = true;
        reset();
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are(fmt("the Deck, %s, the render thread: the peak held", what),
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::PEAK), level_read(n + 1, 48)}));
        check(logged("with the render thread"), fmt("the Deck, %s, the render thread: logged", what));
        check(!mkwvk::gpu_clock_adapting.load(), fmt("the Deck, %s, the render thread: no rule's thread", what));
        mkwvk::render_thread = false;
    }

    // (SteamDeck=1 on another integrated AMD GPU, Adaptive: the Deck's rule; with no thread to be had, the peak after the
    // standard, as on the Deck)
    setenv("SteamDeck", "1", 1);
    device(0x1002, "AMD Radeon 780M (RADV PHOENIX)", true, false, kAdaptive);
    System none_here;
    none_here.no_thread = true;
    reset(none_here);
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("SteamDeck=1 on an integrated AMD GPU, Adaptive: the Deck's rule",
              seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD), level_read(n + 1, 48),
                   "pthread_create refused", level_read(n + 2, 48), pstate(gpu_clock::PEAK)}));
    unsetenv("SteamDeck");

    // (the OLED's PCI device, 0x1435, under a name that is not a Deck's: nothing keys on the PCI id (gpu_clock.h
    // deck_variant), so Adaptive is not the Deck's rule there: the level read, nothing opened)
    device(0x1002, "AMD Unknown (RADV VANGOGH)", true, false, kAdaptive);
    mkwvk::dev.props.deviceID = 0x1435;
    reset();
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("the OLED's PCI device under another name, Adaptive: not the Deck, checked as an APU",
              seq({vk_props(), probe(), level_read(n, 48)}));
    check(logged("not a handheld-class AMD APU: no battery"), "Adaptive, an APU with no battery: not handheld-class, said");
    mkwvk::dev.props.deviceID = 0;

    // (the Deck, Adaptive, a level set elsewhere between the state's request and its read back: said, and no rule's thread,
    // which would take that level for its own)
    device(0x1002, kDeck, true, true, kAdaptive);
    {
        System later;
        later.reads = {"auto", "manual"};
        reset(later);
    }
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("the Deck, Adaptive, the level set elsewhere after the state: no rule's thread",
              seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD), level_read(n + 1, 48)}));
    check(logged("now reads manual (set elsewhere meanwhile, or the driver did not take it): it stays as it is, and the rule "
                 "does not start") && !mkwvk::gpu_clock_adapting.load(),
          "the Deck, Adaptive, the level set elsewhere after the state: logged, no rule's thread");
    // (the Deck, Adaptive, the level not read back after the state: the rule's thread, to read it first (BeanBot L1); the
    // game's waits not sampled meanwhile. Its first read here is a level set elsewhere: it ends, nothing asked, never begun)
    device(0x1002, kDeck, true, true, kAdaptive);
    {
        System gone;
        // (the start's, its read back's, the thread's first two: not read, so it sleeps confirming, then someone else's)
        gone.reads = {"auto", "(none)", "(none)", "manual"};
        reset(gone);
    }
    {
        const int ended0 = code_threads_ended.load();
        sampling_at_sleep.store(0);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        const bool sampling = mkwvk::gpu_clock_adapting.load();
        must(code_threads_end(ended0 + 1, 30000), "the Deck, Adaptive, the level not read back: the thread ended within 30 s");
        calls_are("the Deck, Adaptive, the level not read back after the state: the thread reads it, someone else's: nothing more",
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD),
                       fmt("fopen %s r (none)", kLevelPath), "pthread_create", fmt("fopen %s r (none)", kLevelPath),
                       level_read(n + 1, 48)}));
        check(logged("once the level reads back (not read yet)") && !sampling && !mkwvk::gpu_clock_adapting.load() &&
                  sampling_at_sleep.load() == 0 &&
                  logged("adaptive ends: the power level is manual") && !logged("the rule begins"),
              "the Deck, Adaptive, the level not read back: said, the waits not sampled, the thread's end logged");
    }
    // (the same, the read back failing after copying a part that reads as another level: not read, not someone else's
    // level (BeanBot F1): the thread starts confirming, and ends at the manual level it reads)
    device(0x1002, kDeck, true, true, kAdaptive);
    {
        System back;
        back.reads = {"auto", "(torn)manual", "manual"};
        reset(back);
    }
    {
        const int ended0 = code_threads_ended.load();
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        const bool ended = code_threads_end(ended0 + 1, 10000);
        must(ended, "the Deck, Adaptive, the read back torn: the thread started, and ended at the manual level");
        calls_are("the Deck, Adaptive, the read back torn: read as not read, the thread's read",
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD),
                       level_read(n + 1, 48), "pthread_create", level_read(n + 2, 48)}));
        check(logged("once the level reads back (not read yet)") && logged("adaptive ends: the power level is manual"),
              "the Deck, Adaptive, the read back torn: said as not read yet (BeanBot F1), the thread's end logged");
    }
    // (the same, the thread's first read the standard the start asked: the rule begins there and the game's waits are
    // sampled from then (DrmIo begin), while the game runs timed work; its next read is someone else's level: it ends
    // there, nothing asked)
    device(0x1002, kDeck, true, true, kAdaptive);
    {
        System back;
        back.reads = {"auto", "(none)", "profile_standard", "manual"};   // (the start's, its read back's, the thread's two)
        reset(back);
    }
    {
        const int ended0 = code_threads_ended.load();
        sampling_at_sleep.store(0);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        std::atomic<bool> stop{false};
        std::thread game = own_thread([&] {
            while (!stop.load())
                mkwvk::gpu_clock_timed(1, [] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));
                    return 0;
                });
        });
        const bool ended = code_threads_end(ended0 + 1, 30000);
        stop.store(true);
        game.join();
        must(ended, "the Deck, Adaptive, the level read back late: the rule began, and ended at someone else's level within 30 s");
        calls_are("the Deck, Adaptive, the level read back late: the standard read, the rule's look, then someone else's level",
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD),
                       fmt("fopen %s r (none)", kLevelPath), "pthread_create", level_read(n + 1, 48), level_read(n + 2, 48)}));
        check(logged("the power level reads back the standard state: the rule begins") && sampling_at_sleep.load() > 0 &&
                  logged("adaptive ends: the power level is manual") && !mkwvk::gpu_clock_adapting.load(),
              "the Deck, Adaptive, the level read back late: the rule began, the waits sampled from then (BeanBot F3), its end logged");
    }

    // (SteamDeck=0 on another integrated AMD GPU, Adaptive: not the Deck)
    setenv("SteamDeck", "0", 1);
    device(0x1002, "AMD Radeon 780M (RADV PHOENIX)", true, false, kAdaptive);
    reset();
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("SteamDeck=0 on an integrated AMD GPU, Adaptive: not the Deck, checked as an APU",
              seq({vk_props(), probe(), level_read(n, 48)}));
    unsetenv("SteamDeck");

    // (SteamDeck=1 counts on an integrated GPU alone: a discrete one with Adaptive is not the Deck)
    setenv("SteamDeck", "1", 1);
    device(0x1002, "AMD Radeon RX 6600 (RADV NAVI23)", false, false, kAdaptive);
    reset();
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("SteamDeck=1 on a discrete GPU, Adaptive: not the Deck, checked", seq({vk_props(), probe(), level_read(n, 48)}));
    unsetenv("SteamDeck");

    handheld_cases();

    // (no thread to be had for the rule: the peak asked on the start's context where the level is still the standard it
    // set, and nothing else; the peak refused: the standard stays)
    device(0x1002, kDeck, true, true, kAdaptive);
    for (bool refuse : {false, true}) {
        System none;
        none.no_thread = true;
        none.refuse_peak = refuse;
        reset(none);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        calls_are(fmt("the Deck, Adaptive, no thread%s", refuse ? ", the peak refused" : ""),
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD), level_read(n + 1, 48),
                       "pthread_create refused", level_read(n + 2, 48), pstate(gpu_clock::PEAK)}));
        check(logged(refuse ? "no thread for it" : "the peak held instead"), fmt("no thread%s: logged", refuse ? ", refused" : ""));
        check(!mkwvk::gpu_clock_adapting.load(), "no thread: no rule's thread");
    }
    for (const char* meanwhile : {"manual", "(none)"}) {
        System none;
        none.no_thread = true;
        none.reads = {"auto", "profile_standard", meanwhile};   // (the start's, the held log's, the fallback's)
        reset(none);
        n = stream();
        mkwvk::gpu_clock_device_created(true);
        const bool unread = !strcmp(meanwhile, "(none)");
        calls_are(fmt("the Deck, Adaptive, no thread, the level %s before the fallback", unread ? "not read" : "the player's"),
                  seq({vk_props(), level_read(n, 48), kOpen, kFstat, kVersion, kAlloc, pstate(gpu_clock::STANDARD), level_read(n + 1, 48),
                       "pthread_create refused",
                       unread ? fmt("fopen %s r (none)", kLevelPath) : level_read(n + 2, 48)}));
        check(logged(unread ? "could not be read: nothing more asked (the last asked: the standard state)" : "no longer the standard state (set elsewhere, or put back by the driver, as after a resume): it stays as it is"),
              fmt("no thread, the level %s: logged", unread ? "not read" : "the player's"));
    }

    // (a rule's thread on descriptor 0 whose peak amdgpu refuses: the level read, the peak asked on descriptor 0, then the
    // thread ends there, nothing closed (the context stays, the clocks as the driver left them))
    {
        device(0x1002, kDeck, true, true, kAdaptive);
        System z;
        z.fd = 0;
        z.refuse_peak = true;
        reset(z);
        n = stream();
        const int ended = code_threads_ended.load();
        mkwvk::gpu_clock_device_created(true);
        calls_are("the Deck, Adaptive, descriptor 0: the standard state, then the rule's thread",
                  seq({vk_props(), level_read(n, 48), kOpen, "fstat 0", version_on(0), alloc_on(0), pstate(gpu_clock::STANDARD, 0),
                       level_read(n + 1, 48), "pthread_create"}));
        System zs = z;
        zs.level = "profile_standard";
        reset(zs);
        n = stream();
        std::atomic<bool> halt{false};
        std::thread waits = own_thread([&] {
            while (!halt.load())
                mkwvk::gpu_clock_timed(1, [] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));
                    return 0;
                });
        });
        must(code_threads_end(ended + 1, 30000), "descriptor 0, the peak refused: the rule's thread ended within 30 s");
        halt.store(true);
        waits.join();
        check(!mkwvk::gpu_clock_adapting.load(), "descriptor 0, the peak refused: the rule's thread ended");
        calls_are("descriptor 0, the peak refused: the level read, the peak asked on descriptor 0, nothing closed",
                  seq({level_read(n, 48), pstate(gpu_clock::PEAK, 0)}));
        check(logged("amdgpu refused the peak"), "descriptor 0, the peak refused: logged");
    }

    // (last: the rule's thread lasts as long as the process. The Deck by Adaptive: the standard state held, then the thread,
    // whose ticks read the same level file and ask nothing else; its first tick half a second on)
    device(0x1002, kDeck, true, true, kAdaptive);
    System ctx41;
    ctx41.ctx_id = 41;   // (amdgpu's id, whatever it is, is the one asked on)
    ctx41.minor = 129;   // (and the second render node: its own level file, read by the thread too)
    reset(ctx41);
    const std::string l129 = "/sys/dev/char/226:129/device/power_dpm_force_performance_level";
    const int ended = code_threads_ended.load();
    {
        std::lock_guard lk(events_mu);
        events.clear();
    }
    n = stream();
    mkwvk::gpu_clock_device_created(true);
    calls_are("the Deck, Adaptive: the standard state, then the rule's thread",
              seq({vk_props(), level_read(n, 48, l129.c_str()), fmt("open /dev/dri/renderD129 %#x", O_RDWR | O_CLOEXEC), kFstat,
                   kVersion, kAlloc, pstate(gpu_clock::STANDARD, kFd, 41), level_read(n + 1, 48, l129.c_str()), "pthread_create"}));
    check(mkwvk::gpu_clock_adapting.load(), "the Deck, Adaptive: the rule's thread runs");
    // (the game then waits for the GPU most of each tick, timed as the renderer's entries time their waits: the rule moves
    // to the peak after its settling and two looks, about 5 s. Its calls: the level read first (still the standard the start
    // set), then the peak asked on the start's file and context; nothing more)
    System held;
    held.level = "profile_standard";
    held.ctx_id = 41;
    held.minor = 129;
    System first_unread = held;
    first_unread.reads = {"(none)"};   // (the read before the peak fails once: no change then, the next read the standard)
    reset(first_unread);
    n = stream();
    std::atomic<bool> stop{false};
    std::thread game = own_thread([&] {
        while (!stop.load())
            mkwvk::gpu_clock_timed(1, [] {
                std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));
                return 0;
            });
    });
    must(calls_reach(pstate(gpu_clock::PEAK, kFd, 41), 30000), "the rule's thread: the peak within 30 s");   // (a loaded machine)
    stop.store(true);
    game.join();
    calls_through_are("the rule's thread: a read that failed, no change; the level read, then the peak on the start's file and context",
                      pstate(gpu_clock::PEAK, kFd, 41),
                      seq({fmt("fopen %s r (none)", l129.c_str()), level_read(n, 48, l129.c_str()), pstate(gpu_clock::PEAK, kFd, 41)}));
    check(logged("could not be read; no change asked (the last asked: the standard state) until it can be"), "the rule's thread: the failed read logged");
    // (the change's log comes after its hold is timed: the clock is moved on only after it, up to 30 s for a loaded machine)
    must(logged_soon("adaptive: peak", 30000), "the rule's thread: its change logged within 30 s");
    std::this_thread::sleep_for(std::chrono::milliseconds(kTickMs * 16 / 5));   // (three ticks after it)
    check(mkwvk::gpu_clock_adapting.load(), "the rule's thread: still running after its change");
    // (the peak's hold, 30 s, passed on the rule's clock, the game no longer waiting: its try of the standard, the level
    // read first (the peak it set: the made-up driver's level follows the state), on the same file and context, its stream
    // the next one. The trace is kept, not reset: a test thread held up past the hold would erase a try made meanwhile)
    skew.store(31000000000LL);
    must(calls_reach(pstate(gpu_clock::STANDARD, kFd, 41), 10000), "the rule's thread: the standard within 10 s of the hold");
    calls_between_are("the rule's thread, the peak's hold passed: the level read, then its try of the standard",
                      pstate(gpu_clock::PEAK, kFd, 41), pstate(gpu_clock::STANDARD, kFd, 41),
                      seq({level_read(n + 1, 48, l129.c_str()), pstate(gpu_clock::STANDARD, kFd, 41)}));
    // (the change's log comes after its call: up to 30 s for a loaded machine, as the peak's; the time at the peak 31 s and
    // what passed meanwhile, not the hold's 30)
    must(logged_soon("adaptive: standard", 30000), "the rule's thread: its try of the standard logged within 30 s");
    // (31 s and more where the first standard after the peak was asked with the skew; 30 s and more where the hold passed
    // before it, the test thread held up)
    const long at_peak = skew_at_standard.load() >= 31000000000LL ? 31 : 30;
    check(logged_number("adaptive: standard (tried after ") >= at_peak,
          "the rule's thread: the standard's log says the time at the peak, not the hold's 30");
    // (then a level someone else set, and the game waiting again: the rule reads it before the peak, leaves it theirs and
    // ends: nothing asked, nothing closed (the context and the file last as long as the process))
    System elsewhere = held;
    elsewhere.level = "manual";
    reset(elsewhere);
    n = stream();
    stop.store(false);
    std::thread again = own_thread([&] {
        while (!stop.load())
            mkwvk::gpu_clock_timed(1, [] {
                std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));
                return 0;
            });
    });
    must(code_threads_end(ended + 1, 30000), "the rule's thread: ended within 30 s by a level someone else set");   // (to its return)
    stop.store(true);
    again.join();
    check(!mkwvk::gpu_clock_adapting.load(), "the rule's thread: ended by a level someone else set");
    calls_are("the rule's thread, a level someone else set: read, then nothing", seq({level_read(n, 48, l129.c_str())}));
    check(logged("not the standard state it held (set elsewhere, or put back by the driver, as after a resume): it stays as it is"),
          "the rule's thread: its end logged, not blamed on anyone");
    // (its ticks a tick apart: each of its sleeps kTickMs, and a tick (a read of the clock) after each)
    std::lock_guard lk(events_mu);
    const auto ticks = std::count(events.begin(), events.end(), 'S');
    const bool paced = events.find('s') == std::string::npos && events.find("SS") == std::string::npos;
    check(ticks >= 10 && paced, fmt("the rule's thread: a tick every kTickMs (%lld sleeps; %s)", (long long)ticks, events.substr(0, 60).c_str()));
}

} // namespace

int main() {
#ifdef OLD_DRM
    printf("gpu clock device: built with an amdgpu_drm.h from before the stable power states\n");
    return 0;
#endif
    harness_cases();
    read_line_cases();
    node_cases();
    open_cases();
    request_cases();
    drm_io_cases();
    whole_cases();
    {
        std::lock_guard lk(mu);
        check(streams.size() <= (mkwvk::gpu_clock_adapting.load() ? 1u : 0u), "every stream closed (but the rule's thread's)");
    }
    check(folders_left == 0 && sys.dirs_open == 0, "every case closed each folder it opened");
    if (failures) {
        printf("gpu clock device: %d check(s) failed\n", failures);
        return 1;
    }
    printf("gpu clock device: every call to the system as reviewed, in each case\n");
    return 0;
}
