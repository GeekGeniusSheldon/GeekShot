// RX_VK_MESH_CONV (gpu/vk/mesh_conv.h) on a model of the replay, with the replay's own list of the ops a batch's scan steps
// over (vk_replay.cpp, cut): every indirect mesh draw reads {its arguments' count words at the draw, 1, 1} in modes 0, 1 and 2,
// the mode changing between recordings and the ring coming round; the scan's op kinds a table, as the list's walk answers.
#include "check.h"
#ifndef LS_MUTANT
#define LS_MUTANT 0
#endif
#include "std_all.h"
#include <iterator>
#include <random>

#define _Static_assert static_assert   // (rx_nvn.h is C)
#include "gpu/render/rx_nvn.h"
#include "gpu/vk/mesh_conv.h"

namespace {
// (the must-fail variants, MUTANTS in tests.cmake)
const std::string variant = LS_MUTANT == 1 ? "align16" : LS_MUTANT == 2 ? "no_drop" : LS_MUTANT == 3 ? "clearbuf_passes"
                          : LS_MUTANT == 4 ? "no_hold" : LS_MUTANT == 5 ? "rescan_before" : LS_MUTANT == 6 ? "table_shift"
                          : LS_MUTANT == 7 ? "past_pass" : LS_MUTANT == 8 ? "known_blind"
                          : LS_MUTANT == 9 ? "part_write_blind" : LS_MUTANT == 10 ? "copy_source" : "";
struct Replay {   // (the replay's lists of the ops a scan steps over and of those that name what they write, and the Ops it makes of them)
#include "cut/mesh_pass_ops.inc"
};

// ---- the stream ----
struct Stream {
    std::vector<uint8_t> b;
    template <class T>
    void op(uint32_t code, const T& payload) {
        const uint32_t size = (uint32_t)((8 + sizeof(T) + 7) & ~7u);
        const size_t at = b.size();
        b.resize(at + size);
        const uint32_t h[2] = {code, size};
        std::memcpy(&b[at], h, 8);
        std::memcpy(&b[at + 8], &payload, sizeof(T));
    }
    /// (a uniform update: its payload, then the bytes it writes)
    template <class T>
    void op_data(uint32_t code, const T& payload, const std::vector<uint32_t>& words) {
        const uint32_t size = (uint32_t)((8 + sizeof(T) + words.size() * 4 + 7) & ~7u);
        const size_t at = b.size();
        b.resize(at + size);
        const uint32_t h[2] = {code, size};
        std::memcpy(&b[at], h, 8);
        std::memcpy(&b[at + 8], &payload, sizeof(T));
        if (!words.empty()) std::memcpy(&b[at + 8 + sizeof(T)], words.data(), words.size() * 4);
    }
    void bare(uint32_t code) {
        const uint32_t h[2] = {code, 8};
        const size_t at = b.size();
        b.resize(at + 8);
        std::memcpy(&b[at], h, 8);
    }
};
// (the model's own payloads where the real one does not matter: a write's target, a draw's "stores to memory")
struct Write {
    uint32_t buffer, first, n, value;
};
constexpr uint32_t kBuffers = 4, kWords = 4096 * 4 + 64;   // (each buffer: 4096 records of up to 16 bytes)
constexpr uint64_t kBase = 0x100000000ull, kSpan = 0x100000;   // (buffer i at kBase + i * kSpan)

Stream make_stream(std::mt19937& rng, int ops) {
    Stream s;
    auto pick = [&](int n) { return (int)(rng() % (uint32_t)n); };
    for (int i = 0; i < ops; i++) {
        const int r = pick(100);
        if (r < 12) {
            s.op(NOP_BARRIER, (int32_t)(pick(2) ? 0x28 : 0x12));
        } else if (r < 20) {   // (a dispatch: the GPU culling's, writing counts)
            s.op(NOP_DISPATCH, Write{(uint32_t)pick(kBuffers), (uint32_t)pick(kWords - 64), (uint32_t)(1 + pick(64)), (uint32_t)rng()});
        } else if (r < 21) {   // (an event's wait: what the CPU wrote taken at it)
            s.op(NOP_WAIT_EVENT, Write{(uint32_t)pick(kBuffers), (uint32_t)pick(kWords - 64), (uint32_t)(1 + pick(64)), (uint32_t)rng()});
        } else if (r < 23) {   // (the ops that name the range they write, as the game records them: half into the arguments)
            const auto where = [&] { return pick(2) ? kBase + (uint64_t)pick(kBuffers) * kSpan + 4ull * (uint64_t)pick(kWords - 64) : 0x6000ull + 4ull * (uint64_t)pick(64); };
            const int w = pick(3);
            if (w == 0) s.op(NOP_CLEAR_BUF, nvn_p_clear_buf{where(), 4ull * (uint64_t)(1 + pick(64)), (uint32_t)rng(), 0});
            else if (w == 1) s.op(NOP_COPY_B2B, nvn_p_copy_bb{where(), where(), 4ull * (uint64_t)(1 + pick(64))});
            else s.op(NOP_SIGNAL_EVENT, nvn_p_signal{where(), 0, (uint32_t)rng()});
        } else if (r < 55) {   // (an indirect mesh draw; now and then a direct one, or one of 4096 records)
            nvn_p_draw_mesh d{};
            d.kind = 2;
            d.max = pick(20) == 0 ? 4096 : 1 + pick(300);
            d.stride = pick(2) ? 8 : 16;
            d.indirect = pick(10) == 0 ? 0 : kBase + (uint64_t)pick(kBuffers) * kSpan + 4ull * (uint64_t)pick(64);
            s.op(NOP_DRAW_MESH, d);
        } else if (r < 63) {   // (a plain draw; one in four's program stores to memory)
            const bool stores = pick(4) == 0;
            s.op(NOP_DRAW, Write{stores ? (uint32_t)pick(kBuffers) : 0xFFFFFFFFu, (uint32_t)pick(kWords - 64), (uint32_t)(1 + pick(64)),
                                 (uint32_t)rng()});
        } else if (r < 70) {
            if (pick(3)) {
                s.op(NOP_UPDATE_UB, nvn_p_update_ub{0x5000, 0});
            } else {   // (one that writes where the draws' arguments are: the first 4 KB of a buffer)
                std::vector<uint32_t> words((size_t)(1 + pick(64)));
                for (uint32_t& x : words) x = rng();
                s.op_data(NOP_UPDATE_UB, nvn_p_update_ub{kBase + (uint64_t)pick(kBuffers) * kSpan + 4ull * (uint64_t)pick(1024), words.size() * 4}, words);
            }
        } else if (r < 74) {
            s.op(NOP_RENDER_ENABLE, nvn_p_flag{pick(5) ? 1 : 0, 0});
        } else if (r < 76) {
            // (a counter's report: half of them into the arguments)
            s.op(NOP_REPORT_COUNTER, nvn_p_counter{rng(), pick(2) ? 0x6000 : kBase + (uint64_t)pick(kBuffers) * kSpan + 8ull * (uint64_t)pick(600)});
        } else if (r < 78) {
            s.op(NOP_RESET_COUNTER, nvn_p_counter{0, 0x6000});
        } else {
            s.op(NOP_BIND_PROGRAM, nvn_p_bind_program{nullptr, 0});
        }
    }
    s.bare(NOP_END);
    return s;
}

// ---- the replay and the GPU, in order ----
struct Model {
    uint64_t ring_bytes;
    std::vector<uint32_t> ring;   // (words)
    uint64_t ring_at = 0;         // (mesh_conv::take's count)
    std::vector<std::vector<uint32_t>> args;
    mesh_conv::Batch batch;
    int mode = 0;
    uintptr_t cmd = 1;   // (the command buffer being recorded: a part's end begins another)
    long draws = 0, batched = 0, single = 0, stale = 0, dropped = 0, wrong = 0;
    std::string first_wrong;

