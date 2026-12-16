// (longshot, MeshBatch) tests/test_mesh_batch.py builds this against gpu/vk/mesh_batch.h (or a mutant of it).
//
// Command shapes as the replay records them (draws: fallback or not, indirect, count, rotated, what they sample, write and may write
// in memory, left out early or late; clears, game barriers, dispatches, copies, target changes, part splits, counter reports) are
// recorded twice by a model of vk_draw.cpp's order of decisions (mesh_indirect_convert, draw_hazards, mesh_batch_join, fallback_record,
// mesh_batch_member, begin_pass with mesh_batch_open, the segment redirect, State::draw, the draw's way out (MeshBatchOwed), end_pass
// with mesh_batch_emit): without batching (RX_VK_MESH_BATCH=0) and with it. Both command lists then run on a model of the GPU:
//   - outside a pass, commands in order (LS's full barriers between them): a read sees the last write;
//   - a pass loads its attachments into tiles, its draws and clears write the tiles in order, and it stores them at its end; a texture
//     read of an attachment sees memory, and is a race (its value the set of racing writers) where another draw or clear of the same
//     pass writes that attachment, before or after it (a tile GPU stores tiles as they finish); a buffer or texture read races with a
//     memory write by another draw of the same pass; a storage write to an attachment lands in memory and is lost to the store.
// Every read (draw, clear, conversion, task and mesh dispatch, dispatch, copy: of attachments, textures, the game's buffers, the
// records, the payload, the ring entry, the commands) must see the same writer with batching as without, the final memory must be the
// same (the records sets are scratch), the draws and clears must run in the same order, and the batched lists must be valid (a pass
// begun for secondary command buffers holds only their execution; a segment only draws and clears; no dispatch, copy or barrier in a
// pass). Named cases, then random streams; then controls: deliberate faults of the model that the checks must catch.
#include "mesh_batch.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using mesh_batch::Refuse;
using mesh_batch::State;

int failures = 0, checks = 0;
#define CHECK(c, ...)                                     \
    do {                                                  \
        checks++;                                         \
        if (!(c)) {                                       \
            failures++;                                   \
            if (failures <= 40) {                         \
                std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                std::printf(__VA_ARGS__);                 \
                std::printf("\n");                        \
            }                                             \
        }                                                 \
    } while (0)

// ---- the stream ----
enum class OpK { Draw, Clear, Barrier, Dispatch, Copy, SetRT, Split, Report };
struct Op {
    OpK k = OpK::Draw;
    bool fallback = false, indirect = false, count = false, rotated = false, memory = false, occ = false;
    uint16_t samples = 0, writes = 0;   // (attachments: colour i bit i, depth bit 8)
    bool stencil = false;               // (its stencil test writes the depth attachment's stencil)
    int tex_read = -1, buf_read = -1;   // (a texture that is no attachment, a game buffer: read by its stages)
    int buf_write = -1, tex_write = -1, att_store = -1;   // (memory: a game buffer, a texture, an attachment as a storage image)
    bool fail_early = false, fail_mid = false;    // (left out before draw_hazards, or after it and before its dispatches)
    bool fail_rec = false, fail_late = false;     // (left out in fallback_record, before its pass end, or after it)
    int ind_buf = 0;    // (indirect: the game buffer its records are in)
    int clear_bit = 0;  // (a clear's attachment)
    int targets = 0;    // (SetRT)
    int d_read = -1, d_write = -1, d_tex = -1;   // (a dispatch's or copy's buffer read and write, an attachment it samples)
};

// ---- resources and commands ----
int ATT(int k) { return k; }
int TEX(int t) { return 100 + t; }
int BUF(int b) { return 200 + b; }
int REC(int slot) { return 1000 + slot; }
constexpr int PAY = 3000;
int RING(int i) { return 4000 + i; }
int CMDS(int i) { return 6000 + i; }
constexpr int LIST = 9000;
bool scratch(int r) { return (r >= 1000 && r < 1100) || r == PAY; }

enum class CK { Begin, End, Exec, Barrier, Conv, Task, Mesh, Draw, Clear, Dispatch, Copy, QueryBegin, QueryEnd };
struct Cmd {
    Cmd(CK kind = CK::Barrier) : k(kind) {}
    CK k;
    int op = -1;
    bool secondary = false;   // (Begin: for secondary command buffers)
    int targets = -1;
    size_t from = 0, to = 0;  // (Exec: segments)
    std::vector<int> reads, writes;
    uint16_t att_samples = 0, att_writes = 0;
    int att_store = -1;
};
int code(CK k) { return (int)k; }

