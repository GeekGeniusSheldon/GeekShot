// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, CompileGaps, reports/2026-11-14-compile-gaps.md) BoundScopeNesting (gpu/vk/eden/shader_recompiler/backend/spirv/
// msl_scope.h) on modules tests/test_msl_scope.py writes, and the modules run on the CPU (tests/spirv_run.h):
//   msl_scope_ir bound <in.spv> <out.spv> [levels]   the module with the bound applied (written as it is when it needs none);
//                                                     prints BOUND in=<levels> out=<levels> moved=<n> bounded=<0|1>
//   msl_scope_ir run <module.spv> <out.bin> <lanes>  the entry point once for each of lanes invocations (LocalInvocationId.x =
//                                                     lane, one workgroup), storage binding 0 holding lanes words, 0xDEADBEEF
//                                                     first; writes the words after, prints RUN steps=<n>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "shader_recompiler/backend/spirv/msl_scope.h"
#include "spirv_run.h"

namespace {

std::vector<u32> Read(const char* path) {
    FILE* f{std::fopen(path, "rb")};
    if (!f) throw std::runtime_error(std::string("cannot read ") + path);
    std::vector<u32> words;
    u32 w{};
    while (std::fread(&w, 4, 1, f) == 1) words.push_back(w);
    std::fclose(f);
    return words;
}

void Write(const char* path, const std::vector<u32>& words) {
    FILE* f{std::fopen(path, "wb")};
    if (!f || std::fwrite(words.data(), 4, words.size(), f) != words.size()) throw std::runtime_error(std::string("cannot write ") + path);
    std::fclose(f);
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 4 && !std::strcmp(argv[1], "bound")) {
            std::vector<u32> code{Read(argv[2])};
            const u32 levels{argc > 4 ? static_cast<u32>(std::strtoul(argv[4], nullptr, 10))
                                      : Shader::Backend::SPIRV::MSL_SCOPE_LEVELS};
            const u32 before{Shader::Backend::SPIRV::ScopeNesting(code)};
            const u32 moved{Shader::Backend::SPIRV::BoundScopeNesting(code, levels)};
            const auto& last{Shader::Backend::SPIRV::scope_bound};
            Write(argv[3], code);
            std::printf("BOUND in=%u out=%u moved=%u bounded=%d (deepest=%u deepest_after=%u)\n", before,
                        Shader::Backend::SPIRV::ScopeNesting(code), moved, last.bounded ? 1 : 0, last.deepest,
                        last.deepest_after);
            return 0;
        }
        if (argc == 5 && !std::strcmp(argv[1], "run")) {
            const u32 lanes{static_cast<u32>(std::strtoul(argv[4], nullptr, 10))};
            spirv_run::Machine m{Read(argv[2])};
            m.storage[0] = std::vector<u32>(lanes, 0xDEADBEEFu);
            for (u32 lane = 0; lane < lanes; ++lane) m.RunEntry({0, 0, 0}, {lane, 0, 0});
            Write(argv[3], m.storage[0]);
            std::printf("RUN steps=%zu\n", m.steps);
            return 0;
        }
        std::fprintf(stderr, "usage: msl_scope_ir bound <in.spv> <out.spv> [levels] | run <module.spv> <out.bin> <lanes>\n");
        return 2;
    } catch (const std::exception& e) {
        std::printf("FAIL %s\n", e.what());
        return 1;
    }
}
