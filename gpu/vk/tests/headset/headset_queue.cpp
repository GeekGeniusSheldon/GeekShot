// The headset session's queue (vk_headset_picture.cpp queue_hold, vk_headset.cpp held; PRF-39). On main the runtime's calls
// are made under dev.present_mu, the replay's queue's lock, which every replay submit takes, and an out-of-process runtime's
// frame call may wait for its server. With a queue of its own, a runtime call that stalls holds that queue's lock alone: a
// replay submit takes dev.present_mu meanwhile. A call of 100 ms or more is said with its name and time, at most once a second.
// Without a queue to spare: the replay's queue and its lock.
#include "std_all.h"
#include <cstdarg>
#include "check.h"

using VkQueue = int*;
using XrResult = int;

namespace mkwvk {
static std::string said;   // (every line logged, one after another)
static bool (*locks_held)() = nullptr;   // (whether a queue's lock is held while a line is written)
static bool said_held = false;
void logf(const char* f, ...) {
    char line[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(line, sizeof line, f, a);
    va_end(a);
    said += line, said += "\n";
    if (locks_held && locks_held()) said_held = true;
}
#include "cut/headset_queue_mutex.inc"
namespace rec { struct Settled {}; }
static int queues[2];
static struct {
    VkQueue queue = &queues[0], headset_queue = nullptr;
    uint32_t headset_queue_index = 0;
    QueueMutex present_mu, headset_queue_mu{false};
} dev;
namespace headset {
#include "cut/headset_queue_hold.inc"
#include "cut/headset_held.inc"
}  // namespace headset
}  // namespace mkwvk
using namespace mkwvk;

// (from another thread while the runtime's call runs, as the replay's and a second headset call's would: whether a replay submit
// took dev.present_mu within 50 ms, and whether the session's queue's lock was held. Never tried on the calling thread, which
// holds one of them: a std::mutex's try_lock by its owner is undefined)
static bool submitted = false, own_held = false;
static void probe_meanwhile() {
    bool took = false, held = false;
    std::thread t([&] {
        held = !dev.headset_queue_mu.try_lock();
        if (!held) dev.headset_queue_mu.unlock();
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (std::chrono::steady_clock::now() < until)
            if (dev.present_mu.try_lock()) {
                dev.present_mu.unlock();
                took = true;
                return;
            }
    });
    t.join();
    submitted = took, own_held = held;
}
static bool queue_locks_held() {   // (tried from another thread: the logging one may hold one)
    bool held = false;
    std::thread t([&] {
        for (std::mutex* m : {&dev.present_mu.m, &dev.headset_queue_mu.m})
            if (m->try_lock()) m->unlock();
            else held = true;
    });
    t.join();
    return held;
}
static XrResult stalls(int ms) {   // (a runtime call that waits ms: its server, say)
    probe_meanwhile();
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    return 0;
}

TEST_CASE("the runtime's calls on the session's own queue: the replay's submits go on") {
    dev.headset_queue = &queues[1], dev.headset_queue_index = 1;
    CHECK(headset::session_queue() == dev.headset_queue);
    CHECK_MESSAGE(headset::session_queue_index() == 1, "the session is made on the queue its calls are held for");
    locks_held = queue_locks_held;
    said.clear();
    CHECK(headset::held("xrEndFrame", stalls, 150) == 0);
    CHECK_MESSAGE(submitted, "a replay submit waited for the runtime's call (dev.present_mu held across it, as on main)");
    CHECK_MESSAGE(own_held, "the call is made under the session's own queue's lock");
    CHECK_MESSAGE(said.find("the OpenXR runtime's xrEndFrame took ") != std::string::npos, said);
    CHECK_MESSAGE(said.find(" ms, on the session's own queue (0 more") != std::string::npos, said);
    CHECK_MESSAGE(!said_held, "the slow call is said once the queue's lock is let go");

    said.clear();
    headset::held("xrBeginFrame", stalls, 0);   // (a call that does not wait: nothing said)
    headset::held("xrEndFrame", stalls, 120);    // (slow again within the second: counted, not said)
    CHECK_MESSAGE(said.empty(), said);
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    headset::held("xrReleaseSwapchainImage", stalls, 120);
    CHECK_MESSAGE(said.find("xrReleaseSwapchainImage took") != std::string::npos, said);
    CHECK_MESSAGE(said.find("(1 more over 100 ms since the last line)") != std::string::npos, said);
}

TEST_CASE("no queue to spare: the replay's queue, under its lock") {
    dev.headset_queue = nullptr;
    CHECK(headset::session_queue() == dev.queue);
    CHECK(headset::session_queue_index() == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));   // (the line before's second over)
    said.clear();
    headset::held("xrEndFrame", stalls, 120);
    CHECK_MESSAGE(!submitted, "on the replay's queue the call holds dev.present_mu");
    CHECK_MESSAGE(!own_held, "the session's own queue's lock is not taken for it");
    CHECK_MESSAGE(said.find(" ms, on the replay's queue, under its lock") != std::string::npos, said);
    CHECK_MESSAGE(!said_held, "and said once the replay's queue's lock is let go");
}
