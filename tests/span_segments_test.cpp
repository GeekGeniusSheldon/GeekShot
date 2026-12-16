// The segment planner (gpu/vk/span_segments.h) against brute force: tests/test_span_segments.py compiles and runs this.
// The brute force enumerates every valid cut list (multiples of g, each segment at most the cap, the fewest segments found by
// a breadth-first search) and scores each from the contract's definition in 128-bit arithmetic of its own.
#include "../gpu/vk/span_segments.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

using namespace mkwvk::span_segments;
using u128 = unsigned __int128;

namespace {

constexpr uint64_t KiB = 1ull << 10, MiB = 1ull << 20, GiB = 1ull << 30;
constexpr uint64_t kG = 16 * KiB;
constexpr uint64_t kCap = 41747087360ull;          // MoltenVK 1.4.2 on an M4 Max: maxMemoryAllocationSize = maxBufferSize
constexpr uint64_t kHeap = 0x1000000000ull;        // host/hos.h HOS_HEAP_BASE
constexpr uint64_t kWindow = 1ull << 39;           // host/hos.h HOS_GUEST_SPACE: the 512 GiB guest window

struct Case {
    uint64_t L = 0, H = 0, cap = 0, g = kG;
    std::vector<Demand> d;
    std::vector<uint64_t> prev;
    Weights w;
};

const Case* current = nullptr;
const char* where = "";

void dump() {
    std::printf("  in: %s\n", where);
    if (!current) return;
    const Case& c = *current;
    std::printf("  L=%#llx H=%#llx cap=%llu g=%llu\n", (unsigned long long)c.L, (unsigned long long)c.H,
                (unsigned long long)c.cap, (unsigned long long)c.g);
    for (const Demand& d : c.d)
        std::printf("  demand [%#llx, %#llx) class %d write %d\n", (unsigned long long)d.lo, (unsigned long long)d.hi, int(d.cls),
                    int(d.may_write));
    for (uint64_t p : c.prev) std::printf("  previous %#llx\n", (unsigned long long)p);
    std::printf("  weights gather %llu uniform %llu texel %llu storage %llu piece %llu move %llu\n",
                (unsigned long long)c.w.gather, (unsigned long long)c.w.uniform, (unsigned long long)c.w.texel,
                (unsigned long long)c.w.storage, (unsigned long long)c.w.piece, (unsigned long long)c.w.move);
}

#define CHECK(...) do { if (!(__VA_ARGS__)) { std::printf("FAIL line %d: %s\n", __LINE__, #__VA_ARGS__); dump(); std::exit(1); } } while (0)

uint64_t rng = 0x5e9b1a7d2c4f8e31ull;
uint64_t next() {   // splitmix64: the same cases on every run and both CPUs
    uint64_t z = (rng += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
uint64_t below(uint64_t n) { return n ? next() % n : 0; }

u128 wide(const Cost& c) { return (u128(c.hi) << 64) | c.lo; }

// ---- brute force ----

u128 weight_of(const Demand& d, const Weights& w) {
    const u128 bytes = d.hi - d.lo;
    switch (d.cls) {
    case ConsumerClass::Gather: return u128(w.gather) + bytes * (d.may_write ? 2 : 1);
    case ConsumerClass::Uniform: return w.uniform;
    case ConsumerClass::Texel: return w.texel;
    case ConsumerClass::Storage: return w.storage;
    }
    return 0;
}

struct Score {
    u128 cost = 0;
    uint64_t moved = 0;
    uint64_t straddled[kClasses] = {};
};

std::vector<uint64_t> previous_inside(const Case& c) {   // the previous cuts inside the domain, once each
    std::vector<uint64_t> p;
    for (uint64_t x : c.prev)
        if (c.L < x && x < c.H && std::find(p.begin(), p.end(), x) == p.end()) p.push_back(x);
    return p;
}

// The cost of a list by the contract's definition; fewest is k_min
Score score(const Case& c, const std::vector<uint64_t>& cuts, size_t fewest) {
    Score s;
    for (const Demand& d : c.d) {
        uint64_t in = 0;
        for (uint64_t x : cuts) in += d.lo < x && x < d.hi;
        if (!in) continue;
        s.straddled[size_t(d.cls)]++;
        s.cost += weight_of(d, c.w) + u128(c.w.piece) * (in - 1);
    }
    for (uint64_t x : previous_inside(c)) s.moved += std::find(cuts.begin(), cuts.end(), x) == cuts.end();
    s.cost += u128(c.w.move) * s.moved + u128(c.w.segment) * (cuts.size() + 1 - fewest);
    return s;
}

// At most the cost of every list of `segments` segments that starts with path: the demands path's cuts are inside (later cuts
// only add to them), the previous cuts below its last that it skips, and the segments beyond the fewest
u128 lower(const Case& c, const std::vector<uint64_t>& path, const std::vector<uint64_t>& prev, size_t segments, size_t fewest) {
    u128 lb = u128(c.w.segment) * (segments - fewest);
    for (const Demand& d : c.d) {
        uint64_t in = 0;
        for (uint64_t x : path) in += d.lo < x && x < d.hi;
        if (in) lb += weight_of(d, c.w) + u128(c.w.piece) * (in - 1);
    }
    const uint64_t last = path.empty() ? c.L : path.back();
    for (uint64_t x : prev)
        if (x < last && std::find(path.begin(), path.end(), x) == path.end()) lb += c.w.move;
    return lb;
}

struct Brute {
    size_t fewest = 0, most = 0;   // the segment counts searched: k_min up to the contract's bound
    bool found = false;
    std::vector<uint64_t> best;
    Score score;
    std::vector<std::vector<uint64_t>> seen;              // the values each cut takes over all lists of the fewest segments
    std::vector<std::vector<uint64_t>>* all = nullptr;    // (those lists)
    std::vector<uint64_t> prev;
    uint64_t lists = 0;
};

std::vector<uint64_t> grid(const Case& c) {   // every multiple of g in (L, H)
    std::vector<uint64_t> out;
    for (uint64_t x = (c.L / c.g + 1) * c.g; x < c.H; x += c.g) out.push_back(x);
    return out;
}

size_t fewest(const Case& c, const std::vector<uint64_t>& at) {   // breadth first over the grid
    if (c.H - c.L <= c.cap) return 1;
    std::vector<uint64_t> frontier{c.L};
    for (size_t segs = 2; segs < 100000; segs++) {
        std::vector<uint64_t> reached;
        for (uint64_t x : at)
            for (uint64_t q : frontier)
                if (x > q && x - q <= c.cap) {
                    reached.push_back(x);
                    break;
                }
        if (reached.empty()) return 0;
        for (uint64_t x : reached)
            if (c.H - x <= c.cap) return segs;
        frontier = reached;
    }
    return 0;
}

// Every list of exactly `segments` segments, in lexicographic order. With the fewest, all of them (and the values each cut
// takes); with more, the ones whose lower bound is under the best so far (a list of equal cost and as many or more segments
// comes later in this order, or has more segments, so it loses)
void walk(const Case& c, const std::vector<uint64_t>& at, Brute& b, std::vector<uint64_t>& path, size_t segments) {
    const size_t cuts = segments - 1;
    const bool full = segments == b.fewest;
    if (!full && b.found && lower(c, path, b.prev, segments, b.fewest) >= b.score.cost) return;
    const uint64_t last = path.empty() ? c.L : path.back();
    if (path.size() == cuts) {
        if (c.H - last > c.cap) return;
        b.lists++;
        if (full) {
            for (size_t i = 0; i < cuts; i++) b.seen[i].push_back(path[i]);
            if (b.all) b.all->push_back(path);
        }
        const Score s = score(c, path, b.fewest);
        if (!b.found || s.cost < b.score.cost || (s.cost == b.score.cost && path.size() < b.best.size()) ||
            (s.cost == b.score.cost && path.size() == b.best.size() && path < b.best)) {
            b.found = true;
            b.best = path;
            b.score = s;
        }
        return;
    }
    const uint64_t left = cuts - path.size();   // (cuts still to place, this one included: as many segments after it)
    for (auto it = std::upper_bound(at.begin(), at.end(), last); it != at.end() && *it - last <= c.cap; ++it) {
        if (u128(c.H - *it) > u128(c.cap) * left) continue;
        path.push_back(*it);
        walk(c, at, b, path, segments);
        path.pop_back();
    }
}

// The least list over k_min up to the contract's bound, k_min + min(mu, C0 / segment) capped at kMaxSegments, with mu and C0
// found here from their definitions; `beyond` searches that many counts further too (the bound must not change the answer)
Brute brute(const Case& c, std::vector<std::vector<uint64_t>>* all = nullptr, size_t beyond = 0) {
    Brute b;
    const std::vector<uint64_t> at = grid(c);
    b.fewest = fewest(c, at);
    CHECK(b.fewest);
    b.prev = previous_inside(c);
    b.seen.resize(b.fewest - 1);
    b.all = all;
    std::vector<uint64_t> path;
    walk(c, at, b, path, b.fewest);
    CHECK(b.found);
    std::vector<uint64_t> marks;
    for (const Demand& d : c.d) {
        const u128 m = (u128(d.hi) + c.g - 1) / c.g * c.g;
        if (m > c.L && m < c.H && std::find(marks.begin(), marks.end(), uint64_t(m)) == marks.end()) marks.push_back(uint64_t(m));
    }
    for (uint64_t x : b.prev)
        if (x % c.g == 0 && std::find(marks.begin(), marks.end(), x) == marks.end()) marks.push_back(x);
    b.most = b.fewest + marks.size();
    if (c.w.segment) b.most = size_t(std::min<u128>(b.most, b.fewest + b.score.cost / c.w.segment));
    b.most = std::min(b.most, kMaxSegments);
    const size_t top = std::min(b.most + beyond, at.size() + 1);
    for (size_t k = b.fewest + 1; k <= top; k++) walk(c, at, b, path, k);
    for (auto& s : b.seen) {
        std::sort(s.begin(), s.end());
        s.erase(std::unique(s.begin(), s.end()), s.end());
    }
    return b;
}

// A second oracle with no candidate set and no bound: a DP over every multiple of g and every count of segments, the least
// (cost, segments) and then the lowest list
std::vector<uint64_t> every_count(const Case& c) {
    const std::vector<uint64_t> at = grid(c), prev = previous_inside(c);
    const size_t n = at.size();
    auto inside = [](const Demand& d, uint64_t x) { return d.lo < x && x < d.hi; };
    auto skipped = [&](uint64_t a, uint64_t b) {
        u128 s = 0;
        for (uint64_t x : prev)
            if (a < x && x < b) s += c.w.move;
        return s;
    };
    auto edge = [&](size_t u, size_t v) {   // (u == n: from L)
        u128 s = u128(c.w.segment) + skipped(u == n ? c.L : at[u], at[v]);
        for (const Demand& d : c.d)
            if (inside(d, at[v])) s += u < n && inside(d, at[u]) ? u128(c.w.piece) : weight_of(d, c.w);
        return s;
    };
    std::vector<u128> cost(n + 1);
    std::vector<uint64_t> cuts(n + 1);
    std::vector<bool> ok(n + 1);
    auto solve = [&](size_t u) {   // (u == n: from L)
        const uint64_t from = u == n ? c.L : at[u];
        bool any = false;
        if (c.H - from <= c.cap) cost[u] = skipped(from, c.H), cuts[u] = 0, any = true;
        for (size_t v = u == n ? 0 : u + 1; v < n && at[v] - from <= c.cap; v++) {
            if (!ok[v]) continue;
            const u128 x = edge(u, v) + cost[v];
            if (!any || x < cost[u] || (x == cost[u] && cuts[v] + 1 < cuts[u])) cost[u] = x, cuts[u] = cuts[v] + 1, any = true;
        }
        ok[u] = any;
    };
    for (size_t u = n; u-- > 0;) solve(u);
    solve(n);
    CHECK(ok[n]);
    std::vector<uint64_t> out;
    for (size_t u = n; cuts[u];) {
        const uint64_t from = u == n ? c.L : at[u];
        size_t v = u == n ? 0 : u + 1;
        while (v < n && !(ok[v] && at[v] - from <= c.cap && cuts[v] + 1 == cuts[u] && edge(u, v) + cost[v] == cost[u])) v++;
        CHECK(v < n);
        out.push_back(at[v]);
        u = v;
    }
    return out;
}

// ---- properties ----

// Segments at most the cap, disjoint, adjacent and covering the domain, cuts multiples of g; pieces() of the whole domain
// gives exactly those segments
void invariants(uint64_t L, uint64_t H, uint64_t cap, uint64_t g, const std::vector<uint64_t>& cuts) {
    std::vector<Piece> seg;
    uint64_t at = L;
    for (size_t i = 0; i <= cuts.size(); i++) {
        const uint64_t end = i < cuts.size() ? cuts[i] : H;
        if (i < cuts.size()) CHECK(cuts[i] % g == 0);
        CHECK(at < end && end - at <= cap);
        seg.push_back(Piece{at, end, 0, uint32_t(i)});
        at = end;
    }
    CHECK(at == H);
    CHECK(check_cuts(L, H, cap, g, cuts) == Status::Ok);
    size_t n = 0;
    CHECK(pieces(L, H, cuts, L, H, [&](const Piece& p) {
              CHECK(n < seg.size() && p.lo == seg[n].lo && p.hi == seg[n].hi && p.offset == 0 && p.segment == n);
              n++;
          }) == Status::Ok);
    CHECK(n == seg.size());
}

std::vector<uint64_t> lows(const std::vector<Window>& w) {
    std::vector<uint64_t> out;
    for (const Window& x : w) out.push_back(x.lo);
    return out;
}

Plan run(const Case& c) { return plan(c.L, c.H, c.cap, c.g, c.d, c.prev, c.w); }

uint64_t compared = 0, enumerated = 0;

uint64_t extra_plans = 0, oracle_plans = 0;

// The plan equals the brute force's least list over the same segment counts (and, with `oracle`, the DP over every count),
// and the windows are exactly the values lists of the fewest segments take
Plan compare(const Case& c, std::vector<std::vector<uint64_t>>* all = nullptr, bool oracle = false, size_t beyond = 0) {
    current = &c;
    const Plan p = run(c);
    CHECK(p.ok());
    invariants(c.L, c.H, c.cap, c.g, p.cuts);
    const Brute b = brute(c, all, beyond);
    CHECK(b.found);
    CHECK(p.cuts.size() + 1 >= b.fewest && p.cuts.size() + 1 <= b.most);
    {   // the fewest segments: ceil(span / cap) with every end and the cap aligned, at most one more with only the cap aligned
        const uint64_t span = c.H - c.L, least = span / c.cap + (span % c.cap != 0);
        if (c.cap % c.g == 0) CHECK(b.fewest == least || (b.fewest == least + 1 && (c.L % c.g || c.H % c.g)));
    }
    CHECK(p.cuts == b.best);
    CHECK(wide(p.cost) == b.score.cost);
    CHECK(p.moved == b.score.moved);
    CHECK(p.extra == p.cuts.size() + 1 - b.fewest);
    for (size_t i = 0; i < kClasses; i++) CHECK(p.straddled[i] == b.score.straddled[i]);
    if (oracle) {
        CHECK(every_count(c) == p.cuts);
        oracle_plans++;
    }
    std::vector<Window> win;
    CHECK(windows(c.L, c.H, c.cap, c.g, win) == Status::Ok);
    CHECK(win.size() + 1 == b.fewest);
    for (size_t i = 0; i < win.size(); i++) {
        const std::vector<uint64_t>& s = b.seen[i];
        CHECK(win[i].lo % c.g == 0 && win[i].hi % c.g == 0 && win[i].lo <= win[i].hi);
        CHECK(!s.empty() && s.front() == win[i].lo && s.back() == win[i].hi && s.size() == (win[i].hi - win[i].lo) / c.g + 1);
        if (!p.extra) CHECK(p.cuts[i] >= win[i].lo && p.cuts[i] <= win[i].hi);
        if (i) CHECK(win[i - 1].hi < win[i].lo);
    }
    compared++;
    enumerated += b.lists;
    extra_plans += p.extra != 0;
    current = nullptr;
    return p;
}

uint64_t aligned(uint64_t x, uint64_t a) { return x / a * a; }

// A random domain, demands, previous cuts and weights. Spans reach max_span; endpoints are 16 KiB, 4 KiB (Rosetta's import
// alignment) or byte aligned
Case random_case(uint64_t cap, uint64_t max_span) {
    Case c;
    c.cap = cap;
    static const uint64_t units[] = {16 * KiB, 4 * KiB, 1};
    const uint64_t unit = units[below(3)];
    const uint64_t bases[] = {0, kHeap, 0x7f00000000ull, kWindow - 64 * cap};
    const uint64_t at = bases[below(4)];   // (one draw per statement: the same cases whatever the compiler's order)
    c.L = aligned(at + below(4 * kG), unit);
    c.H = c.L + std::max(unit, aligned(1 + below(max_span), unit));
    const uint64_t span = c.H - c.L;
    for (uint64_t n = below(9); n--;) {
        const uint64_t a = units[below(3)];
        uint64_t lo = c.L + below(span), len;
        switch (below(4)) {
        case 0: len = 1 + below(kG); break;
        case 1: len = 1 + below(cap); break;
        case 2: len = 1 + below(span); break;
        default: len = c.H - lo; break;
        }
        uint64_t hi = lo + std::min(len, c.H - lo);
        if (lo - lo % a >= c.L) lo -= lo % a;
        if (hi % a && hi + (a - hi % a) <= c.H) hi += a - hi % a;
        c.d.push_back(Demand{lo, hi, ConsumerClass(below(kClasses)), below(2) == 1});
    }
    switch (below(3)) {
    case 0: break;
    case 1:
        for (uint64_t n = below(span / cap + 3); n--;) c.prev.push_back(aligned(c.L + below(span), kG));
        break;
    default:   // also values a plan ignores or cannot keep: outside the domain, not multiples of g, repeated
        for (uint64_t n = below(6); n--;) {
            const uint64_t x = c.L + below(span);
            c.prev.push_back(below(2) ? aligned(x, kG) : x);
        }
        c.prev.push_back(c.L);
        c.prev.push_back(c.H);
        c.prev.push_back(c.H + kG);
        if (!c.prev.empty()) c.prev.push_back(c.prev[0]);
        break;
    }
    // (the brute force searches up to k_min + min(mu, C0 / segment) segments: with many multiples of g in the domain, a small
    // segment weight would make that search too long, so there the weight keeps it to a few counts)
    const bool small_grid = span / kG <= 16;
    switch (below(3)) {
    case 0: break;   // production weights
    case 1:          // small: many ties, so the lowest-address rule decides
        c.w = Weights{below(4), below(4), below(4), below(4), below(3), below(5), below(4)};
        if (!small_grid) c.w.segment = 1ull << 40;
        break;
    default: {
        auto any = [] { return below(3) ? 0 : 1ull << below(40); };
        c.w = Weights{any(), any(), any(), any(), any(), any(), any()};
        if (!small_grid) c.w.segment = std::max<uint64_t>(c.w.segment, 1ull << 40);
        break;
    }
    }
    return c;
}

// ---- sections ----

void refusals() {
    where = "refusals";
    const std::vector<Demand> none;
    const std::vector<uint64_t> no_prev;
    std::vector<Window> win{{1, 2}};
    auto refused = [&](uint64_t L, uint64_t H, uint64_t cap, uint64_t g, const std::vector<Demand>& d, Status want) {
        const Plan p = plan(L, H, cap, g, d, no_prev);
        CHECK(p.status == want && p.cuts.empty() && !p.ok());
    };
    refused(0, 1 * MiB, 64 * KiB, 0, none, Status::BadGranularity);
    refused(0, 1 * MiB, 64 * KiB, 12 * KiB, none, Status::BadGranularity);
    refused(0, 1 * MiB, 64 * KiB, (16 * KiB) | 1, none, Status::BadGranularity);
    refused(0, 1 * MiB, 8 * KiB, 16 * KiB, none, Status::CapBelowGranularity);
    refused(0, 1 * MiB, 0, 16 * KiB, none, Status::CapBelowGranularity);
    refused(1 * MiB, 1 * MiB, 64 * KiB, kG, none, Status::EmptyDomain);
    refused(2 * MiB, 1 * MiB, 64 * KiB, kG, none, Status::EmptyDomain);
    refused(0, 1 * MiB, 64 * KiB, kG, {Demand{100, 100, ConsumerClass::Storage, false}}, Status::BadDemand);
    refused(0, 1 * MiB, 64 * KiB, kG, {Demand{200, 100, ConsumerClass::Storage, false}}, Status::BadDemand);
    refused(4096, 1 * MiB, 64 * KiB, kG, {Demand{0, 8192, ConsumerClass::Gather, false}}, Status::BadDemand);
    refused(0, 1 * MiB, 64 * KiB, kG, {Demand{0, 1 * MiB + 1, ConsumerClass::Gather, false}}, Status::BadDemand);
    refused(0, 1 * MiB, 64 * KiB, kG, {Demand{0, 4096, ConsumerClass(7), false}}, Status::BadDemand);
    // the domain's segment count: kMaxSegments is allowed, one more refused
    refused(0, (kMaxSegments + 1) * kG, kG, kG, none, Status::TooManySegments);
    refused(0, UINT64_MAX, kCap, kG, none, Status::TooManySegments);
    refused(0, kWindow, 64 * KiB, kG, none, Status::TooManySegments);
    {
        const Plan p = plan(0, kMaxSegments * kG, kG, kG, none, no_prev);
        CHECK(p.ok() && p.cuts.size() == kMaxSegments - 1);
        invariants(0, kMaxSegments * kG, kG, kG, p.cuts);
    }
    CHECK(windows(0, 1 * MiB, 64 * KiB, 0, win) == Status::BadGranularity && win.empty());
    CHECK(windows(0, (kMaxSegments + 1) * kG, kG, kG, win) == Status::TooManySegments && win.empty());
    CHECK(windows(0, kMaxSegments * kG, kG, kG, win) == Status::Ok && win.size() == kMaxSegments - 1);
    CHECK(windows(0, 0, 64 * KiB, kG, win) == Status::EmptyDomain && win.empty());
    // check_cuts
    const std::vector<uint64_t> good{48 * KiB}, odd{40 * KiB + 1}, wide_gap{16 * KiB}, flat{48 * KiB, 48 * KiB},
        down{64 * KiB, 48 * KiB}, at_l{0}, at_h{96 * KiB};
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, good) == Status::Ok);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, odd) == Status::BadCuts);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, wide_gap) == Status::BadCuts);   // ([16K, 96K) is 80 KiB)
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, flat) == Status::BadCuts);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, down) == Status::BadCuts);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, at_l) == Status::BadCuts);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, at_h) == Status::BadCuts);
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, kG, no_prev) == Status::BadCuts);   // (one 96 KiB segment)
    CHECK(check_cuts(0, 96 * KiB, 64 * KiB, 3, good) == Status::BadGranularity);
    // pieces and texel_pieces refuse before any call
    int calls = 0;
    auto count = [&](const auto&) { calls++; };
    CHECK(pieces(0, 96 * KiB, flat, 0, 4096, count) == Status::BadCuts);
    CHECK(pieces(0, 96 * KiB, down, 0, 4096, count) == Status::BadCuts);
    CHECK(pieces(0, 96 * KiB, at_l, 0, 4096, count) == Status::BadCuts);
    CHECK(pieces(0, 96 * KiB, at_h, 0, 4096, count) == Status::BadCuts);
    CHECK(pieces(96 * KiB, 96 * KiB, no_prev, 0, 4096, count) == Status::BadCuts);
    CHECK(pieces(0, 96 * KiB, good, 4096, 4096, count) == Status::OutsideDomain);
    CHECK(pieces(0, 96 * KiB, good, 8192, 4096, count) == Status::OutsideDomain);
    CHECK(pieces(4096, 96 * KiB, good, 0, 8192, count) == Status::OutsideDomain);
    CHECK(pieces(0, 96 * KiB, good, 0, 96 * KiB + 1, count) == Status::OutsideDomain);
    CHECK(texel_pieces(0, 96 * KiB, flat, 0, 1, 12, 100, false, count) == Status::BadCuts);
    CHECK(texel_pieces(0, 96 * KiB, good, 0, 1, 0, 100, false, count) == Status::BadElement);
    CHECK(texel_pieces(0, 96 * KiB, good, 0, 1, 12, 0, false, count) == Status::BadElement);
    CHECK(texel_pieces(0, 96 * KiB, good, 0, 0, 12, 100, false, count) == Status::OutsideDomain);
    CHECK(texel_pieces(4096, 96 * KiB, good, 0, 1, 12, 100, false, count) == Status::OutsideDomain);
    CHECK(texel_pieces(0, 96 * KiB, good, 96 * KiB, 1, 12, 100, false, count) == Status::OutsideDomain);
    CHECK(texel_pieces(0, 96 * KiB, good, 96 * KiB - 11, 1, 12, 100, false, count) == Status::OutsideDomain);
    CHECK(texel_pieces(0, 96 * KiB, good, 0, UINT64_MAX, 12, 100, false, count) == Status::OutsideDomain);   // (no wrap)
    CHECK(texel_pieces(0, 96 * KiB, good, 0, 8193, 12, 100, false, count) == Status::OutsideDomain);
    CHECK(texel_pieces(0, 96 * KiB, good, 48 * KiB - 4, 2, 12, 100, true, count) == Status::WrittenSeam);
    CHECK(calls == 0);
    CHECK(texel_pieces(0, 96 * KiB, good, 4, 8191, 12, 100000, false, count) == Status::Ok && calls == 3);   // (run, seam, run)
    calls = 0;
    CHECK(texel_pieces(0, 96 * KiB, good, 0, 8192, 12, 100000, false, count) == Status::Ok && calls == 2);   // (48 KiB: a boundary)
}

