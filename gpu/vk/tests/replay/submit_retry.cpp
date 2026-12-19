// A submit refused for want of memory is made again, not dropped (#1879): submit_or_retry cut from vk_replay.cpp on a
// stand-in queue (waits for the GPU and tells the next present, kTries at most; RX_VK_SUBMIT_RETRY=0; RX_VK_TEST_SUBMIT_REFUSE),
// and -3 after a GPU reset (Qualcomm's Windows driver) is a lost device. Each mode a fresh process.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/submit_retry.h"

enum VkResult { VK_SUCCESS = 0, VK_ERROR_OUT_OF_HOST_MEMORY = -1, VK_ERROR_OUT_OF_DEVICE_MEMORY = -2, VK_ERROR_INITIALIZATION_FAILED = -3,
                VK_ERROR_DEVICE_LOST = -4 };
typedef void* VkSemaphore;
enum { VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO = 1000314005, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT = 0x10000 };
struct VkSemaphoreSubmitInfo { int sType; VkSemaphore semaphore; uint64_t value; int stageMask; };
struct VkSubmitInfo2 { int sType; uint32_t waitSemaphoreInfoCount; const VkSemaphoreSubmitInfo* pWaitSemaphoreInfos; };
typedef void* VkFence;
typedef void* VkQueue;
// (the present gate, #3298, cut out: never armed here, so submit_or_retry adds no wait)
static VkSemaphore present_gate = nullptr;
static std::atomic<uint64_t> present_gate_pending{0};
// (#1539's count of refused submits, which a screenshot's annotation reads: counted here, read by no case)
static std::atomic<uint64_t> failed_submit_epoch{0};
static struct { VkQueue queue = nullptr; } dev;
static std::string log_text;
#define logf fixture_logf   // (not <cmath>'s logf)
static void logf(const char* f, ...) {
    char line[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(line, sizeof line, f, ap);
    va_end(ap);
    log_text += line, log_text += "\n";
}
static bool retry_switch = true;
static bool env_on_or(const char* name, int) { return std::strcmp(name, "RX_VK_SUBMIT_RETRY") || retry_switch; }
static int waits = 0, told = 0, pressed = 0, driver_calls = 0;
static VkResult script[8];
static int script_at = 0;
static void vkQueueWaitIdle(VkQueue) { waits++; }
static bool told_after_pressed = true;   // (each flag to the present after the valves were told: it trims for the run)
static void texture_memory_refused() { told_after_pressed &= pressed > told, told++; }
static void memory_submit_refused() { pressed++; }   // (the import valves: memory/import_dead checks what they do with it)
static VkResult vkQueueSubmit2(VkQueue, int, const VkSubmitInfo2*, VkFence) {
    driver_calls++;
    return script[std::min(script_at++, 7)];
}
namespace ui {
static int publications = 0;
static bool accepted = false;
void pause_body_submitted(const VkSubmitInfo2&, bool ok) {
    publications++;
    accepted = ok;
}
}  // namespace ui
// (vk_replay.cpp's device_lost never returns: it writes the report and ends the process. Here it throws, so the test sees it)
struct DeviceLost { std::string why; };
static int lost_calls = 0;
[[noreturn]] static void device_lost(const char* why = nullptr) {
    lost_calls++;
    throw DeviceLost{why ? why : ""};
}

#include "cut/submit_or_retry.inc"

static int failures = 0;
static void expect(bool ok, const char* what) {
    if (!ok) failures++, std::printf("FAIL: %s\n", what);
}
static VkResult run(std::initializer_list<VkResult> answers) {
    int i = 0;
    for (VkResult r : answers) script[i++] = r;
    for (; i < 8; i++) script[i] = VK_SUCCESS;
    script_at = 0, waits = 0, told = 0, pressed = 0, driver_calls = 0, lost_calls = 0, told_after_pressed = true;
    ui::publications = 0;
    VkSubmitInfo2 si{};
    const VkResult result = submit_or_retry(si, nullptr);
    expect(ui::publications == 1 && ui::accepted == (result == VK_SUCCESS), "only the final submit result reaches the painter");
    return result;
}

static int run_case(const char* m) {
    const std::string mode = m;
    if (mode == "on") {
        expect(run({VK_SUCCESS}) == VK_SUCCESS && driver_calls == 1 && waits == 0, "a submit taken: made once, no wait");
        // (the Legion Go's: refused for want of device memory, taken once the GPU is idle and memory given back)
        VkResult r = run({VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS});
        if (driver_calls == 1)
            std::printf("FAIL: a submit refused for want of memory (-2) is dropped, not made again (#1879)\n"), failures++;
        expect(r == VK_SUCCESS, "refused twice, then taken: the submit's result is VK_SUCCESS");
        expect(driver_calls == 3 && waits == 2 && told == 2,
               "each try after a refusal waits for the GPU and tells the next present");
        expect(pressed == 2, "each try after a refusal tells the import valves the system heap is full");
        expect(told_after_pressed, "the present is flagged before the import valves are told: it can miss the run's trim");
        r = run({VK_ERROR_OUT_OF_HOST_MEMORY, VK_SUCCESS});
        expect(r == VK_SUCCESS && driver_calls == 2, "a refusal for want of host memory is tried again too");
        r = run({VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS});
        expect(r == VK_ERROR_OUT_OF_DEVICE_MEMORY && driver_calls == submit_retry::kTries,
               "refused every time: kTries tries in all, then the refusal returned");
        expect(pressed == submit_retry::kTries, "the last try's refusal does not date the import valves' hold");
        expect(told == submit_retry::kTries && told_after_pressed,
               "the last try's refusal does not flag the present: a run of refusals it begins keeps its spare trim pending");
        r = run({VK_ERROR_DEVICE_LOST, VK_SUCCESS});
        expect(r == VK_ERROR_DEVICE_LOST && driver_calls == 1 && waits == 0, "a lost device is not tried again");
        expect(log_text.find("refused for want of memory") != std::string::npos, "the refusal is logged");
    } else if (mode == "off") {   // (RX_VK_SUBMIT_RETRY=0)
        retry_switch = false;
        const VkResult r = run({VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_SUCCESS});
        expect(r == VK_ERROR_OUT_OF_DEVICE_MEMORY && driver_calls == 1 && waits == 0, "RX_VK_SUBMIT_RETRY=0: dropped, as before");
        expect(pressed == 0 && told == 0,
               "RX_VK_SUBMIT_RETRY=0: a refusal presses the import valves or flags the present, not as before");
    } else if (mode == "reset") {   // (Qualcomm's driver after Windows reset a hung GPU: -3 from every submit)
        bool lost = false;
        std::string why;
        try {
            run({VK_ERROR_INITIALIZATION_FAILED, VK_SUCCESS});
        } catch (const DeviceLost& e) {
            lost = true, why = e.why;
        }
        if (!lost)
            std::printf("FAIL: a submit refused with VK_ERROR_INITIALIZATION_FAILED (-3) after a GPU reset is not taken as a lost "
                        "device: the game froze for good with no report (Adreno X1-85, Qualcomm's Windows driver)\n"), failures++;
        expect(!lost || lost_calls == 1, "device_lost is called once");
        expect(driver_calls == 1 && waits == 0, "a submit refused with -3 is not tried again");
        expect(!lost || why.find("reset") != std::string::npos, "the report says the GPU was reset");
        expect(log_text.find("taken as a lost device") != std::string::npos, "the log says why the game ends");
    } else if (mode == "refuse") {   // (RX_VK_TEST_SUBMIT_REFUSE=1: the first try of every submit refused without the driver)
        for (int i = 0; i < 3; i++) {
            const VkResult r = run({VK_SUCCESS});
            expect(r == VK_SUCCESS && driver_calls == 1 && waits == 1, "a test refusal: the second try made, and taken");
        }
    }
    return failures ? 1 : 0;
}

TEST_CASE("submit_or_retry") {
    for (const char* mode : {"on", "off", "reset", "refuse"}) {
        CAPTURE(mode);
        ScopedEnv refuse("RX_VK_TEST_SUBMIT_REFUSE", std::string(mode) == "refuse" ? "1" : nullptr);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

// (the rules the cut cannot see) The body of the function a marker opens, by its braces.
static std::string body(const std::string& src, const char* marker) {
    const size_t at = src.find(marker), open = src.find('{', at);
    REQUIRE_MESSAGE(at != std::string::npos, marker);
    int depth = 0;
    for (size_t i = open; i < src.size(); i++)
        if (src[i] == '{') depth++;
        else if (src[i] == '}' && --depth == 0) return src.substr(at, i + 1 - at);
    return src.substr(at);
}
TEST_CASE("every replay submit retries; nothing destroyed under the queue's lock; the present after a refusal frees") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp"), tex = read_repo_file("gpu/vk/vk_texture.cpp");
    size_t direct = 0;
    for (size_t at = 0; (at = replay.find("vkQueueSubmit2(dev.queue", at)) != std::string::npos; at++) direct++;
    CHECK_MESSAGE(direct == 1, "vkQueueSubmit2 called directly outside submit_or_retry");
    const std::string give = body(replay, "void submit_give_back(int tried, VkResult res)");
    for (const char* destroy : {"reap_now", "destroy_", "vkDestroy", "vmaFree", "vmaDestroy"})
        CHECK_MESSAGE(give.find(destroy) == std::string::npos, "submit_give_back destroys under the queue's lock: ", destroy);
    CHECK((give.find("vkQueueWaitIdle(dev.queue);") != std::string::npos && give.find("submit_refused_tell();") != std::string::npos));
    // (the flag after the valves' run, with release, and taken with acquire below: the present sees the run's start)
    CHECK(body(tex, "void texture_memory_refused()").find("memory_refused.store(true, std::memory_order_release);") !=
          std::string::npos);
    const std::string frame = body(tex, "void texture_frame(uint64_t completed)");
    const size_t took = frame.find("if (memory_refused.exchange(false, std::memory_order_acquire)) {"),
                 arenas = frame.find("for (auto it = arenas.begin(); it != arenas.end();) {");
    REQUIRE_MESSAGE((took != std::string::npos && arenas != std::string::npos && took < arenas),
                    "texture_frame takes the refusal before its look at the staging arenas");
    for (const char* part : {"linux_entered_pressure = true;", "reap_now(UINT64_MAX, true)", "reap_now(UINT64_MAX, false)",
                             "memory_refused_spares()"})
        CHECK_MESSAGE(frame.substr(took, arenas - took).find(part) != std::string::npos, "texture_frame after a refusal: ", part);
}
LS_SELF_MAIN(run_case)
