// (longshot) Where a guest span larger than one device allocation is cut into segments, and how a view maps onto them.
//
// A driver imports at most so many bytes of host memory as one VkDeviceMemory: max_import_size, min(maxMemoryAllocationSize,
// maxBufferSize), 41,747,087,360 bytes on MoltenVK 1.4.2 (M4 Max). Two imports of the same bytes read stale data within one
// submission, so a connected guest span the views of one operation need (a domain) larger than that is imported as disjoint,
// adjacent segments, each one memory of at most the cap. A view across a cut is bound piece by piece (storage and texel
// piece arrays) or gathered into a renderer buffer (vertex, index, indirect and uniform). This header says where the cuts go
// and how a guest range maps onto the segments. Rules only, no Vulkan: vk_memory.cpp holds the segments, and the cap and the
// granularity are parameters (production: max_import_size and max(minImportedHostPointerAlignment, 16 KiB)).
// tests/test_span_segments.py runs tests/span_segments_test.cpp, which checks plan() against brute force.
//
// The contract:
//
// plan(L, H, cap, g, demands, previous, weights)
//   Refuses, with an empty cut list: g 0 or not a power of two (BadGranularity); cap < g (CapBelowGranularity); H <= L
//   (EmptyDomain); a demand with lo >= hi, not inside [L, H) or of no known class (BadDemand); a domain whose fewest segments,
//   or whose least-cost plan, passes kMaxSegments (TooManySegments).
//   Otherwise returns the cuts c[0] < ... < c[k-2], each a multiple of g with L < c < H: segment 0 is [L, c[0]), segment j
//   [c[j-1], c[j]), the last [c[k-2], H), each at most cap bytes. Of all such lists, with any number of segments, the one
//   returned has the least cost, then the fewest segments, then the lowest cuts (the lexicographically least list). The cost:
//   - each demand some cut is strictly inside (lo < c < hi): its class's weight once (a gather its weight plus its bytes,
//     twice its bytes when it may write: gathered, then scattered back), and weights.piece for each further cut inside it;
//   - each previous cut strictly inside (L, H) that is not one of the cuts: weights.move (a handoff);
//   - each segment beyond the fewest any list needs (k_min): weights.segment (one more import).
//   previous may be in any order, repeat and hold values outside the domain (ignored); a value inside that is not a multiple
//   of g can never be kept, so it always counts as moved. The result depends on neither order.
//   The range of segment counts. A mark is the first multiple of g at or above a demand's hi, or a previous cut that is a
//   multiple of g, inside (L, H); mu is the number of distinct marks; C0 is the least cost with k_min segments. In the least
//   plan, a cut that is not a mark is needed (without it the segments either side pass the cap; removing it would cost
//   nothing) and cannot come down by g (moving it would cost nothing), so it sits at ceil(next cut - cap). So the cuts between
//   two consecutive mark cuts (or L, H) are the fewest that span them, and as splitting a span at one point adds at most one
//   segment, k <= k_min + (mark cuts) <= k_min + mu. Its cost is at most C0 and at least weights.segment * (k - k_min), so
//   k <= k_min + C0 / weights.segment. plan() searches every k over the marks and those steps down from them (and from H),
//   so it is exact over [k_min, k_min + min(mu, C0 / weights.segment)]; a least plan over kMaxSegments is refused.
//   k_min is ceil((H - L) / cap) when L, H and cap are multiples of g; at most one more when L or H is not but cap is;
//   possibly more when cap is not a multiple of g. H - L <= cap: k_min is 1.
// windows(L, H, cap, g, out)
//   For lists of k_min segments: cut i of every one, and every multiple of g from out[i].lo to out[i].hi is cut i of one:
//   [H - (k_min-1-i)*cap, L + (i+1)*cap] when L, H and cap are multiples of g. The windows are disjoint and ascending. A
//   plan with k_min segments has cut i in out[i].
// pieces(L, H, cuts, lo, hi, each)
//   Calls each(Piece) for the parts of [lo, hi) in each segment, ascending: they are adjacent and cover [lo, hi) exactly.
//   Refuses before any call: cuts not strictly ascending inside (L, H) (BadCuts); lo >= hi or not inside [L, H) (OutsideDomain).
// texel_pieces(L, H, cuts, base, count, elem, max_elements, written, each)
//   Calls each(TexelPiece) for the elements [0, count) of a texel view at base, elem bytes each, in order: runs of whole
//   elements inside one segment of at most max_elements each, and seams, single elements a cut is strictly inside (12-byte
//   formats: storage texel formats are 1, 2, 4, 8 or 16 bytes and never straddle a multiple of 16 KiB from an aligned base).
//   A seam is gathered and read-only, so a written view with one is refused (WrittenSeam). Refuses before any call: bad cuts
//   (BadCuts); elem or max_elements 0 (BadElement); count 0, base < L or past H (OutsideDomain).
// check_cuts(L, H, cap, g, cuts)
//   Ok when cuts are strictly ascending multiples of g inside (L, H) and every segment is at most cap (any count).
//
// All of it is exact for any L < H <= 2^64 - 1: no sum wraps (costs are 128-bit) and nothing is undefined.
#pragma once
#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace mkwvk::span_segments {