void cost_arithmetic() {
    where = "128-bit cost";
    for (int i = 0; i < 200000; i++) {
        Cost c;
        u128 want = 0;
        for (int k = 0; k < 4; k++) {
            const uint64_t v = below(4) ? next() : UINT64_MAX, n = below(3) ? next() : below(5000);
            if (below(2)) {
                c.add(v);
                want += v;
            } else {
                c.add_times(v, n);
                want += u128(v) * n;
            }
        }
        CHECK(wide(c) == want);
        Cost d;
        d.add(c);
        d.add(c);
        CHECK(wide(d) == want * 2);
        CHECK((c < d) == (want < want * 2) && (d < c) == (want * 2 < want));   // (both modulo 2^128 when four products pass it)
    }
}

// Windows by the design's formula when L, H and cap are multiples of g, in 128 bits of the test's own
void design_windows() {
    where = "design windows";
    for (int i = 0; i < 20000; i++) {
        const uint64_t cap = (1 + below(i % 2 ? 64 : 2548040)) * kG;
        const uint64_t L = aligned(below(kWindow), kG), span = (1 + below(20 * (cap / kG))) * kG;
        const uint64_t H = L + span, k = (span + cap - 1) / cap;
        std::vector<Window> win;
        const Status s = windows(L, H, cap, kG, win);
        if (k > kMaxSegments) {
            CHECK(s == Status::TooManySegments);
            continue;
        }
        CHECK(s == Status::Ok && win.size() == k - 1);
        for (uint64_t j = 1; j < k; j++) {
            CHECK(u128(win[j - 1].lo) == u128(H) - u128(k - j) * cap);
            CHECK(u128(win[j - 1].hi) == u128(L) + u128(j) * cap);
        }
    }
}

