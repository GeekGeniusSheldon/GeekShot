// RX_VK_SPAN_HEAT_PLAIN's point (x86-64): a counting lookup with the plain add holds no lock-prefixed instruction, and the one
// with the locked add holds one (the control). The assembly is span_heat_asm.cpp compiled by tests.cmake with the build's flags.
#include "check.h"
#include <regex>

static int locks(const char* rel) {   // (rel: from the build folder)
    const std::string path = std::string(LS_BUILD) + "/" + rel;
    const std::string s = read_file(path);
    REQUIRE_MESSAGE(!s.empty(), "no assembly at ", path);
    const std::regex lock(R"((^|\n)[ \t]*lock\b)");
    return (int)std::distance(std::sregex_iterator(s.begin(), s.end(), lock), std::sregex_iterator());
}
TEST_CASE("the plain add holds no lock-prefixed instruction; the locked add does") {
    CHECK(locks(LS_SPAN_ASM_PLAIN) == 0);
    CHECK(locks(LS_SPAN_ASM_LOCKED) > 0);
}
