// DLSS 5's model settings (gpu/vk/dlss_nr_settings.h): edits coalesced before the feature is made again, their
// bounds, the model's working size and its settle. No NVIDIA runtime.
#include "check.h"
#include "gpu/vk/dlss_nr_settings.h"
#include <cstdio>
using namespace mkwvk::dlss_nr;
TEST_CASE("DLSS 5's setting edits, their bounds and the working size") {
    Edits edits;
    Settings a;
    a.intensity = 100;
    CHECK((!edits.observe(a, 0)));
    a.intensity = 150;
    CHECK((!edits.observe(a, 300)));
    CHECK((!edits.observe(a, 649)));
    CHECK((edits.observe(a, 650)));
    edits.commit(650);
    CHECK((edits.applied.intensity == 150));
    a.tone = 50;
    CHECK((!edits.observe(a, 1000)));
    CHECK((!edits.observe(a, 2649))); // Avoid flooding the driver's feature pool.
    CHECK((edits.observe(a, 2651)));
    a = edits.applied; // Reverting an edit must cancel the pending recreation.
    CHECK((!edits.observe(a, 3000)));
    CHECK((!edits.observe(a, 4000)));
    a.strengths = 1; // The Model strengths row: a change makes the feature again too.
    CHECK((!edits.observe(a, 4010)));
    CHECK((edits.observe(a, 4360)));
    edits.commit(4360);
    a.intensity = 900; a.structure = -12; a.skin = -5; a.style = 99; a.preset = -1; a.strengths = 7;
    CHECK((!edits.observe(a, 6400)));
    CHECK((edits.observe(a, 6750)));
    edits.commit(6750);
    CHECK((edits.applied.intensity == 200 && edits.applied.structure == 0 && edits.applied.strengths == 1));
    CHECK((edits.applied.skin == -100 && edits.applied.style == 2 && edits.applied.preset == 0));
    CHECK((!edits.observe(a, 9000))); // Clamping must not cause an endless rebuild loop.
    // The model's working size: a percent of the picture, a multiple of 8, at least 8, at most the picture.
    CHECK((extent(3416, 100) == 3416 && extent(1440, 100) == 1440));
    CHECK((extent(3416, 50) == 1712 && extent(1440, 50) == 720));
    CHECK((extent(3416, 25) == 856 && extent(20, 25) == 8 && extent(6, 25) == 6));
    CHECK((extent(1440, 10) == extent(1440, 25) && extent(1440, 150) == 1440));
    // The model resolution row stepped 100 -> 65 by its arrows: one size taken, once it held for 350 ms.
    Settled scale;
    CHECK((scale.take(100, 0) == 100));   // (the first takes at once)
    int value = 100;
    for (int64_t t = 100; value > 65; t += 100) {
        value -= 5;
        CHECK((scale.take(value, t) == 100));   // (each step within 350 ms of the last: still the old size)
    }
    CHECK((scale.take(65, 649) == 100 && scale.take(65, 1050) == 65));
    CHECK((scale.take(70, 2000) == 65 && scale.take(65, 2100) == 65 && scale.take(65, 5000) == 65));   // (back before it took)
}
