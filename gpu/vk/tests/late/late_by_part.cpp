// RX_VK_LATE_BY_PART: a capture's page is late only while the part that last wrote it back is not done on the GPU
// (late_replay.h landed_by_part; vk_memory.cpp late_landed_by_part, its callers; vk_replay.cpp vk_parts_reached, cut),
// not while its whole submission is; and the places in the source the rule relies on.
#include "self_run.h"
#include "std_all.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/page_marks.h"
#include "gpu/vk/late_replay.h"
#define NEED(ok) do { if (!(ok)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)
constexpr uint64_t kPageShift = 12, kChunkPages = 512, kPages = 1u << 14;
using VkSemaphore = uintptr_t;
using VkDevice = uintptr_t;
enum VkResult { VK_SUCCESS = 0, VK_ERROR_DEVICE_LOST = -4 };
constexpr uintptr_t VK_NULL_HANDLE = 0;
struct Dev { VkDevice device = 7; } dev;
VkSemaphore rec_timeline = 0x77;
uint64_t timeline_now = 0;              // (the recordings' timeline's counter)
VkResult counter_result = VK_SUCCESS;
VkResult vkGetSemaphoreCounterValue(VkDevice, VkSemaphore s, uint64_t* v) {
    NEED(s == rec_timeline);
    if (counter_result == VK_SUCCESS) *v = timeline_now;
    return counter_result;
}
bool fences_off = false;
bool per_queue_fences_off() { return fences_off; }
std::mutex rec_map_mu;
std::map<uint64_t, uint64_t> part_rec;   // (part -> its place on the timeline, as submit_recording maps it)
#include "cut/late_parts.inc"
using VkBuffer = uintptr_t;
struct VmaAllocationT {};
using VmaAllocation = VmaAllocationT*;
void logf(const char*, ...) {}
std::mutex wb_pages_mu;
#include "cut/late_wbpages.inc"
;
WbPages wb_pages, wb_parts, wb_direct;
void (*wb_writers_hook)(uint64_t, uint64_t, uint64_t, uint64_t) = nullptr;
mkwvk::PageMarks<kPages, kChunkPages> wb_ever;
#include "cut/late_wbnote.inc"
#include "cut/late_capture.inc"
;
#include "cut/late_bypart.inc"
bool mirror_on() { return true; }
bool mem_check_on() { return false; }
struct { void late_at_replay(size_t) {} } the_check;
decltype(the_check)& mem_checker() { return the_check; }
#include "cut/late_at_replay.inc"
void back(uint64_t page, uint64_t value, uint64_t part) {   // (a mirror's write-back noted by part `part` of submission `value`)
    wb_pages_note(page << kPageShift, (page + 1) << kPageShift, value, part);
}
void in_place(uint64_t page, uint64_t value) { wb_pages_note(page << kPageShift, (page + 1) << kPageShift, value, 0); }
bool landed(uint64_t page, uint64_t done) {   // (late_landed_by_part as the capture asks it: the timeline read first)
    const uint64_t reached = late_by_part_on() ? vk_parts_reached() : 0;
    std::lock_guard lk(wb_pages_mu);
    return late_landed_by_part(page, done, reached);
}
uint8_t buffer[4096];
static int fixture_main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    const bool on = late_by_part_on();
    // (the pure rule: only a page late by its submission, not written in place since, whose part has a place the timeline reached)
    NEED(late_replay::landed_by_part(10, 0, 9, 31, 31));
    NEED(!late_replay::landed_by_part(10, 0, 9, 32, 31));      // (its part not done)
    NEED(!late_replay::landed_by_part(9, 0, 9, 31, 31));       // (not late at all: nothing to spare)
    NEED(!late_replay::landed_by_part(10, 10, 9, 31, 31));     // (written in place by a submission not done)
    NEED(late_replay::landed_by_part(10, 9, 9, 31, 31));       // (in place, done)
    NEED(!late_replay::landed_by_part(10, 0, 9, 0, 31));       // (no place: not submitted yet, older than kept, no part)
    NEED(!late_replay::landed_by_part(10, 0, 9, 31, 0));       // (no timeline)
    // (one frame, submission 10, recorded in parts 1, 2 and 3 (the upscale and HUD, still on the GPU), at places 31, 32, 33; the
    // GPU's progress by submissions is 9: submission 10 is not done)
    const uint64_t A = 100, B = 101, C = 102, D = 103, E = 104, F = 105, G = 106, H = 107;
    back(A, 10, 1);           // (written back by part 1, done)
    back(B, 10, 3);           // (by part 3, not done)
    in_place(C, 10);          // (written in place by submission 10)
    back(D, 10, 1), in_place(D, 10);   // (written back, then in place by the same submission: its words unknown)
    back(E, 11, 4);           // (by part 4 of the next submission, not submitted yet: no place)
    back(F, 10, 9);           // (overlapping recordings: part 9 submitted at place 34 before part 8 at 35)
    back(G, 10, 8);
    back(H, 10, 1), back(H, 10, 3);    // (by part 1, then again by part 3: the newest note, part 3's, decides)
    part_rec = {{1, 31}, {2, 32}, {3, 33}, {9, 34}, {8, 35}};
    timeline_now = 32;
    NEED(vk_parts_reached() == 32 && vk_part_seq(1) == 31 && vk_part_seq(4) == 0 && vk_part_seq(0) == 0);
    NEED(landed(A, 9) == on);
    NEED(!landed(B, 9) && !landed(C, 9) && !landed(D, 9) && !landed(E, 9));
    NEED(!landed(H, 9));     // (part 1 is done, but the page's newest write-back is part 3's)
    NEED(!landed(A, 10));    // (done by its submission: not late, nothing to spare)
    timeline_now = 34;        // (part 9 done, part 8 not)
    NEED(landed(F, 9) == on && !landed(G, 9));
    timeline_now = 35;
    NEED(landed(G, 9) == on);
    // (nothing known: no timeline, RX_VK_PER_QUEUE_FENCES=0, the counter unreadable)
    fences_off = true;
    NEED(vk_parts_reached() == 0 && vk_part_seq(1) == 0 && !landed(A, 9));
    fences_off = false;
    rec_timeline = VK_NULL_HANDLE;
    NEED(vk_parts_reached() == 0 && vk_part_seq(1) == 0 && !landed(A, 9));
    rec_timeline = 0x77;
    counter_result = VK_ERROR_DEVICE_LOST;
    NEED(vk_parts_reached() == 0 && !landed(A, 9));
    counter_result = VK_SUCCESS;
    // (the take: a capture made with the GPU at 9 and the timeline at 32, whose pages capture_make did not find late (the
    // write-backs were recorded after it), completed at its take)
    if (late_at_replay_on()) {
        timeline_now = 40;    // (the timeline now: not what the take judges by)
        Capture c;
        c.pages = {(uint32_t)A, (uint32_t)B, (uint32_t)C, (uint32_t)E, (uint32_t)F, (uint32_t)G};
        c.map = buffer, c.late_done = 9, c.late_reached = on ? 32 : 0;
        capture_late_at_replay(c);
        // (A: part 1 done at the capture, in its copy; F and G: parts 9 and 8 not done at 32; B, part 3, not done; C written
        // in place, not late here (main's rule); E, part 4, not submitted)
        const std::vector<uint32_t> want = on ? std::vector<uint32_t>{1, 3, 4, 5} : std::vector<uint32_t>{0, 1, 3, 4, 5};
        NEED(c.late == want && c.late_new == want);
        NEED(c.late_value == 11);
        // (a page already late at the capture stays late, with its write-back)
        Capture was;
        was.pages = {(uint32_t)A};
        was.map = buffer, was.late_done = 9, was.late_reached = 32, was.late = {0}, was.late_pv = {10}, was.late_value = 10;
        capture_late_at_replay(was);
        NEED(was.late == std::vector<uint32_t>{0} && was.late_pv == std::vector<uint64_t>{10} && was.late_new.empty());
    }
    return 0;
}
static int run_case(const char* name) {
    char exe[] = "x";
    std::string n = name;
    char* argv[] = {exe, n.data(), nullptr};
    return fixture_main(n == "-" ? 1 : 2, argv);
}

TEST_CASE("a capture's page is late by its writer's part, the switch on and off") {
    ScopedEnv c_RX_VK_LATE_BY_PART("RX_VK_LATE_BY_PART", nullptr);
    ScopedEnv c_RX_VK_LATE_AT_REPLAY("RX_VK_LATE_AT_REPLAY", nullptr);
    ScopedEnv c_RX_VK_CAPTURE_WAIT("RX_VK_CAPTURE_WAIT", nullptr);
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; };
    const Case cases[] = {
        {"on", {}},
        {"off", {{"RX_VK_LATE_BY_PART", "0"}}},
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
