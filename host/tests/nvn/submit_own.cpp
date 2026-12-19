// A submission replays what was bound at its own submit, game-free: a recording submitted again while an earlier submission
// of it still waits for the replay, its arrays rewritten, held submits, another thread's submit or release between a resolve
// and its push, a program set again after its bind (host/nvn_native.c and vk_replay.cpp, cut: submit_own_host.c,
// submit_own_replay.cpp). One process a case; the old paths (HOS_NVN_DEFER_COPY=0, HOS_NVN_PROG_COPY=0) must fail.
#include "self_run.h"
#include "source_text.h"

#include <memory>
#include <vector>

int submit_own_case(const char* k);
static int run_case(const std::string& k) { return submit_own_case(k.c_str()); }

TEST_CASE("each submission replays its own binds") {
    struct Case { const char* name; std::vector<std::pair<const char*, const char*>> env; bool passes; const char *need, *never; };
    const std::vector<Case> cases = {
        {"resubmit", {}, true, "submitted again", nullptr},
        {"resubmit", {{"HOS_NVN_DEFER_COPY", "0"}}, false, "submitted again", nullptr},
        {"held", {{"HOS_NVN_HOLD", "1"}}, true, "submitted again", nullptr},
        {"held", {{"HOS_NVN_HOLD", "1"}, {"HOS_NVN_DEFER_COPY", "0"}}, false, "submitted again", nullptr},
        {"replayed", {}, true, nullptr, "submitted again"},
        {"replayed", {{"HOS_NVN_DEFER_COPY", "0"}}, true, nullptr, "submitted again"},
        {"same", {}, true, nullptr, "submitted again"},
        {"same", {{"HOS_NVN_DEFER_COPY", "0"}}, true, nullptr, "submitted again"},
        {"program", {}, true, nullptr, "bound after its release"},
        {"program", {{"HOS_NVN_PROG_COPY", "0"}}, false, "FAIL: own program", nullptr},
        {"program-same", {}, true, nullptr, nullptr},
        {"program-same", {{"HOS_NVN_PROG_COPY", "0"}}, true, nullptr, nullptr},
        {"program-released", {}, true, "bound after its release", nullptr},
        {"program-queue", {}, true, nullptr, "bound after its release"},
        {"settle", {}, true, "submitted again", nullptr},
        {"copied", {}, true, "submitted again", nullptr},
        {"first", {}, true, nullptr, "submitted again"},
        {"first", {{"HOS_NVN_DEFER_COPY", "0"}}, true, nullptr, "submitted again"},
        {"held-late", {{"HOS_NVN_HOLD", "1"}}, true, "submitted again", nullptr},
        {"held-release", {{"HOS_NVN_HOLD", "1"}}, true, nullptr, nullptr},
        {"held-settle", {{"HOS_NVN_HOLD", "1"}}, true, nullptr, "submitted again"},
        {"held-behind", {{"HOS_NVN_HOLD", "1"}}, true, nullptr, "submitted again"},
        {"concurrent", {}, true, "submitted again", nullptr},
        {"concurrent", {{"HOS_NVN_DEFER_COPY", "0"}}, false, "submitted again", nullptr},
        {"concurrent-same", {}, true, "submitted again", nullptr},
        {"concurrent-write", {}, true, nullptr, nullptr},
        {"release-held", {{"HOS_NVN_HOLD", "1"}}, true, nullptr, nullptr},
        {"release-submitting", {}, true, nullptr, nullptr},
        {"release-pushed", {}, true, nullptr, nullptr},
        {"release-resolving", {}, true, nullptr, nullptr},
        {"release-called", {}, true, nullptr, nullptr},
        {"release-inplace", {{"HOS_NVN_DEFER_COPY", "0"}}, true, "submitted again", nullptr},
        {"reader-slots", {}, true, nullptr, nullptr},
        {"twice", {}, true, nullptr, nullptr},
        {"unheld", {{"HOS_NVN_DEFER_COPY", "0"}}, true, "submitted again", nullptr},
        {"unheld-twice", {{"HOS_NVN_DEFER_COPY", "0"}}, true, "submitted again", nullptr},
        {"held-inplace", {{"HOS_NVN_HOLD", "1"}, {"HOS_NVN_DEFER_COPY", "0"}}, true, "submitted again", nullptr},
        {"held-inplace-token", {{"HOS_NVN_HOLD", "1"}, {"HOS_NVN_DEFER_COPY", "0"}}, true, "submitted again", nullptr},
        {"inline", {}, true, nullptr, nullptr},
        {"inline", {{"HOS_NVN_PROG_COPY", "0"}}, true, nullptr, nullptr},
        {"draws", {}, true, nullptr, nullptr},
        {"handover", {}, true, "handed over", nullptr},
        {"handover", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
        {"handover-grow", {}, true, "handed over", nullptr},
        {"handover-grow", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
        {"handover-progs", {}, true, "handed over", nullptr},
        {"handover-progs", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
        {"handover-quarter", {}, true, "handed over", nullptr},
        {"handover-quarter", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
        {"handover-small", {}, true, "copied", nullptr},
        {"handover-tail", {}, true, "copied", "handed over"},
        {"handover-tail", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
        {"handover-node-fallback", {}, true, "handed over", nullptr},
        {"handover-node-fallback", {{"HOS_NVN_REC_HANDOVER", "0"}}, true, "copied", "handed over"},
    };
    for (const Case& c : cases) {
        std::vector<std::unique_ptr<ScopedEnv>> env;
        for (const char* s : {"HOS_NVN_DEFER_COPY", "HOS_NVN_HOLD", "HOS_NVN_PROG_COPY", "HOS_NVN_PROG_KEEP",
                              "HOS_NVN_REC_HANDOVER"})
            env.push_back(std::make_unique<ScopedEnv>(s, nullptr));
        for (const auto& [k, v] : c.env) env.push_back(std::make_unique<ScopedEnv>(k, v));
        const SelfRun r = run_self(c.name);
        CAPTURE(c.name);
        CAPTURE(c.env.size());
        INFO(r.out);
        if (c.passes) CHECK(r.status == 0);
        else CHECK((r.status == 1 && r.out.find("FAIL: own") != std::string::npos));   // (the old path: a submission's own binds)
        if (c.need) CHECK(r.out.find(c.need) != std::string::npos);
        if (c.never) CHECK(r.out.find(c.never) == std::string::npos);
    }
}

// (a present lets the programs go that binds named after their release: do_present calls release_rebound under replay_mu)
TEST_CASE("do_present calls release_rebound under the replay's lock") {
    const std::string present = src_block(read_repo_file("gpu/vk/vk_replay.cpp"),
                                          "void do_present(const nvn_tex* t, const int crop[4], uint64_t native_generation = 0) {");
    const size_t lock = src_at(present, "{\n");
    size_t at = present.find("std::lock_guard lk(replay_mu);", lock);
    for (const char* n : {"bench_frame(presents, t);", "SlowWatch slow(\"present\");", "frame_submits.clear();", "release_rebound();"}) {
        const size_t next = present.find(n, at);
        CHECK_MESSAGE((at != std::string::npos && next != std::string::npos && present.find('}', at) > next), n);
        at = next;
    }
}

LS_SELF_MAIN(run_case)
