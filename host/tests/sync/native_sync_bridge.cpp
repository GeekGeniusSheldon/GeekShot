// HOS_NATIVE_SYNC_FAST's bridge, run for real: host/nn_os_sync.c itself (with host/nn_os_sync_native.h and
// host/nn_os_sync_native_hle.h) compiled whole around a stand-in host (native_sync_bridge.c) and linked with
// game/crates/hos-sync's library, built as the game's Rust is (tests.cmake). Every step goes through the entry points the
// game calls (imp_<nn::os function>) and the host's own (hos_event_signal). No game, no window. Each case is a fresh
// process (the switch is read once, into a static), run without the shell's HOS_ variables.
//
// - WaitAny over an event holder and a semaphore holder, the events and the semaphore native: a thread asleep in WaitAny
//   (its sleep given no end of its own, so only a notification wakes it) is woken once by SignalEvent, by
//   hos_event_signal and by ReleaseSemaphore, and by no signal of an unwatched event; the auto-clear event's signal is
//   consumed by the WaitAny it ended; the semaphore's count is left for an acquire; a manual event stays ready until it
//   is cleared; a TimedWaitAny of the longest time there is sleeps (its end is not a sum that wrapped to the past). The
//   same steps with HOS_NATIVE_SYNC_FAST=0: one loop, both ways.
// - a mutex's number in its guest MutexType (HOS_MUTEX_GUEST_ID unset, =1 and =0): written at the first lock with its
//   page marked, not again while it names the mutex, never with =0; and a lock that writes it and then waits for the
//   mutex's owner has marked the page while it still waits.
// - an address is one object's on both sides, as in main's one table (queues, multi-waits and events reusing an
//   address, their buffers and links freed, a Finalize ending what was made at its address since), both ways.
// - a native mutex's 10 s line names its owner only when it is a live thread.
// - the switch itself: a diagnostic that is set and off leaves the native objects on; each one that is on, and
//   HOS_NATIVE_SYNC_FAST=0, keeps nn_os_sync.c's own; every run's log says which, once though two events are made.
// - a build with no native objects in it (native_sync_bridge_none: nn_os_sync_native.h's own condition turned off) runs
//   on nn_os_sync.c's objects whatever the switch says, and its log says so once ("sync: native objects off (built with").
// The cuts' mutants (cuts.toml nsb_*) are the changes each of which must make it fail.
#include "self_run.h"

#include <io.h>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

extern "C" int fixture_main(int argc, char** argv);
extern char** _environ;

static int run_case(const char* name) {   // ("switch", "startup_reuse <0|1>", "run <0|1>")
    _dup2(1, 2);
    std::istringstream in(name);
    std::vector<std::string> words;
    for (std::string w; in >> w;) words.push_back(w);
    std::vector<char*> argv;
    static char self[] = "fixture";
    argv.push_back(self);
    for (auto& w : words) argv.push_back(w.data());
    argv.push_back(nullptr);
    return fixture_main((int)words.size() + 1, argv.data());
}

namespace {
using Env = std::map<std::string, std::string>;

struct NoHosEnv {   // (the shell's HOS_ switches taken away for the check, put back after)
    std::vector<std::pair<std::string, std::string>> saved;
    NoHosEnv() {
        for (char** e = _environ; e && *e; e++) {
            const std::string kv = *e;
            const size_t eq = kv.find('=');
            if (eq != std::string::npos && eq > 0 && _strnicmp(kv.c_str(), "HOS_", 4) == 0) saved.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
        }
        for (auto& [k, v] : saved) _putenv_s(k.c_str(), "");
    }
    ~NoHosEnv() {
        for (auto& [k, v] : saved) _putenv_s(k.c_str(), v.c_str());
    }
};

SelfRun run_with(const Env& env, const std::string& name) {
    std::vector<std::unique_ptr<ScopedEnv>> set;
    for (auto& [k, v] : env) set.push_back(std::make_unique<ScopedEnv>(k.c_str(), v.c_str()));
    return run_self(name);
}

std::string what(const Env& env) {
    std::string s = "{";
    for (auto& [k, v] : env) s += (s.size() > 1 ? ", " : "") + k + "=" + v;
    return s + "}";
}

std::vector<std::string> lines(const std::string& out) {
    std::vector<std::string> l;
    std::istringstream in(out);
    for (std::string x; std::getline(in, x);) {
        if (!x.empty() && x.back() == '\r') x.pop_back();
        l.push_back(x);
    }
    return l;
}

bool has_line(const std::string& out, const std::string& line) {
    for (auto& l : lines(out)) if (l == line) return true;
    return false;
}

int starting(const std::string& out, const std::string& head) {
    int n = 0;
    for (auto& l : lines(out)) n += l.rfind(head, 0) == 0;
    return n;
}
}  // namespace

