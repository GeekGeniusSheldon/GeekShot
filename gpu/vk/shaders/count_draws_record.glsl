// (longshot, CountDraws: count_draws.h) One record of a count draw on a device without drawIndirectCount: record i of the chunk,
// the draw's record pc.first + i, is the game's own when it lies under the count the GPU reads now, and all zero (instanceCount 0:
// nothing drawn) at or past it. A record past the count is never read. The clamp to maxDrawCount is the dispatch's: only records
// [0, maxDrawCount) are given to it, and only those are drawn. (MeshCountDraws) pc.copy_words words are copied, then pc.ones words
// of 1 written: a mesh count draw's {count, 1, 1}, and {0, 0, 0} at or past the count. Written in the C both languages share:
// count_draws.comp includes it, and so does tests/count_draws_test.cpp, which runs it on the CPU over every count. Bindings:
// src_words (the game's records), count_words (its count), dst_words (the arena's); pc: Push.
void count_draws_record(uint i) {
    if (i >= pc.n) return;
    uint r = pc.first + i;
    uint drawn = count_words[pc.count_word];
    uint from = pc.src_word + i * pc.stride_words;
    uint to = pc.dst_word + i * (pc.copy_words + pc.ones);
    for (uint w = 0u; w < pc.copy_words; w++) {
        if (r < drawn) dst_words[to + w] = src_words[from + w];
        else dst_words[to + w] = 0u;
    }
    for (uint w = 0u; w < pc.ones; w++) {
        if (r < drawn) dst_words[to + pc.copy_words + w] = 1u;
        else dst_words[to + pc.copy_words + w] = 0u;
    }
}
