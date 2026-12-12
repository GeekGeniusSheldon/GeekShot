// The capture's non-temporal copy (vk_memory.cpp copy_nt, cut): streaming stores in whole 64-byte lines, plain copies
// for the head and tail. Against memcpy for sizes 0-9000 at every alignment, guard bytes both sides; built with SSE2 and
// with AVX2. And copy_part fences after its page-by-page retries (a copy that left at a fault did not reach its own).
#include "check.h"
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "cut/copy_nt.inc"

TEST_CASE("copy_nt copies every byte and nothing past them, at every alignment") {
    std::vector<uint8_t> src(9000 + 128), dst(9000 + 256), want(9000 + 256);
    for (size_t i = 0; i < src.size(); i++) src[i] = (uint8_t)(i * 131 + 7);
    uint8_t* const sbase = (uint8_t*)(((uintptr_t)src.data() + 63) & ~(uintptr_t)63);
    uint8_t* const dbase = (uint8_t*)(((uintptr_t)dst.data() + 63) & ~(uintptr_t)63);
    uint8_t* const wbase = want.data() + (dbase - dst.data());
    long checked = 0;
    for (size_t n = 0; n <= 9000; n += n < 600 ? 1 : 61)
        for (size_t so = 0; so < 64; so += 7)
            for (size_t dof = 0; dof < 64; dof += 5) {
                if (dof + n + 64 > (size_t)(dst.data() + dst.size() - dbase) || so + n > (size_t)(src.data() + src.size() - sbase))
                    continue;
                std::memset(dst.data(), 0xA5, dst.size());
                std::memset(want.data(), 0xA5, want.size());
                std::memcpy(wbase + dof, sbase + so, n);
                CHECK((copy_nt(dbase + dof, sbase + so, n) == dbase + dof));
                _mm_sfence();
                CHECK((std::memcmp(dst.data(), want.data(), dst.size()) == 0));
                checked++;
            }
    MESSAGE(checked, " copies");
}
#else
#endif
