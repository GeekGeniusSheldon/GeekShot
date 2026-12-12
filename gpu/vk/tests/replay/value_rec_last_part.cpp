// submit_recording's value -> recording map (vk_replay.cpp map_recording, cut): a submission recorded in parts maps to its
// last part, so a wait for its fence waits for all of it (the first part's let the game write over memory later parts read:
// HUD and lighting garbage on AMD iGPUs, #997).
#include "check.h"
#include "std_all.h"
#include <condition_variable>

struct Recording { uint64_t value = 0, part = 0; };
std::mutex rec_map_mu;
std::condition_variable rec_map_cv;
std::map<uint64_t, uint64_t> value_rec, part_rec;
std::vector<uint64_t> rec_open_values;
static void note(const Recording& r, uint64_t seq) {
#include "cut/value_rec_map.inc"
    ;
    map_recording();
}
static uint64_t rec_of(uint64_t value) { return value_rec.count(value) ? value_rec[value] : 0; }

TEST_CASE("a submission in parts maps to its last part; a stopped one to the recording that finished it") {
    note({10}, 1);
    CHECK(rec_of(10) == 1);   // (the first part submitted: the part the GPU has)
    note({10}, 2);
    rec_open_values.push_back(10);
    note({10}, 3);
    CHECK(rec_of(10) == 3);
    CHECK(rec_open_values.empty());
    note({11}, 4);   // (11 stopped at an event wait, finished in the recording made for 12)
    rec_open_values = {11, 12};
    note({12}, 5);
    CHECK(rec_of(11) == 5);
    CHECK(rec_of(12) == 5);
    note({12}, 2);   // (an older recording never lowers it)
    CHECK(rec_of(12) == 5);
}
