// RX_VK_SKIP_CODE's match (skip_code.h): a list of key prefixes against a program's stage keys (issue 817).
#include "check.h"
#include "gpu/vk/skip_code.h"

using mkwvk::skip_code::matches;

TEST_CASE("a program's stage keys against a skip list") {
    const char* codes = " 1:9bcda2a743ed9704 6:2c56dc1006942f74 7:4797e4cd2b870a69";
    for (const char* hit : {"2c56dc1006942f74", "2c56dc", "2C56DC1006942F74", "9bcd", "4797e4cd2b870a69",
                            "deadbeef,2c56dc1006942f74", "2c56,deadbeef", ",,2c56dc1006942f74,"}) {
        CAPTURE(hit);
        CHECK(matches(codes, hit));
    }
    // (not inside a key, not the stage number, not longer than the key, not an empty list)
    for (const char* miss : {",,", "deadbeef", "56dc1006942f74", "1006942f74", "6:2c56", "1:", "2c56dc1006942f7400", ""}) {
        CAPTURE(miss);
        CHECK_FALSE(matches(codes, miss));
    }
    CHECK_FALSE(matches("", "2c56dc1006942f74"));
    CHECK_FALSE(matches(" ", "2c56"));
}
