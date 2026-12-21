// One driver import at a time, the replay's own first (the map-change proposal 04's B2; gpu/vk/import_gate.h, RX_VK_IMPORT_GATE).
//
// An import commits the guest pages, asks the driver what the pointer can be imported as and allocates over it: 5-45 ms alone, and
// 80-127 ms in the prefetch's notes when the background imports' thread imported beside the replay. import_pool now takes a turn
// of one gate for that driver half: the replay's imports (the synchronous path, and the mirrors' trim) ask first, and the
// background thread takes a turn only while none asks, so the replay waits at most for the one import under way.
// The gate runs on real threads; each "not yet" is looked at after a pause, so a broken gate shows as a failure and a slow machine
// only as a slower pass, and each "it has asked" is waited for (bounded), never assumed from a pause. The last case checks the
// wiring in the source. Ported from dyst's tests/import_gate_test.cpp + tests/test_import_gate.py on #3412.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/import_gate.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
using import_gate::Gate;
using import_gate::Turn;

void pause_briefly() { std::this_thread::sleep_for(std::chrono::milliseconds(60)); }

// (a synchronous import's ask is in the gate's count: looked at under the gate's lock, as the gate reads it, for up to 5 s. A
// pause instead assumed the thread had run and asked within it: on a loaded machine it had not, and the gate's turn then went to
// the background thread, a failure that was the test's own: BeanBot's F4 on #3412)
[[maybe_unused]] bool wait_asking(Gate& g, int at_least = 1) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
        {
            std::lock_guard lk(g.mu);
            if (g.asking >= at_least) return true;
        }
        if (std::chrono::steady_clock::now() >= until) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::mutex order_mu;
std::vector<std::string> order;
void took(const char* who) {
    std::lock_guard lk(order_mu);
    order.push_back(who);
}

// (the gate's test hook: the background thread has looked and found nobody asking, and holds the gate's lock until its turn.
// A replay import tries to ask right then; with the look and the turn one step, its ask cannot be in before that turn)
std::thread late_sync;
bool asked_between = false;
void ask_between(Gate& g) {
    late_sync = std::thread([&g] {
        Turn t(g, false, true);
        took("sync");
    });
    pause_briefly();                  // (time enough for it to ask, were the look and the turn apart)
    asked_between = g.asking != 0;    // (the gate's lock is held here)
}
}  // namespace

TEST_CASE("a background import waits while a synchronous one holds the turn") {
    Gate g;
    std::atomic<bool> bg_in{false};
    auto sync = std::make_unique<Turn>(g, false, true);
    std::thread bg([&] {
        Turn t(g, true, true);
        bg_in = true;
    });
    pause_briefly();
    CHECK(!bg_in);
    sync.reset();
    bg.join();
    CHECK(bg_in);
}

TEST_CASE("a synchronous import that asks while the background's is under way waits for that one alone") {
    Gate g;
    std::atomic<bool> sync_in{false};
    auto bg_turn = std::make_unique<Turn>(g, true, true);
    std::thread sync([&] {
        Turn t(g, false, true);
        sync_in = true;
    });
    pause_briefly();
    CHECK(!sync_in);
    bg_turn.reset();
    sync.join();
    CHECK(sync_in);
}

TEST_CASE("the background thread takes no turn while any synchronous import asks") {
    // (the one holding it, then one waiting for it)
    Gate g;
    order.clear();
    auto a = std::make_unique<Turn>(g, false, true);
    took("a");
    std::thread bg([&] {
        Turn t(g, true, true);
        took("bg");
    });
    pause_briefly();   // (the background thread waits for none asking)
    std::thread b([&] {
        // (a thread slow to ask, as one on a loaded machine is: the release below waits for its ask, not for a pause)
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        Turn t(g, false, true);
        took("b");
        pause_briefly();   // (held a while: the background thread must still wait)
    });
    // (b asks, and waits for a's turn: waited for in the gate's own count, not assumed from a pause. Released before it had
    // asked, a's turn went to the background thread, which saw nobody asking)
#if LS_MUTANT == 1   // (the ask assumed from a pause, as before BeanBot's F4)
    pause_briefly();
    const bool asked = true;
#else
    const bool asked = wait_asking(g);
#endif
    a.reset();
    b.join();
    bg.join();
    CHECK_MESSAGE(asked, "the synchronous import never asked for the turn");
    CHECK((order == std::vector<std::string>{"a", "b", "bg"}));
}

