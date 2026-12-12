// Frame generation's images (gpu/vk/framegen_idle.h) go after 120 presents off, never on a present that recorded made
// frames; FSR 3.1's own by its own use. And framegen_idle's wiring: after the queue call, with this present's recording;
// FSR's use marked in fsr3fi_frames before each generate call.
#include "check.h"
#include "gpu/vk/framegen_idle.h"
using namespace framegen_idle_rule;
static void expect(bool got, bool want, const char* what) { CHECK_MESSAGE(got == want, what); }
// A run of presents: on (the row), rec (made frames recorded); true where the images are let go at the last one
static bool run(int n_off, bool last_on, bool last_rec) {
    uint32_t off = 0;
    for (int i = 0; i < n_off; i++) off = next_off(off, false, false);
    off = next_off(off, last_on, last_rec);
    return release_due(off, true);
}
TEST_CASE("frame generation's images go after 120 presents off; FSR 3.1's by its own use") {
    expect(run(119, false, false), true, "the 120th present off lets them go");
    expect(run(118, false, false), false, "the 119th does not");
    expect(run(119, false, true), false, "a present that recorded made frames, the row Off by the check: not let go (the hang)");
    expect(run(119, true, false), false, "a present with the row on: not let go");
    expect(release_due(500, false), false, "nothing made: nothing to let go");
    {   // (and after a recorded present the count starts again: 120 more off are needed)
        uint32_t off = 0;
        for (int i = 0; i < 119; i++) off = next_off(off, false, false);
        off = next_off(off, false, true);
        for (int i = 0; i < 119; i++) off = next_off(off, false, false);
        expect(release_due(off, true), false, "119 off after a recorded present");
        off = next_off(off, false, false);
        expect(release_due(off, true), true, "the 120th off after a recorded present");
    }
    // FSR 3.1's own images (step: framegen_idle's wiring of the two counts). other: a present recorded by the built-in
    // interpolation or DLSS-G with FSR not chosen (on, FSR not wanted, recorded, FSR not used)
    const Present fsr{true, true, true, true, true}, other{true, false, true, false, true};
    {   // (FSR for 1 present, then another one: 119 presents keep FSR's images, the 120th lets them go; the shared ones stay)
        Counts c;
        step(c, fsr);
        bool early = false;
        for (int i = 0; i < 119; i++) early |= step(c, other).fsr;
        expect(early, false, "FSR, then 119 presents by another: FSR's images kept");
        const Release r = step(c, other);
        expect(r.fsr, true, "FSR, then the 120th present by another: FSR's images let go (the counter the review found)");
        expect(r.shared, false, "... and the shared images, in use by the other, kept");
    }
    {   // (an FSR present at 119 that made nothing shown: a reset, or its history alone, generate called all the same)
        Counts c;
        step(c, fsr);
        for (int i = 0; i < 119; i++) step(c, other);
        const Present history{true, false, true, true, true};   // (the row moved on by the check; generate was called)
        expect(step(c, history).fsr, false, "an FSR reset or history-only present at 119: kept, its count started again");
        bool early = false;
        for (int i = 0; i < 119; i++) early |= step(c, other).fsr;
        expect(early, false, "119 presents by another after it: kept");
        expect(step(c, other).fsr, true, "the 120th: let go");
    }
    {   // (the row changed while the present recorded with FSR: Off, or another one, by the check)
        Counts c;
        for (int i = 0; i < 119; i++) step(c, other);
        c.fsr_off = 119;
        const Release to_off = step(c, Present{false, false, true, true, true});
        expect(to_off.fsr, false, "FSR used, the row Off by the check: FSR's images kept (in this present's recording)");
        expect(to_off.shared, false, "... and the shared ones (its set not shown yet)");
        Counts d;
        d.fsr_off = 119;
        expect(step(d, Present{true, false, true, true, true}).fsr, false, "FSR used, another one chosen by the check: kept");
    }
    {   // (FSR chosen and asked, but no inputs this present: generate not called; the row keeps them)
        Counts c;
        c.fsr_off = 500;
        expect(step(c, Present{true, true, true, false, true}).fsr, false, "FSR chosen, no inputs this present: kept");
    }
    {   // (frame generation off: both go after 120 presents, FSR's too)
        Counts c;
        step(c, fsr);
        const Present off{false, false, false, false, true};
        for (int i = 0; i < 119; i++) step(c, off);
        const Release r = step(c, off);
        expect(r.fsr && r.shared, true, "off for 120 after FSR: both let go");
    }
}
