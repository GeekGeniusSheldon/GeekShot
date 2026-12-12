// A WaitAny is woken only by an object some holder links into a multi-wait (host/nn_os_sync.c poke_multiwait, cut, with
// the watched-address table, Link/Unlink/UnlinkAll/MoveAll and WaitAny's scan) over a harness that counts wakes and
// lookups; and, read from the source, nothing WaitAny's scan reaches under mw_lock (or a lock it takes) waits for a core.
#include <cstring>
#include "self_run.h"
#include "source_text.h"
#include <functional>
#include <map>
#include <regex>
#include <set>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define _Thread_local thread_local
typedef long LONG;
typedef struct { int x; } SRWLOCK;
typedef struct { int x; } CONDITION_VARIABLE;
#define SRWLOCK_INIT {0}
#define CONDITION_VARIABLE_INIT {0}
static int lock_depth, lookups_locked, target_lookups, wakes;
static int fail_next_realloc;
static void *test_realloc(void *p, size_t n) {
    if (fail_next_realloc) { fail_next_realloc = 0; return NULL; }
    return realloc(p, n);
}
#define realloc test_realloc
static LONG InterlockedCompareExchange(volatile LONG *p, LONG x, LONG c) { LONG v = *p; if (v == c) *p = x; return v; }
static void *mw_cv_at, *mw_lock_at;   /* (set in main) */
static int mw_held;                  /* (mw_lock itself held: any sleep then must let it go) */
static void AcquireSRWLockExclusive(SRWLOCK *l) { lock_depth++; if ((void *)l == mw_lock_at) mw_held++; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { lock_depth--; if ((void *)l == mw_lock_at) mw_held--; }
static SRWLOCK table_lock = SRWLOCK_INIT;
static void AcquireSRWLockShared(SRWLOCK *l) { AcquireSRWLockExclusive(l); }
static void ReleaseSRWLockShared(SRWLOCK *l) { ReleaseSRWLockExclusive(l); }
static void WakeAllConditionVariable(CONDITION_VARIABLE *cv) { (void)cv; wakes++; }
typedef struct Obj {
    uint64_t key, event; int sem_max, kind; struct Obj **links; int nlinks, caplinks; struct Obj *mw;
    int64_t due_ns, sig_ns; int sem, qlen, qcap, signaled, autoclear, mwait; SRWLOCK lk; CONDITION_VARIABLE cv;
} Obj;
typedef unsigned long DWORD;
#define INFINITE 0xFFFFFFFFu
static LONG InterlockedIncrement(volatile LONG *p) { return ++*p; }
static LONG InterlockedDecrement(volatile LONG *p) { return --*p; }
static int64_t hos_now_ns(void) { static int64_t t = 1000; return t += 100000; }   /* (0.1 ms a call: timed waits end) */
/* (scheduling points and blocking waits: counted when a lock is held; a sleep there never ends in this fixture) */
static int sched_locked;
static void (*on_sleep)(void);
static int hos_cv_sleep(void *cv, void *lk, unsigned ms) {
    (void)cv; (void)lk; (void)ms;
    if (lock_depth > 1) { puts("FAIL: a sleep under mw_lock (WaitAny's scan)"); exit(1); }
    if (mw_held && lk != mw_lock_at) { puts("FAIL: a sleep with mw_lock held that does not let mw_lock go"); exit(1); }
    if (on_sleep) on_sleep();   /* (an untimed WaitAny: something gets signaled while it sleeps) */
    return 0;
}
static void hos_vcore_checkpoint(void) { if (lock_depth) sched_locked++; }
static void hos_vcore_yield(void) { if (lock_depth) sched_locked++; }
static int wake_lat_on(void) { return 1; }
static void wake_lat_note(int how, int64_t lat_ns) { (void)how; (void)lat_ns; }
/* (HOS_CHAIN off: host/hos.h) */
enum { HOS_CHAIN_WAIT = 1, HOS_CHAIN_WOKE, HOS_CHAIN_SIGNAL };
static volatile int hos_chain_on;
static void hos_chain_note(int kind, uint64_t key, uint64_t lr) { (void)kind; (void)key; (void)lr; }
#define HOS_CHAIN(kind, key) do { if (hos_chain_on) hos_chain_note((kind), (key), 0); } while (0)
enum { K_EVENT = 1, K_TIMER, K_SEMA, K_QUEUE, K_MULTIWAIT, K_HOLDER };
#include "cut/mw_holder_enum.inc"
static Obj objs[128];
static Obj *obj(uint64_t key, int kind) {   /* (the real one is a scheduling point; a target lookup can resurrect it) */
    if (lock_depth) lookups_locked++;
    if (key < 8) target_lookups++;
    objs[key].key = key; objs[key].kind = kind;
    return &objs[key];
}
static Obj *obj_nockpt(uint64_t key, int kind) {   /* (no checkpoint: not a scheduling point) */
    objs[key].key = key; objs[key].kind = kind;
    return &objs[key];
}
static void spin_until_set(Obj *o, volatile int *flag) { (void)o; (void)flag; if (lock_depth) sched_locked++; }
static int wait_until(Obj *o, int64_t deadline) { (void)o; (void)deadline; if (lock_depth) sched_locked++; return 0; }
typedef struct { uint64_t x[8]; } Ctx;
#define ARG(i) (c->x[i])
#define HLE(name) static void name(Ctx *c)
static SRWLOCK mw_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE mw_cv = CONDITION_VARIABLE_INIT;
static volatile LONG mw_waiting;
/* (HOS_NATIVE_SYNC_FAST, host/nn_os_sync_native.h: off here, so the one loop polls this file's own events and
   semaphores; the other side's polls, game/crates/hos-sync's, are host/tests/sync/native_sync_bridge's) */
static int native_sync(void) { return 0; }
static int hos_sync_event_peek(uint64_t key) { (void)key; puts("FAIL: the native event's poll with the switch off"); exit(1); }
static int hos_sync_sema_ready(uint64_t key) { (void)key; puts("FAIL: the native semaphore's poll with the switch off"); exit(1); }
#include "cut/mw_functions.inc"
#define LINK _ZN2nn2os19LinkMultiWaitHolderEPNS0_13MultiWaitTypeEPNS0_19MultiWaitHolderTypeE
#define UNLINK _ZN2nn2os21UnlinkMultiWaitHolderEPNS0_19MultiWaitHolderTypeE
#define UNLINKALL _ZN2nn2os24UnlinkAllMultiWaitHolderEPNS0_13MultiWaitTypeE
#define MOVEALL _ZN2nn2os22MoveAllMultiWaitHolderEPNS0_13MultiWaitTypeES2_
static int bad;
static int count(uint64_t k) { int i = mw_watched_at_locked(k); return i < 0 ? 0 : mw_watched[i].n; }
static void expect(const char *step, int e1, int e2) {
    if (count(1) != e1 || count(2) != e2) {
        printf("FAIL after %s: event1 watched by %d (want %d), event2 by %d (want %d)\n", step, count(1), e1, count(2), e2);
        bad = 1;
    }
}
static int poked(uint64_t k, int waiting) { mw_waiting = waiting; wakes = 0; poke_multiwait(&objs[k]); return wakes; }
static void call(void (*f)(Ctx *), uint64_t a, uint64_t b) { Ctx c = {{a, b}}; f(&c); }
static int run_case(const char *mode) {
    mw_cv_at = &mw_cv, mw_lock_at = &mw_lock;
    const int all = !strcmp(mode, "all");   /* (HOS_MW_WAKE=all set by the caller) */
    const uint64_t A = 10, B = 11, h1 = 20, h2 = 21, h3 = 22, h4 = 23;
    objs[1].key = 1; objs[2].key = 2;
    objs[h1].event = 1; objs[h1].sem_max = H_EVENT;   /* (two holders over event 1, one over event 2, one over a thread) */
    objs[h2].event = 1; objs[h2].sem_max = H_EVENT;
    objs[h3].event = 2; objs[h3].sem_max = H_EVENT;
    objs[h4].event = 3; objs[h4].sem_max = H_THREAD;
    if (poked(1, 1) != all) { puts("FAIL: an unwatched change woke WaitAny"); bad = 1; }
    for (uint64_t h = h1; h <= h4; h++) call(LINK, A, h);
    expect("four links", 2, 1);
    if (poked(1, 1) != 1 || poked(2, 1) != 1) { puts("FAIL: a watched change did not wake WaitAny"); bad = 1; }
    if (poked(5, 1) != all) { puts("FAIL: an unwatched change woke WaitAny with holders linked"); bad = 1; }
    if (poked(1, 0)) { puts("FAIL: a wake with no WaitAny waiting"); bad = 1; }
    call(UNLINK, h2, 0);
    expect("unlink one", 1, 1);
    call(UNLINK, h2, 0);
    expect("unlink it again", 1, 1);
    memset(&objs[1], 0, sizeof objs[1]);   /* (event 1 initialized again, as fresh() does, its holder still linked) */
    objs[1].key = 1;
    if (poked(1, 1) != 1) { puts("FAIL: a re-initialized watched event no longer wakes WaitAny"); bad = 1; }
    call(MOVEALL, B, A);
    expect("move all", 1, 1);
    if (objs[h1].mw != &objs[B] || objs[A].nlinks) { puts("FAIL: move all did not move the holders"); bad = 1; }
    objs[2].kind = 0;   /* (event 2 finalized before its holder is unlinked) */
    call(UNLINKALL, B, 0);
    expect("unlink all", 0, 0);
    if (objs[2].kind) { puts("FAIL: unlink brought a finalized event back"); bad = 1; }
    call(LINK, A, h1);
    call(UNLINKALL, B, 0);
    expect("link again, unlink all of the other", 1, 0);
    call(UNLINK, h1, 0);
    expect("unlink the last", 0, 0);
    if (mw_nwatched) { printf("FAIL: %d addresses still watched\n", mw_nwatched); bad = 1; }
    /* Keep the holder array allocated so the injected failure hits the watched-address table. */
    objs[40].links = (Obj **)realloc(NULL, 32 * sizeof *objs[40].links); objs[40].caplinks = 32;
    for (uint64_t k = 1; k <= 17; k++) {
        objs[k].key = k; objs[64 + k].event = k; objs[64 + k].sem_max = H_EVENT;
        if (k <= 16) call(LINK, 40, 64 + k);
    }
    fail_next_realloc = 1;
    call(LINK, 40, 81);
    {   /* WaitAny's scan holds mw_lock: a lookup there that is a scheduling point (obj: a vcore checkpoint) can give the
           core up while the lock is held, and poke_multiwait's signallers, holding cores, then block on mw_lock until the
           250 ms vcore escape. TryWaitAny over a holder of every kind holder_ready looks up */
        const int before = lookups_locked;
        const int kinds[] = {H_EVENT, H_TIMER, H_SEMA, H_QUEUE_NOT_EMPTY, H_QUEUE_NOT_FULL};
        for (int k = 0; k < 5; k++) {
            objs[100 + k].event = 110 + k; objs[100 + k].sem_max = kinds[k];
            call(LINK, 42, 100 + k);
        }
        objs[111].due_ns = (int64_t)1 << 60;   /* (a timer not yet due: the scan reads its deadline too) */
        /* (every state of event_wait's try path the scan can meet: the event manual or auto-clear, unset (try, 5 ms timed,
           and untimed until it is set during a sleep) and set (try); mw_lock is held throughout each scan) */
        for (int ac = 0; ac < 2; ac++) {
            objs[110].signaled = 0, objs[110].autoclear = ac;
            if (wait_any(42, 0)) { puts("FAIL: TryWaitAny found a holder ready when none was"); bad = 1; }
            if (wait_any(42, 5000000)) { puts("FAIL: a timed WaitAny found a holder ready when none was"); bad = 1; }
            static int sleeps;
            sleeps = 0;
            on_sleep = [] { if (++sleeps == 3) objs[110].signaled = 1; };
            if (wait_any(42, -1) != 100 || sleeps < 3) { puts("FAIL: an untimed WaitAny did not return the event set while it slept"); bad = 1; }
            on_sleep = nullptr;
            objs[110].signaled = 1;
            if (wait_any(42, 0) != 100) { puts("FAIL: TryWaitAny missed the set event's holder"); bad = 1; }
            if (objs[110].signaled != !ac) { puts("FAIL: an auto-clear event not cleared by TryWaitAny"); bad = 1; }
        }
        objs[110].signaled = 0, objs[110].autoclear = 0;
        if (sched_locked) { printf("FAIL: WaitAny's scan reached %d spins, timed waits or vcore calls under mw_lock\n", sched_locked); bad = 1; }
        if (lookups_locked != before) {
            printf("FAIL: WaitAny's scan made %d lookups that are scheduling points under mw_lock\n", lookups_locked - before);
            bad = 1;
        }
        call(UNLINKALL, 42, 0);
    }
    if (fail_next_realloc || poked(17, 1) != 1) { puts("FAIL: failed watch registration lost a wake"); bad = 1; }
    call(UNLINK, 65, 0);   /* free a table slot, then link a second holder over address 17 */
    objs[82].event = 17; objs[82].sem_max = H_EVENT;
    call(LINK, 40, 82);
    call(UNLINK, 81, 0);
    if (poked(17, 1) != 1) { puts("FAIL: unlink of an uncounted holder hid another live holder"); bad = 1; }
    call(UNLINKALL, 40, 0);
    if (mw_nwatched) { puts("FAIL: watches remain after OOM-case cleanup"); bad = 1; }
    if (target_lookups) { printf("FAIL: %d lookups of a watched object (link, unlink, poke look up none)\n", target_lookups); bad = 1; }
    if (lookups_locked) { printf("FAIL: %d lookups (scheduling points) under mw_lock\n", lookups_locked); bad = 1; }
    return bad;
}
LS_SELF_MAIN(run_case)

TEST_CASE("WaitAny is woken only for watched addresses (HOS_MW_WAKE=all: every change)") {
    for (const char* mode : {"targeted", "all"}) {
        CAPTURE(mode);
        ScopedEnv wake("HOS_MW_WAKE", std::string(mode) == "all" ? "all" : nullptr);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

// ---- the source read as a call graph: definitions ("name(params) {", at most one level of parentheses) and calls ----
namespace {
using Defs = std::map<std::string, std::vector<std::string>>;
bool word(char c) { return std::isalnum((unsigned char)c) || c == '_'; }
std::string code_of(std::string s) {   // (comments blanked: words in them are not calls)
    for (size_t i = 0; i + 1 < s.size(); i++) {
        if (s[i] == '/' && s[i + 1] == '*') {
            const size_t e = s.find("*/", i + 2);
            for (size_t k = i; k < (e == std::string::npos ? s.size() : e + 2); k++) if (s[k] != '\n') s[k] = ' ';
        } else if (s[i] == '/' && s[i + 1] == '/') {
            for (; i < s.size() && s[i] != '\n'; i++) s[i] = ' ';
        }
    }
    return s;
}
// Each word followed by ( in text: (its position, the word)
std::vector<std::pair<size_t, std::string>> calls_in(const std::string& t) {
    std::vector<std::pair<size_t, std::string>> out;
    for (size_t i = 0; i < t.size(); i++) {
        if (!word(t[i]) || (i && word(t[i - 1]))) continue;
        size_t e = i;
        while (e < t.size() && word(t[e])) e++;
        size_t k = e;
        while (k < t.size() && std::isspace((unsigned char)t[k])) k++;
        if (k < t.size() && t[k] == '(') out.push_back({i, t.substr(i, e - i)});
        i = e - 1;
    }
    return out;
}
Defs definitions(const std::string& code) {
    Defs defs;
    static const std::set<std::string> keywords = {"if", "for", "while", "switch", "return", "sizeof"};
    for (auto [at, name] : calls_in(code)) {
        size_t k = code.find('(', at) + 1;
        int depth = 1;
        for (; k < code.size() && depth && depth <= 2 && !std::strchr(";{}", code[k]); k++) depth += (code[k] == '(') - (code[k] == ')');
        if (depth) continue;
        while (k < code.size() && std::isspace((unsigned char)code[k])) k++;
        if (k < code.size() && code[k] == '{' && !keywords.count(name)) defs[name].push_back(src_block(code.substr(at), name));
    }
    return defs;
}
const std::regex INDIRECT(R"(\(\s*\*[^()]*\)\s*\(|(->|\.)\s*\w+\s*\(|\]\s*\()");
const std::regex CORE_WAIT(R"(\b(hos_vcore_\w+|vc_\w+|a64_poll\w*|hos_yield\w*|hos_thread_wait|hos_sleep\w*|Sleep\w*|SwitchToThread|sched_yield)\s*\()");
const std::regex SCAN_LOCK(R"(AcquireSRWLock(?:Exclusive|Shared)\(\s*&\s*(mw_lock|table_lock|\w+\s*->\s*lk)\s*\))");

// Reached from WaitAny's mw_lock region: a call to anything not of this file nor known to keep the core and never sleep.
std::vector<std::string> scan_unsafe(const std::string& text) {
    static const std::set<std::string> safe = {"pthread_once", "pthread_setspecific", "hos_fatal", "AcquireSRWLockExclusive",
        "AcquireSRWLockShared", "ReleaseSRWLockExclusive", "ReleaseSRWLockShared", "InitializeSRWLock", "InitializeConditionVariable",
        "InterlockedIncrement", "InterlockedDecrement", "InterlockedCompareExchange", "InterlockedExchange", "__atomic_load_n",
        "__atomic_store_n", "__atomic_compare_exchange_n", "__builtin_ctz", "malloc", "calloc", "realloc", "free", "memset", "memcpy",
        "memmove", "getenv", "env_on", "env_on_or", "hos_now_ns", "offsetof",
        // (HOS_NATIVE_SYNC_FAST's polls of an event and a semaphore, game/crates/hos-sync: a lookup that takes at most that
        // table's host lock and the object's own on a first use, and then table_lock (hos_sync_native_drop_c, as obj_lookup
        // takes it here), then an atomic read or a compare-and-swap; no virtual core given up or waited for, no sleep. And
        // its finalize of the native object at an address obj_lookup has just made one of this file's kinds: that table's
        // host lock, whose holders call nothing of the host's)
        "hos_sync_event_peek", "hos_sync_sema_ready", "hos_sync_drop", "if", "for", "while", "switch", "return", "sizeof",
        "case", "SLEEP_LETS_MW_LOCK_GO"};
    const Defs defs = definitions(code_of(text));
    std::string wa;
    if (defs.count("wait_any")) for (const auto& b : defs.at("wait_any")) wa += b + "\n";
    const size_t from = wa.find("AcquireSRWLockExclusive(&mw_lock)"), to = wa.rfind("ReleaseSRWLockExclusive(&mw_lock)");
    if (from == std::string::npos || to == std::string::npos || to <= from) return {"wait_any (its mw_lock region was not found)"};
    const std::string region = std::regex_replace(wa.substr(from, to - from), std::regex(R"(\bhos_cv_sleep\s*\(\s*&mw_cv\s*,\s*&mw_lock\s*,)"),
                                                  "SLEEP_LETS_MW_LOCK_GO(", std::regex_constants::format_first_only);
    std::set<std::string> bad, seen;
    std::vector<std::pair<std::string, std::string>> todo = {{"wait_any's mw_lock region", region}, {"holder_ready", ""}};
    while (!todo.empty()) {
        auto [name, body] = todo.back();
        todo.pop_back();
        if (body.empty()) {
            if (seen.count(name) || !defs.count(name)) continue;
            seen.insert(name);
            for (const auto& b : defs.at(name)) body += b + "\n";
        }
        if (std::regex_search(body, INDIRECT)) bad.insert(name + " (an indirect call)");
        for (auto& [at, c] : calls_in(body)) {
            if (defs.count(c)) todo.push_back({c, ""});
            else if (!safe.count(c)) bad.insert(name + " (calls " + c + ")");
        }
    }
    if (!seen.count("holder_ready")) bad.insert("holder_ready (not found)");
    return {bad.begin(), bad.end()};
}

// File-wide: a region holding a lock the scan takes (mw_lock, table_lock, an object's lk) that waits for a core.
std::vector<std::string> locked_unsafe(const std::string& text) {
    const Defs defs = definitions(code_of(text));
    std::map<std::string, bool> waits;
    std::function<bool(const std::string&, std::set<std::string>&)> waits_for_core = [&](const std::string& n, std::set<std::string>& stack) {
        if (waits.count(n)) return waits[n];
        if (stack.count(n)) return false;
        stack.insert(n);
        bool w = false;
        for (const auto& b : defs.at(n)) {
            w = w || std::regex_search(b, CORE_WAIT);
            for (auto& [at, c] : calls_in(b)) w = w || (defs.count(c) && waits_for_core(c, stack));
        }
        stack.erase(n);
        return waits[n] = w;
    };
    std::set<std::string> bad;
    for (const auto& [name, bodies] : defs)
        for (const auto& b : bodies)
            for (std::sregex_iterator m(b.begin(), b.end(), SCAN_LOCK), end; m != end; ++m) {
                const std::string lk = std::regex_replace((*m)[1].str(), std::regex(R"(\s)"), "");
                std::string pat = std::regex_replace(lk, std::regex("->"), R"(\s*->\s*)");
                const std::string after = b.substr(m->position(0) + m->length(0));
                std::smatch rel;
                const std::string region = std::regex_search(after, rel, std::regex(R"(ReleaseSRWLock(?:Exclusive|Shared)\(\s*&\s*)" + pat + R"(\s*\))"))
                                               ? after.substr(0, rel.position(0)) : after;
                std::set<std::string> stack;
                bool w = std::regex_search(region, CORE_WAIT);
                for (auto& [at, c] : calls_in(region)) w = w || (defs.count(c) && waits_for_core(c, stack));
                if (w) bad.insert(name + " (holding " + lk + ")");
            }
    return {bad.begin(), bad.end()};
}

std::string with(const std::string& src, const std::string& old, const std::string& now) {
    const size_t at = src.find(old);
    CHECK_MESSAGE(at != std::string::npos, "a control lost its anchor (update the check): ", old);
    return at == std::string::npos ? src : src.substr(0, at) + now + src.substr(at + old.size());
}
}  // namespace

TEST_CASE("nothing WaitAny's scan reaches under mw_lock, or a lock it takes, waits for a virtual core") {
    const std::string src = read_repo_file("host/nn_os_sync.c");
    CHECK(locked_unsafe(src) == std::vector<std::string>{});
    CHECK(scan_unsafe(src) == std::vector<std::string>{});
    // (controls: each change must be caught, so the reading stays able to see one)
    const std::string mwait = "        if (__atomic_load_n(&e->mwait, __ATOMIC_RELAXED) == 1) WakeConditionVariable";
    const std::string lookup = "static Obj *obj_lookup(uint64_t key, int kind) {", nockpt = "static Obj *obj_nockpt(uint64_t key, int kind) {";
    CHECK(!locked_unsafe(with(src, mwait, "        hos_vcore_checkpoint();\n" + mwait)).empty());
    CHECK(!locked_unsafe(with(src, lookup, lookup + " AcquireSRWLockShared(&table_lock); obj(1, 2); ReleaseSRWLockShared(&table_lock);")).empty());
    const std::pair<std::string, std::string> controls[] = {
        {nockpt, nockpt + " hos_vcore_checkpoint();"}, {nockpt, nockpt + " hos_vcore_yield();"}, {lookup, lookup + " Sleep(1);"},
        {nockpt, nockpt + " (*lookup_hook)();"}, {nockpt, nockpt + " lookup_observers[0]();"},
        {": event_peek(obj_nockpt(h->event, K_EVENT));", ": event_wait(obj_nockpt(h->event, K_EVENT), 0, 1);"},
        {"static int event_peek(Obj *e) {", "static int event_peek(Obj *e) { hos_vcore_checkpoint();"},
        {"for (int i = 0; i < mw->nlinks && !found; i++) {", "for (int i = 0; i < mw->nlinks && !found; i++) { if (i && (i & 63) == 0) hos_vcore_checkpoint();"},
        {"        if (found) break;", "        if (found) break;\n        hos_cv_sleep(&mw_cv, &mw_lock, 0);"},
        {"static Obj *find_unlocked(uint64_t key, int kind) {", "static Obj *find_unlocked(uint64_t key, int kind) { hos_vcore_checkpoint();"}};
    for (const auto& [old, now] : controls) {
        CAPTURE(now);
        CHECK(!scan_unsafe(with(src, old, now)).empty());
    }
    CHECK(!scan_unsafe(src + "\n#if 0\nstatic Obj *find_unlocked(uint64_t key, int kind) { hos_vcore_checkpoint(); return 0; }\n#endif\n").empty());
    // (every change passes the object that changed)
    int n = 0;
    const std::regex poke(R"(poke_multiwait\(([^)]*)\);)");
    for (std::sregex_iterator m(src.begin(), src.end(), poke), end; m != end; ++m, n++)
        CHECK(std::regex_match((*m)[1].str(), std::regex(R"(\w+)")));
    CHECK(n > 0);
}