// What a cut through a view costs, heaviest first
enum class ConsumerClass : uint8_t {
    Gather,    // vertex, index, indirect, count, mesh or dispatch arguments, buffer<->texture copies: copied to an arena when cut
    Uniform,   // a uniform buffer (at most maxUniformBufferRange): gathered too
    Texel,     // a uniform or storage texel buffer: a piece array of texel views
    Storage,   // a storage buffer (single, a table's entry, bare, wide): a piece array of descriptors
};
inline constexpr size_t kClasses = 4;

struct Demand {
    uint64_t lo, hi;   // the guest bytes [lo, hi) one operation needs at once, inside the domain
    ConsumerClass cls;
    bool may_write;    // (costs more only for a gather: it is scattered back)
};

enum class Status : uint8_t {
    Ok,
    BadGranularity,        // g is 0 or not a power of two
    CapBelowGranularity,   // cap < g
    EmptyDomain,           // H <= L
    BadDemand,             // a demand empty, not inside [L, H) or of no known class
    TooManySegments,       // the domain needs more than kMaxSegments segments
    BadCuts,               // cuts not strictly ascending inside (L, H); check_cuts: not multiples of g, or a segment over the cap
    OutsideDomain,         // a range to map empty or not inside [L, H)
    BadElement,            // a texel element of 0 bytes, or a piece of at most 0 elements
    WrittenSeam,           // a written texel view with an element a cut splits (a seam is a read-only gather)
};

// A device must allow 4096 memories (Vulkan's least maxMemoryAllocationCount). Even at Vulkan's least maxMemoryAllocationSize,
// 1 GiB, the 512 GiB guest window is 512 segments
inline constexpr size_t kMaxSegments = 4096;

// The costs a plan weighs, in bytes-copied equivalents. Production uses these; tests vary them
struct Weights {
    uint64_t gather = 1ull << 20;    // plus the demand's bytes (twice when it may write): a copy each run, maybe a pass break
    uint64_t uniform = 1ull << 18;   // a gather of at most maxUniformBufferRange, and no descriptor set reuse
    uint64_t texel = 1ull << 17;     // a texel piece-array variant (a 12-byte format: maybe a one-element seam gather)
    uint64_t storage = 1ull << 16;   // a storage piece-array variant: a length query and a branch per piece per access
    uint64_t piece = 1ull << 12;     // each further cut inside a demand already cut: one more piece or copy region
    uint64_t move = 1ull << 30;      // a previous cut not kept: a handoff (submit, fence wait, two imports again)
    uint64_t segment = 1ull << 32;   // a segment beyond the fewest: one more import and memory (of the device's 4096), more
                                     // pieces for views across it. Above move: only a gather of more than ~4 GiB (or as
                                     // many straddles) a cut cannot avoid otherwise is worth one
};