// ---- the replay's decisions (vk_draw.cpp), with batching on or off ----
struct Faults {
    bool shared_records = false;   // (every member draws from the first's records)
    bool no_segment_reset = false; // (a segment keeps the pass's written and sampled targets)
    bool no_owed = false;          // (a held pass end is never made)
    bool hold_sealed = false;      // (conversions go before a sealed pass)
    bool no_dispatch_check = false;// (a member samples an attachment the pass wrote)
    bool no_stencil = false;       // (stencil writes not told to the batch: only depth writes, as draw_hazards counts them)
};

struct Recorder {
    bool on = false;
    int most = mesh_batch::kMembers;
    int slot_fails = -1;   // (a member index whose records set cannot be had: Refuse::Slot)
    Faults f;
    // (the replay's Pass)
    struct Pass {
        bool open = false;
        int targets = -1;
        uint16_t written = 0, sampled = 0;
        int draws = 0;
    } ps;
    State st;
    std::vector<std::vector<Cmd>> segs;
    std::vector<std::vector<Cmd>>* store;   // (the emitted segments, which Exec names)
    std::vector<Cmd> P;
    bool owed = false;
    int ring = 0, targets = 0;
    // (what happened)
    int passes = 0, ends = 0, batches = 0, joined = 0, refused[mesh_batch::kRefusals]{};

