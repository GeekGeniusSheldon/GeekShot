// A sync check's cases, each a fresh process (the switches are read once): fixture_main gets the case's words as its
// arguments, and its stderr (the FAIL lines) is in the output read. End the check with LS_SELF_MAIN(run_case).
#pragma once
#include "self_run.h"
#include "source_text.h"
#include <sstream>
#include <unistd.h>
extern "C" int fixture_main(int argc, char** argv);

static int run_case(const char* name) {
    dup2(1, 2);
    std::istringstream in(name);
    std::vector<std::string> w{"fixture"};
    for (std::string s; in >> s;) w.push_back(s);
    std::vector<char*> argv;
    for (auto& s : w) argv.push_back(s.data());
    argv.push_back(nullptr);
    return fixture_main((int)w.size(), argv.data());
}

// With switch sw at value (nullptr: unset), case right passes and case wrong fails at a CHECK.
inline void both_ways(const char* sw, const char* value, const char* right, const char* wrong) {
    ScopedEnv e(sw, value);
    const SelfRun ok = run_self(right), bad = run_self(wrong);
    CHECK_MESSAGE(ok.status == 0, ok.out);
    CHECK((bad.status != 0 && src_has(bad.out, "FAIL:")));
}