    explicit Model(uint64_t ring) : ring_bytes(ring), ring(ring / 4, 0xDEADBEEFu), args(kBuffers, std::vector<uint32_t>(kWords)) {
        std::fill(this->ring.begin(), this->ring.end(), 1u);   // (vk_draw.cpp mesh_ring_make: filled with 1s once)
        uint32_t v = 7;
        for (auto& a : args)
            for (auto& w : a) w = v = v * 1103515245u + 12345u;
    }
    uint64_t take(uint32_t n, uint64_t* start) {
        if (variant == "align16") {   // (the slots as they were: 16-byte aligned)
            const uint64_t bytes = ((uint64_t)n * 12 + 15) & ~15ull;
            uint64_t off = ring_at % ring_bytes;
            if (off + bytes > ring_bytes) ring_at += ring_bytes - off, off = 0;
            *start = ring_at;
            ring_at += bytes;
            return off;
        }
        return mesh_conv::take(ring_at, ring_bytes, n, start);
    }
    void write(const Write& w) {
        if (w.buffer >= kBuffers) return;
        for (uint32_t i = 0; i < w.n; i++) args[w.buffer][w.first + i] = w.value + i;
    }
    /// the word at a GPU address, or null: not in the arguments' buffers
    uint32_t* word_at(uint64_t gpu) {
        if (gpu < kBase || gpu >= kBase + kBuffers * kSpan || (gpu - kBase) % kSpan / 4 >= kWords) return nullptr;
        return &args[(size_t)((gpu - kBase) / kSpan)][(size_t)((gpu - kBase) % kSpan / 4)];
    }
    void fill(uint64_t dst, uint64_t size, uint32_t value) {   // (a buffer clear, an event's signal)
        for (uint64_t i = 0; i < size; i += 4)
            if (uint32_t* w = word_at(dst + i)) *w = value;
    }
    void copy(uint64_t src, uint64_t dst, uint64_t size) {   // (a buffer copy: words from outside the buffers read as their address)
        std::vector<uint32_t> v((size_t)(size / 4));
        for (size_t i = 0; i < v.size(); i++) {
            const uint32_t* w = word_at(src + i * 4);
            v[i] = w ? *w : (uint32_t)(src + i * 4);
        }
        for (size_t i = 0; i < v.size(); i++)
            if (uint32_t* w = word_at(dst + i * 4)) *w = v[i];
    }
    // (vk_replay.cpp ub_updates: a uniform update is written at a flush, a part's end's or its recording's end)
    struct Update { uint64_t dst; std::vector<uint32_t> words; };
    std::vector<Update> updates;
    /// tell: the batch hears what is written first (vk_replay.cpp split_part, mesh_conv_written)
    void flush(bool tell) {
        for (const Update& u : updates) {
            if (tell) dropped += (long)batch.written(u.dst, u.dst + u.words.size() * 4);
            for (size_t i = 0; i < u.words.size(); i++)
                if (uint32_t* w = word_at(u.dst + i * 4)) *w = u.words[i];
        }
        updates.clear();
    }
    uint32_t arg_word(uint64_t indirect, uint64_t byte) const {
        const uint64_t a = indirect - kBase + byte;
        return args[(size_t)(a / kSpan)][(size_t)(a % kSpan / 4)];
    }
    /// a draw's records copied into its slot (mode 0: the slot filled with 1s first)
    void convert(const nvn_p_draw_mesh& d, uint64_t off, bool fill) {
        const uint32_t n = (uint32_t)std::clamp(d.max, 1, 4096);
        const uint32_t stride = d.stride > 0 ? (uint32_t)d.stride : 8;
        if (fill)
            for (uint32_t i = 0; i < n * 3; i++) ring[(size_t)(off / 4) + i] = 1;
        for (uint32_t i = 0; i < n; i++) ring[(size_t)((off + i * mesh_conv::kRecord) / 4)] = arg_word(d.indirect, (uint64_t)i * stride);
    }
    /// another recording thread's draw: its slot taken from the same ring and written (counts of its own, the fill as mode 0)
    void foreign(std::mt19937& rng) {
        const uint32_t n = 1 + rng() % 2000;
        uint64_t start = 0;
        const uint64_t off = take(n, &start);
        for (uint32_t i = 0; i < n * 3; i++) ring[(size_t)(off / 4) + i] = i % 3 ? 1u : rng();
    }
    void drop() {
        if (batch.live()) dropped += (long)(batch.e.size() - batch.next);
        if (batch.live()) lost = true;
        batch.clear();
    }
    const uint8_t* rescan = nullptr;   // (vk_replay.cpp mesh_rescan_at)
    const uint8_t *from = nullptr, *to = nullptr;   // (vk_replay.cpp mesh_scan_from, mesh_scan_to)
    bool lost = true;   // (vk_draw.cpp mesh_batch_lost)
    long kept = 0;
    /// right after a barrier of the game's, or right after the op the last scan ended at (vk_replay.cpp mesh_conv_at_barrier)
    void at_barrier(const uint8_t* next, const mesh_conv::Ops& ops, bool after_op = false) {
        if (mode >= 3 && !after_op && from && next > from && next <= to && !lost) {
            kept++;
            return;
        }
        batch.clear(), lost = false;
        rescan = from = to = nullptr;
        if (mode < 2) return;
        std::vector<mesh_conv::Item> items;
        uint32_t stop = 0;
        const uint8_t* at = nullptr;
        std::vector<mesh_conv::Known> k(std::begin(Replay::known), std::end(Replay::known));
        if (variant == "known_blind")
            for (auto& x : k) x.addr = 0;   // (a counter's type taken for its address)
        if (variant == "copy_source")
            for (auto& x : k)
                if (x.op == NOP_COPY_B2B) x.addr = offsetof(nvn_p_copy_bb, src);   // (what a copy reads taken for what it writes)
        if (mesh_conv::scan(ops, next, nullptr, items, ring_bytes / 4, 256, &stop, &at, mode >= 3 ? k.data() : nullptr, mode >= 3 ? k.size() : 0) == mesh_conv::kStopOp) rescan = at;
        from = next, to = at;
        for (const auto& it : items) {
            nvn_p_draw_mesh d{};
            d.max = it.max, d.stride = it.stride, d.indirect = it.indirect;
            uint64_t start = 0;
            const uint64_t off = take((uint32_t)std::clamp(it.max, 1, 4096), &start);
            convert(d, off, false);
            const uint64_t records = (uint64_t)std::clamp(it.max, 1, 4096), stride = it.stride > 0 ? (uint64_t)it.stride : 8;
            batch.e.push_back({it.op, off, start, it.indirect, it.indirect + (records - 1) * stride + 4});
        }
        batch.cmd = (const void*)cmd;
    }
    void draw_mesh(const uint8_t* op, const nvn_p_draw_mesh& d) {
        if (!d.indirect) return;
        uint64_t off = 0;
        bool have = false;
        if (mode >= 2) {
            if (const mesh_conv::Entry* e = batch.take((const void*)cmd, op)) {
                if (variant == "no_hold" || mesh_conv::still_holds(ring_at, e->start, ring_bytes)) {
                    off = e->off, have = true, batched++;
                } else {
                    stale++;
                }
            }
        }
        if (!have) {
            uint64_t start = 0;
            off = take((uint32_t)std::clamp(d.max, 1, 4096), &start);
            convert(d, off, mode == 0);
            single++;
        }
        // (the GPU's read: as many records as were converted, each {count word, 1, 1})
        draws++;
        const uint32_t n = (uint32_t)std::clamp(d.max, 1, 4096), stride = d.stride > 0 ? (uint32_t)d.stride : 8;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t* r = &ring[(size_t)((off + i * mesh_conv::kRecord) / 4)];
            const uint32_t want = arg_word(d.indirect, (uint64_t)i * stride);
            if (r[0] != want || r[1] != 1 || r[2] != 1) {
                if (!wrong++) {
                    char b[200];
                    snprintf(b, sizeof b, "draw %ld (mode %d) record %u: {%u, %u, %u}, the arguments say {%u, 1, 1}", draws, mode, i,
                             r[0], r[1], r[2], want);
                    first_wrong = b;
                }
                break;
            }
        }
    }
};

