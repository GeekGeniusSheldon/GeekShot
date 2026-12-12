// A capture's late pages are completed when the replay takes it (late_replay.h complete), and vk_memory.cpp calls it
// there, between the capture queue and the take.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/late_replay.h"
#define NEED(x) do { if (!(x)) { std::fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); std::exit(1); } } while (0)
// (the write-backs recorded: a page's newest, and its newest one made in place; vk_memory.cpp's wb_pages and wb_direct)
static std::map<uint32_t, uint64_t> wb, direct;
static uint64_t wb_of(uint32_t page) { return wb.count(page) ? wb[page] : 0; }
static uint64_t direct_of(uint32_t page) { return direct.count(page) ? direct[page] : 0; }
// (capture_make's rule, on the game's thread: late by the write-backs recorded when the capture is made)
static void at_capture(const std::vector<uint32_t>& pages, uint64_t done, std::vector<uint32_t>& late, std::vector<uint64_t>& pv) {
    late.clear(), pv.clear();
    for (size_t i = 0; i < pages.size(); i++)
        if (wb_of(pages[i]) > done) late.push_back((uint32_t)i), pv.push_back(wb_of(pages[i]));
}
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    const std::vector<uint32_t> pages{10, 11, 12, 13, 14, 15};
    std::vector<uint32_t> late, added;
    std::vector<uint64_t> pv;
    std::vector<int32_t> sidx, none;
    // the frames before: page 11 written back by submission 96293, page 13 by 96295, both done when the capture is made
    wb = {{11, 96293}, {13, 96295}};
    direct.clear();
    const uint64_t done = 96296;
    at_capture(pages, done, late, pv);
    NEED(late.empty());                                 // (nothing late that the game's thread could know of)
    // ... the replay then records 96297 to 96300: 96300 writes page 11 back from its mirror, 96299 page 14 in place,
    // and 96298 page 15 from a mirror with 96300 writing it in place after
    wb[11] = 96300, wb[14] = 96299, direct[14] = 96299, wb[15] = 96300, direct[15] = 96300;
    sidx = {0, 1, -1, 2, 3, 4};                          // (staging slots: page 12 had none)
    uint64_t newest = late_replay::complete(pages, done, late, pv, added, sidx, wb_of, direct_of);
    NEED(late == std::vector<uint32_t>{1} && pv == std::vector<uint64_t>{96300});    // (page 11, and only it)
    NEED(added == std::vector<uint32_t>{1} && newest == 96300);
    NEED(sidx == (std::vector<int32_t>{0, -1, -1, 2, 3, 4}));                        // (read from the buffer, as a late page)
    // a mirror's write-back after an older write in place: late (the mirror is synced over)
    direct[15] = 96297;
    at_capture(pages, done, late, pv);                   // (as if made after 96300 was recorded: both known there too)
    NEED(late == (std::vector<uint32_t>{1, 4, 5}));     // (capture_make's own rule takes the page written in place as well)
    late = {4}, pv = {96299};                            // (a list with one page found at the capture: it stays)
    wb[14] = 96301;                                      // (and a newer write-back of it recorded since)
    newest = late_replay::complete(pages, done, late, pv, added, none, wb_of, direct_of);
    NEED(late == (std::vector<uint32_t>{1, 4, 5}));     // (in the pages' order)
    NEED(pv == (std::vector<uint64_t>{96300, 96301, 96300}));
    NEED(added == (std::vector<uint32_t>{1, 5}) && newest == 96301);
    NEED(none.empty());
    // done again with nothing new recorded: the same list, nothing added
    newest = late_replay::complete(pages, done, late, pv, added, none, wb_of, direct_of);
    NEED(late == (std::vector<uint32_t>{1, 4, 5}) && added.empty() && newest == 96301);
    // a capture made with everything done: nothing late, nothing to wait for
    late.clear(), pv.clear();
    newest = late_replay::complete(pages, 96301, late, pv, added, none, wb_of, direct_of);
    NEED(late.empty() && pv.empty() && added.empty() && newest == 0);
    // a list that came with no write-back values (RX_VK_CAPTURE_WAIT's other modes): each gets the newest there is
    late = {3}, pv.clear();
    newest = late_replay::complete(pages, 96290, late, pv, added, none, wb_of, direct_of);
    NEED(late == (std::vector<uint32_t>{1, 3, 4, 5}) && pv == (std::vector<uint64_t>{96300, 96295, 96301, 96300}));
    NEED(added == (std::vector<uint32_t>{1, 4, 5}) && newest == 96301);
    return 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("late_replay::complete: the late list completed at the take") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"-", {}},
    };
    for (const Case& c : cases) {
        CAPTURE(c.name);
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (auto& [k, v] : c.env) {
            CAPTURE(k);
            env.push_back(std::make_unique<ScopedEnv>(k, v));
        }
        const SelfRun r = run_self(c.name);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
LS_SELF_MAIN(run_case)
