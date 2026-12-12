// hold_toggle.h: a press latches once; a menu, focus or pause reset needs a release before it latches again.
#include "check.h"
#include "host/hold_toggle.h"

TEST_CASE("press edges latch; a reset needs a release") {
    HoldToggle s = {};
    const uint64_t r = 1 << 7, zl = 1 << 8;
    CHECK(hold_toggle_apply(&s, r, r, 0) == r);
    CHECK(hold_toggle_apply(&s, r, r, 0) == r);   // (held: no new press)
    CHECK(hold_toggle_apply(&s, 0, r, 0) == r);
    CHECK(hold_toggle_apply(&s, r, r, 0) == 0);
    hold_toggle_apply(&s, 0, r, 0);
    CHECK(hold_toggle_apply(&s, r | zl, r | zl, 0) == (r | zl));
    CHECK(hold_toggle_apply(&s, 0, r | zl, 1) == 0);           // (a menu hides the input)
    CHECK(hold_toggle_apply(&s, r | zl, r | zl, 0) == 0);      // (still held at resume)
    hold_toggle_apply(&s, 0, r | zl, 0);
    CHECK(hold_toggle_apply(&s, r, r | zl, 0) == r);
    CHECK(hold_toggle_apply(&s, 0, 0, 0) == 0);                // (disabling drops the latch)
    CHECK(hold_toggle_apply(&s, r, 0, 0) == r);                // (Off is ordinary input)
    CHECK(hold_toggle_apply(&s, 0, 0, 0) == 0);
}