// A 128-bit sum: any number of demands of up to 2^64 bytes each cannot wrap it
struct Cost {
    uint64_t hi = 0, lo = 0;
    void add(uint64_t v) {
        lo += v;
        hi += lo < v;
    }
    void add(const Cost& c) {
        add(c.lo);
        hi += c.hi;
    }
    void add_times(uint64_t v, uint64_t n) {   // v * n (128 bits) added
        const uint64_t a = v >> 32, b = v & 0xffffffffu, c = n >> 32, d = n & 0xffffffffu;
        const uint64_t bd = b * d, ad = a * d, bc = b * c, ac = a * c;
        const uint64_t mid = (bd >> 32) + (ad & 0xffffffffu) + (bc & 0xffffffffu);
        add((mid << 32) | (bd & 0xffffffffu));
        hi += ac + (ad >> 32) + (bc >> 32) + (mid >> 32);
    }
    friend bool operator==(const Cost&, const Cost&) = default;
    friend std::strong_ordering operator<=>(const Cost&, const Cost&) = default;   // (hi first: the 128-bit order)
};

struct Window {
    uint64_t lo, hi;   // every multiple of g in [lo, hi]; both are multiples of g
};

struct Plan {
    Status status = Status::Ok;
    std::vector<uint64_t> cuts;            // ascending interior cuts (none: one segment, or a refusal)
    Cost cost;                             // the cost of these cuts (see the contract above)
    uint64_t straddled[kClasses] = {};     // demands some cut is inside, by class
    uint64_t moved = 0;                    // previous cuts inside (L, H) not kept
    uint64_t extra = 0;                    // segments beyond the fewest (k_min)
    bool ok() const { return status == Status::Ok; }
};

struct Piece {
    uint64_t lo, hi;     // the guest bytes [lo, hi) in this segment
    uint64_t offset;     // lo - the segment's start
    uint32_t segment;    // 0: [L, cuts[0]); j: [cuts[j-1], cuts[j]); cuts.size(): [cuts.back(), H)
};

struct TexelPiece {
    uint64_t first, count;   // the view's elements [first, first + count)
    uint64_t lo;             // the guest address of element first
    uint64_t offset;         // lo - its segment's start
    uint32_t segment;        // the segment lo is in (a seam's bytes run on into the next)
    bool seam;               // one element a cut is strictly inside: gathered, read-only
};

