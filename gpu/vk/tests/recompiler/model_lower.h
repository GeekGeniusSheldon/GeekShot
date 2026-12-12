// The Ampere -> Maxwell lowering's checks share these: a native instruction from its four words, EXIT, and LowerToMaxwell
// over one instruction (with EXIT after it) or a whole program.
#pragma once
#include <cstdint>
#include <vector>
#include "shader_recompiler/frontend/ampere/lower_to_maxwell.h"

using Shader::Ampere::Instruction;
inline Instruction insn(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    Instruction i{};
    i.words[0] = a; i.words[1] = b; i.words[2] = c; i.words[3] = d;
    return i;
}
inline const Instruction exit_insn = insn(0x0000794d, 0, 0x03800000, 0x000fea00);   // EXIT
inline Shader::Ampere::LoweredProgram lower(Instruction i) {
    return Shader::Ampere::LowerToMaxwell(std::vector<Instruction>{i, exit_insn});
}
inline Shader::Ampere::LoweredProgram lower_all(std::vector<Instruction> code) { return Shader::Ampere::LowerToMaxwell(code); }
// the program with EXIT appended
inline Shader::Ampere::LoweredProgram lower_list(std::vector<Instruction> code) {
    code.push_back(exit_insn);
    return Shader::Ampere::LowerToMaxwell(code);
}