// A = [0, 32 GiB), B = [16, 48 GiB), the real cap: the window is [9.12, 38.88] GiB and every cut splits A or B
void worked_example() {
    for (const uint64_t base : {uint64_t(0), kHeap}) {
        where = base ? "48 GiB example at the heap base" : "48 GiB example";
        const uint64_t L = base, H = base + 48 * GiB, lo = base + 48 * GiB - kCap, hi = base + kCap;
        CHECK(48 * GiB - kCap == 9792520192ull && kCap % kG == 0);
        std::vector<Window> win;
        CHECK(windows(L, H, kCap, kG, win) == Status::Ok);
        CHECK(win.size() == 1 && win[0].lo == lo && win[0].hi == hi);
        auto two = [&](ConsumerClass a, bool aw, ConsumerClass b, bool bw) {
            return std::vector<Demand>{{base, base + 32 * GiB, a, aw}, {base + 16 * GiB, base + 48 * GiB, b, bw}};
        };
        const std::vector<uint64_t> none;
        const Weights w;
        auto one = [&](const Plan& p, uint64_t cut) {
            CHECK(p.ok() && p.cuts.size() == 1 && p.cuts[0] == cut);
            invariants(L, H, kCap, kG, p.cuts);
        };
        {   // A storage, B gathered: avoid B, so at most 16 GiB; the lowest such is the window's bottom, B whole above it
            const auto d = two(ConsumerClass::Storage, false, ConsumerClass::Gather, false);
            Plan p = plan(L, H, kCap, kG, d, none);
            one(p, lo);
            CHECK(p.straddled[size_t(ConsumerClass::Storage)] == 1 && p.straddled[size_t(ConsumerClass::Gather)] == 0);
            CHECK(p.cost == Cost{0, w.storage} && p.moved == 0);
            CHECK(H - p.cuts[0] == kCap);   // (the second segment is exactly the cap)
            std::vector<Piece> got;
            CHECK(pieces(L, H, p.cuts, base, base + 32 * GiB, [&](const Piece& x) { got.push_back(x); }) == Status::Ok);
            CHECK(got.size() == 2 && got[0].lo == base && got[0].hi == lo && got[0].segment == 0 && got[0].offset == 0);
            CHECK(got[1].lo == lo && got[1].hi == base + 32 * GiB && got[1].segment == 1 && got[1].offset == 0);
            got.clear();
            CHECK(pieces(L, H, p.cuts, base + 16 * GiB, H, [&](const Piece& x) { got.push_back(x); }) == Status::Ok);
            CHECK(got.size() == 1 && got[0].segment == 1 && got[0].offset == 16 * GiB - (lo - base));
            // a previous cut at 16 GiB costs the same and moves nothing: kept
            const std::vector<uint64_t> at16{base + 16 * GiB};
            p = plan(L, H, kCap, kG, d, at16);
            one(p, base + 16 * GiB);
            CHECK(p.moved == 0 && p.cost == Cost{0, w.storage});
            // a previous cut at 20 GiB splits both: gathering 32 GiB costs more than a handoff, so it moves
            const std::vector<uint64_t> at20{base + 20 * GiB};
            p = plan(L, H, kCap, kG, d, at20);
            one(p, lo);
            CHECK(p.moved == 1 && wide(p.cost) == u128(w.storage) + w.move);
            // unless moving costs more than that gather
            Weights stay;
            stay.move = 64 * GiB;
            p = plan(L, H, kCap, kG, d, at20, stay);
            one(p, base + 20 * GiB);
            CHECK(p.moved == 0 && wide(p.cost) == u128(stay.storage) + stay.gather + 32 * GiB);
        }
        one(plan(L, H, kCap, kG, two(ConsumerClass::Gather, false, ConsumerClass::Storage, false), none), base + 32 * GiB);
        one(plan(L, H, kCap, kG, two(ConsumerClass::Texel, false, ConsumerClass::Uniform, false), none), lo);
        one(plan(L, H, kCap, kG, two(ConsumerClass::Uniform, false, ConsumerClass::Texel, false), none), base + 32 * GiB);
        one(plan(L, H, kCap, kG, two(ConsumerClass::Storage, false, ConsumerClass::Storage, true), none), lo);
        // both gathered, 32 GiB each: equal, so the lowest; scattering A back as well makes B the one to cut
        one(plan(L, H, kCap, kG, two(ConsumerClass::Gather, false, ConsumerClass::Gather, false), none), lo);
        one(plan(L, H, kCap, kG, two(ConsumerClass::Gather, true, ConsumerClass::Gather, false), none), base + 32 * GiB);
        // a 12-byte texel view whose element 4 the cut splits: run, seam, run
        std::vector<TexelPiece> tp;
        const std::vector<uint64_t> cut{lo};
        CHECK(texel_pieces(L, H, cut, lo - 52, 1000, 12, UINT64_MAX, false, [&](const TexelPiece& t) { tp.push_back(t); }) ==
              Status::Ok);
        CHECK(tp.size() == 3);
        CHECK(!tp[0].seam && tp[0].first == 0 && tp[0].count == 4 && tp[0].segment == 0 && tp[0].offset == lo - 52 - base);
        CHECK(tp[1].seam && tp[1].first == 4 && tp[1].count == 1 && tp[1].lo == lo - 4 && tp[1].segment == 0);
        CHECK(!tp[2].seam && tp[2].first == 5 && tp[2].count == 995 && tp[2].segment == 1 && tp[2].offset == 8);
        CHECK(texel_pieces(L, H, cut, lo - 52, 1000, 12, UINT64_MAX, true, [&](const TexelPiece&) { CHECK(false); }) ==
              Status::WrittenSeam);
        CHECK(texel_pieces(L, H, cut, lo - 64, 1000, 16, UINT64_MAX, true, [&](const TexelPiece& t) { CHECK(!t.seam); }) ==
              Status::Ok);
    }
}