namespace detail {

inline uint64_t down(uint64_t x, uint64_t g) { return x & ~(g - 1); }
// the least multiple of g at or above x, for x <= 2^64 - g (no wrap)
inline uint64_t ceil_to(uint64_t x, uint64_t g) { return (x + (g - 1)) & ~(g - 1); }
// the least multiple of g at or above x; false when that is past 2^64 - 1
inline bool up(uint64_t x, uint64_t g, uint64_t& out) {
    const uint64_t r = x & ~(g - 1);
    if (r != x && r > UINT64_MAX - g) return false;
    out = r == x ? r : r + g;
    return true;
}
inline bool inside(const Demand& d, uint64_t c) { return d.lo < c && c < d.hi; }

inline Status domain(uint64_t L, uint64_t H, uint64_t cap, uint64_t g) {
    if (!g || (g & (g - 1))) return Status::BadGranularity;
    if (cap < g) return Status::CapBelowGranularity;
    if (H <= L) return Status::EmptyDomain;
    return Status::Ok;
}

inline Cost weight(const Demand& d, const Weights& w) {
    Cost c;
    switch (d.cls) {
    case ConsumerClass::Gather:
        c.add(w.gather);
        c.add(d.hi - d.lo);
        if (d.may_write) c.add(d.hi - d.lo);
        break;
    case ConsumerClass::Uniform: c.add(w.uniform); break;
    case ConsumerClass::Texel: c.add(w.texel); break;
    case ConsumerClass::Storage: c.add(w.storage); break;
    }
    return c;
}

inline bool cuts_ok(uint64_t L, uint64_t H, std::span<const uint64_t> cuts) {
    if (H <= L || cuts.size() >= kMaxSegments) return false;
    uint64_t at = L;
    for (uint64_t c : cuts) {
        if (c <= at || c >= H) return false;
        at = c;
    }
    return true;
}
inline uint32_t segment_of(std::span<const uint64_t> cuts, uint64_t addr) {
    return uint32_t(std::upper_bound(cuts.begin(), cuts.end(), addr) - cuts.begin());
}
inline uint64_t start_of(uint64_t L, std::span<const uint64_t> cuts, uint32_t s) { return s ? cuts[s - 1] : L; }
inline uint64_t end_of(uint64_t H, std::span<const uint64_t> cuts, uint32_t s) { return s < cuts.size() ? cuts[s] : H; }

// The cost of these cuts by the contract, counted from its definition; prev is ascending and unique, fewest is k_min - 1
inline void tally(Plan& p, std::span<const Demand> demands, std::span<const Cost> wd, const std::vector<uint64_t>& prev,
                  const Weights& w, size_t fewest) {
    const std::vector<uint64_t>& cuts = p.cuts;
    for (size_t i = 0; i < demands.size(); i++) {
        const Demand& d = demands[i];
        const auto a = std::upper_bound(cuts.begin(), cuts.end(), d.lo), b = std::lower_bound(cuts.begin(), cuts.end(), d.hi);
        if (a >= b) continue;
        p.straddled[size_t(d.cls)]++;
        p.cost.add(wd[i]);
        p.cost.add_times(w.piece, uint64_t(b - a) - 1);
    }
    for (uint64_t c : prev) p.moved += !std::binary_search(cuts.begin(), cuts.end(), c);
    p.cost.add_times(w.move, p.moved);
    p.extra = cuts.size() - fewest;
    p.cost.add_times(w.segment, p.extra);
}

} // namespace detail

inline Status windows(uint64_t L, uint64_t H, uint64_t cap, uint64_t g, std::vector<Window>& out) {
    out.clear();
    if (const Status s = detail::domain(L, H, cap, g); s != Status::Ok) return s;
    // The highest each cut can be: cut as late as the cap allows from L. This greedy also gives the fewest segments
    std::vector<uint64_t> reach;
    for (uint64_t r = L; H - r > cap;) {
        if (reach.size() + 2 > kMaxSegments) return Status::TooManySegments;
        r = detail::down(r + cap, g);   // (r + cap < H: no wrap; above r, as cap >= g)
        reach.push_back(r);
    }
    if (reach.empty()) return Status::Ok;
    // The lowest each cut can be: from H down, each segment at most the cap. With the fewest segments, cut i's lowest is above
    // cut i-1's highest (otherwise one segment fewer would do), so the windows are disjoint
    const uint64_t first = detail::down(L, g) + g;   // (the least multiple of g above L; at most reach[0], no wrap)
    out.resize(reach.size());
    uint64_t b = H;
    for (size_t i = reach.size(); i-- > 0;) {
        uint64_t lo = first;
        if (b - L > cap) lo = std::max(lo, detail::ceil_to(b - cap, g));   // (b - cap <= H - g: no wrap)
        out[i] = {lo, reach[i]};
        b = lo;
    }
    return Status::Ok;
}

inline Status check_cuts(uint64_t L, uint64_t H, uint64_t cap, uint64_t g, std::span<const uint64_t> cuts) {
    if (const Status s = detail::domain(L, H, cap, g); s != Status::Ok) return s;
    if (!detail::cuts_ok(L, H, cuts)) return Status::BadCuts;
    uint64_t at = L;
    for (uint64_t c : cuts) {
        if ((c & (g - 1)) || c - at > cap) return Status::BadCuts;
        at = c;
    }
    return H - at > cap ? Status::BadCuts : Status::Ok;
}

