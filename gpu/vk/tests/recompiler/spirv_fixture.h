// A recompiler SPIR-V fixture as a check: its fixture_main(argc, argv) writes modules into the folder it is given
// (after an optional flag), and fails by exiting; then every module must pass spirv-val (layout: extra spirv-val flags).
#pragma once
#include <filesystem>
#include "check.h"

inline void run_spirv_fixture(int (*fixture)(int, char**), const char* flag, const std::string& layout) {
    TempDir dir;
    std::string out = dir.path.string();
    std::vector<char*> argv{const_cast<char*>("fixture")};
    if (flag) argv.push_back(const_cast<char*>(flag));
    argv.push_back(out.data());
    argv.push_back(nullptr);
    REQUIRE(fixture(int(argv.size()) - 1, argv.data()) == 0);
    int modules = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir.path)) {
        if (e.path().extension() != ".spv") continue;
        modules++;
        CAPTURE(e.path().string());
        CHECK(spirv_valid(e.path().string(), layout));
    }
    CHECK(modules > 0);
}