    std::vector<Cmd>& cur() { return st.open ? segs.back() : P; }
    void end_pass() {
        if (!ps.open) return;
        owed = false;
        if (st.open) emit();
        P.push_back({CK::End});
        ps.open = false;
        ends++;
    }
    void emit() {
        const size_t base = store->size();
        for (auto& s : segs) store->push_back(s);
        st.runs([&](size_t a, size_t b) {
            if (a) {
                P.push_back({CK::End});
                P.push_back({CK::Barrier});
                passes++;
            }
            Cmd c{CK::Begin};
            c.secondary = true, c.targets = ps.targets;
            P.push_back(c);
            Cmd e{CK::Exec};
            e.from = base + a, e.to = base + b;
            P.push_back(e);
        });
        st.close();
        segs.clear();
    }
    void begin_pass(int t, bool opens) {
        if (ps.open && ps.targets == t) return;
        end_pass();
        P.push_back({CK::Barrier});   // (pass_start_barrier)
        if (opens && on) {
            st.begin();
            segs.assign(1, {});
            batches++;
        } else {
            Cmd c{CK::Begin};
            c.targets = t;
            P.push_back(c);
        }
        ps = Pass{true, t, 0, 0, 0};
        passes++;
    }
    bool join(const Op& o) {
        const bool same = ps.open && ps.targets == targets;
        Refuse why = st.join(same, o.memory, f.no_dispatch_check ? 0 : o.samples, most);
        if (why == Refuse::None && st.members == slot_fails) why = Refuse::Slot;
        if (why != Refuse::None) {
            refused[(int)why]++;
            return false;
        }
        return true;
    }
    void guard() {
        if (!owed) return;
        owed = false;
        if (!f.no_owed && st.open) end_pass();
    }
    void draw(int i, const Op& o) {
        owed = false;
        int conv = -1;
        if (o.fallback && o.indirect && !o.count) {   // (mesh_indirect_convert: a count draw on the fallback is not converted)
            if (on && (f.hold_sealed ? st.open : st.holds())) owed = true;
            else end_pass();
            Cmd c{CK::Conv};
            c.op = i, c.reads = {BUF(o.ind_buf)}, conv = ring++, c.writes = {RING(conv)};
            P.push_back(c);
        }
        if (o.fail_early) return guard();
        if (ps.open && ps.targets == targets) {   // (draw_hazards)
            const bool hazard = (o.samples & ps.written & ~o.writes) || (o.writes & ps.sampled);
            if (hazard) end_pass();
        }
        if (o.fail_mid) return guard();
        const bool joins = o.fallback && st.open && join(o);
        int rec = REC(0);
        if (o.fallback) {   // (fallback_record)
            if (o.fail_rec) return guard();
            if (!joins) end_pass();
            else owed = true;
            if (o.fail_late) return guard();
            if (joins && !f.shared_records) rec = REC(st.members);
            Cmd t{CK::Task};
            t.op = i, t.att_samples = o.samples, t.writes = {PAY};
            if (o.memory && o.buf_write >= 0) t.writes.push_back(BUF(o.buf_write));   // (a program that may write memory: its stages)
            if (o.buf_read >= 0) t.reads.push_back(BUF(o.buf_read));
            if (o.tex_read >= 0) t.reads.push_back(TEX(o.tex_read));
            if (o.indirect) t.reads.push_back(BUF(o.ind_buf));
            if (conv >= 0) t.reads.push_back(RING(conv));
            P.push_back(t);
            Cmd m{CK::Mesh};
            m.op = i, m.reads = {PAY}, m.writes = {rec};
            if (o.count) m.writes.push_back(CMDS(i));
            P.push_back(m);
        }
        if (joins) {   // (mesh_batch_member)
            segs.push_back({});
            st.split();
            owed = false;
            if (!f.no_segment_reset) ps.written = 0, ps.sampled = 0, ps.draws = 0;
            joined++;
        }
        begin_pass(targets, o.fallback && !joins && !o.memory);
        if (st.open) st.draw(o.samples, (uint16_t)(o.writes | (o.stencil && !f.no_stencil ? 1u << 8 : 0u)), o.memory);
        if (o.occ) {
            Cmd q{CK::QueryBegin};
            q.op = i;
            cur().push_back(q);
        }
        Cmd d{CK::Draw};
        d.op = i, d.att_samples = o.samples, d.att_writes = (uint16_t)(o.writes | (o.stencil ? 1u << 8 : 0u));
        if (o.fallback) d.reads.push_back(rec);
        if (o.count) d.reads.push_back(CMDS(i));
        if (o.rotated) d.reads.push_back(LIST);
        if (o.tex_read >= 0) d.reads.push_back(TEX(o.tex_read));
        if (o.buf_read >= 0) d.reads.push_back(BUF(o.buf_read));
        if (o.memory) {
            if (o.buf_write >= 0) d.writes.push_back(BUF(o.buf_write));
            if (o.tex_write >= 0) d.writes.push_back(TEX(o.tex_write));
            d.att_store = o.att_store;
        }
        cur().push_back(d);
        if (o.occ) {
            Cmd q{CK::QueryEnd};
            q.op = i;
            cur().push_back(q);
        }
        ps.written |= o.writes, ps.sampled |= o.samples, ps.draws++;   // (the replay's: draw_hazards' writes, no stencil)
        guard();
    }
    void clear(int i, const Op& o) {
        if (ps.open && ps.draws > 0) end_pass();   // (clear_after_draws)
        begin_pass(targets, false);
        const uint16_t bit = (uint16_t)(1u << o.clear_bit);
        if (st.open) st.draw(0, bit, false);
        Cmd c{CK::Clear};
        c.op = i, c.att_writes = bit;
        cur().push_back(c);
        ps.written |= bit;
    }
    void outside(int i, const Op& o, CK k) {   // (a game barrier, a dispatch, a copy, a part split: end_pass first)
        end_pass();
        Cmd c{k};
        c.op = i;
        if (o.d_read >= 0) c.reads.push_back(BUF(o.d_read));
        if (o.d_write >= 0) c.writes.push_back(BUF(o.d_write));
        if (o.d_tex >= 0) c.att_samples = (uint16_t)(1u << o.d_tex);
        P.push_back(c);
    }
    void run(const std::vector<Op>& ops) {
        for (int i = 0; i < (int)ops.size(); i++) {
            const Op& o = ops[i];
            switch (o.k) {
            case OpK::Draw: draw(i, o); break;
            case OpK::Clear: clear(i, o); break;
            case OpK::Barrier: case OpK::Split: outside(i, o, CK::Barrier); break;
            case OpK::Dispatch: outside(i, o, CK::Dispatch); break;
            case OpK::Copy: outside(i, o, CK::Copy); break;
            case OpK::SetRT: targets = o.targets; break;
            case OpK::Report: break;   // (written on the CPU in stream order: no command)
            }
        }
        end_pass();
    }
};

// ---- the GPU model ----
struct Seen {
    std::map<std::pair<int, int>, int64_t> reads;   // ((op, command kind * 100000 + resource) -> its writer)
    std::map<int, int64_t> mem;                     // (the final memory, scratch left out)
    std::vector<std::pair<int, int>> order;         // (the draws and clears as they ran: op, kind)
    bool valid = true;
    std::string why;
};
int64_t race(const std::set<int64_t>& writers) {
    int64_t h = -1469598103934665603LL;
    for (int64_t w : writers) h = (h ^ w) * 1099511628211LL;
    return h < 0 ? h : -h - 1;   // (negative: a race, by its writers)
}

