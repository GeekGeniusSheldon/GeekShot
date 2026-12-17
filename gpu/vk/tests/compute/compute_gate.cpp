// compute_gate (gpu/vk/compute_gate.h; Mesa Intel and small RADV PCs were killed for memory preparing shaders): how many of the driver's compute compiles run at once. The budget the memory gives,
// the rule for one more by the compiles' weights, and the gate itself under threads: one always let through, one more only
// while its weight fits and the memory is there, never more than an asked limit, a stop that ends a wait without a turn.
// No game, no GPU.
#include "check.h"
#include "gpu/vk/compute_gate.h"
#include "std_all.h"
#include <cctype>
using compute_gate::budget_for;
using compute_gate::kAmdHeavyMB;
using compute_gate::kFreeMB;
using compute_gate::kMost;
using compute_gate::kPinnedMB;
using compute_gate::kReserveMB;
using compute_gate::kUnknownMB;
using compute_gate::may_start;
namespace {
void expect(bool ok, const char* what) { CHECK_MESSAGE(ok, what); }
void rules() {
    expect(compute_gate::weight(true, 0) == kPinnedMB && compute_gate::weight(false, 0) == kFreeMB && kPinnedMB > kFreeMB,
           "a compile held to 32 lanes weighs more");
    expect(compute_gate::weight(true, 2190) == compute_gate::kHeavyMB && compute_gate::weight(true, 1892) == kPinnedMB &&
               compute_gate::weight(false, 12329) == kFreeMB && compute_gate::kHeavyMB > kPinnedMB,
           "a pinned compile of 2,000 phis or more weighs the most; at the driver's lanes the phis do not count");
    expect(compute_gate::weight(true, 58, true) == compute_gate::kMeshMB && compute_gate::kMeshMB > kPinnedMB &&
               compute_gate::kHeavyMB > compute_gate::kMeshMB && compute_gate::weight(true, 80000, true) == compute_gate::kHeavyMB &&
               compute_gate::weight(false, 58, true) == kFreeMB && compute_gate::weight(true, 58) == kPinnedMB,
           "a pinned mesh fallback stage weighs more than an ordinary pinned compile, whatever its phis");
    expect(budget_for(0) == 0 && budget_for(kReserveMB) == 0 && budget_for(kUnknownMB) == 0, "no budget: one at a time");
    expect(budget_for(kReserveMB + 100) == 100, "the budget: what is past the reserve");
    const uint64_t plenty = uint64_t(1) << 40, budget = 16 * 1024;
    // (no gate)
    expect(may_start(99, 0, kPinnedMB, 0, false, 0, 0), "no limit and no memory rule: no gate");
    // (none running: always, whatever the memory)
    expect(may_start(0, 0, kPinnedMB, 0, true, 0, 0) && may_start(0, 0, kPinnedMB, 1, false, 0, 0), "the first one always starts");
    // (an asked limit: the limit alone)
    expect(!may_start(4, 0, kFreeMB, 4, false, 0, plenty) && may_start(3, 0, kFreeMB, 4, false, 0, 0), "an asked limit alone");
    // (by memory: the weights in the budget, and the weight available now)
    expect(may_start(1, kPinnedMB, kFreeMB, 0, true, budget, plenty), "one more that fits");
    expect(!may_start(1, budget - kFreeMB + 1, kFreeMB, 0, true, budget, plenty), "not one more past the budget");
    expect(!may_start(1, kFreeMB, kFreeMB, 0, true, budget, kReserveMB + kFreeMB - 1), "not one more without the memory now");
    expect(may_start(1, kFreeMB, kFreeMB, 0, true, budget, kReserveMB + kFreeMB), "one more with exactly its memory");
    expect(!may_start(1, kFreeMB, kFreeMB, 0, true, budget, kUnknownMB), "memory unknown now: no more than one");
    expect(!may_start(kMost, 0, 0, 0, true, plenty, plenty), "never more than kMost");
    expect(!may_start(1, kFreeMB, kFreeMB, 0, true, 0, plenty), "no budget: one at a time");
    // (the PC this was measured on: about 16 GB past the reserve: 8 held to 32 lanes, or kMost others)
    expect(may_start(7, 7 * kPinnedMB, kPinnedMB, 0, true, budget, plenty) &&
               !may_start(8, 8 * kPinnedMB, kPinnedMB, 0, true, budget, plenty) &&
               may_start(kMost - 1, (kMost - 1) * kFreeMB, kFreeMB, 0, true, budget, plenty),
           "16 GB past the reserve: 8 held to 32 lanes, or 16 others");
    // (the freed memory handed back: only where there is a gate, and only after a long compile)
    expect(!compute_gate::trims(false, 60000), "no gate: nothing is handed back, as before");
    expect(!compute_gate::trims(true, compute_gate::kTrimAfterMs - 1), "a short compile hands nothing back");
    expect(compute_gate::trims(true, compute_gate::kTrimAfterMs) && compute_gate::trims(true, 600000), "a long one does");
    // (RADV, an integrated GPU: #1398, a Radeon 760M with 12 GB killed for memory while its first start compiled the mesh
    // fallback's stages on 12 threads. By the phis alone, at twice what was measured on discrete cards, as the Intel weights
    // are: the 80,000-phi stages took 2.9 GB, those up to 29,400 under 700 MB)
    using compute_gate::weight_radv;
    expect(weight_radv(79947) == compute_gate::kRadvBigMB && weight_radv(compute_gate::kRadvBigPhis) == compute_gate::kRadvBigMB &&
               compute_gate::kRadvBigMB >= 2 * 2900,
           "RADV: a stage of 80,000 phis weighs less than twice its measured 2.9 GB");
    expect(weight_radv(29372) == compute_gate::kRadvMidMB && weight_radv(compute_gate::kRadvBigPhis - 1) == compute_gate::kRadvMidMB &&
               compute_gate::kRadvMidMB >= 2 * 700,
           "RADV: a stage of up to 29,400 phis weighs less than twice its measured 700 MB");
    expect(weight_radv(0) == compute_gate::kRadvMB && weight_radv(compute_gate::kRadvMidPhis - 1) == compute_gate::kRadvMB &&
               compute_gate::kRadvMB >= 2 * 200 && compute_gate::kRadvMB < compute_gate::kRadvMidMB &&
               compute_gate::kRadvMidMB < compute_gate::kRadvBigMB,
           "RADV: a small stage weighs the least, and not under twice 200 MB");
    // (the 760M's PC at its first start, say 7 GB available: 3 GB past the reserve. The large stages run alone, the small ones
    // side by side, up to what fits; with plenty of memory, as many as before)
    {
        const uint64_t avail = 7 * 1024, b = budget_for(avail);
        expect(!may_start(1, compute_gate::kRadvMB, compute_gate::kRadvBigMB, 0, true, b, avail) &&
                   may_start(0, 0, compute_gate::kRadvBigMB, 0, true, b, avail),
               "RADV, 7 GB available: a stage of 80,000 phis starts beside another");
        expect(may_start(1, compute_gate::kRadvMidMB, compute_gate::kRadvMidMB, 0, true, b, avail) &&
                   !may_start(2, 2 * compute_gate::kRadvMidMB, compute_gate::kRadvMidMB, 0, true, b, avail),
               "RADV, 7 GB available: three stages of 10,000 phis or more at once");
        expect(may_start(5, 5 * compute_gate::kRadvMB, compute_gate::kRadvMB, 0, true, b, avail) &&
                   !may_start(6, 6 * compute_gate::kRadvMB, compute_gate::kRadvMB, 0, true, b, avail),
               "RADV, 7 GB available: not 6 small stages at once, or more");
        expect(!may_start(3, 3 * compute_gate::kRadvMB, compute_gate::kRadvMB, 0, true, b, kReserveMB + compute_gate::kRadvMB - 1),
               "RADV: one more starts with the memory gone meanwhile");
        const uint64_t lots = 32 * 1024;
        expect(may_start(kMost - 1, (kMost - 1) * compute_gate::kRadvMB, compute_gate::kRadvMB, 0, true, budget_for(lots), lots),
               "RADV, 32 GB available: fewer small stages at once than kMost");
    }
    // (where RADV's gate is on by default: an integrated GPU on a PC with under 13 GB of RAM, as #1398's 12 GB. The Steam Deck
    // (16 GB, about 14.5 GB the system's) and 16 GB APUs keep main's rule: nobody has run the gate there)
    {
        using compute_gate::radv_by_memory;
        expect(radv_by_memory(true, 11 * 1024) && radv_by_memory(true, 7 * 1024), "RADV, integrated, 12 or 8 GB: gated");
        expect(!radv_by_memory(true, 14848), "RADV, the Steam Deck (about 14.5 GB of RAM to the system): not gated, as on main");
        expect(!radv_by_memory(true, 15 * 1024) && !radv_by_memory(true, 32 * 1024), "RADV, integrated, 16 GB or more: not gated");
        expect(!radv_by_memory(false, 8 * 1024), "RADV, a discrete card: not gated, whatever the RAM");
        expect(!radv_by_memory(true, 0), "RADV, integrated, the RAM not known: not gated, as on main");
    }
    // (AMD's proprietary driver, #3621/#3692: 24 mesh fallback compiles at once, 38.5 GB, on a 16 GB PC. Weighed, the start's
    // pass on such a PC runs them by what is available, the heavy ones alone where little is)
    {
        using compute_gate::kAmdMB;
        using compute_gate::weight_amd;
        expect(weight_amd(false, true) == kAmdHeavyMB && weight_amd(true, false) == kAmdHeavyMB && weight_amd(false, false) == kAmdMB &&
                   kAmdHeavyMB >= 2 * 1600 - 200 && kAmdMB >= 2 * 520 - 50,
               "AMD: a mesh fallback stage or a pinned compile weighs twice the measured 1.6 GB, another twice 520 MB");
        const uint64_t avail = 7 * 1024, b = budget_for(avail);   // (a 16 GB PC with the game up)
        expect(may_start(0, 0, kAmdHeavyMB, 0, true, b, avail) && !may_start(1, kAmdHeavyMB, kAmdHeavyMB, 0, true, b, avail),
               "AMD, 7 GB available: one mesh fallback compile at a time");
        unsigned n = 0;
        uint64_t held = 0;
        while (may_start(n, held, kAmdHeavyMB, 0, true, budget_for(64 * 1024), 64 * 1024)) n++, held += kAmdHeavyMB;
        expect(n >= 12 && n <= kMost, "AMD, 64 GB available: a dozen or more at once, as before");
        using compute_gate::windows_available_mb;
        expect(windows_available_mb(9000, 1500) == 1500 && windows_available_mb(3000, 20000) == 3000,
               "Windows: the least of the free memory and the commit left (#3692: 2.4 GB of page file)");
        expect(budget_for(windows_available_mb(9000, 1500)) == 0, "Windows, the commit nearly gone: one at a time");
    }
    // (a cgroup's limit: what memory.max leaves past memory.current. None set: no bound from it)
    {
        using compute_gate::cgroup_room_mb;
        expect(cgroup_room_mb("max\n", 1ull << 30) == compute_gate::kUnknownMB, "cgroup: no limit (max): no bound");
        expect(cgroup_room_mb("", 0) == compute_gate::kUnknownMB && cgroup_room_mb(nullptr, 0) == compute_gate::kUnknownMB &&
                   cgroup_room_mb("junk", 0) == compute_gate::kUnknownMB,
               "cgroup: nothing read, or not a number: no bound");
        expect(cgroup_room_mb("17179869184\n", 12ull << 30) == 4096, "cgroup: a 16 GB limit with 12 GB in use leaves 4 GB");
        expect(cgroup_room_mb("8589934592\n", 9ull << 30) == 0, "cgroup: past its limit leaves nothing");
        expect(budget_for(std::min<uint64_t>(30 * 1024, cgroup_room_mb("17179869184", 12ull << 30))) == 0,
               "cgroup: a host with 30 GB free in a slice with 4 GB left compiles one at a time");
    }
}
/// `threads` threads each take `each` turns of weight_mb at a gate; avail_mb is what the memory reads. The most that ran at once
int most_running(unsigned limit, bool by_memory, uint64_t budget_mb, uint64_t weight_mb, uint64_t avail_mb, unsigned threads,
                 int each, uint64_t* waits = nullptr) {
    compute_gate::Gate gate;
    gate.set(limit, by_memory, budget_mb);
    std::atomic<int> running{0}, most{0}, turns{0};
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; t++)
        pool.emplace_back([&] {
            for (int i = 0; i < each; i++) {
                if (!gate.enter(weight_mb, [&] { return avail_mb; }, [] { return false; })) continue;
                const int now = ++running;
                int seen = most.load();
                while (now > seen && !most.compare_exchange_weak(seen, now)) {}
                std::this_thread::sleep_for(std::chrono::microseconds(300));
                --running;
                turns++;
                gate.leave(weight_mb);
            }
        });
    for (std::thread& t : pool) t.join();
    expect(turns.load() == (int)threads * each, "every compile got its turn: none is left out");
    expect(running.load() == 0, "nothing is left running");
    unsigned gate_most = 0;
    uint64_t gate_waits = 0;
    gate.seen(&gate_most, &gate_waits);
    expect((int)gate_most == most.load(), "the gate's own count of the most at once is what ran");
    if (waits) *waits = gate_waits;
    return most.load();
}
void gate() {
    const uint64_t plenty = uint64_t(1) << 30, none = 0;
    uint64_t waits = 0;
    expect(most_running(0, false, 0, kPinnedMB, none, 8, 40) > 1, "no gate: they run together, as before");
    expect(most_running(1, false, 0, kFreeMB, plenty, 8, 40, &waits) == 1 && waits > 0, "an asked 1: one at a time");
    {
        const int most = most_running(3, false, 0, kFreeMB, none, 8, 40);
        expect(most <= 3 && most >= 2, "an asked 3: up to three, whatever the memory");
    }
    {
        const int most = most_running(0, true, 3 * kPinnedMB, kPinnedMB, plenty, 8, 40);
        expect(most <= 3 && most >= 2, "a budget of three pinned compiles: up to three of them");
    }
    {
        const int most = most_running(0, true, 3 * kPinnedMB, kFreeMB, plenty, 20, 25);
        expect(most > 3 && most <= (int)kMost, "the same budget: more of the light ones, never past kMost");
    }
    // (the budget allows several, but there is not a compile's worth of memory available now: one at a time, and still every one)
    expect(most_running(0, true, 16 * 1024, kPinnedMB, none, 8, 20) == 1, "within the budget without the memory: one at a time");
    expect(most_running(0, true, 16 * 1024, kPinnedMB, kReserveMB + kPinnedMB - 1, 8, 20) == 1, "one MB short: one at a time");
}
void stopped() {
    // (one holds the only turn; the one waiting behind it is told to stop: it gets no turn, and does not hang)
    compute_gate::Gate gate;
    gate.set(1, false);
    expect(gate.enter(kFreeMB, [] { return uint64_t(0); }, [] { return false; }), "the first turn");
    std::atomic<bool> stop{false}, returned{false}, got{true};
    std::thread waiter([&] {
        got = gate.enter(kFreeMB, [] { return uint64_t(0); }, [&] { return stop.load(); });
        returned = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    expect(!returned.load(), "the second waits while the first runs");
    stop = true;
    waiter.join();
    expect(returned.load() && !got.load(), "a stop ends the wait with no turn taken");
    gate.leave(kFreeMB);
    stop = false;
    expect(gate.enter(kFreeMB, [] { return uint64_t(0); }, [] { return true; }), "a free gate gives a turn even when stopped");
    gate.leave(kFreeMB);
}
void memory_returns() {
    // (the second waits for memory, not for a turn: it starts when the memory is back, without any leave())
    compute_gate::Gate gate;
    gate.set(0, true, 16 * 1024);
    std::atomic<uint64_t> avail{0};
    expect(gate.enter(kPinnedMB, [&] { return avail.load(); }, [] { return false; }), "the first turn");
    std::atomic<bool> entered{false};
    std::thread waiter([&] { entered = gate.enter(kPinnedMB, [&] { return avail.load(); }, [] { return false; }); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    expect(!entered.load(), "no second compile while the memory is short");
    avail = kReserveMB + kPinnedMB;
    waiter.join();
    expect(entered.load(), "the second starts once the memory is available again");
    gate.leave(kPinnedMB);
    gate.leave(kPinnedMB);
}

/// Until one more caller than before is waiting at the gate (Gate::seen's count of those that waited): the thread under test
/// has reached its wait, so what the test does next happens while it waits, whatever the scheduling
void until_waiting(compute_gate::Gate& gate, uint64_t before) {
    unsigned most = 0;
    uint64_t waits = 0;
    for (;;) {
        gate.seen(&most, &waits);
        if (waits > before) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}
uint64_t waits_of(compute_gate::Gate& gate) {
    unsigned most = 0;
    uint64_t waits = 0;
    gate.seen(&most, &waits);
    return waits;
}

void budget_refreshes() {
    // (#3826 F3: the budget set with little memory at the first compile does not hold a later batch to one at a time once the
    // memory is back; it is worked out again at each batch's first compile, with none running)
    compute_gate::Gate gate;
    std::atomic<uint64_t> avail{kReserveMB};   // (nothing past the reserve: a budget of 0)
    gate.set(0, true, compute_gate::budget_for(avail.load()), true);
    expect(gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }), "the first turn, little memory");
    avail = 64 * 1024;   // (another program closed)
    std::atomic<int> stops{0};
    expect(!gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [&] { return stops++ > 0; }),
           "the batch under way keeps its budget: no second turn beside the first");
    gate.leave(kAmdHeavyMB);
    // (stop() true: one not let in at once returns false, so a stale budget fails here rather than hanging the suite)
    int taken = 0;
    for (int i = 0; i < 4; i++) taken += gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return true; });
    expect(taken == 4, "the next batch runs several at once");
    for (int i = 0; i < taken; i++) gate.leave(kAmdHeavyMB);
    // (one that waited behind a compile starts the next batch when that one leaves: on the memory available then)
    avail = kReserveMB;
    gate.set(0, true, 0, true);
    expect(gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }), "the first turn, little memory");
    std::atomic<bool> second{false};
    const uint64_t before = waits_of(gate);
    std::thread waiter([&] { second = gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }); });
    until_waiting(gate, before);
    avail = 64 * 1024;
    gate.leave(kAmdHeavyMB);
    waiter.join();
    expect(second.load(), "the waiter takes the next turn");
    const bool beside = gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return true; });   // (not let in: false, no hang)
    expect(beside, "and the batch it started holds more than one");
    if (beside) gate.leave(kAmdHeavyMB);
    gate.leave(kAmdHeavyMB);
    // (a waiter stopped while it waited does not take the turn a leave() frees)
    gate.set(0, true, 0, true);
    avail = kReserveMB;
    expect(gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }), "the first turn");
    std::atomic<bool> gone{false}, got{true};
    const uint64_t queued = waits_of(gate);
    std::thread stopped([&] { got = gate.enter(kAmdHeavyMB, [&] { return avail.load(); }, [&] { return gone.load(); }); });
    until_waiting(gate, queued);
    gone = true;
    gate.leave(kAmdHeavyMB);
    stopped.join();
    expect(!got.load(), "a stopped waiter does not start when a turn frees");
    // (and without refresh, as set: the budget stays)
    compute_gate::Gate fixed;
    avail = kReserveMB;
    fixed.set(0, true, 0);
    expect(fixed.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }), "the first turn");
    fixed.leave(kAmdHeavyMB);
    avail = 64 * 1024;
    expect(fixed.enter(kAmdHeavyMB, [&] { return avail.load(); }, [] { return false; }), "the first turn again");
    stops = 0;
    expect(!fixed.enter(kAmdHeavyMB, [&] { return avail.load(); }, [&] { return stops++ > 0; }), "a set budget is not worked out again");
    fixed.leave(kAmdHeavyMB);
}
}   // namespace

