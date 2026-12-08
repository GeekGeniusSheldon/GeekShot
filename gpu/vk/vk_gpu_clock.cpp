// (longshot) The GPU's clock on the Steam Deck (vk_gpu_clock.h; why and when: gpu_clock.h).
//
// The device's render node (VK_EXT_physical_device_drm: /dev/dri/renderD<minor>) is opened once more, beside the driver's own
// file, and an amdgpu context is made on it with DRM_IOCTL_AMDGPU_CTX (AMDGPU_CTX_OP_ALLOC_CTX). That context asks for the
// stable power state (AMDGPU_CTX_OP_SET_STABLE_PSTATE), which the driver applies to the whole device. The file stays open
// until the process ends: then the driver frees the context and puts back the level it found (auto), whether the game closed
// or crashed. Nothing is submitted on the context. The level is read from sysfs first (/sys/dev/char/<major>:<minor>/device/
// power_dpm_force_performance_level, readable by every user), so that a level someone chose is left alone. On the Steam Deck
// by default (the device policy's gpu_clock_adapt), elsewhere only when RX_VK_GPU_CLOCK asks for it (gpu_clock.h looked_at,
// choose): there, unset, nothing is opened or read. RX_VK_GPU_CLOCK=adaptive: the same context changes the state as gpu_clock.h's Adapt says, on a thread of
// its own (adapt_start).
#include "vk_gpu_clock.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <thread>

#ifdef __linux__
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#endif

#include "gpu_clock.h"
#include "settings/settings.h"   // (settings_start: gpu_clock)
#include "setting_text.h"
#include "vk_internal.h"

