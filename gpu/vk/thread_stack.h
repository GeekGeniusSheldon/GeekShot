// (longshot) The renderer's threads, with at least the stack a thread gets on Linux, on macOS too. macOS starts a std::thread
// with 512 KiB (its main thread with 8 MiB), where Linux starts one with 8 MiB (RLIMIT_STACK) and Windows with longshot.exe's
// 8 MiB (/stack, nx2/build.py). On macOS, MoltenVK converts each shader to Metal's language with SPIRV-Cross on the thread that
// creates the pipeline, and SPIRV-Cross recurses once per block along a program's control flow: a preparation worker overran its
// 512 KiB there (CFG::walk_from, under vkCreateComputePipelines from seed_compute, 2026-11-14). thread_stack::thread is what
// the renderer starts its threads with: on macOS a thread like std::thread, started with kBytes of stack; elsewhere std::thread
// itself, so the other platforms build what they built before. tests/test_thread_stack.py: every thread the renderer starts is
// one, and each kind of them runs 2 MiB deep.
#pragma once

#include <thread>
#include <future>
#include <functional>
#include <tuple>
#include <type_traits>
#include <utility>
#if defined(__APPLE__)
#include <pthread.h>
#include <cerrno>
#include <cstddef>
#include <exception>
#include <functional>
#include <memory>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#endif

namespace thread_stack {
#if defined(__APPLE__)
/// 16 MiB: twice Linux's and Windows' 8 MiB, because only macOS runs SPIRV-Cross's recursion on these threads, on top of Eden's
/// translation that the 8 MiB already carries. Address space only: a stack's pages are committed as they are touched
inline constexpr size_t kBytes = size_t{16} << 20;

/// std::thread's construction (the function and its arguments decay-copied here, called with them moved on the thread; an
/// exception out of it ends the process), joinable, join, detach and native_handle, on a thread with kBytes of stack
class thread {
public:
    thread() noexcept = default;
    template <class F, class... Args, class = std::enable_if_t<!std::is_same_v<std::decay_t<F>, thread>>>
    explicit thread(F&& f, Args&&... args) {
        using Call = std::tuple<std::decay_t<F>, std::decay_t<Args>...>;
        auto call = std::make_unique<Call>(std::forward<F>(f), std::forward<Args>(args)...);
        pthread_attr_t attr;
        int r = pthread_attr_init(&attr);
        if (!r) {
            r = pthread_attr_setstacksize(&attr, kBytes);
            if (!r) r = pthread_create(&handle, &attr, &run<Call>, call.get());
            pthread_attr_destroy(&attr);
        }
        if (r) {
            handle = nullptr;
            throw std::system_error(r, std::generic_category(), "thread constructor failed");
        }
        call.release();   // (the thread's now)
    }
    thread(thread&& o) noexcept : handle(std::exchange(o.handle, nullptr)) {}
    thread& operator=(thread&& o) noexcept {
        if (joinable()) std::terminate();
        handle = std::exchange(o.handle, nullptr);
        return *this;
    }
    thread(const thread&) = delete;
    thread& operator=(const thread&) = delete;
    ~thread() {
        if (joinable()) std::terminate();
    }
    bool joinable() const noexcept { return handle != nullptr; }
    pthread_t native_handle() noexcept { return handle; }
    void join() {
        const int r = handle ? pthread_join(handle, nullptr) : EINVAL;
        if (r) throw std::system_error(r, std::generic_category(), "thread::join failed");
        handle = nullptr;
    }
    void detach() {
        const int r = handle ? pthread_detach(handle) : EINVAL;
        if (r) throw std::system_error(r, std::generic_category(), "thread::detach failed");
        handle = nullptr;
    }

private:
    template <class Call>
    static void* run(void* p) noexcept {
        const std::unique_ptr<Call> call(static_cast<Call*>(p));
        std::apply([](auto& f, auto&... args) { std::invoke(std::move(f), std::move(args)...); }, *call);
        return nullptr;
    }
    pthread_t handle = nullptr;
};
#else
using thread = std::thread;
#endif

// (std::async on the renderer's threads too: on macOS a thread with kBytes of stack runs the work, the future as std::async's
// else; elsewhere std::async itself. Unlike std::async, a future left behind does not wait for its work at destruction: the
// detached thread finishes on its own.)
template <class F, class... A>
auto async(F&& f, A&&... a) {
#if defined(__APPLE__)
    using R = std::invoke_result_t<std::decay_t<F>, std::decay_t<A>...>;
    std::packaged_task<R()> task([f = std::forward<F>(f), ... a = std::forward<A>(a)]() mutable -> R {
        return std::invoke(std::move(f), std::move(a)...);
    });
    std::future<R> fut = task.get_future();
    thread(std::move(task)).detach();
    return fut;
#else
    return std::async(std::launch::async, std::forward<F>(f), std::forward<A>(a)...);
#endif
}
}   // namespace thread_stack
