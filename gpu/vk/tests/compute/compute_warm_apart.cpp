// The preparation's compute warm, each variant an item of its own (vk_draw.cpp warm_computes_apart, cut): on an Iris Xe a
// pinned variant took 15-25 s and four programs held four workers for half an hour. Every variant warmed once while its
// program is borrowed, side by side, failures left out, a plan's programs only, a stop that ends the pass.
#include "gpu/vk/thread_stack.h"   // (a cut of the renderer uses it)
#include "check.h"
#include "std_all.h"
#include <condition_variable>
struct Stage { int module = 1; };
struct Program {
    uint64_t key = 0, variant = 0;
    bool compute = true, failed = false;
    std::vector<Stage> stages{Stage{}};
    std::atomic<bool> alive{true};
};
static void desc_template_destroy(const Program&) {}   // (RX_VK_CMD_FAST's: none made here)
static std::atomic<bool> stop{false};
static bool prepare_stopped() { return stop.load(); }
static unsigned usable_cpus() { return 8; }
static void ub_thread_off() {}
#define THREAD_PRIORITY_BELOW_NORMAL 0
static int GetCurrentThread() { return 0; }
static void SetThreadPriority(int, int) {}
static void Sleep(unsigned ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
static void compute_compiles_log() {}
static std::vector<uint64_t> keys;
static std::vector<uint64_t> program_cache_compute_keys() { return keys; }
static std::atomic<int> borrowed_now{0}, most_borrowed{0};
static void program_cache_borrow_all(uint64_t key, const std::function<void(std::vector<std::unique_ptr<Program>>&)>& fn) {
    std::vector<std::unique_ptr<Program>> v;
    for (uint64_t i = 0; i < key % 100; i++) {   // (key % 100 variants: up to 64 in the game)
        auto p = std::make_unique<Program>();
        p->key = key, p->variant = i;
        if (key == 7 && i == 1) p->failed = true;          // (a failed variant)
        if (key == 7 && i == 2) p->stages[0].module = 0;   // (one with no module)
        v.push_back(std::move(p));
    }
    const int n = ++borrowed_now;
    int seen = most_borrowed.load();
    while (n > seen && !most_borrowed.compare_exchange_weak(seen, n)) {}
    fn(v);
    for (auto& p : v) p->alive = false;   // (its modules let go, as program_cache_borrow_all does)
    --borrowed_now;
}
#include "cut/warm_computes_apart.inc"
static std::mutex seen_mu;
static std::multiset<std::pair<uint64_t, uint64_t>> warmed;
static std::atomic<int> most_of_one{0};
static std::atomic<uint64_t> heavy_running{0};
TEST_CASE("each compute variant warmed once, apart, while its program is borrowed; a plan and a stop kept") {
    keys = {164, 7, 103, 1, 132, 110};   // (64, 7, 3, 1, 32 and 10 variants)
    size_t want = 0;
    for (uint64_t k : keys) want += k % 100;
    want -= 2;   // (key 7's failed variant and the one without a module)
    std::vector<size_t> ticks;
    const size_t done = warm_computes_apart([](size_t d, size_t t) { (void)d, (void)t; }, [&](Program& p) {
        CHECK_MESSAGE((p.alive.load()), "a variant warmed after its program was let go");
        CHECK_MESSAGE((!p.failed && p.stages[0].module), "a failed variant or one with no module warmed");
        if (p.key == 164) {   // (the program of 64 variants: its variants side by side)
            const int n = (int)++heavy_running;
            int seen = most_of_one.load();
            while (n > seen && !most_of_one.compare_exchange_weak(seen, n)) {}
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(p.key == 164 ? 20 : 2));
        if (p.key == 164) --heavy_running;
        std::lock_guard lk(seen_mu);
        warmed.insert({p.key, p.variant});
    }, nullptr);
    CHECK_MESSAGE((done == keys.size()), "every program done");
    CHECK_MESSAGE((warmed.size() == want), "every variant warmed");
    std::set<std::pair<uint64_t, uint64_t>> once(warmed.begin(), warmed.end());
    CHECK_MESSAGE((once.size() == warmed.size()), "a variant warmed twice");
    CHECK_MESSAGE((most_of_one.load() >= 4), "one program's variants were not compiled side by side");
    CHECK_MESSAGE((most_borrowed.load() <= (int)usable_cpus()), "more programs read in at once than threads");
    // (the plan's programs alone: a key it names that has no program is not one, and the others are never read in)
    {
        const std::unordered_set<uint64_t> only{7, 110, 999};
        std::multiset<uint64_t> of;
        const size_t some = warm_computes_apart(nullptr, [&](Program& p) {
            std::lock_guard lk(seen_mu);
            of.insert(p.key);
        }, &only);
        CHECK_MESSAGE((some == 2), "the programs done were not the plan's two");
        CHECK_MESSAGE((of.size() == 5 + 10 && of.count(7) == 5 && of.count(110) == 10), "a program the plan does not name was warmed");
        const std::unordered_set<uint64_t> none;
        CHECK_MESSAGE((warm_computes_apart(nullptr, [&](Program&) { CHECK_MESSAGE(false, "warmed with an empty plan"); }, &none) == 0), "an empty plan warmed programs");
    }
    // (stopped meanwhile: the pass ends, every borrowed program let go)
    stop = false;
    keys.clear();
    for (uint64_t k = 0; k < 200; k++) keys.push_back(1000 + k * 100 + 20);
    std::atomic<int> n{0};
    std::thread stopper([] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); stop = true; });
    const size_t partly = warm_computes_apart(nullptr, [&](Program&) { n++, std::this_thread::sleep_for(std::chrono::milliseconds(5)); },
                                              nullptr);
    stopper.join();
    CHECK_MESSAGE((partly < keys.size() && borrowed_now.load() == 0), "a stop did not end the pass, or left a program borrowed");
}
