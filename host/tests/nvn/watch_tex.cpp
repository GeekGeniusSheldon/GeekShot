// HOS_NVN_WATCH_TEX's cases, each in a fresh process with its switch (the watch reads it once).
#include "self_run.h"

extern "C" int watch_tex_main(const char* mode);
static int run_case(const char* mode) { return watch_tex_main(mode); }
LS_SELF_MAIN(run_case)

TEST_CASE("the texture watch") {
    const std::pair<const char*, const char*> cases[] = {{"unset", nullptr}, {"zero", "0"}, {"other", "beef"},
        {"wide", "ffffffffffffffff"}, {"match", "1234"}, {"fiber", "1234"}, {"race", "1234"}};
    for (auto [mode, value] : cases) {
        CAPTURE(mode);
        ScopedEnv w("HOS_NVN_WATCH_TEX", value);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