Seen execute(const std::vector<Cmd>& P, const std::vector<std::vector<Cmd>>& store) {
    Seen s;
    std::map<int, int64_t> mem;
    auto get = [&](int r) { const auto it = mem.find(r); return it == mem.end() ? (int64_t)0 : it->second; };
    auto fail = [&](const std::string& w) { if (s.valid) s.valid = false, s.why = w; };
    auto writer = [](const Cmd& c) { return (int64_t)c.op * 16 + code(c.k); };
    for (size_t i = 0; i < P.size(); i++) {
        const Cmd& c = P[i];
        if (c.k == CK::Begin) {
            std::vector<Cmd> L;   // (the pass's commands, the segments executed in place)
            size_t j = i + 1;
            for (; j < P.size() && P[j].k != CK::End; j++) {
                if (c.secondary) {
                    if (P[j].k != CK::Exec) fail("a pass for secondary command buffers records more than their execution");
                    else
                        for (size_t g = P[j].from; g < P[j].to; g++)
                            for (const Cmd& x : store[g]) {
                                if (x.k != CK::Draw && x.k != CK::Clear && x.k != CK::QueryBegin && x.k != CK::QueryEnd)
                                    fail("a segment records what a pass may not hold");
                                L.push_back(x);
                            }
                } else {
                    if (P[j].k != CK::Draw && P[j].k != CK::Clear && P[j].k != CK::QueryBegin && P[j].k != CK::QueryEnd)
                        fail("a pass holds a dispatch, copy, barrier or execution");
                    L.push_back(P[j]);
                }
            }
            if (j == P.size()) fail("a pass never ends");
            // (who writes what in this pass)
            std::map<int, std::set<int64_t>> att_writers, mem_writers;
            std::vector<int> open_q;
            for (const Cmd& x : L) {
                for (int k = 0; k < 9; k++)
                    if (x.att_writes >> k & 1) att_writers[k].insert(writer(x));
                for (int r : x.writes) mem_writers[r].insert(writer(x));
                if (x.att_store >= 0) mem_writers[ATT(x.att_store)].insert(writer(x));
                if (x.k == CK::QueryBegin) open_q.push_back(x.op);
                if (x.k == CK::QueryEnd) {
                    if (open_q.empty() || open_q.back() != x.op) fail("a query ended where it was not begun");
                    else open_q.pop_back();
                }
            }
            if (!open_q.empty()) fail("a query begun in a pass is not ended in it");
            int64_t tile[9];
            const std::map<int, int64_t> begin = mem;
            auto at_begin = [&](int r) { const auto it = begin.find(r); return it == begin.end() ? (int64_t)0 : it->second; };
            for (int k = 0; k < 9; k++) tile[k] = at_begin(ATT(k));
            for (const Cmd& x : L) {
                if (x.k != CK::Draw && x.k != CK::Clear) continue;
                s.order.push_back({x.op, code(x.k)});
                const int64_t me = writer(x);
                for (int k = 0; k < 9; k++) {
                    if (!(x.att_samples >> k & 1)) continue;
                    std::set<int64_t> others = att_writers[k];
                    for (int64_t w : mem_writers[ATT(k)]) others.insert(w);
                    const bool self = others.erase(me) > 0;
                    int64_t v = others.empty() ? at_begin(ATT(k)) : race(others);
                    if (self && others.empty()) v = v * 2 + 1;   // (a feedback loop on its own writes alone)
                    s.reads[{x.op, code(x.k) * 100000 + ATT(k)}] = v;
                }
                for (int r : x.reads) {
                    std::set<int64_t> others = mem_writers[r];
                    others.erase(me);
                    s.reads[{x.op, code(x.k) * 100000 + r}] = others.empty() ? at_begin(r) : race(others);
                }
                for (int k = 0; k < 9; k++)
                    if (x.att_writes >> k & 1) tile[k] = me;
                for (int r : x.writes) mem[r] = me;
                if (x.att_store >= 0) mem[ATT(x.att_store)] = me;
            }
            for (int k = 0; k < 9; k++) mem[ATT(k)] = tile[k];   // (the store: every attachment, as LS's STORE_OP_STORE)
            i = j;
            continue;
        }
        switch (c.k) {
        case CK::End: fail("a pass ends that never began"); break;
        case CK::Exec: fail("an execution outside a pass"); break;
        case CK::Draw: case CK::Clear: case CK::QueryBegin: case CK::QueryEnd: fail("a draw or clear outside a pass"); break;
        case CK::Barrier: break;
        default: {
            for (int k = 0; k < 9; k++)
                if (c.att_samples >> k & 1) s.reads[{c.op, code(c.k) * 100000 + ATT(k)}] = get(ATT(k));
            for (int r : c.reads) s.reads[{c.op, code(c.k) * 100000 + r}] = get(r);
            for (int r : c.writes) mem[r] = writer(c);
        }
        }
    }
    for (const auto& [r, v] : mem)
        if (!scratch(r)) s.mem[r] = v;
    return s;
}

