// Auto's speakers follow the default output's speaker positions, not its channel count (host/nn_audio.c
// au_layout_channels, #2182): an interface's 8 outputs with no mask, quad, or no mask at all count as stereo.
#include "check.h"
#include "src_rules.h"
#include "cut/audio_layout_channels.inc"

TEST_CASE("Auto counts 5.1 speakers, not channels") {
    const struct { int channels, extensible; unsigned long mask; int want; } cases[] = {
        {2, 1, 0x3, 2}, {2, 0, 0x0, 2}, {1, 1, 0x4, 2}, {6, 1, 0x3F, 6}, {6, 1, 0x60F, 6}, {8, 1, 0x63F, 8},
        {8, 1, 0x0, 2},   // (a Scarlett 18i8's outputs, no speaker named: #2182)
        {18, 1, 0x0, 2}, {4, 1, 0x33, 2}, {4, 1, 0x107, 2}, {6, 1, 0x3B, 2}, {6, 0, 0x0, 2}, {8, 1, 0xFF, 8}};
    for (const auto& c : cases) {
        CAPTURE(c.channels);
        CAPTURE(c.mask);
        CHECK(au_layout_channels(c.channels, c.extensible, c.mask) == c.want);
    }
}