TEST_CASE("a replay import that asks just after the background thread looked waits for that one import") {
    // (it was never between the look and the turn, where it could ask and still lose the turn (BeanBot's L3 on #3412))
    Gate g;
    order.clear();
    asked_between = false;
    g.after_background_look = ask_between;
    std::thread bg([&] {
        Turn t(g, true, true);
        took("bg");
        pause_briefly();   // (the import under way: the replay's waits for it)
    });
    bg.join();
    late_sync.join();
    CHECK(!asked_between);
    CHECK((order == std::vector<std::string>{"bg", "sync"}));
    CHECK((g.asking == 0 && !g.held));
}

TEST_CASE("off: no turn is taken, by either") {
    Gate g;
    std::atomic<int> in{0};
    auto held = std::make_unique<Turn>(g, false, true);
    std::thread bg([&] {
        Turn t(g, true, false);
        in++;
    });
    std::thread sync([&] {
        Turn t(g, false, false);
        in++;
    });
    bg.join();
    sync.join();
    CHECK(in == 2);
    held.reset();
}

TEST_CASE("the gate is left as it was found: a later background turn is not held by a count left over") {
    Gate g;
    { Turn t(g, false, true); }
    { Turn t(g, false, true); }
    std::atomic<bool> bg_in{false};
    std::thread bg([&] {
        Turn t(g, true, true);
        bg_in = true;
    });
    bg.join();
    CHECK((bg_in && g.asking == 0 && !g.held));
}

TEST_CASE("import_pool takes the gate's turn once, after the refusals that ask no driver, and only the background marks itself theirs") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp");
    // (the turn after the refusals that ask no driver (a held range, one past the limit), and before the commit: to the end)
    const std::string pool = src_block(memory, "bool import_pool(uint64_t lo, uint64_t hi, Pool& p) {");
    src_in_order(pool, {"if (import_on_hold(lo, hi)) return false;", "if (hi <= lo || hi - lo > max_import_size) {",
                        "const import_gate::Turn turn(imports_gate, import_bg_thread, import_gate_on());",
                        "VirtualAlloc(ptr, (SIZE_T)bytes, MEM_COMMIT, PAGE_READWRITE)", "vkGetMemoryHostPointerPropertiesEXT(",
                        "vkAllocateMemory(dev.device, &ai, nullptr, &p.memory);"});
    CHECK_MESSAGE(src_count(pool, "import_gate::Turn") == 1, "import_pool takes the gate's turn more than once");
    // (the background thread's imports are the ones that wait; every other caller of import_pool is the replay's)
    const std::string bg = src_block(memory, "void bg_main() {");
    src_in_order(bg, {"import_bg_thread = true;", "for (;;) {", "import_pool(r.first, r.second, p);"});
    CHECK_MESSAGE(src_count(memory, "import_bg_thread = true;") == 1,
                  "a thread other than the background imports' marks itself as theirs");
    CHECK_MESSAGE(src_has(memory, "thread_local bool import_bg_thread = false;"), "import_bg_thread is not the thread's own");
    // (the gate's test hook is the tests' alone: nothing in the renderer sets it)
    CHECK_MESSAGE(!src_has(memory, "after_background_look"), "vk_memory.cpp sets the import gate's test hook");
    const std::string on = src_block(memory, "bool import_gate_on() {");
    CHECK_MESSAGE((src_has(on, "getenv(\"RX_VK_IMPORT_GATE\")") && src_has(on, "!e || atoi(e) != 0")),
                  "import_gate_on is not RX_VK_IMPORT_GATE, on unless set to 0");
    CHECK_MESSAGE(src_has(read_repo_file("gpu/vk/switches.def"), "SW(RX_VK_IMPORT_GATE, kill, bool,"),
                  "switches.def has no RX_VK_IMPORT_GATE row");
}
