// Linux, real threads over host/posix/win32_posix.c: inside the real ReplayPin, guest_bytes' helper threads (vk_texture.cpp)
// read on the process's logical processors and the replaying thread on the pin, undone after; registered std::threads,
// a CreateThread thread and one that calls ExitThread each give their thread record back once.
#include "check.h"
#include <windows.h>
#include <pthread.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>
#include "gpu/vk/cxx_escape.h"
extern "C" long hthread_made, hthread_freed;
static uint64_t mask_now() {
    cpu_set_t s;
    CPU_ZERO(&s);
    REQUIRE(sched_getaffinity(0, sizeof s, &s) == 0);
    uint64_t m = 0;
    for (int i = 0; i < 64; i++) if (CPU_ISSET(i, &s)) m |= 1ull << i;
    return m;
}
static uint64_t reserved;
static std::mutex seen_mu;
static std::map<long, std::set<uint64_t>> seen;   // (each reading thread's masks)
namespace mkwvk {
static void logf(const char*, ...) {}
struct Host {
    uint8_t* (*gpu_ptr)(uint64_t gpu, uint64_t* avail);
    int (*gpu_read)(uint64_t gpu, void* dst, uint64_t n);
    uint64_t (*reserved_cpus)(void);
};
static Host host_v = {
    [](uint64_t, uint64_t* avail) -> uint8_t* { *avail = 0; return nullptr; },
    [](uint64_t gpu, void* dst, uint64_t n) -> int {
        { std::lock_guard<std::mutex> l(seen_mu); seen[syscall(SYS_gettid)].insert(mask_now()); }
        for (uint64_t i = 0; i < n; i++) ((uint8_t*)dst)[i] = (uint8_t)((gpu + i) * 13);
        return 1;
    },
    [] { return reserved; },
};
static Host* host = &host_v;
static bool async_on() { return false; }
static const uint8_t* memory_as_submitted(uint64_t, const uint8_t* p, uint64_t, std::vector<uint8_t>&) { return p; }
#include "cut/rc_replay_pin_mask.inc"
thread_local int replay_pin_depth = 0;
thread_local DWORD_PTR replay_pin_prev = 0;
#include "cut/rc_replay_pin.inc"
;
#include "cut/rc_guest_bytes.inc"
}
static void* registered_exit(void*) {
    GetCurrentThreadId();
    ExitThread(7);
}
static DWORD WINAPI created(void*) { return 3; }
static uint64_t made_mask = 0;
static DWORD WINAPI made_pinned(void*) { made_mask = mask_now(); return 0; }
static void wait_freed(long want) {   // (a thread gives its record back after it is marked done)
    // (up to 30 s: on a loaded CPU (the suite's other checks, the mutants' runs) the last exits came past the old 1 s;
    // the 20 ms after it still catches a record given back twice)
    for (int i = 0; i < 30000 && __atomic_load_n(&hthread_freed, __ATOMIC_ACQUIRE) < want; i++) usleep(1000);
    usleep(20000);
}
// (the records of threads that ended before a count's start given back first: under load the pinned block's thread
// gave its record back during the next count (201 of 200 freed). Settled: no record given back for 200 ms)
static void settle() {
    long last = __atomic_load_n(&hthread_freed, __ATOMIC_ACQUIRE);
    for (int quiet = 0, i = 0; quiet < 200 && i < 10000; i++) {
        usleep(1000);
        const long now = __atomic_load_n(&hthread_freed, __ATOMIC_ACQUIRE);
        quiet = now == last ? quiet + 1 : 0, last = now;
    }
}

TEST_CASE("a pinned replay's helper threads read on the process's processors; thread records given back once") {
    const uint64_t process = mask_now();
    if (__builtin_popcountll(process) < 2 || std::thread::hardware_concurrency() < 4) return;   // (too few for the helpers)
    reserved = 1ull << (63 - __builtin_clzll(process));
    GetCurrentThreadId();   // (the main thread's record, made before the counts)
    std::vector<uint8_t> scratch;
    const uint64_t gpu = 3ull << 40, n = 32ull << 20;
    const long tid = syscall(SYS_gettid);
    {
        mkwvk::ReplayPin pin;
        CHECK(mask_now() == reserved);
        const uint8_t* got = mkwvk::guest_bytes(gpu, n, scratch);
        for (uint64_t i = 0; i < n; i += 4093) CHECK(got[i] == (uint8_t)((gpu + i) * 13));
        HANDLE m = CreateThread(nullptr, 0, made_pinned, nullptr, 0, nullptr);   // (made by the pinned thread: not on its pin)
        REQUIRE(m);
        CHECK(WaitForSingleObject(m, INFINITE) == WAIT_OBJECT_0);
        CloseHandle(m);
        CHECK(made_mask == process);
    }
    CHECK(mask_now() == process);   // (the pin undone)
    CHECK((seen.count(tid) && seen[tid] == std::set<uint64_t>{reserved}));
    CHECK(seen.size() >= 2);
    for (auto& [t, masks] : seen)
        if (t != tid) CHECK(masks == std::set<uint64_t>{process});
    settle();
    long made = hthread_made, freed = hthread_freed;
    for (int round = 0; round < 20; round++) {   // (registered std::threads that end)
        std::vector<std::thread> pool;
        for (int i = 0; i < 10; i++) pool.emplace_back([] { GetCurrentThreadId(); });
        for (auto& t : pool) t.join();
    }
    wait_freed(freed + 200);
    CHECK(hthread_made - made == 200);
    CHECK(hthread_freed - freed == 200);
    made = hthread_made, freed = hthread_freed;
    HANDLE h = CreateThread(nullptr, 0, created, nullptr, 0, nullptr);
    REQUIRE(h);
    CHECK(WaitForSingleObject(h, INFINITE) == WAIT_OBJECT_0);
    DWORD code = 0;
    CHECK((GetExitCodeThread(h, &code) && code == 3));
    CloseHandle(h);
    wait_freed(freed + 1);
    CHECK((hthread_made - made == 1 && hthread_freed - freed == 1));
    made = hthread_made, freed = hthread_freed;
    pthread_t th;
    REQUIRE(pthread_create(&th, nullptr, registered_exit, nullptr) == 0);
    CHECK(pthread_join(th, nullptr) == 0);
    wait_freed(freed + 1);
    CHECK((hthread_made - made == 1 && hthread_freed - freed == 1));
}