// (records are read by their own draw: compared by writer, the slot left out of the key)
int64_t norm_key(int key) {
    const int r = key % 100000;
    return scratch(r) && r != PAY ? key - r + 1000 : key;
}
struct Outcome {
    Recorder plain, batched;
    Seen a, b;
    bool equal = true;
    std::string why;
};
Outcome compare(const std::vector<Op>& ops, int most, int slot_fails, const Faults& f = {}) {
    Outcome o;
    std::vector<std::vector<Cmd>> sa, sb;
    o.plain.store = &sa, o.batched.store = &sb;
    o.batched.on = true, o.batched.most = most, o.batched.slot_fails = slot_fails, o.batched.f = f;
    o.plain.run(ops);
    o.batched.run(ops);
    o.a = execute(o.plain.P, sa), o.b = execute(o.batched.P, sb);
    auto no = [&](const std::string& w) { if (o.equal) o.equal = false, o.why = w; };
    if (!o.a.valid) no("without batching: " + o.a.why);
    if (!o.b.valid) no("with batching: " + o.b.why);
    std::map<std::pair<int, int64_t>, int64_t> ra, rb;
    for (const auto& [k, v] : o.a.reads) ra[{k.first, norm_key(k.second)}] = v;
    for (const auto& [k, v] : o.b.reads) rb[{k.first, norm_key(k.second)}] = v;
    if (ra.size() != rb.size()) no("not the same reads");
    for (const auto& [k, v] : ra) {
        const auto it = rb.find(k);
        if (it == rb.end()) { no("a read only without batching (op " + std::to_string(k.first) + ")"); break; }
        if (it->second != v) {
            no("op " + std::to_string(k.first) + " read " + std::to_string(k.second) + ": " + std::to_string(v) + " without batching, " +
               std::to_string(it->second) + " with");
            break;
        }
    }
    if (o.a.mem != o.b.mem) no("the final memory differs");
    if (o.a.order != o.b.order) no("the draws and clears ran in another order");
    if (o.batched.ends > o.plain.ends) no("more pass ends with batching");
    return o;
}

// ---- named cases ----
Op fb(uint16_t writes = 1 | 1u << 8, bool indirect = false) {
    Op o;
    o.fallback = true, o.indirect = indirect, o.writes = writes;
    return o;
}
Op plain_draw(uint16_t writes = 1 | 1u << 8) {
    Op o;
    o.writes = writes;
    return o;
}
Op kind(OpK k) {
    Op o;
    o.k = k;
    return o;
}

