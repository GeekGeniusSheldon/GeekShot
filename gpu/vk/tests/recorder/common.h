// The recorder checks' shared parts: vk_work.h's glue (as the renderer defines it) and no-op driver stubs.
#pragma once
#include "child.h"

#include "std_all.h"
#include <type_traits>

namespace mkwvk {
thread_local uint64_t work_epoch = 0;
thread_local bool other_work_since_barrier = true;
thread_local bool dispatch_barrier_owed = false;   // (no dispatch of the game's here: never owed)
void dispatch_owed_barrier() {}
bool gprof_glue_on() { return false; }
GprofGlue::GprofGlue(VkCommandBuffer c, const char* l) : cmd(c), label(l) {}
GprofGlue::~GprofGlue() {}
const char* const call_kind_names[kCallKinds] = {};
std::atomic<uint64_t> call_counts[kCallKinds];
bool call_count_on() { return false; }
inline void (*g_on_log)(const char*) = nullptr;   // (a check counting the lines it looks for)
void logf(const char* fmt, ...) {
    char b[1024];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    std::printf("LOG: %s\n", b);
    if (g_on_log) g_on_log(b);
}
} // namespace mkwvk
namespace rec = mkwvk::rec;

template <class F>
struct Stub;
template <class R, class... A>
struct Stub<R(VKAPI_PTR*)(A...)> {
    static R VKAPI_CALL call(A...) {
        if constexpr (!std::is_void_v<R>) return R{};
    }
};
// (every driver function the fixtures reach, a no-op; a check sets the ones it watches)
#define RX_STUB(f) PFN_##f f = Stub<PFN_##f>::call;
#define RX_STUB_ALL                                                                                                              \
    namespace vkx {                                                                                                              \
    RX_REC_CALLS(RX_STUB, RX_STUB)                                                                                               \
    RX_STUB(vkBeginCommandBuffer) RX_STUB(vkEndCommandBuffer) RX_STUB(vkResetCommandPool) RX_STUB(vkQueueSubmit2)                \
    RX_STUB(vkWaitForFences) RX_STUB(vkGetQueryPoolResults) RX_STUB(vkDestroyBuffer) RX_STUB(vkDestroyDevice)                     \
    RX_STUB(vkGetSemaphoreCounterValue) RX_STUB(vkWaitSemaphores) RX_STUB(vkGetQueueCheckpointDataNV)                            \
    RX_STUB(vkGetDeviceFaultInfoEXT) RX_STUB(vkResetDescriptorPool) RX_STUB(vkDestroyDescriptorPool) RX_STUB(vkResetFences)       \
    RX_STUB(vkDestroyImage) RX_STUB(vkDestroyImageView)                                                                          \
    }

template <class T>
static T H(uint64_t v) {
    return (T)(uintptr_t)v;
}
