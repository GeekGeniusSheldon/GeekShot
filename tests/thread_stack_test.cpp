// thread_stack (gpu/vk/thread_stack.h): each kind of thread the renderer starts runs a recursion 2 MiB deep, started through the
// real helper, the preparation's bounded pool through warm_bounded::run itself. On macOS the helper's threads have
// thread_stack::kBytes of stack where a std::thread has 512 KiB; elsewhere the helper is std::thread. Built with -DCONTROL, the
// same kinds start std::threads: on macOS each must overflow (the recursion is deeper than macOS's own stack), which is
// caught on an alternate signal stack and said, without a crash report. Also std::thread's own rules for joinable, join, detach
// and moves. No game, no GPU. tests/test_thread_stack.py.
#include "thread_stack.h"
#include "warm_bounded.h"

#include <pthread.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <type_traits>
#include <vector>

#ifdef CONTROL
using Thread = std::thread;
#else
using Thread = thread_stack::thread;
#endif

#if !defined(__APPLE__)
static_assert(std::is_same_v<thread_stack::thread, std::thread>, "off macOS the renderer's threads are std::thread itself");
#endif

namespace {
constexpr size_t kDeep = size_t{2} << 20;   // (the recursion: 2 MiB of frames, four times macOS's own 512 KiB)

int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) std::printf("FAIL: %s\n", what), failures++;
}

std::atomic<const char*> g_kind{"none"};
void say(const char* text) { (void)!write(2, text, std::strlen(text)); }
std::atomic<bool> told{false};
void overflowed(int sig) {   // (on the thread's alternate stack: write and _exit only)
    if (told.exchange(true))   // (the first thread to overflow says it and ends the process; the others wait for that)
        for (;;) pause();
    say("OVERFLOW: ");
    say(sig == SIGBUS ? "SIGBUS" : "SIGSEGV");
    say(" on a thread of the kind ");
    say(g_kind.load());
    say(": its stack is smaller than the recursion\n");
    _exit(3);
}

size_t stack_size() {
#if defined(__APPLE__)
    return pthread_get_stacksize_np(pthread_self());
#else
    pthread_attr_t a;
    size_t size = 0;
    if (!pthread_getattr_np(pthread_self(), &a)) {
        pthread_attr_getstacksize(&a, &size);
        pthread_attr_destroy(&a);
    }
    return size;
#endif
}

__attribute__((noinline)) size_t deep(uintptr_t top, size_t want) {
    volatile unsigned char frame[480];
    frame[0] = 1;
    const size_t used = (size_t)(top - (uintptr_t)&frame[0]);
    const size_t got = used < want ? deep(top, want) : used;
    frame[1] = frame[0];   // (after the call: no tail call)
    return got;
}

struct Seen {
    int threads = 0;
    size_t deepest = SIZE_MAX, stack = SIZE_MAX;
};
std::mutex seen_mu;
Seen seen;

// what every thread runs: an alternate signal stack of its own, then the recursion
void dive() {
    stack_t alt{};
    alt.ss_size = 256 << 10;
    alt.ss_sp = std::malloc(alt.ss_size);
    expect(alt.ss_sp && !sigaltstack(&alt, nullptr), "an alternate signal stack");
    volatile unsigned char mark = 0;
    const size_t got = deep((uintptr_t)&mark, kDeep);
    {
        std::lock_guard lk(seen_mu);
        seen.threads++;
        seen.deepest = std::min(seen.deepest, got);
        seen.stack = std::min(seen.stack, stack_size());
    }
    stack_t off{};
    off.ss_flags = SS_DISABLE;
    sigaltstack(&off, nullptr);
    std::free(alt.ss_sp);
}

std::atomic<int> left{0};
void wait_left(const char* what) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (left.load() > 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    expect(left.load() == 0, what);
}

void begin(const char* kind) {
    g_kind = kind;
    std::lock_guard lk(seen_mu);
    seen = Seen{};
}
void report(const char* kind, int want) {
    std::lock_guard lk(seen_mu);
    std::printf("kind=%s threads=%d deepest=%zu stack=%zu\n", kind, seen.threads, seen.deepest, seen.stack);
    expect(seen.threads == want, "every thread of the kind ran");
    expect(seen.deepest >= kDeep, "the recursion went 2 MiB deep");
#if defined(__APPLE__) && !defined(CONTROL)
    expect(seen.stack >= thread_stack::kBytes, "the thread has thread_stack::kBytes of stack");
#endif
    std::fflush(stdout);
}

// vk_jobs.cpp's workers, the replay, presenter, parallel-replay and frame-generation threads, the cache save: started, let go
void detached() {
    begin("detached");
    left = 4;
    for (int i = 0; i < 4; i++) Thread([] { dive(), left--; }).detach();
    wait_left("the detached threads finished");
    report("detached", 4);
}