// The cuts with the least cost (see the contract at the top). Runs where a domain's segments are planned, not per access
inline Plan plan(uint64_t L, uint64_t H, uint64_t cap, uint64_t g, std::span<const Demand> demands,
                 std::span<const uint64_t> previous, const Weights& w = {}) {
    Plan p;
    std::vector<Window> win;
    p.status = windows(L, H, cap, g, win);
    if (p.status != Status::Ok) return p;
    for (const Demand& d : demands)
        if (d.lo >= d.hi || d.lo < L || d.hi > H || size_t(d.cls) >= kClasses) {
            p.status = Status::BadDemand;
            return p;
        }
    std::vector<uint64_t> prev;   // (the previous cuts inside the domain, once each, ascending)
    for (uint64_t c : previous)
        if (L < c && c < H) prev.push_back(c);
    std::sort(prev.begin(), prev.end());
    prev.erase(std::unique(prev.begin(), prev.end()), prev.end());
    std::vector<Cost> wd(demands.size());
    for (size_t i = 0; i < demands.size(); i++) wd[i] = detail::weight(demands[i], w);
    const size_t fewest = win.size();   // (the cuts of the fewest segments, k_min - 1)

    // The previous cuts, when they are a list of the fewest segments that cuts no demand: nothing costs less, and of the other
    // lists of no cost, with a cost to moving, none keeps them all without more segments
    if ((w.move || prev.empty()) && prev.size() == fewest && check_cuts(L, H, cap, g, prev) == Status::Ok &&
        std::none_of(demands.begin(), demands.end(), [&](const Demand& d) {
            const auto a = std::upper_bound(prev.begin(), prev.end(), d.lo);
            return a != prev.end() && *a < d.hi;
        })) {
        p.cuts = prev;
        detail::tally(p, demands, wd, prev, w, fewest);
        return p;
    }

    // Candidates: the marks (the first multiple of g at or above each demand's hi, below which a cut would be inside it, and
    // the previous cuts that can be kept), and the steps down by ceil(x - cap) from each mark and from H. In the least plan a
    // cut that is not a mark sits one such step below the next cut (the contract's argument), so every cut is a candidate
    std::vector<uint64_t> at;
    for (const Demand& d : demands) {
        uint64_t m;
        if (detail::up(d.hi, g, m) && L < m && m < H) at.push_back(m);
    }
    for (uint64_t c : prev)
        if (!(c & (g - 1))) at.push_back(c);
    const size_t marks = at.size();
    for (size_t i = 0; i <= marks; i++)
        for (uint64_t x = i < marks ? at[i] : H; x - L > cap;) {
            x = detail::ceil_to(x - cap, g);   // (x - cap <= H - g: no wrap; above L)
            at.push_back(x);
        }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());

    struct Node {
        uint64_t at;
        std::vector<size_t> in;   // the demands it is strictly inside
        Cost rest;                // the least cost after a cut here: later cuts, their segments, previous cuts skipped
        uint64_t later;           // the cuts after it in that least plan (of equal costs, the fewest)
    };
    std::vector<Node> nodes;
    nodes.reserve(at.size());
    for (uint64_t c : at) {
        Node& v = nodes.emplace_back(Node{c, {}, {}, 0});
        for (size_t k = 0; k < demands.size(); k++)
            if (detail::inside(demands[k], c)) v.in.push_back(k);
    }
    auto skipped = [&](uint64_t a, uint64_t b) {   // (previous cuts strictly between a < b: not kept)
        return uint64_t(std::lower_bound(prev.begin(), prev.end(), b) - std::upper_bound(prev.begin(), prev.end(), a));
    };
    // A cut at v after a cut at u (u null: after L): each demand v is inside costs its weight, or a piece when u is inside it
    // too; the previous cuts between them are not kept; one more segment
    auto step = [&](const Node* u, const Node& v) {
        Cost c;
        for (size_t k : v.in) {
            if (u && detail::inside(demands[k], u->at)) c.add(w.piece);
            else c.add(wd[k]);
        }
        c.add_times(w.move, skipped(u ? u->at : L, v.at));
        c.add(w.segment);
        c.add(v.rest);
        return c;
    };
    struct Best {
        Cost cost;
        uint64_t cuts = 0;
        bool any = false;
    };
    auto better = [](const Cost& c, uint64_t cuts, const Best& b) {   // (the cost first, then fewer segments)
        return !b.any || c < b.cost || (c == b.cost && cuts < b.cuts);
    };
    // The least (cost, cuts) from position `from` (a cut there, or L) on: no more cuts when H is within the cap, or a next
    // candidate within the cap. Every candidate has one: the steps down from H are at most cap apart and reach within cap of L
    auto least = [&](uint64_t from, size_t j, const Node* u) {
        Best b;
        if (H - from <= cap) {
            b.any = true;
            b.cost.add_times(w.move, skipped(from, H));
        }
        for (; j < nodes.size() && nodes[j].at - from <= cap; j++)
            if (const Cost c = step(u, nodes[j]); better(c, nodes[j].later + 1, b)) b = {c, nodes[j].later + 1, true};
        return b;
    };
    for (size_t i = nodes.size(); i-- > 0;) {
        const Best b = least(nodes[i].at, i + 1, &nodes[i]);
        nodes[i].rest = b.cost;
        nodes[i].later = b.cuts;
    }
    Best t = least(L, 0, nullptr);
    if (t.cuts + 1 > kMaxSegments) {
        p.status = Status::TooManySegments;
        return p;
    }
    // Forward, the lowest next cut that keeps the least (cost, cuts). The candidates within the cap come first, and one of
    // them gave t, so the scan stops there (the bound only keeps the index in range)
    const Node* u = nullptr;
    for (size_t j = 0; t.cuts && j < nodes.size(); j++) {
        const Node& v = nodes[j];
        if (v.later + 1 != t.cuts || step(u, v) != t.cost) continue;
        u = &v;
        p.cuts.push_back(v.at);
        t = {v.rest, v.later, true};
    }
    detail::tally(p, demands, wd, prev, w, fewest);
    return p;
}

