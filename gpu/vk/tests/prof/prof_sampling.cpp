// The per-draw phase timers (PROF_HOT, vk_internal.h, cut) time one draw in eight on a fake clock: a nested phase never reads
// more than the one around it, a slow path (PROF / PROF_EXACT) counts once as it is, the totals stay true; ALL
// (RX_VK_PROF_ALL=1) or prof_full times every scope exactly.
#include "check.h"
#include <atomic>
#include <cstring>
#include <random>
static int64_t now_ns, clock_reads;
namespace mkwvk {
enum ProfPhase { PROF_SUBMIT, PROF_PRESENT, PROF_DRAW, PROF_DESC, PROF_TEXGET, PROF_UPLOAD, PROF_PIPE, PROF_PROGRAM,
                 PROF_CMDS, PROF_DISPATCH, PROF_MEMSYNC, PROF_QSUBMIT, PROF_SLOTWAIT, PROF_COUNT };
int64_t prof_ns[PROF_COUNT];
inline int64_t prof_now() { return clock_reads++, now_ns; }
#include "cut/prof_scopes.inc"
#define PROF_EXACT() ::mkwvk::ProfScope prof_scope_exact(-1)   // (the header's last line)
using namespace mkwvk;

static int64_t truth[PROF_COUNT];
struct Truth {
    int phase;
    int64_t t0 = now_ns;
    explicit Truth(int p) : phase(p) {}
    ~Truth() { truth[phase] += now_ns - t0; }
};
static std::mt19937_64 work(12345);
static int64_t cheap() { return 300 + (int64_t)(work() % 4000); }
static bool rare(int in) { return work() % in == 0; }
struct Draw { int64_t d[PROF_COUNT]; int k; bool slow; int64_t exact; };
static void slow(Draw& r, int64_t ns) { PROF_EXACT(); now_ns += ns, r.exact += ns, r.slow = true; }
static Draw draw() {   // as vk_draw.cpp's draw() nests its phases
    int64_t before[PROF_COUNT];
    std::memcpy(before, prof_ns, sizeof before);
    Draw r{};
    {
        PROF_HOT(PROF_DRAW);
        Truth t(PROF_DRAW);
        now_ns += cheap();
        if (rare(200)) slow(r, 5000000);
        {
            PROF_HOT(PROF_PROGRAM);
            Truth tp(PROF_PROGRAM);
            now_ns += cheap();
            if (rare(500)) slow(r, 15000000);   // (a translation)
        }
        {
            PROF_HOT(PROF_PIPE);
            Truth tp(PROF_PIPE);
            now_ns += cheap();
            if (rare(300)) slow(r, 20000000);   // (a pipeline made)
        }
        if (!rare(3)) {
            PROF_HOT(PROF_DESC);
            Truth td(PROF_DESC);
            now_ns += cheap();
            for (int i = 0, n = (int)(work() % 4); i < n; i++) {
                PROF_HOT(PROF_TEXGET);
                Truth tt(PROF_TEXGET);
                now_ns += cheap() / 4;
                if (rare(400)) {   // (create, then upload)
                    PROF_EXACT();
                    now_ns += 3000000;
                    PROF(PROF_UPLOAD);
                    Truth tu(PROF_UPLOAD);
                    now_ns += 7000000;
                    r.exact += 10000000, r.slow = true;
                }
            }
        }
        PROF_HOT(PROF_CMDS);
        Truth tc(PROF_CMDS);
        now_ns += cheap();
        r.k = prof_t.k;
    }
    CHECK(prof_t.open == 0);
    for (int i = 0; i < PROF_COUNT; i++) r.d[i] = prof_ns[i] - before[i];
    return r;
}
static void reset() { std::memset(prof_ns, 0, sizeof prof_ns), std::memset(truth, 0, sizeof truth), clock_reads = 0; }
static bool exact() {
    for (int p = 0; p < PROF_COUNT; p++)
        if (prof_ns[p] != truth[p]) return false;
    return true;
}

TEST_CASE("one draw in eight timed, nested phases bounded, slow paths once, totals true") {
    const int n = 400000;
    int64_t slow_unsampled = 0, sampled = 0;
    bool bounded = true, slow_once = true, weighed = true, whole = true;   // (one CHECK each, not one a draw)
    reset();
    for (int i = 0; i < n; i++) {
        int64_t t[PROF_COUNT];
        std::memcpy(t, truth, sizeof t);
        const Draw r = draw();
        bounded &= (ALL ? r.k == 1 : (r.k == 0 || r.k == 8)) &&
                   r.d[PROF_PROGRAM] + r.d[PROF_PIPE] + r.d[PROF_DESC] + r.d[PROF_CMDS] <= r.d[PROF_DRAW] &&
                   r.d[PROF_TEXGET] <= r.d[PROF_DESC] && r.d[PROF_UPLOAD] <= r.d[PROF_TEXGET] &&
                   r.d[PROF_UPLOAD] == truth[PROF_UPLOAD] - t[PROF_UPLOAD];
        sampled += r.k != 0;
        if (r.k == 0) {   // only the slow paths, once and as they are
            slow_unsampled += r.slow;
            slow_once &= r.d[PROF_DRAW] == r.exact;
            for (int p : {PROF_PROGRAM, PROF_PIPE, PROF_DESC, PROF_TEXGET, PROF_CMDS}) slow_once &= r.d[p] % 1000000 == 0;
        }
        if (r.k == 8) weighed &= r.d[PROF_DRAW] == (truth[PROF_DRAW] - t[PROF_DRAW] - r.exact) * 8 + r.exact;
        if (r.k == 1)
            for (int p = 0; p < PROF_COUNT; p++) whole &= r.d[p] == truth[p] - t[p];
    }
    CHECK(bounded);
    CHECK(slow_once);
    CHECK(weighed);
    CHECK(whole);
    if (ALL) {
        CHECK(sampled == n);
        CHECK(exact());
        return;
    }
    CHECK(slow_unsampled > 1000);
    CHECK((sampled > n / 8 * 0.95 && sampled < n / 8 * 1.05));
    for (int p : {PROF_DRAW, PROF_PROGRAM, PROF_PIPE, PROF_DESC, PROF_TEXGET, PROF_CMDS}) {
        CAPTURE(p);
        const double e = (double)prof_ns[p] / (double)truth[p] - 1.0;
        CHECK((e > -0.02 && e < 0.02));   // unbiased within 2%
    }
    const int64_t reads = clock_reads;
    prof_full++;   // (as RX_VK_BENCH sets it: every scope exact, about eight times the reads)
    reset();
    bool all_one = true;
    for (int i = 0; i < n; i++) all_one &= draw().k == 1;
    CHECK(all_one);
    CHECK(exact());
    prof_full--;
    CHECK(reads * 4 < clock_reads);
}