// The 512 GiB guest window at the real cap: 14 segments, each window 32.3 GiB wide; and domains at the top of the u64 range
void real_scale() {
    where = "512 GiB window";
    const uint64_t L = 0, H = kWindow;
    std::vector<Window> win;
    CHECK(windows(L, H, kCap, kG, win) == Status::Ok && win.size() == 13);
    for (size_t i = 0; i < 13; i++) CHECK(win[i].lo == H - (13 - i) * kCap && win[i].hi == (i + 1) * kCap);
    const std::vector<Demand> none;
    const std::vector<uint64_t> no_prev;
    Plan p = plan(L, H, kCap, kG, none, no_prev);
    CHECK(p.ok() && p.cuts == lows(win) && p.cost == Cost{});
    invariants(L, H, kCap, kG, p.cuts);
    std::vector<uint64_t> highs;
    for (const Window& x : win) highs.push_back(x.hi);
    p = plan(L, H, kCap, kG, none, highs);
    CHECK(p.ok() && p.cuts == highs && p.moved == 0);
    // a 2 GiB gathered index extent over cut 4's lowest: cuts 0-4 rise by 1 GiB (each segment within the cap of the next)
    const std::vector<Demand> idx{{win[4].lo - GiB, win[4].lo + GiB, ConsumerClass::Gather, false}};
    p = plan(L, H, kCap, kG, idx, no_prev);
    CHECK(p.ok() && p.cuts.size() == 13 && p.cost == Cost{});
    for (size_t i = 0; i < 13; i++) CHECK(p.cuts[i] == win[i].lo + (i <= 4 ? GiB : 0));
    invariants(L, H, kCap, kG, p.cuts);
    // and a written 8 GiB storage buffer over cut 9's lowest: cut 9 rises 4 GiB past it, so do cuts 0-8, over the extent too
    std::vector<Demand> both = idx;
    both.push_back(Demand{win[9].lo - 4 * GiB, win[9].lo + 4 * GiB, ConsumerClass::Storage, true});
    p = plan(L, H, kCap, kG, both, no_prev);
    CHECK(p.ok() && p.cuts.size() == 13 && p.cost == Cost{});
    for (size_t i = 0; i < 13; i++) CHECK(p.cuts[i] == win[i].lo + (i <= 9 ? 4 * GiB : 0));
    invariants(L, H, kCap, kG, p.cuts);
    // the same storage buffer from the previous cuts (the window highs): kept, nothing cut
    p = plan(L, H, kCap, kG, both, highs);
    CHECK(p.ok() && p.cuts == highs && p.cost == Cost{});

    where = "domains at the top of the u64 range";
    for (const uint64_t top : {UINT64_MAX, UINT64_MAX - 4095, UINT64_MAX - kG + 1}) {
        const uint64_t lo = top - kWindow;
        CHECK(windows(lo, top, kCap, kG, win) == Status::Ok && win.size() == 13);
        // cap is a multiple of g, so the windows are the design's, rounded inward to g, in 128 bits
        for (size_t i = 0; i < 13; i++) {
            const u128 a = u128(top) - u128(13 - i) * kCap, b = u128(lo) + u128(i + 1) * kCap;
            CHECK(u128(win[i].lo) == (a + kG - 1) / kG * kG && u128(win[i].hi) == b / kG * kG);
        }
        const std::vector<Demand> d{{top - 3 * GiB, top, ConsumerClass::Gather, true}, {lo, lo + 40 * GiB, ConsumerClass::Texel, false}};
        p = plan(lo, top, kCap, kG, d, no_prev);
        CHECK(p.ok() && p.cuts.size() == 13);
        invariants(lo, top, kCap, kG, p.cuts);
        CHECK(p.straddled[0] == 0);   // (the last segment can start below the gathered tail)
    }
    // the whole u64 range in four segments of at most 2^62
    for (const uint64_t cap : {1ull << 62, (1ull << 62) + kG, 3ull << 61}) {
        p = plan(0, UINT64_MAX, cap, kG, none, no_prev);
        CHECK(p.ok());
        invariants(0, UINT64_MAX, cap, kG, p.cuts);
    }
    // one forced cut at 2^63, through eight demands of 2^64 - 1 bytes gathered and scattered back: the cost passes 2^64
    {
        const uint64_t cap = 1ull << 63;
        CHECK(windows(0, UINT64_MAX, cap, kG, win) == Status::Ok && win.size() == 1 && win[0].lo == cap && win[0].hi == cap);
        std::vector<Demand> d(8, Demand{0, UINT64_MAX, ConsumerClass::Gather, true});
        const std::vector<uint64_t> moved{cap - kG, cap + kG};
        p = plan(0, UINT64_MAX, cap, kG, d, moved);
        CHECK(p.ok() && p.cuts.size() == 1 && p.cuts[0] == cap && p.moved == 2 && p.straddled[0] == 8);
        const Weights w;
        CHECK(wide(p.cost) == 8 * (u128(w.gather) + 2 * u128(UINT64_MAX)) + 2 * u128(w.move));
        CHECK(p.cost.hi > 0);
    }
}

