// An op's payload (vk_replay.cpp payload<T>): one at least as long as T copied whole, a shorter one for its length with the
// rest of T zero.
#include "check.h"
#include <cstring>
#include "cut/occ_payload.inc"

TEST_CASE("a payload is copied whole, or for its length with the rest zero") {
    struct P { uint32_t a, b, c, d; };
    uint8_t buf[64];
    for (int i = 0; i < 64; i++) buf[i] = (uint8_t)(i + 1);
    for (uint32_t n = 0; n <= 32; n++) {
        CAPTURE(n);
        const P v = payload<P>(buf, n);
        uint8_t got[sizeof v];
        std::memcpy(got, &v, sizeof v);
        for (uint32_t i = 0; i < sizeof v; i++) CHECK(got[i] == (i < n ? buf[i] : 0));
    }
}