void named() {
    {   // a run of five fallback draws: one pass, four members, four pass ends saved
        const std::vector<Op> ops{fb(), fb(), fb(true ? 1 | 1u << 8 : 0, true), fb(), fb()};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "run of five: %s", r.why.c_str());
        CHECK(r.batched.batches == 1 && r.batched.joined == 4, "run of five: %d batches, %d joined", r.batched.batches, r.batched.joined);
        CHECK(r.plain.ends == 5 && r.batched.ends == 1, "run of five: %d and %d pass ends", r.plain.ends, r.batched.ends);
    }
    {   // ordinary draws between them stay in the pass, in order
        const std::vector<Op> ops{plain_draw(), fb(), plain_draw(), fb(), plain_draw(1), fb()};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "draws between: %s", r.why.c_str());
        CHECK(r.batched.joined == 2 && r.batched.ends == 2, "draws between: %d joined, %d ends", r.batched.joined, r.batched.ends);
    }
    {   // a game barrier, a dispatch, a copy, a part split or a target change between: the batch ends there
        for (OpK k : {OpK::Barrier, OpK::Dispatch, OpK::Copy, OpK::Split, OpK::SetRT}) {
            Op mid = kind(k);
            mid.targets = 1, mid.d_read = 0, mid.d_write = 1;
            const std::vector<Op> ops{fb(), fb(), mid, fb(), fb()};
            const Outcome r = compare(ops, 8, -1);
            CHECK(r.equal, "op %d between: %s", (int)k, r.why.c_str());
            CHECK(r.batched.batches == 2 && r.batched.joined == 2, "op %d between: %d batches, %d joined", (int)k, r.batched.batches,
                  r.batched.joined);
        }
    }
    {   // a counter report and a uniform update between (CPU only): one batch
        const std::vector<Op> ops{fb(), kind(OpK::Report), fb(), fb()};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal && r.batched.batches == 1 && r.batched.joined == 2, "report between: %s", r.why.c_str());
    }
    {   // a draw that writes memory seals the batch: the next fallback draw does not join (an indirect one's conversion already ends
        // the pass: it reads the records that draw may have written), and opens the next batch
        Op m = plain_draw();
        m.memory = true, m.buf_write = 0;
        for (const bool indirect : {false, true}) {
            Op g = fb(1 | 1u << 8, indirect);
            g.ind_buf = 0, g.buf_read = 0;   // (its records and its stages read what the draw wrote)
            const std::vector<Op> ops{fb(), fb(), m, g, fb()};
            const Outcome r = compare(ops, 8, -1);
            CHECK(r.equal, "sealed: %s", r.why.c_str());
            CHECK(r.batched.batches == 2 && r.batched.joined == 2 && r.batched.refused[(int)Refuse::Sealed] == (indirect ? 0 : 1),
                  "sealed (indirect %d): %d batches, %d joined, %d refusals", (int)indirect, r.batched.batches, r.batched.joined,
                  r.batched.refused[(int)Refuse::Sealed]);
        }
    }
    {   // a fallback program that may write memory does not join
        Op m = fb();
        m.memory = true, m.buf_write = 1;
        const std::vector<Op> ops{fb(), m, fb()};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal && r.batched.refused[(int)Refuse::Writes] == 1, "writes: %s", r.why.c_str());
    }
    {   // a fallback draw sampling an attachment written before a virtual split does not join (its dispatches would read it before the
        // pass); one sampling an attachment its own segment wrote ends the pass first, by the hazard rule, as without batching
        Op s = fb(4);
        s.samples = 1;
        const Outcome r = compare({fb(1), fb(2), s, fb(2)}, 8, -1);
        CHECK(r.equal && r.batched.refused[(int)Refuse::Sampled] == 1, "sampled: %s (%d refused)", r.why.c_str(),
              r.batched.refused[(int)Refuse::Sampled]);
        const Outcome r2 = compare({fb(1), s, fb(2)}, 8, -1);
        CHECK(r2.equal && r2.batched.batches == 2 && r2.batched.joined == 1 && r2.batched.refused[(int)Refuse::Sampled] == 0,
              "sampled in its segment: %s (%d batches, %d joined)", r2.why.c_str(), r2.batched.batches, r2.batched.joined);
    }
    {   // a later draw sampling an attachment written before a virtual split: its segment is a pass of its own
        Op d = plain_draw(2);
        d.samples = 1;
        const std::vector<Op> ops{fb(1), fb(4), d, fb(4)};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "read across a split: %s", r.why.c_str());
        CHECK(r.batched.passes == 2, "read across a split: %d passes", r.batched.passes);
    }
    {   // a later draw writing an attachment sampled before a virtual split: likewise
        Op d = plain_draw(4);
        d.samples = 2;
        const std::vector<Op> ops{d, fb(1), plain_draw(2), fb(1)};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "write across a split: %s", r.why.c_str());
    }
    {   // a feedback loop (samples and writes colour 0) after a virtual split, colour 0 written before it
        Op d = plain_draw(1);
        d.samples = 1;
        const std::vector<Op> ops{fb(1), fb(2), d, fb(2)};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "feedback across a split: %s", r.why.c_str());
    }
    {   // a draw writing memory (an attachment as a storage image) after a virtual split
        Op d = plain_draw(0);
        d.memory = true, d.att_store = 0;
        const std::vector<Op> ops{fb(1), fb(1), d, plain_draw(1)};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "storage write across a split: %s", r.why.c_str());
    }
    {   // an indirect fallback draw left out after its conversion: the pass end it owes is made
        Op skip = fb(1, true);
        skip.fail_early = true;
        Op loop = plain_draw(1);
        loop.samples = 1;
        const std::vector<Op> ops{fb(1), skip, loop};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal, "left out after its conversion: %s", r.why.c_str());
        Op late = fb(1);
        late.fail_late = true;
        const Outcome r2 = compare({fb(1), late, loop}, 8, -1);
        CHECK(r2.equal, "left out after its pass end: %s", r2.why.c_str());
    }
    {   // count draws and rotated draws join, each with its own records and commands
        Op c = fb(1, true);
        c.count = true;
        Op t = fb(1, true);
        t.rotated = true;
        const std::vector<Op> ops{fb(1, true), c, t, c};
        const Outcome r = compare(ops, 8, -1);
        CHECK(r.equal && r.batched.joined == 3, "count and rotated: %s (%d joined)", r.why.c_str(), r.batched.joined);
    }
    {   // clears: after a member's draw (a pass of its own, as without batching), and in a segment whose member was left out
        Op cl = kind(OpK::Clear);
        cl.clear_bit = 0;
        Op s = plain_draw(2);
        s.samples = 1;
        Op late = fb(2);
        late.fail_late = true;
        const Outcome r = compare({fb(1), fb(1), cl, fb(1)}, 8, -1);
        CHECK(r.equal, "clear after a member: %s", r.why.c_str());
        const Outcome r2 = compare({fb(2), s, late, cl, fb(2)}, 8, -1);
        CHECK(r2.equal, "clear in a segment: %s", r2.why.c_str());
    }
    {   // occlusion queries begin and end in their draw's segment
        Op q = fb(1);
        q.occ = true;
        const Outcome r = compare({q, q, q}, 8, -1);
        CHECK(r.equal && r.batched.joined == 2, "queries: %s", r.why.c_str());
    }
    {   // the batch full: a new one; a records set refused: the pass ends, the next batch opens
        const std::vector<Op> ops{fb(), fb(), fb(), fb(), fb()};
        const Outcome r = compare(ops, 2, -1);
        CHECK(r.equal && r.batched.batches == 3 && r.batched.refused[(int)Refuse::Members] == 2, "full: %s (%d batches)", r.why.c_str(),
              r.batched.batches);
        const Outcome r2 = compare(ops, 8, 2);
        CHECK(r2.equal && r2.batched.refused[(int)Refuse::Slot] >= 1, "no records set: %s", r2.why.c_str());
    }
    {   // a dispatch sampling an attachment after the batch sees it as stored
        Op d = kind(OpK::Dispatch);
        d.d_tex = 0;
        const Outcome r = compare({fb(1), fb(1), d}, 8, -1);
        CHECK(r.equal, "dispatch after: %s", r.why.c_str());
    }
}

