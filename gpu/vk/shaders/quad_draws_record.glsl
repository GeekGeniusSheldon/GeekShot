// (longshot, IndirectQuads: quad_draws.h) An indirect quad draw's records, and an indexed one's triangles, made on the GPU. Written in
// the C both languages share: quad_draws.comp includes it, and so does tests/quad_draws_test.cpp, which runs it on the CPU.
// Bindings: src_words (the game's records; for mode 3 the index buffer's window), count_words (its count), dst_words (the arena's
// records; for mode 3 the output index buffer's window), state_words (this draw's spans and dispatch arguments, in the arena),
// census_words (the device's counts of what no record could draw); pc: quad_draws::Push. Every record past the count the GPU reads now
// is written all zero (instanceCount 0: nothing drawn) and never read, as in the count draw (count_draws_record.glsl); without a count
// every record is read. Records past maxDrawCount are never given to a dispatch.

uint quad_drawn() { return pc.has_count != 0u ? count_words[pc.count_word] : 0xFFFFFFFFu; }
uint quad_corner(uint k) { return (pc.corners >> (2u * k)) & 3u; }

void quad_write_record(uint to, uint w0, uint w1, uint w2, uint w3, uint w4) {
    dst_words[to] = w0;
    dst_words[to + 1u] = w1;
    dst_words[to + 2u] = w2;
    dst_words[to + 3u] = w3;
    dst_words[to + 4u] = w4;
}

// Mode 0: a non-indexed record {vertexCount, instanceCount, firstVertex, firstInstance} becomes the indexed one
// {6 floor(vertexCount / 4), instanceCount, 0, firstVertex, firstInstance} over the device's pattern, whose quad q is
// 4q + corner(k): vertex index = pattern + vertexOffset = firstVertex + 4q + corner(k), the direct draw's. A record whose quads the
// pattern does not hold draws nothing and is counted, with the most quads such a record asked for (the pattern grows to it)
void quad_plain_record(uint i) {
    if (i >= pc.n) return;
    uint r = pc.first + i;
    uint to = pc.dst_word + 5u * i;
    uint w0 = 0u, w1 = 0u, w3 = 0u, w4 = 0u;
    if (r < quad_drawn()) {
        uint from = pc.src_word + i * pc.stride_words;
        uint quads = src_words[from] / 4u;
        uint inst = src_words[from + 1u];
        if (quads > pc.pattern_quads) {
            if (inst != 0u) {
                atomicAdd(census_words[0], 1u);
                atomicMax(census_words[1], quads);
            }
        } else {
            w0 = 6u * quads;
            w1 = inst;
            w3 = src_words[from + 2u];
            w4 = src_words[from + 3u];
        }
    }
    quad_write_record(to, w0, w1, 0u, w3, w4);
}

// The whole quads of an indexed record (n indices from position f) whose four positions lie inside the index extent
uint quad_indexed_quads(uint n, uint f) {
    uint room = f < pc.positions ? (pc.positions - f) / 4u : 0u;
    return min(n / 4u, room);
}

// Mode 1: an indexed record's quads noted in its phase's span (f mod 4: which positions start its quads). The state's words: the
// phases used (a mask), then each phase's first quad, then the end of its last ([pos 4q + phase, + 4) is quad q of that phase)
void quad_indexed_span(uint i) {
    if (i >= pc.n) return;
    uint r = pc.first + i;
    if (r >= quad_drawn()) return;
    uint from = pc.src_word + i * pc.stride_words;
    uint n = src_words[from];
    uint inst = src_words[from + 1u];
    uint f = src_words[from + 2u];
    if (inst == 0u) return;
    uint quads = quad_indexed_quads(n, f);
    if (quads < n / 4u) {   // (quads past the extent: not drawn, counted)
        atomicAdd(census_words[2], 1u);
        atomicAdd(census_words[3], n / 4u - quads);
    }
    if (quads == 0u) return;
    uint phase = f & 3u;
    atomicOr(state_words[pc.state_word], 1u << phase);
    atomicMin(state_words[pc.state_word + 1u + phase], f >> 2u);
    atomicMax(state_words[pc.state_word + 5u + phase], (f >> 2u) + quads);
}

// The phase slot s holds: the s-th phase the records use, in phase order (4: none)
uint quad_phase_of(uint mask, uint s) {
    uint left = s;
    for (uint phase = 0u; phase < 4u; phase++) {
        if ((mask & (1u << phase)) == 0u) continue;
        if (left == 0u) return phase;
        left--;
    }
    return 4u;
}