TEST_CASE("the compute gate: the budget, the rule, the gate under threads, a stop, memory coming back") {
    rules();
    gate();
    stopped();
    memory_returns();
    budget_refreshes();
}
#include "source_text.h"
#include <filesystem>
#include <regex>

// A function's text: from its head to the first line closing it at column 0
static std::string fn(const std::string& src, const std::string& head) {
    const size_t at = src_at(src, head);
    if (at == std::string::npos) return "";
    return src.substr(at, src.find("\n}\n", at) + 3 - at);
}
static std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b + 1 - a);
}

TEST_CASE("every compile of a game compute program takes its turn at the gate first") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string cached = fn(draw, "VkResult cached_compute(const VkComputePipelineCreateInfo* ci, VkPipeline* pl) {");
    CHECK(src_at(cached, "const ComputeTurn turn(*ci);") < src_at(cached, "create_cached(guarded_compute_held, ci, pl)"));
    // (#3826 F1: the caches asked before the turn compile nothing, so a warm start's hits do not wait behind a cold compile)
    {
        const std::string probe = cached.substr(0, src_at(cached, "const ComputeTurn turn(*ci);"));
        CHECK_MESSAGE(src_has(probe, "ask.flags |= VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT;"),
                      "cached_compute asks the caches before its turn without FAIL_ON_PIPELINE_COMPILE_REQUIRED: it would compile beside the gate");
    }
    CHECK_MESSAGE(src_has(cached, "if (!turn.ok()) return"), "cached_compute compiles after a wait that was stopped");
    // (the driver's compile of a game program is guarded_compute_held: only the three gated callers reach it. guarded_compute
    // itself: through the two wrappers, and the renderer's own shaders with no pipeline cache)
    std::vector<std::string> held, plain;
    for (size_t at = draw.find("guarded_compute"); at != std::string::npos; at = draw.find("guarded_compute", at + 1)) {
        if (at && (std::isalnum((unsigned char)draw[at - 1]) || draw[at - 1] == '_')) continue;
        size_t end = at + 15;
        const bool is_held = draw.compare(end, 5, "_held") == 0;
        if (is_held) end += 5;
        if (end < draw.size() && (std::isalnum((unsigned char)draw[end]) || draw[end] == '_')) continue;
        const size_t ls = draw.rfind('\n', at) + 1;
        const std::string line = trim(draw.substr(ls, draw.find('\n', at) - ls));
        const std::string name = is_held ? "guarded_compute_held" : "guarded_compute";
        if (line.rfind("VkResult guarded_compute", 0) == 0 || line.rfind("__declspec(noinline) VkResult guarded_compute(", 0) == 0 ||
            line.rfind("//", 0) == 0)
            continue;
        if (line.find("//") != std::string::npos && line.find("//") < line.find(name)) continue;   // (in a comment after code)
        (is_held ? held : plain).push_back(line);
    }
    std::sort(held.begin(), held.end());
    std::vector<std::string> want_held = {"return create_cached(guarded_compute_held, ci, pl);", "return guarded_compute_held(cache, ci, out);",
                                          // (the port: the compiler service's watched create, and prepare_run through the worker caches)
                                          "if (compiles_watched()) return create_watched(guarded_compute_held, ci, pl);   // (longshot: compiler_service, RX_VK_SLOW_COMPILE_S)",
                                          "const VkResult r = caches && compiles_watched() ? create_watched(guarded_compute_held, &ci, &pl)",
                                          ": caches ? create_cached(guarded_compute_held, &ci, &pl) : guarded_compute_held(pcache, &ci, &pl);",   // (two calls, the line twice)
                                          ": caches ? create_cached(guarded_compute_held, &ci, &pl) : guarded_compute_held(pcache, &ci, &pl);",
                                          // (cached_compute's ask of the caches before its turn: compiles nothing)
                                          "if (!asking.busy && create_cached(guarded_compute_held, &ask, &hit) == VK_SUCCESS) return *pl = hit, VK_SUCCESS;"};
    std::sort(want_held.begin(), want_held.end());
    CHECK(held == want_held);
    const std::vector<std::string> wrapper_lines = {"return entry.end(note_out_of_memory(guarded_compute(cache, ci, pl)));",
                                                    "VkResult r = guarded_compute(cache, ci, pl);",
                                                    "const VkResult p = guarded_compute(cache, &plain, pl);"};
    std::vector<std::string> wrappers;
    size_t own = 0;
    for (const auto& l : plain) {
        if (std::find(wrapper_lines.begin(), wrapper_lines.end(), l) != wrapper_lines.end()) wrappers.push_back(l);
        if (l.find("guarded_compute(VK_NULL_HANDLE, ") != std::string::npos) own++;
    }
    std::sort(wrappers.begin(), wrappers.end());
    std::vector<std::string> want_wrappers = wrapper_lines;
    std::sort(want_wrappers.begin(), want_wrappers.end());
    CAPTURE(plain.size());
    CHECK(wrappers == want_wrappers);
    CHECK(wrappers.size() + own == plain.size());
    const std::regex ext("extern_guarded_compute\\(([^,]*),");
    for (const auto& e : std::filesystem::directory_iterator(repo_path("gpu/vk"))) {
        if (e.path().extension() != ".cpp") continue;
        const std::string text = read_file(e.path().string());
        for (auto it = std::sregex_iterator(text.begin(), text.end(), ext); it != std::sregex_iterator(); ++it) {
            const std::string arg = trim((*it)[1]);
            CAPTURE(e.path().filename().string());
            CHECK((arg == "VK_NULL_HANDLE" || arg == "VkPipelineCache cache"));
        }
    }
    const std::string prepare = fn(draw, "bool prepare_run(void (*progress)(size_t done, size_t total), bool background, bool refresh_states) {");
    CHECK(src_at(prepare, "const ComputeTurn turn(ci);") < src_at(prepare, "guarded_compute_held(pcache, &ci, &pl)"));
    // (Intel's lock on Windows taken inside the turn: else the two can wait on each other)
    CHECK(src_at(cached, "ComputeTurn turn(") < src_at(cached, "IntelDriverGate gate"));
    CHECK(src_at(prepare, "ComputeTurn turn(") < src_at(prepare, "IntelDriverGate gate"));
    const size_t t0 = src_at(draw, "struct ComputeTurn {");
    const std::string turn = draw.substr(t0, src_at(draw, "VkResult cached_compute(") - t0);
    for (const char* needle : {"VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT) ? nullptr : &compute_compiles()",
                               "gate->enter(weight, memory_available_mb, [] {\n                return prepare_stopped() || (compute_turn_cancel && compute_turn_cancel->load(",
                               "gate = nullptr, stopped = true, compute_turn_cancelled = true;", "gate->leave(weight);",
                               "weight(compute_weight(ci))", "if (compute_gate::trims(gated, held_ms)) malloc_trim(0);",
                               "began = std::chrono::steady_clock::now();   // (the turn is taken: the compile starts)"}) {
        CAPTURE(needle);
        CHECK(src_has(turn, needle));
    }
    // (the back end's own pipelines come in with no description of a game program)
    const std::string own_fn = fn(draw, "VkResult own_cache_compute_pipeline(VkPipelineCache cache, const VkComputePipelineCreateInfo* ci, VkPipeline* out) {");
    CHECK(src_at(own_fn, "const ComputeTurn turn(*ci);") < src_at(own_fn, "guarded_compute_held(cache, ci, out)"));
    CHECK(src_has(own_fn, "if (!turn.ok()) return"));
    CHECK(src_at(own_fn, "compute_described = {};") < src_at(own_fn, "const ComputeTurn turn(*ci);"));
    const std::string shared = fn(draw, "VkResult shared_compute_pipeline(const VkComputePipelineCreateInfo* ci, VkPipeline* out) {");
    CHECK(src_at(shared, "compute_described = {};") < src_at(shared, "cached_compute(ci, out)"));
    CHECK_MESSAGE(src_at(turn, "prepare_compiled();") < src_at(turn, "compiling.erase(mine);"), "the watchdog can race the completion");
    CHECK_MESSAGE(src_at(turn, "gate->leave(weight);") < src_at(turn, "malloc_trim(0);"), "the memory handed back before the turn");
    const std::string weigh = fn(draw, "uint64_t compute_weight(const VkComputePipelineCreateInfo& ci) {");
    CHECK(src_has(weigh, "if (dev.facts.radv()) return compute_gate::weight_radv(compute_described.phis);"));
    CHECK(src_has(weigh, "return compute_gate::weight(compute_pinned(ci), compute_described.phis, compute_described.fallback);"));
    CHECK_MESSAGE(src_has(weigh, "if (dev.driver_id == VK_DRIVER_ID_AMD_PROPRIETARY) return compute_gate::weight_amd("),
                  "a compile on AMD's proprietary driver is not weighed by weight_amd");
    CHECK(src_has(fn(draw, "uint64_t memory_available_mb() {"), "compute_gate::cgroup_memory().available_mb"));
    CHECK_MESSAGE(src_has(fn(draw, "uint64_t memory_available_mb() {"),
                          "compute_gate::windows_available_mb(m.ullAvailPhys >> 20, m.ullAvailPageFile >> 20)"),
                  "on Windows the memory available is the free memory alone: the commit left is not seen (#3692)");
    // (#3826 F4: a mesh fallback compile still waiting when the start's pass hands off to play does not start, and its program
    // is built again in play, not left out)
    const std::string at_create = fn(draw, "void precompile_at_create(void (*progress)(size_t done, size_t total)) {");
    CHECK(src_has(at_create, "compute_turn_cancel = &pass->gone;"));
    CHECK(src_has(at_create, "store(fallback_state_after(made)"));
    CHECK(src_has(fn(draw, "bool fallback_compute_pipelines(Program& p) {"), "if (compute_turn_cancelled || service_skipped) {"));
    CHECK(src_has(fn(draw, "int fallback_state_after(bool made) {"), "!made && fallback_retry ? 0 : 2"));
    const std::string cgroup = read_repo_file("gpu/vk/compute_gate.h");
    for (const char* needle : {"\"/proc/self/cgroup\"", "/memory.max", "/memory.current", "cgroup_room_mb(max, current)"}) {
        CAPTURE(needle);
        CHECK(src_has(cgroup, needle));
    }
    const std::string g = fn(draw, "compute_gate::Gate& compute_compiles() {");
    for (const char* needle : {"settings_start().compute_compiles_at_once", "gate.set(n, false);",
                               "} else if (dev.driver_id == VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA) {",
                               "} else if (dev.facts.radv() && compute_gate::radv_by_memory(dev.facts.integrated(), dev.facts.ram >> 20)) {",
                               "gate.set(0, true, budget, true);", "compute_gate::budget_for(avail)"}) {
        CAPTURE(needle);
        CHECK(src_has(g, needle));
    }
    // (#3692: AMD's proprietary driver, device_policy.h compute_gate_amd, on the memory's budget, worked out again at each batch)
    const size_t amd_at = src_at(g, "} else if (dev.policy.compute_gate_amd) {");
    REQUIRE_MESSAGE(amd_at != std::string::npos, "the gate's default is no longer AMD's proprietary driver's (#3692)");
    const std::string amd = g.substr(amd_at, g.find("\n        }", amd_at + 1) + 1 - amd_at);
    for (const char* needle : {"const uint64_t avail = memory_available_mb();", "const uint64_t budget = compute_gate::budget_for(avail);",
                               "gate.set(0, true, budget, true);"}) {
        CAPTURE(needle);
        CHECK(src_has(amd, needle));
    }
    CHECK_MESSAGE(src_count(g, "gate.set(0, true, budget, true);") == 3, "any other GPU keeps no limit unless RX_VK_COMPUTE_AT_ONCE asks");
    CHECK(src_count(g, "gate.set(") == 4);
}
