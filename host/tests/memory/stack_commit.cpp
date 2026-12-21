// Runs stack_commit.c's cases each in its own process: a refused stack page waits for commit and the thread goes on;
// commit that never comes, or a stack that really ran out, still ends as a stack overflow (0xc00000fd).
#include "self_run.h"
#include <vector>
extern "C" int stack_commit_case(int argc, char** argv);

static int run_case(const char* name) {
    std::string s = name;
    std::vector<std::string> words{"x"};
    for (size_t at = 0; at != std::string::npos;) {
        const size_t sp = s.find(' ', at);
        words.push_back(s.substr(at, sp == std::string::npos ? sp : sp - at));
        at = sp == std::string::npos ? sp : sp + 1;
    }
    std::vector<char*> argv;
    for (auto& w : words) argv.push_back(w.data());
    return stack_commit_case((int)argv.size(), argv.data());
}

TEST_CASE("a stack page refused at the commit limit") {
    const unsigned overflow = 0xC00000FDu;
    struct { const char* args; unsigned code; bool oom; } cases[] = {
        {"recovers", 0, false}, {"recovers small", 0, false}, {"never", overflow, true}, {"never small", overflow, true},
        {"ran-out", overflow, false}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        const auto c = cases[i];
        const SelfRun r = run_self(c.args);
        CAPTURE(std::string(c.args));
        CAPTURE(r.out);
        // (the whole check skips, and only before anything was judged: a later case without a Job object fails)
        if (r.status == 4 && i == 0) { std::printf("\nSKIP: stack setup failed\n%s", r.out.c_str()); return; }
        CHECK((unsigned)r.status == c.code);
        if (c.code == 0) CHECK(r.out.find("returned 0") != std::string::npos);
        if (c.oom) CHECK(r.out.find("mem: Windows is out of memory (RAM and page file)") != std::string::npos);
    }
}

LS_SELF_MAIN(run_case)
