// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) MoltenVK: Metal's compiler refuses source nesting more than 256 brackets of one kind ("bracket nesting level exceeded
// maximum of 256", clang's -fbracket-depth, which MoltenVK gives no way to raise), braces among them, and SPIRV-Cross, which writes
// MoltenVK's Metal source, prints each selection and loop construct of a function as a scope of its own: a `{` on its own line, 4
// spaces deeper than the statement before. A program whose control flow nests 256 constructs deep in one function was refused
// with its 257th brace at column 1025 of its line, past 1024 spaces (reports/2026-11-14-compile-gaps.md). BoundScopeNesting
// rewrites a finished module so that no function nests deeper than a number of construct levels: where one would, a construct is
// moved into a function of its own, which SPIRV-Cross prints with its own scopes from the first. Profile::bound_scope_nesting
// (MoltenVK only) runs it last in EmitSPIRV; off, nothing reads it
#pragma once

#include <span>
#include <vector>

#include "common/common_types.h"

namespace Shader::Backend::SPIRV {

/// The deepest a function may nest, in the model's levels (a selection 1, a switch 2, a loop 2, a conditional break or continue
/// 1: SPIRV-Cross prints a switch's cases and some loops with a scope more, and the rest after a break in an `else`), half of
/// Metal's 256 braces, which leaves the function's own brace and the scope of a break's own `if` to spare
inline constexpr u32 MSL_SCOPE_LEVELS = 128;
/// The bound for a SPIRV-Cross other than the one modeled (6c09849f, MoltenVK 1.4.2), which may print more scopes a construct:
/// a quarter of Metal's 256, so up to four braces a level stay within it
inline constexpr u32 MSL_SCOPE_LEVELS_CONSERVATIVE = 64;

/// What BoundScopeNesting did on this thread since it was last cleared (vk_shader.cpp clears it before a translation and logs it
/// after one that moved a construct): the deepest function before and after, constructs moved, and whether every module came out
/// within the bound
struct ScopeBound {
    u32 deepest{};         // (the deepest function before, in levels)
    u32 deepest_after{};   // (and after)
    u32 moved{};           // (constructs moved into functions of their own)
    bool bounded{true};    // (false: a function is still deeper than the levels: no construct around it could be moved)
};
inline thread_local ScopeBound scope_bound{};

/// Moves constructs into functions of their own until no function of code nests deeper than levels (the model in msl_scope.cpp);
/// returns how many were moved. A module that needs none is left as it is. The moved code computes what it did: its values come
/// in as parameters, the values it makes for the rest of the function go out through Function variables, and a code it returns
/// says which way it left (its merge, a break or continue of the loop around it, or a return)
u32 BoundScopeNesting(std::vector<u32>& code, u32 levels = MSL_SCOPE_LEVELS);

/// The model's deepest function of code, in levels, for the tests
u32 ScopeNesting(std::span<const u32> code);

} // namespace Shader::Backend::SPIRV