// The quads of phase `phase`'s span in piece j: [lo, hi) from the state, cut to the piece's quads
uint quad_piece_lo(uint phase, uint j) { return max(state_words[pc.state_word + 1u + phase], j * pc.piece_quads); }
uint quad_piece_hi(uint phase, uint j) { return min(state_words[pc.state_word + 5u + phase], j * pc.piece_quads + pc.piece_quads); }

// Mode 2 (record 0 of the draw only): each slot's and piece's expansion dispatch, {x, y, 1} workgroups of 64 for the quads it holds
void quad_args(uint mask) {
    for (uint s = 0u; s < pc.slots; s++) {
        uint phase = quad_phase_of(mask, s);
        for (uint j = 0u; j < pc.pieces; j++) {
            uint quads = 0u;
            if (phase < 4u) {
                uint lo = quad_piece_lo(phase, j), hi = quad_piece_hi(phase, j);
                quads = hi > lo ? hi - lo : 0u;
            }
            uint groups = (quads + 63u) / 64u;
            uint x = min(groups, pc.max_groups);
            uint y = x != 0u ? (groups + x - 1u) / x : 1u;
            uint at = pc.state_word + 9u + 3u * (s * pc.pieces + j);
            state_words[at] = x;
            state_words[at + 1u] = y;
            state_words[at + 2u] = 1u;
        }
    }
}

// Mode 2: an indexed record {n, instanceCount, f, vertexOffset, firstInstance} becomes {6 quads, instanceCount, its first quad's
// triangles in its phase's slot, vertexOffset, firstInstance}: the same indices, base vertex, instances and draw index
void quad_indexed_record(uint i) {
    uint mask = state_words[pc.state_word];
    if (pc.first == 0u && i == 0u) quad_args(mask);
    if (i >= pc.n) return;
    uint r = pc.first + i;
    uint to = pc.dst_word + 5u * i;
    uint w0 = 0u, w1 = 0u, w2 = 0u, w3 = 0u, w4 = 0u;
    if (r < quad_drawn()) {
        uint from = pc.src_word + i * pc.stride_words;
        uint n = src_words[from];
        uint inst = src_words[from + 1u];
        uint f = src_words[from + 2u];
        uint quads = inst != 0u ? quad_indexed_quads(n, f) : 0u;
        if (quads != 0u) {
            uint phase = f & 3u;
            w0 = 6u * quads;
            w1 = inst;
            w2 = uint(bitCount(mask & ((1u << phase) - 1u))) * pc.slot_entries + 6u * (f >> 2u);
            w3 = src_words[from + 3u];
            w4 = src_words[from + 4u];
        }
    }
    quad_write_record(to, w0, w1, w2, w3, w4);
}

// Position p of the piece's index window (from its first position): its unit's bytes, little-endian
uint quad_index(uint p) {
    uint at = pc.index_byte + p * pc.unit;
    uint v = 0u;
    for (uint b = 0u; b < pc.unit; b++) v |= ((src_words[(at + b) >> 2u] >> (8u * ((at + b) & 3u))) & 0xFFu) << (8u * b);
    return v;
}

// Mode 3 (slot pc.slot, piece pc.first): thread t makes the six indices of its quad q, corner k from the index at position
// 4q + phase + corner(k): in u32 entries, or in u16 ones (8-bit input) three whole words a quad
void quad_expand(uint t) {
    uint mask = state_words[pc.state_word];
    uint phase = quad_phase_of(mask, pc.slot);
    if (phase > 3u) return;
    uint lo = quad_piece_lo(phase, pc.first), hi = quad_piece_hi(phase, pc.first);
    if (hi <= lo || t >= hi - lo) return;
    uint q = lo + t - pc.first * pc.piece_quads;   // (from the piece's first quad)
    uint c0 = quad_index(4u * q + phase), c1 = quad_index(4u * q + phase + 1u), c2 = quad_index(4u * q + phase + 2u),
         c3 = quad_index(4u * q + phase + 3u);
    uint v[6];
    for (uint k = 0u; k < 6u; k++) {
        uint c = quad_corner(k);
        v[k] = c == 0u ? c0 : c == 1u ? c1 : c == 2u ? c2 : c3;
    }
    if (pc.out16 != 0u) {
        uint e = pc.dst_word + 3u * q;
        dst_words[e] = v[0] | (v[1] << 16u);
        dst_words[e + 1u] = v[2] | (v[3] << 16u);
        dst_words[e + 2u] = v[4] | (v[5] << 16u);
    } else {
        uint e = pc.dst_word + 6u * q;
        for (uint k = 0u; k < 6u; k++) dst_words[e + k] = v[k];
    }
}
