// (longshot, Widen8: widen8.h) One thread's work, shared with the CPU test (tests/widen8_test.cpp compiles it as C++): indices 2t and
// 2t + 1 of the pc.n from byte pc.src_byte of src_words, widened zero-extended (NVN's 0xFF with restart off) into word t of dst_words,
// the first in the low half (an odd count's last word: its high half 0, never read); the 0xFF met added to census word 0 (log-only).
// C and GLSL alike
uint widen8_index(uint k) {
    uint a = pc.src_byte + k;
    return (src_words[a >> 2u] >> ((a & 3u) * 8u)) & 0xFFu;
}
void widen8_pair(uint t) {
    uint k = t * 2u;
    if (k >= pc.n) return;
    uint lo = widen8_index(k);
    uint hi = k + 1u < pc.n ? widen8_index(k + 1u) : 0u;
    uint ff = (lo == 0xFFu ? 1u : 0u) + (hi == 0xFFu ? 1u : 0u);
    if (ff != 0u) atomicAdd(census_words[0u], ff);
    dst_words[t] = lo | (hi << 16u);
}