int run_one(uint32_t seed, uint64_t ring, const mesh_conv::Ops& ops, Model& m) {
    std::mt19937 rng(seed);
    const Stream s = make_stream(rng, 4000);
    const uint8_t* p = s.b.data();
    bool enabled = true;
    for (;;) {
        if (rng() % 97 == 0) m.flush(false), m.mode = (int)(rng() % 4), m.batch.clear(), m.lost = true, m.cmd++;   // (a new recording: HOS_AB's value read)
        else if (rng() % 151 == 0) {   // (a part's end: a new command buffer; mode 3 takes the batch along)
            if (rng() % 2) m.flush(variant != "part_write_blind");   // (split_ub_flush: the part's uniform updates written here)
            m.cmd++;
            if (m.mode >= 3) m.batch.cmd = (const void*)m.cmd;
        }
        if (rng() % 7 == 0) m.foreign(rng);   // (another segment's thread converting a draw of its own into the shared ring)
        uint32_t h[2];
        std::memcpy(h, p, 8);
        if (h[0] == NOP_END) break;
        const uint8_t* a = p + 8;
        // (rescan_before: the draws after the op that ended a scan converted before that op, not after it)
        if (variant == "rescan_before" && p == m.rescan) m.at_barrier(p + h[1], ops);
        switch (h[0]) {
        case NOP_BARRIER: m.at_barrier(p + h[1], ops); break;
        case NOP_WAIT_EVENT:   // (met: the CPU's data taken for what follows it, vk_replay.cpp resume_queue's capture)
        case NOP_DISPATCH: {   // (the GPU writes the buffer; a dispatch drops the batch, vk_draw.cpp dispatch())
            Write w;
            std::memcpy(&w, a, sizeof w);
            if (h[0] == NOP_DISPATCH) m.drop();
            m.write(w);
            break;
        }
        case NOP_CLEAR_BUF: {   // (the ops that name the range they write: the GPU writes it in stream order)
            nvn_p_clear_buf c;
            std::memcpy(&c, a, sizeof c);
            m.fill(c.dst, c.size, c.value);
            break;
        }
        case NOP_COPY_B2B: {
            nvn_p_copy_bb c;
            std::memcpy(&c, a, sizeof c);
            m.copy(c.src, c.dst, c.size);
            break;
        }
        case NOP_SIGNAL_EVENT: {
            nvn_p_signal e;
            std::memcpy(&e, a, sizeof e);
            m.fill(e.gpu, 4, e.value);
            break;
        }
        case NOP_UPDATE_UB: {   // (queued: written at a flush, not here)
            nvn_p_update_ub u;
            std::memcpy(&u, a, sizeof u);
            if (u.size && u.size <= h[1] - 8 - sizeof u) {
                Model::Update q{u.dst, std::vector<uint32_t>((size_t)(u.size / 4))};
                std::memcpy(q.words.data(), a + sizeof u, q.words.size() * 4);
                m.updates.push_back(std::move(q));
            }
            break;
        }
        case NOP_DRAW: {   // (vk_draw.cpp draw(): a program that writes memory drops the batch, then the draw writes)
            Write w;
            std::memcpy(&w, a, sizeof w);
            if (!enabled) break;
            if (w.buffer < kBuffers && variant != "no_drop") m.drop();
            m.write(w);
            break;
        }
        case NOP_REPORT_COUNTER: {   // (16 bytes at its address: no drop, vk_replay.cpp's report knows nothing of the batch)
            nvn_p_counter c;
            std::memcpy(&c, a, sizeof c);
            if (c.addr >= kBase) m.write({(uint32_t)((c.addr - kBase) / kSpan), (uint32_t)((c.addr - kBase) % kSpan / 4), 4, (uint32_t)c.type});
            break;
        }
        case NOP_RENDER_ENABLE: {
            nvn_p_flag f;
            std::memcpy(&f, a, sizeof f);
            enabled = f.value != 0;
            break;
        }
        case NOP_DRAW_MESH: {
            nvn_p_draw_mesh d;
            std::memcpy(&d, a, sizeof d);
            if (enabled) m.draw_mesh(p, d);
            break;
        }
        default: break;
        }
        if (variant != "rescan_before" && p == m.rescan) m.at_barrier(p + h[1], ops, true);   // (replay(): after the op)
        p += h[1];
    }
    (void)ring;
    return m.wrong ? 1 : 0;
}

