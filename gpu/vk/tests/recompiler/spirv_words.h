// A SPIR-V module's instructions, for the checks that look at what the back end (or a cut of it) emitted.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "check.h"

struct SpvInst {
    uint32_t op;
    std::vector<uint32_t> args;   // (the operands, without the opcode word)
};
inline std::vector<SpvInst> spv_instructions(const std::vector<uint32_t>& w) {
    std::vector<SpvInst> out;
    for (size_t i = 5; i < w.size();) {
        const uint32_t n = w[i] >> 16;
        REQUIRE(n > 0);
        REQUIRE(i + n <= w.size());
        out.push_back({w[i] & 0xFFFF, std::vector<uint32_t>(w.begin() + i + 1, w.begin() + i + n)});
        i += n;
    }
    return out;
}
inline size_t spv_count(const std::vector<SpvInst>& ops, uint32_t op) {
    size_t n = 0;
    for (const SpvInst& in : ops) n += in.op == op;
    return n;
}
inline std::vector<uint32_t> spv_read(const std::string& path) {
    const std::string bytes = read_file(path);
    std::vector<uint32_t> w(bytes.size() / 4);
    std::memcpy(w.data(), bytes.data(), w.size() * 4);
    return w;
}
// A module written to `path` and checked by spirv-val (Vulkan 1.3 unless env says otherwise)
inline bool spv_valid_words(const std::vector<uint32_t>& words, const std::string& path, const std::string& env = "vulkan1.3") {
    write_file(path, words.data(), words.size() * 4);
    if (env == "vulkan1.3") return spirv_valid(path);
    return run_command(std::string("\"") + LS_SPIRV_VAL + "\" --target-env " + env + " \"" + path + "\"") == 0;
}
