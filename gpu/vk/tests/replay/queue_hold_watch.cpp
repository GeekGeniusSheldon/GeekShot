// A hold of the replay's queue's lock (dev.present_mu) of 100 ms or more is said by the thread that held it, with its name and
// the longest named call it made in it (vk_replay.cpp queue_hold_watch, vk_internal.h QueueCall; PRF-39: a 5 s freeze in the
// headset whose holder the log did not name). The recorder's own events still reach it; the other queue locks are not timed;
// at most one line a second, the holds in between counted in the next.
#include "std_all.h"
#include <cstdarg>
#include <cwchar>
#include "check.h"

// (the Win32 calls the thread's name is read with: host/posix/windows.h's on Linux)
using HRESULT = long;
using PWSTR = wchar_t*;
using HANDLE = void*;
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
constexpr unsigned CP_UTF8 = 65001;
static HANDLE GetCurrentThread() { return nullptr; }
static HRESULT GetThreadDescription(HANDLE, PWSTR* w) {
    static const wchar_t name[] = L"mkw_vk test";
    *w = (PWSTR)std::calloc(sizeof name / sizeof *name, sizeof(wchar_t));
    std::wmemcpy(*w, name, sizeof name / sizeof *name);
    return 0;
}
static void* LocalFree(void* p) { std::free(p); return nullptr; }
static int WideCharToMultiByte(unsigned, unsigned long, const wchar_t* w, int, char* s, int cap, const char*, int*) {
    int n = 0;
    for (; w[n] && n < cap - 1; n++) s[n] = (char)w[n];
    s[n] = 0;
    return n + 1;
}

namespace mkwvk {
static std::string said;
static bool (*held_now)() = nullptr;   // (whether the timed lock is held while a line is written)
static bool said_held = false;
void logf(const char* f, ...) {
    char line[512];
    va_list a;
    va_start(a, f);
    std::vsnprintf(line, sizeof line, f, a);
    va_end(a);
    said += line, said += "\n";
    if (held_now && held_now()) said_held = true;
}
namespace rec {
static int events[5];   // (what the recorder was told, by phase)
void queue_lock_event(int phase, bool) { events[phase]++; }
}  // namespace rec
#include "cut/qhw_queue_mutex.inc"
#include "cut/qhw_watch.inc"
}  // namespace mkwvk
using namespace mkwvk;

static QueueMutex present_mu, other_mu{false};
static bool present_mu_held() {   // (tried from another thread: the logging one may hold it)
    bool took = false;
    std::thread([&] { if (present_mu.m.try_lock()) present_mu.m.unlock(), took = true; }).join();
    return !took;
}
static void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static bool has(const char* text) { return said.find(text) != std::string::npos; }

TEST_CASE("a long hold of dev.present_mu said, with its thread and its longest call") {
    queue_lock_hook = queue_hold_watch;
    held_now = present_mu_held;
    said.clear();
    {
        std::lock_guard lk(present_mu);
        { const QueueCall named("vkQueueSubmit2"); sleep_ms(5); }
        { const QueueCall named("vkDeviceWaitIdle"); sleep_ms(120); }
        sleep_ms(30);
    }
    CHECK_MESSAGE(has("vk: the replay's queue's lock (dev.present_mu) held "), said);
    CHECK_MESSAGE(has(" ms by mkw_vk test, "), said);
    CHECK_MESSAGE(has(" ms of it in vkDeviceWaitIdle\n"), said);   // (the longest call, not the last nor the first)
    CHECK_MESSAGE((rec::events[1] == 1 && rec::events[2] == 1), "the recorder is told of the lock still");
    CHECK_MESSAGE(!said_held, "the line is written once dev.present_mu is let go");

    said.clear();
    { std::lock_guard lk(present_mu); sleep_ms(5); }   // (short: nothing)
    { std::lock_guard lk(other_mu); sleep_ms(120); }   // (another queue's lock: not timed)
    CHECK_MESSAGE(said.empty(), said);

    { std::lock_guard lk(present_mu); sleep_ms(110); }   // (long, but within the second of the line before: counted)
    CHECK_MESSAGE(said.empty(), said);
    sleep_ms(1000);
    {
        std::unique_lock lk(present_mu, std::try_to_lock);   // (a try that took it is timed too)
        REQUIRE(lk.owns_lock());
        sleep_ms(110);
    }
    CHECK_MESSAGE(has(" ms by mkw_vk test (1 more"), said);   // (no named call in this hold: the one before's is not carried over)
    CHECK_MESSAGE(has("(1 more over 100 ms since the last line)\n"), said);
}
