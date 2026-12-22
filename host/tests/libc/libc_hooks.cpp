// The host's libc entry hooks (host/nn_libc.c ENTRY_HOOK_SYMs, which the lift calls at the SDK's own functions): the
// ones defined with their size gates, LIBC_PIECE below Windows' non-temporal size, and libc_hooks.c run with and
// without HOS_GUEST_LIBC=1, each in a fresh process (it logs its choice once).
#include "self_run.h"
#include <filesystem>
#include <map>
#include <regex>

extern "C" int libc_main(int guest);
static int run_case(const char* name) { return libc_main(std::string(name) == "guest"); }
LS_SELF_MAIN(run_case)

TEST_CASE("the hooks the host defines, with their size gates") {
    std::map<std::string, int> got;
    static const std::regex hook(R"(^ENTRY_HOOK_SYM(?:\((\w+)\)|_FROM\((\w+),\s*(\d+)\)))", std::regex::multiline);
    for (const char* dir : {"host", "game"})
        for (const auto& e : std::filesystem::directory_iterator(repo_path(dir))) {
            if (e.path().extension() != ".c") continue;
            const std::string text = read_file(e.path().string());
            for (std::sregex_iterator m(text.begin(), text.end(), hook), end; m != end; ++m)
                got[(*m)[1].matched ? (*m)[1].str() : (*m)[2].str()] = (*m)[3].matched ? std::stoi((*m)[3]) : 0;
        }
    // (every ENTRY_HOOK_SYM of host/ and game/, not the libc ones alone: nn::crypto's is host/tests/net's)
    CHECK(got == std::map<std::string, int>{{"memcpy", 0}, {"memmove", 0}, {"memset", 8}, {"memcmp", 16}, {"strlen", 0}, {"strcmp", 0},
                                            {"_ZN2nn6crypto36GenerateCryptographicallyRandomBytesEPvm", 0}});
}

TEST_CASE("a copy goes in pieces below Windows' non-temporal size (about 1.75 MB)") {
    std::smatch m;
    const std::string src = read_repo_file("host/nn_libc.c");
    REQUIRE(std::regex_search(src, m, std::regex(R"(#define LIBC_PIECE \((\d+)u << (\d+)\))")));
    CHECK((std::stoll(m[1]) << std::stoi(m[2])) <= (1 << 20));
}

TEST_CASE("the hooks against the SDK's functions, and HOS_GUEST_LIBC=1") {
    for (const char* mode : {"host", "guest"}) {
        CAPTURE(mode);
        ScopedEnv guest("HOS_GUEST_LIBC", std::string(mode) == "guest" ? "1" : nullptr);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}