// Random domains, demands, previous cuts and weights at the four caps, each against the brute force; then each plan's cuts
// as the previous cuts of a grown or changed domain
void randomized() {
    struct Size {
        uint64_t cap, max_span;
        int cases;
        const char* name;
    };
    const Size sizes[] = {{48 * KiB, 14 * 48 * KiB, 4000, "random, cap 48 KiB"},
                          {64 * KiB, 10 * 64 * KiB, 4000, "random, cap 64 KiB"},
                          {96 * KiB, 8 * 96 * KiB, 3000, "random, cap 96 KiB"},
                          {1 * MiB, 2 * MiB + 600 * KiB, 1500, "random, cap 1 MiB"},
                          // (beyond the four: caps that are not multiples of g, as max_import_size need not be)
                          {40 * KiB + 3, 14 * 40 * KiB, 1500, "random, cap 40 KiB + 3"},
                          {100000, 10 * 100000, 1500, "random, cap 100,000"}};
    for (const Size& s : sizes) {
        where = s.name;
        for (int i = 0; i < s.cases; i++) {
            Case c = random_case(s.cap, s.max_span);
            const Plan p = compare(c, nullptr, (c.H - c.L) / kG <= 24);
            // the same with the demands and previous cuts in another order
            Case shuffled = c;
            for (size_t k = shuffled.d.size(); k > 1; k--) std::swap(shuffled.d[k - 1], shuffled.d[below(k)]);
            for (size_t k = shuffled.prev.size(); k > 1; k--) std::swap(shuffled.prev[k - 1], shuffled.prev[below(k)]);
            current = &shuffled;
            const Plan q = run(shuffled);
            CHECK(q.ok() && q.cuts == p.cuts && q.cost == p.cost && q.moved == p.moved);
            current = nullptr;
            // the next admission: the domain grows at either end or not, demands change, these cuts are the previous ones
            Case n = c;
            n.prev = p.cuts;
            const uint64_t step = below(2) ? kG : 4 * KiB;
            const uint64_t grow = below(3) ? aligned(below(s.cap), step) : 0;
            if (below(2) && n.L >= grow) n.L -= grow;
            else n.H += grow;
            if (!n.d.empty() && below(2)) n.d.erase(n.d.begin() + below(n.d.size()));
            if (below(2)) {
                const uint64_t lo = n.L + below(n.H - n.L);
                n.d.push_back(Demand{lo, lo + 1 + below(n.H - lo), ConsumerClass(below(kClasses)), below(2) == 1});
            }
            compare(n, nullptr, (n.H - n.L) / kG <= 24);
        }
    }
}

