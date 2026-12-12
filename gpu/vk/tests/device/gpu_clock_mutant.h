// gpu_clock's negative controls that name the check meant to catch them (cuts.toml: GPU_CLOCK_MUTANT_CATCH, which the
// mutant's cut defines, and its `output`): where that check fails, the run prints GPU_CLOCK_MUTANT_CAUGHT and the catch,
// and ends with status 1. tests/test.py takes the mutant as caught only with that line and a normal nonzero exit: a
// crash, an exit without the line or another check's failure is no catch (review F9).
#pragma once
#ifdef GPU_CLOCK_MUTANT_CATCH
#include <cstdio>
#include <cstdlib>

namespace gpu_clock_mutant {

// (the check meant to catch the mutant failed: the line its `output` asks for, and the run ends there)
[[noreturn]] inline void caught() {
    std::printf("GPU_CLOCK_MUTANT_CAUGHT: %s\n", GPU_CLOCK_MUTANT_CATCH);
    std::fflush(nullptr);
    std::_Exit(1);
}

}   // namespace gpu_clock_mutant
#endif