// ---- random streams ----
std::vector<Op> random_stream(std::mt19937& rng, int n) {
    std::uniform_int_distribution<int> pct(0, 99);
    auto bits = [&](int p0, int p1, int p8) {
        uint16_t b = 0;
        if (pct(rng) < p0) b |= 1;
        if (pct(rng) < p1) b |= 2;
        if (pct(rng) < p8) b |= 1u << 8;
        return b;
    };
    std::vector<Op> ops;
    for (int i = 0; i < n; i++) {
        Op o;
        const int r = pct(rng);
        if (r < 72) {
            o.k = OpK::Draw;
            o.fallback = pct(rng) < 60;
            o.indirect = o.fallback && pct(rng) < 55;
            o.count = o.indirect && pct(rng) < 12;
            o.rotated = o.fallback && pct(rng) < 25;
            o.memory = pct(rng) < 7;
            o.writes = bits(80, 30, 50);
            o.samples = bits(10, 10, 10);
            o.stencil = pct(rng) < 10;
            o.tex_read = pct(rng) < 30 ? pct(rng) % 3 : -1;
            o.buf_read = pct(rng) < 40 ? pct(rng) % 3 : -1;
            if (o.memory) {
                o.buf_write = pct(rng) < 60 ? pct(rng) % 3 : -1;
                o.tex_write = pct(rng) < 30 ? pct(rng) % 3 : -1;
                o.att_store = pct(rng) < 25 ? (pct(rng) % 2 ? 8 : pct(rng) % 2) : -1;
            }
            o.fail_early = pct(rng) < 5;
            o.fail_late = o.fallback && pct(rng) < 5;
            o.fail_mid = pct(rng) < 3;
            o.fail_rec = o.fallback && pct(rng) < 3;
            o.occ = pct(rng) < 30;
            o.ind_buf = pct(rng) % 3;
        } else if (r < 77) {
            o.k = OpK::Clear, o.clear_bit = pct(rng) % 3 == 2 ? 8 : pct(rng) % 2;
        } else if (r < 81) {
            o.k = OpK::Barrier;
        } else if (r < 85) {
            o.k = OpK::Dispatch, o.d_read = pct(rng) % 3, o.d_write = pct(rng) < 50 ? pct(rng) % 3 : -1;
            o.d_tex = pct(rng) < 30 ? (pct(rng) % 2 ? 8 : 0) : -1;
        } else if (r < 87) {
            o.k = OpK::Copy, o.d_read = pct(rng) % 3, o.d_write = pct(rng) % 3;
        } else if (r < 93) {
            o.k = OpK::SetRT, o.targets = pct(rng) % 3;
        } else if (r < 95) {
            o.k = OpK::Split;
        } else {
            o.k = OpK::Report;
        }
        ops.push_back(o);
    }
    return ops;
}