template <class F>
inline Status pieces(uint64_t L, uint64_t H, std::span<const uint64_t> cuts, uint64_t lo, uint64_t hi, F&& each) {
    if (!detail::cuts_ok(L, H, cuts)) return Status::BadCuts;
    if (lo >= hi || lo < L || hi > H) return Status::OutsideDomain;
    for (uint32_t s = detail::segment_of(cuts, lo); lo < hi; s++) {
        const uint64_t start = detail::start_of(L, cuts, s), end = std::min(hi, detail::end_of(H, cuts, s));
        each(Piece{lo, end, lo - start, s});
        lo = end;
    }
    return Status::Ok;
}

template <class F>
inline Status texel_pieces(uint64_t L, uint64_t H, std::span<const uint64_t> cuts, uint64_t base, uint64_t count, uint64_t elem,
                           uint64_t max_elements, bool written, F&& each) {
    if (!detail::cuts_ok(L, H, cuts)) return Status::BadCuts;
    if (!elem || !max_elements) return Status::BadElement;
    if (!count || base < L || base >= H || count > (H - base) / elem) return Status::OutsideDomain;
    const uint64_t end = base + count * elem;   // (<= H)
    if (written)
        for (uint64_t c : cuts)
            if (c > base && c < end && (c - base) % elem) return Status::WrittenSeam;
    uint32_t s = detail::segment_of(cuts, base);
    for (uint64_t e = 0, addr = base; e < count;) {
        while (s < cuts.size() && cuts[s] <= addr) s++;
        const uint64_t start = detail::start_of(L, cuts, s), whole = (detail::end_of(H, cuts, s) - addr) / elem;
        if (!whole) {   // (a cut inside element e)
            each(TexelPiece{e, 1, addr, addr - start, s, true});
            e++, addr += elem;
            continue;
        }
        for (uint64_t left = std::min(whole, count - e); left;) {
            const uint64_t m = std::min(left, max_elements);
            each(TexelPiece{e, m, addr, addr - start, s, false});
            e += m, addr += m * elem, left -= m;
        }
    }
    return Status::Ok;
}

} // namespace mkwvk::span_segments