// Every single demand (4 KiB steps, every class; a gather also with a segment priced under it) in small domains, against the
// brute force and the DP over every count
void exhaustive_single() {
    for (const uint64_t cap : {48 * KiB, 64 * KiB}) {
        where = cap == 48 * KiB ? "exhaustive single demand, cap 48 KiB" : "exhaustive single demand, cap 64 KiB";
        for (const uint64_t base : {kHeap, kHeap + 4 * KiB, kHeap + 8 * KiB, kHeap + 12 * KiB})
            for (uint64_t span = cap + 4 * KiB; span <= 3 * cap; span += 4 * KiB)
                for (uint64_t lo = base; lo < base + span; lo += 4 * KiB)
                    for (uint64_t hi = lo + 4 * KiB; hi <= base + span; hi += 4 * KiB)
                        for (int k = 0; k < 6; k++) {
                            Case c;
                            c.cap = cap;
                            c.L = base;
                            c.H = base + span;
                            const ConsumerClass cls = k >= 4 ? ConsumerClass::Gather : ConsumerClass(k);
                            c.d.push_back(Demand{lo, hi, cls, k == 4});
                            if (k == 5) c.w.segment = 1ull << 12;
                            compare(c, nullptr, true);
                        }
    }
}

// Existing cuts are kept when feasible: with no demands, every valid list given as the previous cuts comes back unchanged
// (also among values it ignores), and with no cost to moving the lowest list comes back
void stability() {
    const uint64_t caps[] = {48 * KiB, 64 * KiB, 96 * KiB, 1 * MiB};
    for (const uint64_t cap : caps) {
        where = "previous cuts kept";
        for (const uint64_t off : {uint64_t(0), 4 * KiB, 12 * KiB})
            for (const uint64_t span : {cap + kG, 2 * cap - 4 * KiB, 2 * cap + 20 * KiB, 3 * cap - kG}) {
                Case c;
                c.cap = cap;
                c.L = kHeap + off;
                c.H = c.L + span;
                std::vector<std::vector<uint64_t>> all;
                compare(c, &all);
                CHECK(!all.empty());
                std::vector<Window> win;
                CHECK(windows(c.L, c.H, cap, kG, win) == Status::Ok);
                for (const std::vector<uint64_t>& s : all) {
                    Case k = c;
                    k.prev = s;
                    current = &k;
                    Plan p = run(k);
                    CHECK(p.ok() && p.cuts == s && p.moved == 0 && p.cost == Cost{});
                    k.prev.push_back(c.L);
                    k.prev.push_back(c.H);
                    k.prev.push_back(s[0] + 1);
                    k.prev.push_back(s[0]);
                    p = run(k);
                    CHECK(p.ok() && p.cuts == s && p.moved == 1);   // (s[0] + 1 is inside but no multiple of g: never kept)
                    k.prev = s;
                    k.w.move = 0;
                    p = run(k);
                    CHECK(p.ok() && p.cuts == lows(win) && p.cost == Cost{});
                    current = nullptr;
                }
            }
    }
    where = "a kept cut through a demand";
    Case c;
    c.cap = 64 * KiB;
    c.L = 0;
    c.H = 96 * KiB;
    c.prev = {48 * KiB};
    c.d = {Demand{40 * KiB, 56 * KiB, ConsumerClass::Storage, false}};
    Plan p = compare(c);
    CHECK(p.cuts == std::vector<uint64_t>{48 * KiB} && p.moved == 0);   // (a storage piece array costs less than a handoff)
    c.d[0].cls = ConsumerClass::Gather;
    p = compare(c);
    CHECK(p.cuts == std::vector<uint64_t>{48 * KiB} && p.moved == 0);   // (1 MiB + 16 KiB gathered < 1 GiB)
    c.w.gather = 1ull << 31;
    p = compare(c);
    CHECK(p.cuts == std::vector<uint64_t>{32 * KiB} && p.moved == 1);   // (now the gather costs more than the move)
}