// ---- the op kinds ----
// (the walk kind_of was before the table: the reference)
mesh_conv::OpKind walk(const uint32_t* pass, size_t npass, uint32_t op) {
    if (op == NOP_DRAW_MESH) return mesh_conv::OpKind::Draw;
    for (size_t i = 0; i < npass; i++)
        if (pass[i] == op) return mesh_conv::OpKind::Pass;
    return mesh_conv::OpKind::Stop;
}
// (kind_of, or a broken one: table_shift, past_pass)
mesh_conv::OpKind kind_tested(const mesh_conv::Ops& ops, uint32_t op) {
    if (variant == "table_shift") return mesh_conv::kind_of(ops, op + 1);
    if (variant == "past_pass" && op >= mesh_conv::kOpTable) return mesh_conv::OpKind::Pass;
    return mesh_conv::kind_of(ops, op);
}
/// kind_of on ops answers as the walk of pass for every opcode up to 4096, each of rx_nvn.h's with one high bit set (an
/// opcode cut to fewer bits on the way answers as the op it was cut to) and the huge ones; what: which Ops, for the message
bool kinds_match(const mesh_conv::Ops& ops, const uint32_t* pass, size_t npass, const char* what) {
    std::vector<uint32_t> codes;
    for (uint32_t o = 0; o <= 4096; o++) codes.push_back(o);
    for (uint32_t o = 0; o < NOP_COUNT_; o++)
        for (int bit = 8; bit < 32; bit++) codes.push_back(o | 1u << bit);
    for (uint32_t o : {0xFFFFu, 0x10000u, 0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFEu, 0xFFFFFFFFu}) codes.push_back(o);
    for (uint32_t o : codes)
        if (kind_tested(ops, o) != walk(pass, npass, o)) {
            FAIL_CHECK(what << ": op " << o << " is " << (int)kind_tested(ops, o) << ", the list's walk says "
                       << (int)walk(pass, npass, o));
            return false;
        }
    return true;
}
constexpr uint32_t boundary_pass[] = {mesh_conv::kOpTable, NOP_BEGIN};
constexpr mesh_conv::Ops boundary_pass_ops = mesh_conv::make_ops(NOP_END, NOP_BARRIER, NOP_DRAW_MESH, boundary_pass, 2);
constexpr mesh_conv::Ops boundary_draw_ops = mesh_conv::make_ops(NOP_END, NOP_BARRIER, mesh_conv::kOpTable, boundary_pass + 1, 1);
static_assert(boundary_pass_ops.kind[NOP_BEGIN] == mesh_conv::OpKind::Pass);
static_assert(boundary_pass_ops.kind[NOP_DRAW_MESH] == mesh_conv::OpKind::Draw);
static_assert(boundary_draw_ops.kind[NOP_BEGIN] == mesh_conv::OpKind::Pass);
} // namespace

