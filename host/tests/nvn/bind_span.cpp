// Every array bind of the native NVN layer checks its count and its whole span before it reads the array (edge, zero,
// null, past, order, over, huge, negative, far), each entry and case a fresh process, the texture watch on and off.
#include "self_run.h"

extern "C" int bind_span_main(int argc, char** argv);
static int run_case(const char* name) {
    std::string entry = name, c = entry.substr(entry.find(' ') + 1);
    entry.resize(entry.find(' '));
    char* argv[] = {(char*)"bind_span", entry.data(), c.data(), nullptr};
    return bind_span_main(3, argv);
}
LS_SELF_MAIN(run_case)

TEST_CASE("each array bind, each case") {
    const std::vector<std::string> handle_cases = {"edge", "zero", "zero-null", "null", "past", "order", "over", "huge", "negative"};
    for (const char* entry : {"BindTextures", "BindImages", "BindSeparateTextures", "BindSeparateSamplers", "BindTexturesDeferred",
                              "BindImagesDeferred", "BindSeparateTexturesDeferred", "BindSeparateSamplersDeferred", "BindVertexBuffers",
                              "BindVertexBuffer"}) {
        const std::string e = entry;
        std::vector<std::string> cases = handle_cases;
        if (e == "BindVertexBuffers") cases.push_back("far");
        if (e == "BindVertexBuffer") cases = {"edge", "over", "far", "negative"};
        const bool watched = e == "BindTextures" || e == "BindTexturesDeferred";   // (the watch reads the array first)
        for (const char* watch : {(const char*)nullptr, "beef"}) {
            if (watch && !watched) continue;
            ScopedEnv w("HOS_NVN_WATCH_TEX", watch);
            for (const std::string& c : cases) {
                CAPTURE(e);
                CAPTURE(c);
                CAPTURE(watch ? watch : "unset");
                const SelfRun r = run_self(e + " " + c);
                CHECK_MESSAGE(r.status == 0, r.out);
            }
        }
    }
}
