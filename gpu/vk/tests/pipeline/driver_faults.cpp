// The programs the driver's compiler faulted on stay out of the driver (gpu/vk/driver_faults.h, issue 996): on AMD's Windows
// driver a fault inside vkCreateGraphicsPipelines left the compile unfinished and every later build of it waited forever
// (the game froze closing the pause menu). The file's lines are kept for this vendor and driver only; a faulted program is
// refused from then on; a second build waits outside the driver while the first runs (not on other drivers); a cold probe
// is told busy. And, in their scope: build_graphics's gate around the driver, the guards' own fault result (kDriverFault).
#include "gpu/vk/driver_faults.h"
#include "std_all.h"
#include <regex>

#include "check.h"
#include "source_text.h"

using driver_faults::Quarantine;
using namespace std::chrono_literals;

static void file_lines() {
    const uint32_t amd = 0x1002, drv = 0x800161;
    std::string text = "# a comment\n";
    text += driver_faults::line(amd, drv, 0x6eaa646d07ea4e43ull);
    text += driver_faults::line(amd, drv, 0x5fa56485a6b07619ull);
    text += driver_faults::line(amd, 0x800170, 0x4e5ce183a33b0855ull);   // (another driver version: tried again)
    text += driver_faults::line(0x10de, drv, 0x1111111111111111ull);     // (another vendor)
    text += "1002 00800161\n";                                           // (malformed: no key)
    text += "1002 00800161 0000000000000000\n";                          // (no program has key 0)
    text += "1002 00800161 2222222222222222 trailing\n";                 // (malformed: more than three fields)
    text += "1002 00800161 3333333333333333";                            // (the last line without its newline)
    const auto keys = driver_faults::parse(text, amd, drv);
    CHECK_UNARY(keys.size() == 3);
    CHECK_UNARY(keys.count(0x6eaa646d07ea4e43ull) && keys.count(0x5fa56485a6b07619ull) && keys.count(0x3333333333333333ull));
    CHECK_UNARY(driver_faults::line(amd, drv, 0x6eaa646d07ea4e43ull) == "1002 00800161 6eaa646d07ea4e43\n");
    CHECK_UNARY(driver_faults::parse("", amd, drv).empty());
}

static void refused_after_fault() {
    Quarantine q;
    q.load({0xAAull});
    CHECK_UNARY(q.contains(0xAA) && q.begin(0xAA) == Quarantine::kFaulted);   // (an earlier run's fault)
    CHECK_UNARY(q.begin(0xBB) == Quarantine::kGo);
    CHECK_UNARY(!q.end(0xBB, false));                                          // (built: not quarantined)
    CHECK_UNARY(q.begin(0xBB) == Quarantine::kGo);
    CHECK_UNARY(q.end(0xBB, true));                                            // (faulted: new)
    CHECK_UNARY(q.contains(0xBB) && q.begin(0xBB) == Quarantine::kFaulted && q.begin(0xBB, false) == Quarantine::kFaulted);
}

/// A second build of a program waits while the first is in the driver, and learns how it ended
static void second_build_waits(bool faulted) {
    Quarantine q;
    CHECK_UNARY(q.begin(0xCC) == Quarantine::kGo);
    CHECK_UNARY(q.begin(0xCC, false) == Quarantine::kBusy);   // (a cold probe does not wait)
    CHECK_UNARY(q.begin(0xDD, false) == Quarantine::kGo);     // (another program is not held up)
    q.end(0xDD, false);
    std::atomic<int> got{-1};
    std::thread second([&] { got = q.begin(0xCC); });
    std::this_thread::sleep_for(100ms);
    CHECK_UNARY(got == -1);   // (still waiting: the first build is in the driver)
    q.end(0xCC, faulted);
    second.join();
    CHECK_UNARY(got == (faulted ? Quarantine::kFaulted : Quarantine::kGo));
    if (!faulted) q.end(0xCC, false);
    CHECK_UNARY(q.begin(0xCC, false) == (faulted ? Quarantine::kFaulted : Quarantine::kGo));
}

/// Many threads build the same program while one of them faults: none is left waiting, none goes to the driver afterwards
static void many_builders() {
    Quarantine q;
    std::atomic<int> in_driver{0}, most{0}, went{0}, refused{0};
    std::vector<std::thread> t;
    for (int i = 0; i < 8; i++)
        t.emplace_back([&, i] {
            if (q.begin(0xEE) != Quarantine::kGo) return void(refused++);
            const int now = ++in_driver;
            for (int m = most; now > m && !most.compare_exchange_weak(m, now);) {}
            std::this_thread::sleep_for(5ms);
            --in_driver;
            went++;
            q.end(0xEE, i == 3 || went == 4);   // (one of the first few faults)
        });
    for (auto& x : t) x.join();
    CHECK_UNARY(most == 1);   // (one build of the program in the driver at a time)
    CHECK_UNARY(went >= 1 && went + refused == 8 && refused >= 4 && q.contains(0xEE));
}