// More segments than the fewest, when they cost less: the 32 GiB index extent at the real cap, equal costs, the 4096 limit
void extra_segments() {
    for (const uint64_t base : {uint64_t(0), kHeap}) {
        where = base ? "the 32 GiB index extent at the heap base" : "the 32 GiB index extent";
        // [8, 40) GiB gathered in [0, 48) GiB: two segments must cut it (the window is [9.12, 38.88] GiB); three need not
        const uint64_t L = base, H = base + 48 * GiB, low = base + 40 * GiB - kCap;
        CHECK(40 * GiB - kCap == 1202585600ull);
        const std::vector<Demand> idx{{base + 8 * GiB, base + 40 * GiB, ConsumerClass::Gather, false}};
        const std::vector<uint64_t> none;
        const Weights w;
        Plan p = plan(L, H, kCap, kG, idx, none);
        CHECK(p.ok() && p.cuts == (std::vector<uint64_t>{low, base + 40 * GiB}));   // ([0, 1.12), [1.12, 40) = cap, [40, 48))
        CHECK(p.extra == 1 && p.straddled[size_t(ConsumerClass::Gather)] == 0 && p.cost == Cost{0, w.segment});
        invariants(L, H, kCap, kG, p.cuts);
        std::vector<Piece> got;
        CHECK(pieces(L, H, p.cuts, base + 8 * GiB, base + 40 * GiB, [&](const Piece& x) { got.push_back(x); }) == Status::Ok);
        CHECK(got.size() == 1 && got[0].segment == 1 && got[0].offset == base + 8 * GiB - low);   // (whole, no gather)
        // from the two-segment plan's cut at 9.12 GiB: moved, as the gather costs more than a segment and a move
        const std::vector<uint64_t> old{base + 48 * GiB - kCap};
        p = plan(L, H, kCap, kG, idx, old);
        CHECK(p.ok() && p.cuts == (std::vector<uint64_t>{low, base + 40 * GiB}) && p.moved == 1 && p.extra == 1);
        CHECK(wide(p.cost) == u128(w.segment) + w.move);
        // a segment priced over the gather: two segments, the gather cut
        Weights dear;
        dear.segment = 64 * GiB;
        p = plan(L, H, kCap, kG, idx, none, dear);
        CHECK(p.ok() && p.cuts == old && p.extra == 0 && p.straddled[size_t(ConsumerClass::Gather)] == 1);
        CHECK(wide(p.cost) == u128(dear.gather) + 32 * GiB);
    }

    where = "equal costs: the fewer segments";
    Case c;
    c.cap = 64 * KiB;
    c.L = 0;
    c.H = 96 * KiB;
    c.d = {Demand{16 * KiB, 80 * KiB, ConsumerClass::Gather, false}};   // (every cut of two segments is inside it)
    c.w.gather = 0;
    c.w.segment = 64 * KiB;   // (three segments, {16K, 80K}, cost exactly what gathering its 64 KiB does)
    Plan p = compare(c, nullptr, true, 2);
    CHECK(p.cuts == std::vector<uint64_t>{32 * KiB} && p.extra == 0 && wide(p.cost) == 64 * KiB);
    c.w.segment = 64 * KiB - 1;
    p = compare(c, nullptr, true, 2);
    CHECK(p.cuts == (std::vector<uint64_t>{16 * KiB, 80 * KiB}) && p.extra == 1 && wide(p.cost) == 64 * KiB - 1);

    where = "one segment needed, a previous cut kept for less than a move";
    c = Case{};
    c.cap = 64 * KiB;
    c.L = 0;
    c.H = 40 * KiB;
    c.prev = {16 * KiB};
    p = compare(c, nullptr, true, 2);   // (production: a segment costs more than the move)
    CHECK(p.cuts.empty() && p.moved == 1 && wide(p.cost) == c.w.move);
    c.w.segment = 1;
    c.w.move = 10;
    p = compare(c, nullptr, true, 2);
    CHECK(p.cuts == std::vector<uint64_t>{16 * KiB} && p.extra == 1 && p.moved == 0 && wide(p.cost) == 1);

    where = "a least plan over kMaxSegments";
    // cap 2g over 8192g: 4096 segments of exactly 2g, every cut at an even multiple of g, inside one of 4095 gathers there
    c = Case{};
    c.cap = 2 * kG;
    c.L = 0;
    c.H = 2 * kG * kMaxSegments;
    for (uint64_t j = 1; j < kMaxSegments; j++) c.d.push_back(Demand{2 * j * kG - 1, 2 * j * kG + 1, ConsumerClass::Gather, false});
    current = &c;
    p = run(c);   // (production: the 4095 gathers cost less than one more segment)
    CHECK(p.ok() && p.cuts.size() == kMaxSegments - 1 && p.extra == 0 && p.straddled[size_t(ConsumerClass::Gather)] == kMaxSegments - 1);
    c.w.segment = 1;
    p = run(c);   // (the least plan: every odd multiple of g, 4097 segments)
    CHECK(p.status == Status::TooManySegments && p.cuts.empty());
    c.H -= 2 * kG;
    c.d.pop_back();
    p = run(c);   // (one pair shorter: the odd multiples are 4096 segments, allowed)
    CHECK(p.ok() && p.cuts.size() == kMaxSegments - 1 && p.extra == 1 && p.straddled[size_t(ConsumerClass::Gather)] == 0);
    for (size_t i = 0; i < p.cuts.size(); i++) CHECK(p.cuts[i] == (2 * i + 1) * kG);
    invariants(c.L, c.H, c.cap, c.g, p.cuts);
    current = nullptr;
}

