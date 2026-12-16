// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) MoltenVK: Metal's compiler refuses source nesting more than 256 brackets ("bracket nesting level exceeded maximum of
// 256", clang's -fbracket-depth, which MoltenVK gives no way to raise), and SPIRV-Cross, which writes MoltenVK's Metal source,
// prints a value used once inside the expression of its user. A long chain of such values is one deeply bracketed expression
// (reports/2026-11-14-msl-depth.md). BoundForwardedDepth rewrites a finished module so that no expression SPIRV-Cross may
// forward nests deeper than a number of instructions: where one would, its value is stored to a Function variable of its own and
// loaded back, which SPIRV-Cross prints as a statement of its own. Profile::bound_forwarded_depth (MoltenVK only) runs it
#pragma once

#include <span>
#include <vector>

#include "common/common_types.h"

namespace Shader::Backend::SPIRV {

/// The deepest an expression may nest, in instructions. SPIRV-Cross 6c09849f wraps an operand in at most 4 brackets (a cast, the
/// function, a cast of the operand and an enclosing pair: emit_unary_func_op_cast, emit_trinary_func_op_bitextract), so 32 levels
/// stay within 128 of Metal's 256, half, which leaves the statement's own brackets and any wrapping not counted to spare
inline constexpr u32 MSL_NESTING_LEVELS = 32;

/// Stores and loads back, through a Function variable each, the values whose expressions would otherwise nest deeper than levels
/// instructions in SPIRV-Cross's output (the model in msl_depth.cpp); returns how many. A module that needs none is left as it is
/// With conservative, no value is taken for a temporary SPIRV-Cross declares (each use counts as forwarded): for a SPIRV-Cross
/// other than the one modeled, whose choice of temporaries the model cannot know
u32 BoundForwardedDepth(std::vector<u32>& code, u32 levels = MSL_NESTING_LEVELS, bool conservative = false);

/// The model's deepest expression in code, in instructions (1 + the deepest operand of an instruction, a value SPIRV-Cross prints
/// by its name counting 0), for the tests
u32 ForwardedDepth(std::span<const u32> code);

} // namespace Shader::Backend::SPIRV
