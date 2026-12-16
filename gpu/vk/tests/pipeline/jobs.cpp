// The job queues (vk_jobs.cpp, cut, over stand-ins for the renderer): a waited-for job still queued runs once on the
// waiting thread; jobs_hurry and jobs_push_late's order; a throwing job publishes its failure and wakes its waiter on every
// path; and the shader and pipeline jobs' failure callbacks (cut) leave their resource ready and failed. A process per case.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"
#include <condition_variable>
#include <stdexcept>
#include "gpu/vk/vk_jobs.h"
#include "host/hos_tracy.h"
#include "gpu/vk/compat/longshot_env.h"
using HANDLE = void*;
constexpr int THREAD_PRIORITY_BELOW_NORMAL = -1;
inline HANDLE GetCurrentThread() { return nullptr; }
inline int SetThreadPriority(HANDLE, int) { return 1; }
inline long SetThreadDescription(HANDLE, const wchar_t*) { return 0; }
namespace mkwvk {
inline void logf(const char*, ...) {}
struct StandInDevice { struct { unsigned workers; } policy; };   // (4, or the run's RX_VK_WORKERS)
inline StandInDevice dev{{std::getenv("RX_VK_WORKERS") ? (unsigned)std::atoi(std::getenv("RX_VK_WORKERS")) : 4u}};
inline void ub_thread_off() {}
inline void pipeline_cache_between_builds() {}
}  // namespace mkwvk
#include "cut/jobs_queue.inc"
}  // namespace mkwvk
using namespace mkwvk;
using Fn = std::function<void()>;
using namespace std::chrono_literals;
#define NEED(x, ...) do { if (!(x)) { std::printf("FAIL:%d %s\n", __LINE__, #x); std::fflush(stdout); std::_Exit(1); } } while (0)
namespace {
// (every worker held in a job until released, so that a job pushed after them stays queued)
std::mutex gate_mu;
std::condition_variable gate_cv;
bool gate_open = false;
std::atomic<int> held{0};
void hold() {
    held++;
    std::unique_lock lk(gate_mu);
    gate_cv.wait(lk, [] { return gate_open; });
}
void release() {
    {
        std::lock_guard lk(gate_mu);
        gate_open = true;
    }
    gate_cv.notify_all();
}

constexpr unsigned kHolds = 32;   // (more than start() makes: every worker is held, and some holds stay queued)
std::vector<std::atomic<bool>> holds_done(kHolds);
void hold_every_worker(int workers_at_least = 2) {
    for (unsigned i = 0; i < kHolds; i++)
        jobs_push([i] { hold(); holds_done[i].store(true); jobs_notify(); }, false, &holds_done[i]);
    const auto t0 = std::chrono::steady_clock::now();
    while (held.load() < workers_at_least && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5)) std::this_thread::yield();
    NEED(held.load() >= workers_at_least, "the workers took the holding jobs");
}
bool drained() {
    const auto t0 = std::chrono::steady_clock::now();
    while (jobs_pending() != 0 && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return jobs_pending() == 0;
}

// The draw's pipeline build, queued behind every busy worker, runs on the waiting thread, once
void steal() {
    hold_every_worker();
    std::atomic<bool> ready{false};
    std::atomic<int> runs{0};
    std::thread::id ran_on{};
    jobs_push([&] { runs++; ran_on = std::this_thread::get_id(); ready.store(true, std::memory_order_release); }, false, &ready);
    const bool here = jobs_wait(ready);   // (every worker is held: without the steal, this waited until release())
    NEED(ready.load(), "the waited-for job ran");
    NEED(ran_on == std::this_thread::get_id(), "it ran on the waiting thread");
    NEED(here, "jobs_wait says it ran the job here");

    std::atomic<bool> unflagged{false};
    jobs_push([&] { unflagged.store(true, std::memory_order_release); jobs_notify(); });   // (no flag: left in the queue)
    release();
    NEED(!jobs_wait(unflagged), "a job pushed without its flag is not run by the waiter");
    NEED(unflagged.load(), "a job pushed without its flag still runs on a worker");
    for (unsigned i = 0; i < kHolds; i++) jobs_wait(holds_done[i]);
    NEED(drained(), "nothing is left in the queue");
    NEED(runs.load() == 1, "the stolen job ran once: the queue kept no copy of it for a worker");
}

// Free workers and waiters racing for the same job: whoever takes it, it runs once and no copy stays queued
void race() {
    constexpr int kRounds = 2000;
    int twice = 0, never = 0, here = 0;
    for (int r = 0; r < kRounds; r++) {
        std::atomic<bool> ready{false};
        std::atomic<int> runs{0};
        jobs_push([&] { runs++; ready.store(true, std::memory_order_release); jobs_notify(); }, false, &ready);
        std::atomic<int> ran_here{0};
        std::thread other([&] { ran_here += jobs_wait(ready); });   // (a second recording thread waiting for the same one)
        ran_here += jobs_wait(ready);
        other.join();
        twice += runs.load() > 1, never += runs.load() == 0, here += ran_here.load();
        if (ran_here.load() > 1) twice++;
    }
    NEED(twice == 0, "a waited-for job never runs twice");
    NEED(never == 0, "a waited-for job always runs before jobs_wait returns");
    NEED(drained(), "no taken job is left in the queue");
    std::printf("(race: %d of %d jobs ran on a waiting thread, the rest on a worker)\n", here, kRounds);
}

// (run with RX_VK_WORKERS=1) jobs_hurry: a queued job moved to the front runs next, on the worker, before what was queued
// ahead of it; one not queued is not found
void hurry() {
    hold_every_worker(1);
    std::atomic<int> order{0};
    std::atomic<bool> a_done{false}, b_done{false};
    std::atomic<int> a_at{-1}, b_at{-1};
    std::atomic<int> b_runs{0};
    std::thread::id b_on{};
    jobs_push([&] { a_at = order++; a_done.store(true); jobs_notify(); }, false, &a_done);
    jobs_push([&] { b_runs++; b_on = std::this_thread::get_id(); b_at = order++; b_done.store(true); jobs_notify(); }, false, &b_done);
    NEED(jobs_hurry(b_done), "the queued job is found");
    std::atomic<bool> never{false};
    NEED(!jobs_hurry(never), "a flag with no queued job is not found");
    release();
    NEED(jobs_wait_for(b_done, 5000), "the hurried job ran");
    jobs_wait(a_done);
    NEED(b_at.load() < a_at.load(), "the hurried job ran before the one queued ahead of it");
    NEED(b_on != std::this_thread::get_id() && b_runs.load() == 1, "it ran once, on the worker");
    NEED(!jobs_hurry(b_done), "a done job is not hurried");
    for (unsigned i = 0; i < kHolds; i++) jobs_wait(holds_done[i]);
    NEED(drained(), "nothing is left in the queue");
}

// (run with RX_VK_WORKERS=1) jobs_push_late: a late job runs after a job pushed after it the usual way; a draw that waits for
// one runs it on its own thread
void late_case() {
    hold_every_worker(1);
    std::atomic<int> order{0};
    std::atomic<bool> late_done{false}, game_done{false}, waited_done{false};
    std::atomic<int> late_at{-1}, game_at{-1};
    std::thread::id waited_on{};
    jobs_push_late([&] { late_at = order++; late_done.store(true); jobs_notify(); }, &late_done);
    jobs_push_late([&] { waited_on = std::this_thread::get_id(); waited_done.store(true); jobs_notify(); }, &waited_done);
    jobs_push([&] { game_at = order++; game_done.store(true); jobs_notify(); }, false, &game_done);
    NEED(jobs_wait(waited_done), "a waited-for late job runs on the waiting thread");
    NEED(waited_on == std::this_thread::get_id(), "it ran here");
    release();   // (waited for without running them here: the worker's order is what is checked)
    NEED(jobs_wait_for(late_done, 5000) && jobs_wait_for(game_done, 5000), "the worker ran both");
    NEED(game_at.load() < late_at.load(), "the late job ran after the job pushed after it the usual way");
    for (unsigned i = 0; i < kHolds; i++) jobs_wait(holds_done[i]);
    NEED(drained(), "nothing is left in the queue");
}

template<class Predicate>
bool until(Predicate pred) {
    const auto end = std::chrono::steady_clock::now() + 3s;
    while (!pred() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(1ms);
    return pred();
}


void failure(const std::string& mode, bool nonstd) {   // (a throwing job: worker, serial or stolen by its waiter)
    const bool serial = mode == "serial";
    const bool steal = mode == "steal";
    std::atomic<bool> release{false};
    std::atomic<int> held{0};
    if (steal) {
        for (int i = 0; i < 32; ++i) jobs_push([&] {
            ++held;
            while (!release.load()) std::this_thread::sleep_for(1ms);
        });
        NEED(until([&] { return held.load() >= 2; }), "workers started");
    }
    std::atomic<bool> started{false}, ready{false}, waiting_done{false};
    int failure_calls = 0;
    bool failed = false; // published by the release store to ready
    Fn body = [&] {
        started.store(true);
        if (!steal) while (!release.load()) std::this_thread::sleep_for(1ms);
        if (nonstd) throw 42;
        throw std::runtime_error("intentional job failure");
    };
    Fn recovery = [&]() noexcept {
        ++failure_calls;
        failed = true;
        ready.store(true, std::memory_order_release);
    };
    if (serial) jobs_push_serial(body, recovery, false);
    else jobs_push(body, false, &ready, recovery);
    if (!steal) NEED(until([&] { return started.load(); }), "job taken by worker");
    std::thread waiter([&] { jobs_wait(ready); waiting_done.store(true); });
    if (!steal) release.store(true);
    NEED(until([&] { return waiting_done.load(); }), "exception must complete the resource and release jobs_wait");
    waiter.join();
    NEED(ready.load(std::memory_order_acquire) && failed && failure_calls == 1,
          "failure is published exactly once before readiness");
    release.store(true);

    std::atomic<bool> next_done{false};
    Fn success = [&] { next_done.store(true, std::memory_order_release); };
    Fn unexpected = [&]() noexcept { std::_Exit(2); };
    if (serial) jobs_push_serial(success, unexpected, false);
    else jobs_push(success, false, &next_done, unexpected);
    NEED(until([&] { return next_done.load(std::memory_order_acquire); }), "the queue runs the next job");
    jobs_wait(next_done);
    NEED(until([] { return jobs_pending() == 0; }), "pending shared jobs drained");
}
}  // namespace

namespace recover {   // (the failure callbacks over small resource stand-ins)
using VkPipeline = uintptr_t;
constexpr VkPipeline VK_NULL_HANDLE = 0;
struct Program {
    bool failed = false;
    std::atomic<bool> ready{false};
    std::atomic<int> compute_state{0};
    uintptr_t compute_pipeline = 0;
    std::vector<uintptr_t> fallback_compute;
};
struct PipeEntry { uintptr_t pipeline = 0; std::atomic<bool> ready{false}; };
struct Job { Program* p = nullptr; PipeEntry* e = nullptr; };
}  // namespace recover

TEST_CASE("a failed shader or pipeline job leaves its resource ready, and failed") {
    using namespace recover;
    for (int i = 0; i < 2; i++) {   // (the mesh and the graphics translations)
        Program p;
        auto job = std::make_shared<Job>();
        job->p = &p;
        if (i) {
            auto r =
#include "cut/jobs_recover_translate.inc"
            ;
            r();
        } else {
            auto r =
#include "cut/jobs_recover_mesh.inc"
            ;
            r();
        }
        CHECK((p.ready.load() && p.failed));
    }
    for (uintptr_t pipeline : {uintptr_t(0), uintptr_t(123)}) {   // (a graphics pipeline: a linked one kept)
        PipeEntry e;
        e.pipeline = pipeline;
        auto job = std::make_shared<Job>();
        job->e = &e;
        auto r =
#include "cut/jobs_recover_graphics.inc"
        ;
        r();
        CHECK((e.ready.load() && e.pipeline == pipeline));
    }
    for (int i = 0; i < 2; i++) {   // (the fallbacks', ready and late: no fallback published)
        Program p;
        p.compute_state = 1;
        auto* job = &p;
        if (i) {
            auto r =
#include "cut/jobs_recover_fallback_late.inc"
            ;
            r();
        } else {
            auto r =
#include "cut/jobs_recover_fallback.inc"
            ;
            r();
        }
        CHECK((p.compute_state.load() == 2 && p.fallback_compute.empty()));
    }
    Program p;
    p.compute_state = 1, p.compute_pipeline = 123;
    const auto* job = &p;
    auto r =
#include "cut/jobs_recover_compute.inc"
    ;
    r();
    CHECK((p.compute_state.load() == 2 && p.failed && !p.compute_pipeline));
}

TEST_CASE("a draw's pipeline and translation jobs are pushed with their flags, and jobs_wait runs them queued") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    CHECK(src_has(draw, "jobs_push(std::move(build), false, &e->ready,"));
    CHECK(src_has(draw, "jobs_push_late(std::move(build), &e->ready,"));
    CHECK(src_count(read_repo_file("gpu/vk/vk_shader.cpp"), "&raw->ready,") >= 2);
    const std::string wait = src_block(read_repo_file("gpu/vk/vk_jobs.cpp"), "bool jobs_wait(");
    CHECK((src_has(wait, "it->flag == &flag") && src_has(wait, "{&queue, &late}")));
    std::string d = draw.substr(src_at(draw, "void draw(VkCommandBuffer"));
    d = d.substr(0, src_at(d, "    dlss_trace_draw(s, p, d, at);"));
    CHECK(src_has(d.substr(src_at(d, "if (!pe->ready.load(std::memory_order_acquire))")), "wait_for(pe->ready)"));
    CHECK(src_has(d.substr(src_at(d, "auto wait_for = ")), "jobs_wait(ready)"));
}

static int run_case(const char* c) {
    const std::string m = c;
    if (m == "steal") steal();
    else if (m == "race") race();
    else if (m == "hurry") hurry();
    else if (m == "late") late_case();
    else failure(m.substr(0, m.find('-')), m.find("-nonstd") != std::string::npos);
    std::fflush(stdout);
    std::_Exit(0);   // (the workers are detached and wait forever)
}

TEST_CASE("the job queues: steal, race, hurry, late, and a throwing job on every path") {
    ScopedEnv w("RX_VK_WORKERS", nullptr);
    for (const char* c : {"steal", "race", "worker", "serial", "steal-fail", "worker-nonstd", "serial-nonstd", "steal-fail-nonstd"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
    ScopedEnv one("RX_VK_WORKERS", "1");   // (one worker: the queue's order is what is checked)
    for (const char* c : {"hurry", "late"}) {
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(run_case)
