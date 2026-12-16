// The capture's copy helpers (vk_memory.cpp copy_pages, copy_pairs and the helpers' queue, cut): shared by take_capture's
// shadow (copy_pairs) and guest page captures (copy_pages) from two threads at once; each call returns with its own copies
// made, and runs its own parts when every helper is busy. The helpers wait for ever: a process of its own.
#define _CRT_SECURE_NO_WARNINGS
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "gpu/vk/compat/longshot_env.h"
#include "self_run.h"
#include "std_all.h"
#include <condition_variable>
#define EXPECT(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::fflush(stderr); std::_Exit(1); } } while (0)
typedef size_t SIZE_T;
constexpr uint64_t kPageShift = 12;
static std::vector<uint8_t> guest(4096 * 4096);   // (16 MB of "guest memory")
struct Host { void* guest_base() { return guest.data(); } uint64_t guest_size() { return guest.size(); } } host_obj, *host = &host_obj;
static std::atomic<bool> hold_guest{false};   // (copy_pages' guest copies wait while it is set: the helpers kept busy)
// (capture_threads as the game sets it from RX_VK_CAPTURE_THREADS: the count plus one; unset Auto)
static struct { int capture_threads = 0; } fixture_settings;
static const auto& settings_start() {
    const char* e = std::getenv("RX_VK_CAPTURE_THREADS");
    fixture_settings.capture_threads = e ? std::atoi(e) + 1 : 0;
    return fixture_settings;
}
static std::atomic<int> held{0};
static bool guarded_copy(void* dst, const void* src, size_t n) {
    if (hold_guest.load()) {
        held++;
        while (hold_guest.load()) std::this_thread::yield();
    }
    std::memcpy(dst, src, n);
    return true;
}
static void copy_fence() {}   // (#1619's fence after a page-by-page retry: the stub's copies are plain memcpy)
static int GetCurrentThread() { return 0; }
static void SetThreadDescription(int, const wchar_t*) {}
#include "cut/copy_pair.inc"
#include "cut/copy_part_struct.inc"
;
#include "cut/copy_part_fn.inc"
#include "cut/copy_helpers_struct.inc"
 copy_helpers;
#include "cut/copy_helpers_rest.inc"
static void fill(uint8_t* p, uint32_t seed) { for (int i = 0; i < 4096; i += 4) { uint32_t v = seed * 2654435761u + i; std::memcpy(p + i, &v, 4); } }
static int run_case(const char*) {
    for (uint32_t pg = 0; pg < 4096; pg++) fill(guest.data() + (uint64_t)pg * 4096, pg + 1);
    std::atomic<bool> stop{false};
    // (another thread keeps the helpers busy with captures of guest pages, as the replay thread's would)
    std::thread other([&] {
        std::vector<uint32_t> pages(3000);
        std::vector<uint8_t> out(pages.size() * 4096), ok(pages.size());
        for (int round = 0; !stop.load(); round++) {
            for (size_t i = 0; i < pages.size(); i++) pages[i] = (uint32_t)((i * 7 + round) % 4096);
            copy_pages(pages.data(), (int64_t)pages.size(), out.data(), ok.data());
            for (size_t i = 0; i < pages.size(); i++) {
                EXPECT(ok[i]);
                EXPECT(std::memcmp(out.data() + i * 4096, guest.data() + (uint64_t)pages[i] * 4096, 4096) == 0);
            }
        }
    });
    // (this thread: the shadow's pairs, of every size around the helpers' threshold, each checked as soon as its call returns)
    std::vector<uint8_t> src(2500 * 4096), dst(2500 * 4096);
    for (int round = 0; round < 200; round++) {
        static const int sizes[] = {1, 127, 128, 129, 500, 2500};
        const int n = sizes[round % 6];
        for (int i = 0; i < n; i++) fill(src.data() + (uint64_t)i * 4096, (uint32_t)(round * 10007 + i));
        std::memset(dst.data(), 0, (size_t)n * 4096);
        std::vector<CopyPair> pairs;
        for (int i = 0; i < n; i++) pairs.push_back({dst.data() + (uint64_t)(n - 1 - i) * 4096, src.data() + (uint64_t)i * 4096});
        copy_pairs(pairs.data(), (int64_t)pairs.size());
        for (int i = 0; i < n; i++) EXPECT(std::memcmp(dst.data() + (uint64_t)(n - 1 - i) * 4096, src.data() + (uint64_t)i * 4096, 4096) == 0);
    }
    stop = true;
    other.join();
    {   // (every helper (RX_VK_CAPTURE_THREADS=2) and the other caller held in copy_pages' guest copies: copy_pairs runs its
        // own parts and returns)
        hold_guest = true;
        std::vector<uint32_t> pages(3000);
        for (size_t i = 0; i < pages.size(); i++) pages[i] = (uint32_t)i;
        std::vector<uint8_t> out(pages.size() * 4096), ok(pages.size());
        std::thread held_caller([&] { copy_pages(pages.data(), (int64_t)pages.size(), out.data(), ok.data()); });
        while (held.load() < 3) std::this_thread::yield();
        const int n = 2500;
        for (int i = 0; i < n; i++) fill(src.data() + (uint64_t)i * 4096, (uint32_t)(77 + i));
        std::vector<CopyPair> pairs;
        for (int i = 0; i < n; i++) pairs.push_back({dst.data() + (uint64_t)i * 4096, src.data() + (uint64_t)i * 4096});
        copy_pairs(pairs.data(), n);
        EXPECT(std::memcmp(dst.data(), src.data(), (size_t)n * 4096) == 0);
        hold_guest = false;
        held_caller.join();
        for (size_t i = 0; i < pages.size(); i++) EXPECT(ok[i] && std::memcmp(out.data() + i * 4096, guest.data() + i * 4096, 4096) == 0);
    }
    std::printf("PASS: copy_pairs and copy_pages share the helpers; each call returns with its own copies made, "
                "its own parts run by itself when the helpers are busy\n");
    std::fflush(stdout);
    // (the helpers are detached and wait on copy_helpers' condition variable for good: running its destructor at exit would
    // wait for them, as the game never does)
    std::_Exit(0);
}

TEST_CASE("copy_pairs and copy_pages share the helpers; each call returns with its own copies made") {
    ScopedEnv threads("RX_VK_CAPTURE_THREADS", "2");
    const SelfRun r = run_self("helpers");
    CAPTURE(r.out);
    CHECK(r.status == 0);
    CHECK(r.out.find("PASS") != std::string::npos);
}
LS_SELF_MAIN(run_case)
