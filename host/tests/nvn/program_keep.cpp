// A program the game releases while a recording binds it keeps its code for that recording's draws, game-free
// (HOS_NVN_PROG_KEEP; BeanBot's L3 on PR 3346): host/nvn_native.c and the renderer's code by serial, cut (keep_host.c,
// keep_replay.cpp). One process a case; HOS_NVN_PROG_KEEP=0, the old path, must fail on the program's own code.
#include "self_run.h"

#include <memory>
#include <vector>

int program_keep_case(const char* k);
static int run_case(const std::string& k) { return program_keep_case(k.c_str()); }

TEST_CASE("a released program keeps its code for the recordings that bind it, and only for them") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; const char* fails_on; };
    const std::vector<Case> cases = {
        {"reuse", {}, nullptr},
        {"reuse", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"drawn", {}, nullptr},
        {"drawn", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"copy", {}, nullptr},
        {"copy", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"inline", {}, nullptr},
        {"inline", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"race", {{"RX_VK_DUMP_STAGES", "@DUMP@"}}, nullptr},
        {"race", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"queue", {}, nullptr},
        {"queue", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"torn", {}, nullptr},
        {"torn", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"partial", {}, nullptr},
        {"partial", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"gone", {}, nullptr},
        {"gone", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"gone_zero", {}, nullptr},
        {"gone_zero", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"gone_during", {}, nullptr},
        {"gone_during", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"gone_remap", {}, nullptr},
        {"gone_remap", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"vmap", {}, nullptr},
        {"vmap", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"collide", {}, nullptr},
        {"collide", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"shared", {}, nullptr},
        {"shared", {{"HOS_NVN_PROG_KEEP", "0"}}, nullptr},
        {"compute", {}, nullptr},
        {"compute", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"cs_torn", {}, nullptr},
        {"cs_torn", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"cs_rewritten", {}, nullptr},
        {"cs_rewritten", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"cs_order", {}, nullptr},
        {"cs_order", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"cs_order_live", {}, nullptr},
        {"cs_order_live", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"evicted", {}, nullptr},
        {"evicted", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"dump", {{"RX_VK_DUMP_STAGES", "@DUMP@"}}, nullptr},
        {"unbound", {}, nullptr},
        {"unbound", {{"HOS_NVN_PROG_KEEP", "0"}}, nullptr},
        {"abandoned", {}, nullptr},
        {"abandoned", {{"HOS_NVN_PROG_KEEP", "0"}}, nullptr},
        {"rebound", {}, nullptr},
        {"rebound", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"rebegun", {}, nullptr},
        {"rebegun", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"midrec", {}, nullptr},
        {"midrec", {{"HOS_NVN_PROG_KEEP", "0"}}, "code"},
        {"moved", {}, nullptr},
        {"deferred", {}, nullptr},
        {"deferred", {{"HOS_NVN_PROG_KEEP", "0"}}, "count"},
        {"own", {}, nullptr},
        {"filter", {}, nullptr},
        {"filter_off", {{"HOS_NVN_PROG_KEEP", "0"}}, nullptr},
    };
    for (const Case& c : cases) {
        TempDir dumps;
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (const char* s : {"HOS_NVN_PROG_KEEP", "RX_VK_DUMP_STAGES"}) env.push_back(std::make_unique<ScopedEnv>(s, nullptr));
        for (const auto& [k, v] : c.env)
            env.push_back(std::make_unique<ScopedEnv>(k, std::string(v) == "@DUMP@" ? dumps.path.string().c_str() : v));
        const SelfRun r = run_self(c.name);
        CAPTURE(c.name);
        CAPTURE(c.env.size());
        INFO(r.out);
        if (!c.fails_on) CHECK(r.status == 0);
        else CHECK((r.status == 1 && r.out.find(std::string("FAIL: own ") + c.fails_on) != std::string::npos));
    }
}

LS_SELF_MAIN(run_case)
