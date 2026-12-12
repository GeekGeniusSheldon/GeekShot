// program_life.h: a unit is queued once at the first create of prepared stages, a first use waits only for a load under
// way, and a unit is let go by count only once the game freed all its programs and it was drawn, longest freed first.
#include "check.h"
#include "gpu/vk/program_life.h"
using namespace program_life;

TEST_CASE("create, load and use") {
    Table t;
    CHECK(t.use(7) == Use::Miss);
    CHECK(t.create(1, 7, true));
    CHECK(t.find(7)->state == State::Created);
    CHECK(t.use(7) == Use::Miss);   // not queued yet: nothing to wait for
    t.loading(7);
    CHECK_FALSE(t.create(2, 7, true));
    CHECK(t.use(7) == Use::Wait);
    t.loaded(7, true);
    CHECK((t.find(7)->state == State::Ready && !t.find(7)->drawn));
    CHECK_FALSE(t.create(3, 7, true));
    CHECK((t.use(7) == Use::Ready && t.find(7)->drawn));
    CHECK((t.find(7)->live == 3 && t.programs() == 3 && t.units() == 1));
    CHECK((t.unit_of(2) == 7 && t.unit_of(9) == 0));
}

TEST_CASE("nothing prepared, a failed job, shaders set again") {
    Table t;
    CHECK_FALSE(t.create(1, 5, false));   // never a translation at create
    t.loading(5);
    CHECK(t.find(5)->state == State::Loading);
    Table u;
    CHECK((!u.create(1, 5, false) && u.use(5) == Use::Miss));
    CHECK(u.create(2, 5, true));
    Table f;
    CHECK(f.create(1, 5, true));
    f.loading(5);
    f.loaded(5, false);
    CHECK((f.find(5)->state == State::Created && f.use(5) == Use::Miss));
    CHECK_FALSE(f.create(2, 5, false));
    CHECK(f.find(5)->loads == 0);
    Table s;
    s.create(1, 5, true);
    s.loading(5), s.loaded(5, true);
    CHECK(s.create(1, 6, true));
    CHECK((s.find(5)->live == 0 && s.find(6)->live == 1 && s.unit_of(1) == 6));
    s.free(1);
    s.free(1);
    CHECK((s.find(6)->live == 0 && s.programs() == 0));   // a free counts once
}

TEST_CASE("release by count") {
    Table t;
    for (uint64_t u = 1; u <= 6; u++) t.create(u, 100 + u, true), t.loading(100 + u), t.loaded(100 + u, true);
    for (uint64_t u = 1; u <= 5; u++) t.use(100 + u);   // (106 never drawn)
    CHECK(t.release_candidates(0).empty());
    t.free(3), t.free(1), t.free(6), t.free(2);          // (104, 105 still alive)
    CHECK(t.release_candidates(3).empty());
    CHECK(t.release_candidates(2) == std::vector<uint64_t>{103});
    CHECK(t.release_candidates(0) == std::vector<uint64_t>{103, 101, 102});
    t.released(103);
    CHECK((t.find(103)->state == State::Released && t.use(103) == Use::Miss));
    t.released(104);
    CHECK(t.find(104)->state == State::Ready);   // refused: still alive
    CHECK(t.release_candidates(0).size() == 2);
    CHECK(t.create(7, 103, true));               // made again: loads again
    t.loading(103), t.loaded(103, true);
    CHECK((t.find(103)->loads == 2 && t.find(103)->state == State::Ready && !t.find(103)->drawn));
    CHECK(t.release_candidates(0).size() == 2);
    t.free(4);
    CHECK((!t.create(8, 104, true) && t.find(104)->state == State::Ready));
    CHECK((t.count(State::Ready) == 6 && t.count(State::Released) == 0));
}