namespace mkwvk {

std::atomic<bool> gpu_clock_adapting{false};

#ifdef __linux__
namespace {

// The amdgpu context ioctl as the kernel's include/uapi/drm/amdgpu_drm.h has it (union drm_amdgpu_ctx, DRM_IOCTL_AMDGPU_CTX),
// written out so that the build needs neither libdrm nor the kernel's headers; tests/test_gpu_clock.py compares it with the
// system's header where there is one
struct CtxIn {
    uint32_t op, flags, ctx_id;
    int32_t priority;
};
union CtxOut {
    struct {
        uint32_t ctx_id, pad;
    } alloc;
    struct {
        uint64_t flags;
        uint32_t hangs, reset_status;
    } state;
    struct {
        uint32_t flags, pad;
    } pstate;
};
union Ctx {
    CtxIn in;
    CtxOut out;
};
static_assert(sizeof(Ctx) == 16, "union drm_amdgpu_ctx is 16 bytes");
constexpr uint32_t kOpAllocCtx = 1;          // (AMDGPU_CTX_OP_ALLOC_CTX)
constexpr uint32_t kOpSetStablePstate = 6;   // (AMDGPU_CTX_OP_SET_STABLE_PSTATE)
// (DRM_IOWR(DRM_COMMAND_BASE + DRM_AMDGPU_CTX, union drm_amdgpu_ctx): DRM_IOCTL_BASE 'd', DRM_COMMAND_BASE 0x40, DRM_AMDGPU_CTX 2)
const unsigned long kIoctlAmdgpuCtx = _IOWR('d', 0x40 + 0x02, Ctx);

bool read_line(const char* path, char* out, size_t n) {
    FILE* f = fopen(path, "r");
    if (!f) return false;
    const bool ok = fgets(out, (int)n, f) != nullptr;
    fclose(f);
    if (ok) out[strcspn(out, "\r\n")] = 0;
    return ok;
}

// (Adapt's rule: gpu_clock.h Worker) The device as the rule's thread asks it: the level from sysfs, the state on the
// start's context
// (the level's path, /sys/dev/char/<major>:<minor>/device/power_dpm_force_performance_level, and the render node's,
// /dev/dri/renderD<minor>: room for any device numbers, 32 bits each; a path cut short would read no level, ever)
constexpr size_t kLevelPath = 96, kNodePath = 48;
static_assert(kLevelPath >= sizeof "/sys/dev/char/4294967295:4294967295/device/power_dpm_force_performance_level" &&
                  kNodePath >= sizeof "/dev/dri/renderD4294967295",
              "the paths have room for any render node's numbers");

struct DrmIo {
    int fd;
    uint32_t id;
    std::array<char, kLevelPath> path;   // (the level's path, by value: the thread outlives the start's buffer)
    int err = 0;                 // (the refused ioctl's errno, for the log)
    static int64_t now() { return gpu_clock_now(); }
    static int64_t waited() { return gpu_clock_waits.total.load(std::memory_order_relaxed); }
    bool level(char* out, size_t n) const { return read_line(path.data(), out, n); }
    bool set(unsigned state) {
        Ctx q{};
        q.in.op = kOpSetStablePstate, q.in.ctx_id = id, q.in.flags = state;
        if (ioctl(fd, kIoctlAmdgpuCtx, &q) == 0) return true;
        err = errno;
        return false;
    }
    static void unread(unsigned held) {
        logf("vk: GPU clock: adaptive: the power level could not be read; the %s state stays until it can be", gpu_clock::name(held));
    }
    static void theirs(const char* level, unsigned held) {
        logf("vk: GPU clock: adaptive ends: the power level is %s, not the %s state it held (set by someone else): it stays theirs",
             level, gpu_clock::name(held));
    }
    void refused(unsigned want, unsigned held) const {
        logf("vk: GPU clock: adaptive ends: amdgpu refused the %s power state (%s); its level stays %s, the clocks as the driver "
             "left them", gpu_clock::name(want), strerror(err), gpu_clock::name(held));
    }
    static void changed(unsigned want, const gpu_clock::Adapt& a, int changes) {
        if (want == gpu_clock::PEAK)
            logf("vk: GPU clock: adaptive: peak (the game waited for the GPU %.1f%% of its last look at the standard state; the "
                 "standard tried again in %.0f s), change %d", a.share * 100, a.hold / 1e9, changes);
        else
            logf("vk: GPU clock: adaptive: standard (tried after %.0f s at the peak), change %d", a.hold / 1e9, changes);
    }
};

// (RX_VK_GPU_CLOCK=adaptive, and Auto on the Deck) The rule's thread (gpu_clock.h Worker): a tick every half second, and a
// change of state asked there, as each takes the driver 5-11 ms (the Deck OLED, 2026-12-07: standard and peak in turn on
// one context), so that no frame of the game waits for it. On a kernel without amdgpu's fix to its context's teardown
// (stable kernels got it in 2026), the context's end gives back auto over a level someone wrote meanwhile, as with a held
// state. The thread lasts as long as the process, as the file does; with no thread to be had, the peak (gpu_clock.h
// no_worker)
void adapt_start(int fd, uint32_t id, const char* path, unsigned start) {
    gpu_clock_adapting.store(true, std::memory_order_relaxed);
    DrmIo io{fd, id, {}};   // (no allocation before the try below: the renderer's new_handler ends the game)
    snprintf(io.path.data(), io.path.size(), "%s", path);
    try {
        std::thread([io, start]() mutable {
            gpu_clock::Worker<DrmIo> w(io, start);
            do std::this_thread::sleep_for(std::chrono::milliseconds(500));
            while (w.tick());
            gpu_clock_adapting.store(false, std::memory_order_relaxed);
        }).detach();
    } catch (const std::exception& e) {   // (std::system_error: no thread to be had, at a task limit)
        gpu_clock_adapting.store(false, std::memory_order_relaxed);
        switch (gpu_clock::no_worker(io, start)) {
        case gpu_clock::NoWorker::peak:
            logf("vk: GPU clock: adaptive ends: no thread for it (%s); the peak held instead, as with the render thread", e.what());
            break;
        case gpu_clock::NoWorker::unread:
            logf("vk: GPU clock: adaptive ends: no thread for it (%s); the power level could not be read: the standard state "
                 "stays", e.what());
            break;
        case gpu_clock::NoWorker::theirs:
            logf("vk: GPU clock: adaptive ends: no thread for it (%s); the power level is someone else's: it stays theirs", e.what());
            break;
        case gpu_clock::NoWorker::refused:
            logf("vk: GPU clock: adaptive ends: no thread for it (%s); amdgpu refused the peak (%s): the clocks as the driver left "
                 "them", e.what(), strerror(io.err));
            break;
        }
    }
}


// The device at its creation, as the system has it (gpu_clock.h start, which says what each is for): the render node
// VK_EXT_physical_device_drm names, its power level's file in sysfs, the node's own file, checked to be that node, and
// amdgpu's context on it, made and asked for the state
struct DrmStart {
    bool drm;   // (VK_EXT_physical_device_drm enabled on the device)
    VkPhysicalDeviceDrmPropertiesEXT props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT};
    char path[kLevelPath] = "", node_path[kNodePath] = "";
    bool node() {
        if (drm) {
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            p2.pNext = &props;
            vkGetPhysicalDeviceProperties2(dev.physical, &p2);
        }
        if (!props.hasRender) {
            logf("vk: GPU clock: the driver's own (the device's render node is not known: no VK_EXT_physical_device_drm)");
            return false;
        }
        snprintf(path, sizeof path, "/sys/dev/char/%lld:%lld/device/power_dpm_force_performance_level", (long long)props.renderMajor,
                 (long long)props.renderMinor);
        snprintf(node_path, sizeof node_path, "/dev/dri/renderD%lld", (long long)props.renderMinor);
        return true;
    }
    bool level(char* out, size_t n) const { return read_line(path, out, n); }
    static bool render_thread() { return replay_render_thread_on(); }   // (vk_internal.h; decided once, from the settings)
    static void own(const gpu_clock::Choice& c, const char* level) {
        logf("vk: GPU clock: the driver's own: %s (the power level: %s)", c.why, level ? level : "not read");
    }
    int open() const {
        const int fd = ::open(node_path, O_RDWR | O_CLOEXEC);
        struct stat st{};
        if (fd < 0 || fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode) ||
            st.st_rdev != makedev((unsigned)props.renderMajor, (unsigned)props.renderMinor)) {
            logf("vk: GPU clock: the driver's own: %s is not the device's render node (%s)", node_path, fd < 0 ? strerror(errno) : "");
            if (fd >= 0) ::close(fd);
            return -1;
        }
        return fd;
    }
    bool context(int fd, uint32_t& id) const {
        Ctx a{};
        a.in.op = kOpAllocCtx;
        if (ioctl(fd, kIoctlAmdgpuCtx, &a) != 0) {
            logf("vk: GPU clock: the driver's own: no amdgpu context on %s (%s)", node_path, strerror(errno));
            return false;
        }
        id = a.out.alloc.ctx_id;
        return true;
    }
    static bool state(int fd, uint32_t id, unsigned pstate) {
        Ctx a{};
        a.in.op = kOpSetStablePstate, a.in.ctx_id = id, a.in.flags = pstate;
        if (ioctl(fd, kIoctlAmdgpuCtx, &a) != 0) {
            logf("vk: GPU clock: the driver's own: amdgpu refused the %s power state (%s)", gpu_clock::name(pstate), strerror(errno));
            return false;
        }
        return true;
    }
    static void close(int fd) { ::close(fd); }
    void held(const gpu_clock::Choice& c, const char* level) const {
        char now[48] = "";
        read_line(path, now, sizeof now);
        logf("vk: GPU clock: amdgpu's %s power state held while the game runs%s (%s; the power level %s -> %s). RX_VK_GPU_CLOCK=0 "
             "leaves the clocks to the driver", gpu_clock::name(c.pstate), c.adapt ? ", then the peak where the game waits for the GPU" : "",
             c.why, level ? level : "not read", now[0] ? now : "not read");
    }
    void adapt(int fd, uint32_t id, unsigned pstate) const { adapt_start(fd, id, path, pstate); }
};

} // namespace

void gpu_clock_device_created(bool drm) {
    const VkPhysicalDeviceProperties& p = dev.props;
    gpu_clock::Facts f;
    f.amd = p.vendorID == 0x1002;
    f.deck = gpu_clock::steam_deck(p.deviceName, getenv("SteamDeck"), p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU);
    f.auto_adapt = dev.policy.gpu_clock_adapt;   // (device_policy.h: the Deck's own APU, on Linux)
    // (the gpu_clock setting, RX_VK_GPU_CLOCK, as the switch's text: Auto none, Off "0", Peak "peak", Standard "standard",
    // Adaptive "adaptive")
    f.env = setting_word(settings_start().gpu_clock, {nullptr, "0", "peak", "standard", "adaptive"});
    DrmStart io{drm};
    gpu_clock::start(io, f);
}

#else
void gpu_clock_device_created(bool) {}
#endif

} // namespace mkwvk