// Random cases where more segments can pay: demands a list of the fewest segments may have to cut, segments priced near
// them. Each against the brute force over the same counts and two beyond the bound, and against the DP over every count
void random_extra() {
    struct Size {
        uint64_t cap, max_span, demands;
        bool prev;
        int cases;
        const char* name;
    };
    const Size sizes[] = {{48 * KiB, 16 * kG, 6, true, 3000, "more segments, cap 48 KiB"},
                          {64 * KiB, 16 * kG, 6, true, 3000, "more segments, cap 64 KiB"},
                          {96 * KiB, 24 * kG, 5, true, 2000, "more segments, cap 96 KiB"},
                          {1 * MiB, 1 * MiB + 600 * KiB, 2, false, 300, "more segments, cap 1 MiB"}};
    static const uint64_t units[] = {16 * KiB, 4 * KiB, 1};
    for (const Size& s : sizes) {
        where = s.name;
        for (int i = 0; i < s.cases; i++) {
            Case c;
            c.cap = s.cap;
            const uint64_t unit = units[below(3)];
            c.L = aligned(kHeap + below(4 * kG), unit);
            c.H = c.L + std::max(unit, aligned(s.cap + 1 + below(s.max_span - s.cap), unit));
            const uint64_t span = c.H - c.L;
            for (uint64_t n = 1 + below(s.demands); n--;) {
                const uint64_t lo = c.L + below(span);
                const uint64_t len = 1 + below(s.cap);
                const ConsumerClass cls = below(3) ? ConsumerClass::Gather : ConsumerClass(below(kClasses));
                c.d.push_back(Demand{lo, lo + std::min(len, c.H - lo), cls, below(4) == 0});
            }
            if (s.prev)
                for (uint64_t n = below(3); n--;) {
                    const uint64_t x = c.L + below(span);
                    c.prev.push_back(below(2) ? aligned(x, kG) : x);
                }
            c.w.segment = 1ull << (12 + 2 * below(5));   // (4 KiB to 1 MiB of gathered bytes)
            if (below(2)) c.w.move = 1ull << (10 + 2 * below(6));
            compare(c, nullptr, true, 2);
        }
    }
}

// Random ranges and texel views over random plans: pieces exact, seams exactly the elements a cut is strictly inside
void mapping() {
    where = "pieces and texel pieces";
    for (int i = 0; i < 20000; i++) {
        const uint64_t cap = i % 2 ? 48 * KiB : 96 * KiB;
        Case c = random_case(cap, 12 * cap);
        current = &c;
        const Plan p = run(c);
        CHECK(p.ok());
        const std::vector<uint64_t>& cuts = p.cuts;
        auto seg = [&](uint64_t a) {   // (the segment byte a is in, by a linear scan)
            uint32_t s = 0;
            while (s < cuts.size() && cuts[s] <= a) s++;
            return s;
        };
        auto start = [&](uint32_t s) { return s ? cuts[s - 1] : c.L; };
        auto end = [&](uint32_t s) { return s < cuts.size() ? cuts[s] : c.H; };
        for (int r = 0; r < 4; r++) {
            const uint64_t lo = c.L + below(c.H - c.L), hi = lo + 1 + below(c.H - lo);
            uint64_t at = lo, n = 0, inside = 0;
            for (uint64_t x : cuts) inside += lo < x && x < hi;
            CHECK(pieces(c.L, c.H, cuts, lo, hi, [&](const Piece& x) {
                      CHECK(x.lo == at && x.lo < x.hi && x.hi <= hi);
                      CHECK(x.segment == seg(x.lo) && x.segment == seg(x.hi - 1) && x.offset == x.lo - start(x.segment));
                      CHECK(x.hi == hi || x.hi == end(x.segment));
                      at = x.hi;
                      n++;
                  }) == Status::Ok);
            CHECK(at == hi && n == inside + 1);
        }
        for (int r = 0; r < 4; r++) {
            static const uint64_t elems[] = {12, 12, 12, 1, 2, 4, 8, 16, 3, 6, 24};
            const uint64_t elem = elems[below(11)];
            const uint64_t base = c.L + below(c.H - c.L);
            if ((c.H - base) / elem == 0) continue;
            const uint64_t count = 1 + below(std::min<uint64_t>((c.H - base) / elem, 3 * cap / elem));
            static const uint64_t maxes[] = {1, 7, 1000, 4096, UINT64_MAX};
            const uint64_t max_elements = maxes[below(5)];
            auto seam = [&](uint64_t e) {
                const uint64_t a = base + e * elem;
                for (uint64_t x : cuts)
                    if (a < x && x < a + elem) return true;
                return false;
            };
            bool any = false;
            for (uint64_t e = 0; e < count && !any; e++) any = seam(e);
            uint64_t e = 0;
            const TexelPiece* last = nullptr;
            TexelPiece prev_piece{};
            const Status st = texel_pieces(c.L, c.H, cuts, base, count, elem, max_elements, false, [&](const TexelPiece& t) {
                CHECK(t.first == e && t.count >= 1 && t.lo == base + e * elem);
                CHECK(t.segment == seg(t.lo) && t.offset == t.lo - start(t.segment));
                if (t.seam) {
                    CHECK(t.count == 1 && seam(e));
                } else {
                    CHECK(t.count <= max_elements);
                    for (uint64_t k = e; k < e + t.count; k++) CHECK(!seam(k));
                    CHECK(t.lo + t.count * elem <= end(t.segment));
                    // a run ends at its segment's last whole element, at the view's end, or after max_elements
                    if (last && !last->seam && last->segment == t.segment) CHECK(last->count == max_elements);
                }
                prev_piece = t;
                last = &prev_piece;
                e += t.count;
            });
            CHECK(st == Status::Ok && e == count);
            int calls = 0;
            const Status wst = texel_pieces(c.L, c.H, cuts, base, count, elem, max_elements, true, [&](const TexelPiece&) { calls++; });
            CHECK(any ? wst == Status::WrittenSeam && calls == 0 : wst == Status::Ok);
            if (elem <= 16 && !(elem & (elem - 1))) {   // storage texel sizes from an aligned base never straddle a cut
                const uint64_t b = base - base % elem;
                if (b >= c.L)
                    CHECK(texel_pieces(c.L, c.H, cuts, b, std::min(count, (c.H - b) / elem), elem, max_elements, true,
                                       [&](const TexelPiece& t) { CHECK(!t.seam); }) == Status::Ok);
            }
        }
        current = nullptr;
    }
}

} // namespace

int main() {
    refusals();
    cost_arithmetic();
    design_windows();
    worked_example();
    real_scale();
    stability();
    extra_segments();
    exhaustive_single();
    randomized();
    random_extra();
    mapping();
    std::printf("span_segments: ok (%llu plans against brute force, %llu cut lists enumerated; %llu plans with more than the "
                "fewest segments; %llu also against the DP over every count)\n",
                (unsigned long long)compared, (unsigned long long)enumerated, (unsigned long long)extra_plans,
                (unsigned long long)oracle_plans);
#if defined(__APPLE__)
    int translated = 0;   // (1: an x86_64 build running under Rosetta)
    size_t size = sizeof translated;
    if (sysctlbyname("sysctl.proc_translated", &translated, &size, nullptr, 0) != 0) translated = -1;
#if defined(__x86_64__)
    std::printf("span_segments: built for x86_64, sysctl.proc_translated=%d\n", translated);
#elif defined(__aarch64__)
    std::printf("span_segments: built for arm64, sysctl.proc_translated=%d\n", translated);
#endif
#endif
    return 0;
}
