// The Game frame rate cap's host side (host/nn_vi.c, cap_30.c): each cap and HOS_FPS_MAX, with and without a movie
// override, in a process of its own (the switches are read once); and the row's declaration the host reads (#2434).
#include "self_run.h"
#include "source_text.h"
#include "mod_toml.h"

extern "C" int cap30_main(int argc, char** argv);

static int run_case(const char* name) {
    // (NAME: cap,HOS_FPS_MAX,expected,HOS_MOVIE_PACE)
    std::vector<std::string> parts;
    std::string s = name;
    for (size_t at; (at = s.find(',')) != std::string::npos; s.erase(0, at + 1)) parts.push_back(s.substr(0, at));
    parts.push_back(s);
    if (parts.size() != 4) return 2;
    char* argv[] = {(char*)"cap30", parts[0].data(), parts[1].data(), parts[2].data(), parts[3].data(), nullptr};
    return cap30_main(5, argv);
}

TEST_CASE("a single host 30 FPS period, live changes, HOS_FPS_MAX read once, the movie boost and its expiry") {
    const struct { int cap; const char* env; int expected; } cases[] = {
        {-1, "unset", 30}, {0, "30", 30}, {6, "30", 30}, {-1, "60", 60}, {-1, "120", 120}, {-1, "1000", 1000}, {-1, "0", 60},
        {-1, "invalid", 60}, {7, "unset", 45}, {8, "unset", 40}, {9, "unset", 48}, {10, "unset", 50}, {11, "unset", 72},
        {12, "unset", 80}, {13, "unset", 100}, {14, "unset", 180}, {15, "unset", 60}, {-3, "unset", 60}, {-2, "unset", 45},
        {-2, "45", 45}, {0, "45", 45}};
    for (const auto& c : cases)
        for (const char* movie : {"unset", "0"}) {
            const std::string name = std::to_string(c.cap) + "," + c.env + "," + std::to_string(c.expected) + "," + movie;
            CAPTURE(name);
            const SelfRun r = run_self(name);
            CAPTURE(r.out);
            CHECK(r.status == 0);
        }
}

LS_SELF_MAIN(run_case)