// prepare_run's, state_list_prepare's, warm_libraries', precompile_at_create's and the program cache's pools: joined
void pool() {
    begin("pool");
    std::vector<Thread> threads;
    for (int i = 0; i < 6; i++) threads.emplace_back([] { dive(); });
    for (Thread& t : threads) t.join();
    report("pool", 6);
}

// precompile_run's and predict_run's pools, their stragglers left running when the start goes on
void pool_left_running() {
    begin("pool-left-running");
    left = 3;
    std::vector<Thread> threads;
    for (int i = 0; i < 3; i++) threads.emplace_back([] { dive(), left--; });
    for (Thread& t : threads) t.detach();
    wait_left("the pool left running finished");
    report("pool-left-running", 3);
}

// prepare_with_screen's worker and painter
void named() {
    begin("named");
    Thread worker([] { dive(); });
    Thread painter([] { dive(); });
    worker.join();
    painter.join();
    expect(!worker.joinable() && !painter.joinable(), "a joined thread is not joinable");
    report("named", 2);
}

// vk_programs.cpp's load_worker(i), vk_fsr4.cpp's build_unrolled(..., std::move(sets)), vk_memory.cpp's cap_spare_make(bytes, index):
// a function and its arguments, a move-only one among them
void with_arguments_main(int i, std::unique_ptr<int> moved, std::string name) {
    expect(moved && *moved == i && name == "load_worker", "the arguments arrive, moved");
    dive();
    left--;
}
void with_arguments() {
    begin("arguments");
    left = 3;
    for (int i = 0; i < 3; i++) Thread(with_arguments_main, i, std::make_unique<int>(i), std::string("load_worker")).detach();
    wait_left("the threads with arguments finished");
    report("arguments", 3);
}

// vk_recorder.h's Recorder: a member thread assigned once started, joined at its end
struct Owner {
    Thread th;
    bool start() {
        th = Thread([this] { main(); });
        return th.joinable();
    }
    void main() { dive(); }
    void stop() {
        if (th.joinable()) th.join();
    }
};
void member() {
    begin("member");
    Owner o;
    expect(!o.th.joinable(), "a member thread not started is not joinable");
    expect(o.start(), "a started member thread is joinable");
    o.stop();
    expect(!o.th.joinable(), "a stopped member thread is not joinable");
    report("member", 1);
}

#ifndef CONTROL
// vk_draw.cpp's precompile_warm: warm_bounded::run's own pool, each item the recursion
void bounded() {
    begin("warm_bounded");
    const size_t done = warm_bounded::run(12, 4, [](size_t) { dive(); }, [] { return false; }, [](size_t) {});
    expect(done == 12, "warm_bounded::run did every item");
    report("warm_bounded", 12);
}
#endif

// std::thread's own rules, which the helper keeps on macOS (and are std::thread's elsewhere)
void rules() {
    g_kind = "rules";
    Thread empty;
    expect(!empty.joinable(), "a thread made empty is not joinable");
    for (int k = 0; k < 2; k++) {
        try {
            k ? empty.detach() : empty.join();
            expect(false, "join or detach of an empty thread throws");
        } catch (const std::system_error& e) {
            expect(e.code() == std::errc::invalid_argument, "join or detach of an empty thread says invalid_argument");
        }
    }
    std::atomic<int> ran{0};
    Thread a([&] { ran++; });
    Thread b(std::move(a));
    expect(!a.joinable() && b.joinable(), "a move takes the thread");
    empty = std::move(b);
    expect(empty.joinable() && !b.joinable(), "a move assignment takes the thread");
    empty.join();
    expect(!empty.joinable() && ran.load() == 1, "the moved thread ran once and was joined");
    std::printf("kind=rules\n");
}
}   // namespace

// thread-stack [KIND]: every kind, or that one alone (the control runs each in a process of its own, as each must overflow)
int main(int argc, char** argv) {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = overflowed;
    sa.sa_flags = SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
#if defined(__APPLE__) && !defined(CONTROL)
    std::printf("thread_stack::kBytes=%zu\n", thread_stack::kBytes);
    expect(thread_stack::kBytes >= (size_t{8} << 20), "macOS's renderer threads get at least Linux's 8 MiB");
#endif
    const std::string only = argc > 1 ? argv[1] : "";
    static const struct {
        const char* name;
        void (*run)();
    } kinds[] = {{"rules", rules}, {"detached", detached}, {"pool", pool}, {"pool-left-running", pool_left_running}, {"named", named},
                 {"arguments", with_arguments}, {"member", member},
#ifndef CONTROL
                 {"warm_bounded", bounded},
#endif
    };
    bool ran = false;
    for (const auto& k : kinds)
        if (only.empty() || only == k.name) k.run(), ran = true;
    expect(ran, "the kind asked for is known");
    if (failures) return std::printf("%d checks failed\n", failures), 1;
    std::printf("thread_stack: ok\n");
    return 0;
}