TEST_CASE("RX_VK_MESH_CONV: every indirect mesh draw reads its arguments' count words") {
    CHECK(mesh_conv::kind_of(boundary_pass_ops, mesh_conv::kOpTable) == mesh_conv::OpKind::Stop);
    CHECK(mesh_conv::kind_of(boundary_draw_ops, mesh_conv::kOpTable) == mesh_conv::OpKind::Stop);
    // (the replay's list and Ops, from vk_replay.cpp; clearbuf_passes adds buffer clears)
    const auto make = [](const uint32_t* list, size_t n) { return mesh_conv::make_ops(NOP_END, NOP_BARRIER, NOP_DRAW_MESH, list, n); };
    const size_t np = std::size(Replay::pass_ops);
    std::vector<uint32_t> clear_ops(Replay::pass_ops, Replay::pass_ops + np);
    clear_ops.push_back(NOP_CLEAR_BUF);
    const mesh_conv::Ops clear = make(clear_ops.data(), clear_ops.size());
    const mesh_conv::Ops& ops = variant == "clearbuf_passes" ? clear : Replay::ops;
    // (the op kinds: as the list's walk, and still so once the list the Ops was made from is overwritten: a table)
    CHECK(kinds_match(Replay::ops, Replay::pass_ops, np, "the replay's Ops"));
    // (RX_VK_PERF_LINES' discard op is a pass op: the scan goes on past it as it does without the switch)
    CHECK(mesh_conv::kind_of(Replay::ops, NOP_DISCARD) == mesh_conv::OpKind::Pass);
    CHECK(kinds_match(clear, clear_ops.data(), clear_ops.size(), "the Ops with buffer clears added"));
    {
        std::vector<uint32_t> list(Replay::pass_ops, Replay::pass_ops + np);
        const mesh_conv::Ops made = make(list.data(), list.size());
        for (uint32_t& o : list) o = NOP_DISPATCH;
        CHECK(kinds_match(made, Replay::pass_ops, np, "the Ops after its list was overwritten"));
    }
    // (the scan: what it stops at and what it passes, against rx_nvn.h's ops)
    for (uint32_t o : {(uint32_t)NOP_DISPATCH, (uint32_t)NOP_DISPATCH_INDIRECT, (uint32_t)NOP_COPY_B2B, (uint32_t)NOP_CLEAR_BUF,
                       (uint32_t)NOP_SIGNAL_EVENT, (uint32_t)NOP_WAIT_EVENT, (uint32_t)NOP_COPY_B2T, (uint32_t)NOP_COPY_T2B,
                       (uint32_t)NOP_COPY_T2T, (uint32_t)NOP_CLEAR_TEX, (uint32_t)NOP_REPORT_COUNTER})
        CHECK_MESSAGE(mesh_conv::kind_of(ops, o) == mesh_conv::OpKind::Stop, "the scan steps over op ", o);
    // (slots: every x word at 0 mod 12, slots never overlapping while the ring holds them)
    {
        uint64_t pos = 0, start = 0;
        for (uint32_t n = 1; n < 5000; n += 7) {
            const uint64_t off = mesh_conv::take(pos, 1 << 20, n % 4097 ? n % 4097 : 1, &start);
            CHECK((off % 48 == 0 && off + mesh_conv::slot_bytes(n % 4097 ? n % 4097 : 1) <= (1u << 20) && start % (1 << 20) == off));
        }
    }
    long draws = 0, batched = 0, single = 0, stale = 0, dropped = 0, wrong = 0, kept = 0;
    std::string first;
    for (uint32_t seed = 1; seed <= 60; seed++) {
        const uint64_t ring = seed % 3 == 0 ? (64u << 10) : seed % 3 == 1 ? (256u << 10) : (4u << 20);
        Model m(ring);
        m.mode = (int)(seed % 4);
        run_one(seed, ring, ops, m);
        draws += m.draws, batched += m.batched, single += m.single, stale += m.stale, dropped += m.dropped, wrong += m.wrong, kept += m.kept;
        if (m.wrong && first.empty()) first = "seed " + std::to_string(seed) + ": " + m.first_wrong;
    }
    CHECK_MESSAGE(wrong == 0, wrong, " draws read records other than their arguments' (", first, ")");
    // (the model reaches every path: batched, stale, dropped, a batch kept over a barrier)
    CHECK((batched >= draws / 10 && stale && dropped && kept));
}