#ifndef NSB_NOT_BUILT
TEST_CASE("the native bridge through nn_os_sync.c's entry points, both ways") {
    NoHosEnv clean;
    // (the environment, the way the run must go: 1 the native objects) The switch alone. A diagnostic set and off does
    // not take it away; one that is on does
    const std::pair<Env, int> switches[] = {
        {{{"HOS_NATIVE_SYNC_FAST", "1"}}, 1}, {{{"HOS_NATIVE_SYNC_FAST", "off"}}, 0},
        {{{"HOS_WAKE_LAT", "0"}}, 1}, {{{"HOS_WAIT_LOG", "off"}}, 1}, {{{"HOS_LONG_WAITS", "false"}}, 1},
        {{{"HOS_WAKE_LAT", "no"}, {"HOS_WAIT_LOG", "0"}, {"HOS_LONG_WAITS", "OFF"}}, 1},
        {{{"HOS_MUTEX_WATCH", "0"}}, 1}, {{{"HOS_MUTEX_TRACE", "0"}}, 1}, {{{"HOS_MUTEX_TRACE", "-1"}}, 1},
        {{{"HOS_MUTEX_TRACE", "5x"}}, 1}, {{{"HOS_PROFILE_GATE", "Main"}}, 1},
        {{{"HOS_WAKE_LAT", "1"}}, 0}, {{{"HOS_WAIT_LOG", "1"}}, 0}, {{{"HOS_LONG_WAITS", "on"}}, 0},
        {{{"HOS_MUTEX_WATCH", "106a387d58"}}, 0}, {{{"HOS_MUTEX_TRACE", "5"}}, 0}, {{{"HOS_WAIT_WHO", "Main"}}, 0},
        {{{"HOS_PROFILE_GATE", "Main:7100001234"}}, 0}};
    for (const auto& [env, native] : switches) {
        CAPTURE(what(env));
        const SelfRun r = run_with(env, "switch");
        CHECK_MESSAGE(r.status == 0, r.out);
        CHECK_MESSAGE(has_line(r.out, "native " + std::to_string(native)), r.out);
        const std::string said = std::string("log: sync: native objects ") + (native ? "on" : "off") +
                                 " (HOS_NATIVE_SYNC_FAST=" + std::to_string(native);
        CHECK_MESSAGE(starting(r.out, said) == 1, "the log says once which side's objects the run is on: ", r.out);
    }
    for (const auto& [env, native] : {std::pair<Env, int>{{}, 1}, {{{"HOS_NATIVE_SYNC_FAST", "0"}}, 0}}) {
        CAPTURE(what(env));
        const SelfRun r = run_with(env, "startup_reuse " + std::to_string(native));
        CHECK_MESSAGE(r.status == 0, r.out);
        CHECK_MESSAGE(r.out.find("PASS: startup_reuse") != std::string::npos, r.out);
    }
    // (the scenarios, whole)
    const std::pair<Env, int> runs[] = {{{}, 1}, {{{"HOS_NATIVE_SYNC_FAST", "0"}}, 0}, {{{"HOS_MUTEX_GUEST_ID", "1"}}, 1},
                                        {{{"HOS_MUTEX_GUEST_ID", "0"}}, 1}};
    for (const auto& [env, native] : runs) {
        CAPTURE(what(env));
        const SelfRun r = run_with(env, "run " + std::to_string(native));
        CHECK_MESSAGE(r.status == 0, r.out);
        CHECK_MESSAGE(r.out.find("PASS") != std::string::npos, r.out);
    }
}
#else
TEST_CASE("a build with no native objects runs on nn_os_sync.c's own, and its log says so once") {
    NoHosEnv clean;
    for (const Env& env : {Env{}, Env{{"HOS_NATIVE_SYNC_FAST", "1"}}}) {
        CAPTURE(what(env));
        const SelfRun r = run_with(env, "switch");
        CHECK_MESSAGE(r.status == 0, r.out);
        CHECK_MESSAGE(has_line(r.out, "native 0"), r.out);
        CHECK_MESSAGE(starting(r.out, "log: sync: native objects ") == 1, r.out);
        CHECK_MESSAGE(starting(r.out, "log: sync: native objects off (built with ") == 1, r.out);
    }
}
#endif
LS_SELF_MAIN(run_case)