struct Totals {
    int64_t streams = 0, plain_ends = 0, batched_ends = 0, joined = 0, batches = 0, real = 0, refused[mesh_batch::kRefusals]{};
};
bool fuzz(uint32_t seed, int streams, const Faults& f, Totals* t, std::string* first) {
    std::mt19937 rng(seed);
    bool all = true;
    for (int s = 0; s < streams; s++) {
        const int n = 10 + (int)(rng() % 70);
        const std::vector<Op> ops = random_stream(rng, n);
        const int most = (int)(rng() % 4 == 0 ? 2 + rng() % 3 : mesh_batch::kMembers);
        const int slot_fails = rng() % 10 == 0 ? 1 + (int)(rng() % 4) : -1;
        const Outcome r = compare(ops, most, slot_fails, f);
        if (t) {
            t->streams++, t->plain_ends += r.plain.ends, t->batched_ends += r.batched.ends, t->joined += r.batched.joined;
            t->batches += r.batched.batches, t->real += r.batched.passes - r.batched.ends;
            for (int i = 0; i < mesh_batch::kRefusals; i++) t->refused[i] += r.batched.refused[i];
        }
        if (!r.equal) {
            if (all && first) *first = "stream " + std::to_string(s) + " of seed " + std::to_string(seed) + ": " + r.why;
            all = false;
        }
    }
    return all;
}

}   // namespace

int main(int argc, char** argv) {
    const int streams = argc > 1 ? std::atoi(argv[1]) : 20000;
    named();
    Totals t;
    std::string first;
    const bool ok = fuzz(20261114u, streams, {}, &t, &first);
    CHECK(ok, "random streams: %s", first.c_str());
    std::printf("random streams: %lld (pass ends %lld without batching, %lld with; %lld batches, %lld draws joined, %lld segments made "
                "passes of their own); refused:",
                (long long)t.streams, (long long)t.plain_ends, (long long)t.batched_ends, (long long)t.batches, (long long)t.joined,
                (long long)t.real);
    for (int i = 1; i < mesh_batch::kRefusals; i++) std::printf(" %s %lld;", mesh_batch::refuse_name((Refuse)i), (long long)t.refused[i]);
    std::printf("\n");
    CHECK(t.joined > t.streams && t.batched_ends < t.plain_ends && t.real > 0, "random streams batched too little to prove anything");
    // (controls: each fault of the model must be caught by the checks above, on the named cases or the streams)
    const struct {
        const char* name;
        Faults f;
    } controls[] = {
        {"members sharing the first's records", {true, false, false, false, false, false}},
        {"segments keeping the pass's targets", {false, true, false, false, false, false}},
        {"held pass ends never made", {false, false, true, false, false, false}},
        {"conversions before a sealed pass", {false, false, false, true, false, false}},
        {"members sampling written attachments", {false, false, false, false, true, false}},
        {"stencil writes not told to the batch", {false, false, false, false, false, true}},
    };
    for (const auto& c : controls) {
        std::string why;
        const bool passed = fuzz(7u, streams / 4 + 200, c.f, nullptr, &why);
        CHECK(!passed, "control not caught: %s", c.name);
        if (!passed) std::printf("control caught: %s (%s)\n", c.name, why.c_str());
    }
    std::printf("%d checks, %d failures\n", checks, failures);
    if (!failures) std::printf("ALL PASS\n");
    return failures ? 1 : 0;
}