/// Not serial (a driver other than AMD's): builds of one program go to the driver side by side, never waiting nor busy, and a
/// fault still keeps the program out afterwards
static void not_serial() {
    Quarantine q;
    q.set_serial(false);
    CHECK_UNARY(!q.serial());
    CHECK_UNARY(q.begin(0xF1) == Quarantine::kGo && q.begin(0xF1) == Quarantine::kGo && q.begin(0xF1, false) == Quarantine::kGo);
    std::atomic<int> in_driver{0}, most{0};
    std::vector<std::thread> t;
    for (int i = 0; i < 4; i++)
        t.emplace_back([&] {
            CHECK_UNARY(q.begin(0xF2) == Quarantine::kGo);
            const int now = ++in_driver;
            for (int m = most; now > m && !most.compare_exchange_weak(m, now);) {}
            std::this_thread::sleep_for(50ms);
            --in_driver;
            q.end(0xF2, false);
        });
    for (auto& x : t) x.join();
    CHECK_UNARY(most > 1);   // (side by side, as before the quarantine)
    CHECK_UNARY(q.end(0xF1, true) && !q.end(0xF1, true));   // (the fault is new once)
    CHECK_UNARY(q.begin(0xF1) == Quarantine::kFaulted && q.begin(0xF1, false) == Quarantine::kFaulted);
}

TEST_CASE("a faulted program stays out of the driver, in this run and on this driver later; one build at a time") {
    file_lines();
    refused_after_fault();
    second_build_waits(true);
    second_build_waits(false);
    many_builders();
    not_serial();
}

TEST_CASE("the guards answer a fault with kDriverFault; build_graphics gates the driver and notes the fault") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    // (the four guards, Windows and Linux, graphics and compute: -77, kDriverFault; a driver's own VK_ERROR_UNKNOWN is not a fault)
    const size_t g0 = src_at(draw, "#ifdef _WIN32\n__declspec(noinline) VkResult guarded_graphics("), g1 = src_at(draw, "\n#endif\nVkPipeline build_graphics");
    REQUIRE((g0 != std::string::npos && g1 != std::string::npos && g0 < g1));
    const std::string guards = draw.substr(g0, g1 - g0);
    CHECK(!src_has(guards, "VK_ERROR_UNKNOWN"));
    CHECK_MESSAGE(src_count(guards, "return (VkResult)-77;") == 4, "each of the four guards answers a fault with -77");
    CHECK((!src_has(guards, "kDriverFault") && !src_has(guards, "driver_faults::") && !src_has(guards, "fault_quarantine")));
    // (each fault branch empties the output first: a handle the driver wrote before it faulted is not a pipeline)
    const std::regex branch_re(R"(\} __except \(1\) \{|if \(sigsetjmp\(fault_jmp, 1\) != 0\) \{)");
    std::vector<size_t> starts;
    for (std::sregex_iterator b(guards.begin(), guards.end(), branch_re), end; b != end; ++b) starts.push_back(b->position(0) + b->length(0));
    CHECK(!starts.empty());
    for (size_t s : starts) {
        const std::string branch = guards.substr(s);
        const size_t ret = branch.find("return (VkResult)-77;");
        REQUIRE(ret != std::string::npos);
        CHECK_MESSAGE(src_has(branch.substr(0, ret), "*pl = VK_NULL_HANDLE;"), "a fault branch leaves the driver's output as it was");
    }
    // (build_graphics: the gate before the driver, its end right after it, a fault noted in the file)
    std::string build = draw.substr(src_at(draw, "VkPipeline build_graphics(const Program& p, const NvnState& s, const Targets& at, "
                                                 "VkPrimitiveTopology topo, int part, bool* cold) {"));
    build = build.substr(0, build.find("\n}\n"));
    const size_t i_begin = build.find("fault_quarantine().begin(p.key, !cold && !quick_build)"),
                 i_end = build.find("fault_quarantine().end(p.key, r == kDriverFault)");
    // (the driver is reached through guarded_graphics, or graphics_with, which goes to it through the play caches, #1772)
    std::vector<size_t> calls;
    const std::regex call_re(R"(\b(?:guarded_graphics|graphics_with)\()");
    for (std::sregex_iterator c(build.begin(), build.end(), call_re), end; c != end; ++c) calls.push_back(c->position(0));
    REQUIRE(!calls.empty());
    CHECK((i_begin != std::string::npos && i_begin < calls.front()));
    CHECK((i_end != std::string::npos && calls.back() < i_end));   // (the AMD retry too, #1747)
    REQUIRE(i_end != std::string::npos);
    CHECK(src_has(build.substr(i_end), "driver_fault_note(p.key)"));
    CHECK_MESSAGE(std::regex_search(build, std::regex(R"(kBusy\) return gate_busy = true, cold \? \(\*cold = true, VK_NULL_HANDLE\) : VK_NULL_HANDLE;)")),
                  "a busy program answers a cold probe as cold, and a quick build with none, both saying busy");
    // (#1747's retry without the optimizer followed the guard's VK_ERROR_UNKNOWN, which a fault was then: it still does)
    if (src_has(build, "recovered with optimization disabled")) CHECK(src_has(build, "(r == VK_ERROR_UNKNOWN || r == kDriverFault)"));
    // (the file's comment once: in append mode Windows' ftell says 0 until the first write, so the end is sought first)
    std::string note = draw.substr(src_at(draw, "void driver_fault_note(uint64_t key) {"));
    note = note.substr(0, note.find("\n}\n"));
    CHECK_MESSAGE(src_at(note, "fseek(f, 0, SEEK_END);") < src_at(note, "if (ftell(f) == 0)"), "the comment is written with every fault");
    // (a folder the game cannot write to is said once in the log)
    CHECK_MESSAGE(std::regex_search(note, std::regex(R"(if \(!f\) \{[^}]*logf\()")), "a file that cannot be written is not logged");
}
