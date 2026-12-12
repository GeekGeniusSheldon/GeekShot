/* LockMutex/UnlockMutex's lookup (host/nn_os_sync.c obj_mutex, obj_by_word, cut) with HOS_MUTEX_GUEST_ID: the object's
   number kept in the guest MutexType finds the table's object, changes no guest byte but those words (marked after
   the store), runs the checkpoint first; read once, at the first sync object. obj_guest_id.cpp runs a config a process. */
#include "obj_harness.h"

/* (obj_mutex's checkpoint, counted, with what had been looked up when it ran: lookup_marks, in MAIN) */
static long ckpts, ckpt_snap, range_calls;
static long lookup_marks(void);
static void hos_vcore_checkpoint(void) { ckpts++; ckpt_snap = lookup_marks(); }
#define WINDOW (1u << 24)
static uint8_t *win;
static void *hos_guest_range(uint64_t a, uint64_t n) {
    range_calls++;
    return a < WINDOW && n <= WINDOW - a ? win + a : NULL;
}
/* (a mark counted, with the word's bytes when it is made: a mark before the store would see the old ones) */
static int marks;
static uint32_t marked_value;
#define HOS_WRITTEN(p, n) ((void)(n), memcpy(&marked_value, (const void *)(p), 4), marks++)
static int numbered = 1;   /* (0: obj_new_locked's fallback with no number, as past OBJ_CHUNKS) */
#include "cut/gi_table.inc"
static Obj *obj_lookup_real(uint64_t key, int kind);
static Obj *counted_lookup(uint64_t key, int kind);
static int obj_cache_due;
#define obj_lookup counted_lookup
#include "cut/gi_cache.inc"
#undef obj_lookup
#include "cut/gi_real.inc"
static Obj *obj_by_word(uint64_t key, int kind, int mode);
#include "cut/gi_word.inc"

typedef struct { uint64_t x[31]; } Ctx;
#define ARG(n) (c->x[n])
#define watched(k) ((void)(k), 0)
#define watch_log(...) ((void)0)
static Obj *hle_locked, *hle_unlocked;
static long obj_calls;
static Obj *obj(uint64_t key, int kind) { obj_calls++; hos_vcore_checkpoint(); return obj_nockpt(key, kind); }
static void mutex_lock(Obj *m, uint64_t guest, uint64_t lr) { (void)guest, (void)lr; hle_locked = m; }
static int mutex_unlock(Obj *m) { hle_unlocked = m; return 1; }
#include "cut/gi_hle.inc"

#include <stdarg.h>
static void hos_log(const char *fmt, ...) { (void)fmt; logs++; }
static void require(int ok, const char *m) { if (!ok) { fprintf(stderr, "FAIL: %s\n", m); exit(1); } }
static uint64_t rng = 0x853C49E6748FEA9Bull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static long lookups_made;
static Obj *counted_lookup(uint64_t key, int kind) { lookups_made++; return obj_lookup_real(key, kind); }
static uint8_t shadow[WINDOW];
static Obj *table_of(uint64_t key) {
    AcquireSRWLockExclusive(&table_lock);
    Obj *t = find_locked(key);
    ReleaseSRWLockExclusive(&table_lock);
    return t;
}
/* (what a lookup has done so far: table lookups, per-thread cache probes, guest reads) */
static long lookup_marks(void) { return lookups_made + (long)obj_cache_tl_looks + range_calls; }
static uint32_t word(uint64_t key) { uint32_t w; memcpy(&w, win + key + MUTEX_GUEST_WORD, 4); return w; }
static Obj *lock(uint64_t key) {   /* (LockMutex's lookup) the table's object of that address, a mutex */
    const long ck = ckpts, done = lookup_marks();
    const int m0 = marks;
    ckpt_snap = -1;
    Obj *o = obj_mutex(key, K_MUTEX);
    require(ckpts == ck + 1, "each LockMutex lookup runs the core checkpoint once");
    require(ckpt_snap == done, "the core checkpoint comes before the lookup (nothing looked up or read before it)");
    require(o && o->key == key && o->kind == K_MUTEX && o == table_of(key), "the lookup answers the table's mutex");
    if (marks != m0) require(marked_value == word(key), "a word is marked after its store (the mark sees the new number)");
    return o;
}
/* (LockMutex and UnlockMutex themselves, cut from the source: their lookup is obj_mutex, never obj()) */
static void hle(uint64_t key, int g) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = key;
    const long calls = obj_calls, ck = ckpts;
    hle_locked = hle_unlocked = NULL;
    hle_lock_mutex(&c);
    require(obj_calls == calls && ckpts == ck + 1, "LockMutex looks its mutex up through obj_mutex, not obj()");
    require(hle_locked && hle_locked == table_of(key) && hle_locked->kind == K_MUTEX, "LockMutex locks the table's mutex");
    if (g && hle_locked->id) require(word(key) == hle_locked->id, "LockMutex's lookup keeps the number in the word");
    hle_unlock_mutex(&c);
    require(obj_calls == calls && ckpts == ck + 2, "UnlockMutex looks its mutex up through obj_mutex, not obj()");
    require(hle_unlocked == hle_locked, "UnlockMutex unlocks the table's mutex");
}
static void set_word(uint64_t key, uint32_t w) { memcpy(win + key + MUTEX_GUEST_WORD, &w, 4); }
static void finalize(uint64_t key) { drop(key); }   /* (FinalizeMutex's way: drop, cut with the table) */

int obj_guest_id_main(int argc, char **argv) {
    require(argc == 2 || argc == 3, "usage: obj_guest_id <the mode HOS_MUTEX_GUEST_ID should be read as> [first-object]");
    if (argc == 3) {   /* (first-object: an event made before any LockMutex reads the switch, with every cache) */
        Obj *e = obj_nockpt(0x900000, K_EVENT);
        require(e && e->kind == K_EVENT, "first-object: the event is made");
#ifdef _WIN32
        _putenv(atoi(argv[1]) ? "HOS_MUTEX_GUEST_ID=0" : "HOS_MUTEX_GUEST_ID=2");
#else
        setenv("HOS_MUTEX_GUEST_ID", atoi(argv[1]) ? "0" : "2", 1);
#endif
        require(mutex_guest_id() == atoi(argv[1]), "the switch is read when the first sync object is made (a flip after it "
                "changes nothing), with the sets cache too");
        return 0;
    }
    const int g = mutex_guest_id();
    require(g == atoi(argv[1]), "HOS_MUTEX_GUEST_ID read as expected (unset: 2; 0, off, no, false: off; exactly 1: 1; "
            "else 2)");
    const int no_cache = env_on("HOS_NO_OBJ_CACHE");
    const int sets = obj_cache_mode_read() == OBJ_CACHE_SETS;
    win = (uint8_t *)malloc(WINDOW);
    for (size_t i = 0; i < WINDOW; i++) win[i] = (uint8_t)rnd();
    memcpy(shadow, win, WINDOW);
    uint64_t keys[64], rkeys[300];
    for (int i = 0; i < 64; i++) keys[i] = 0x100000 + (uint64_t)i * 0x10000 + (rnd() & 0xffc0);   /* (past the first MiB) */
    for (int i = 0; i < 300; i++) rkeys[i] = 0x800000 + (uint64_t)i * 0x2000 + (rnd() & 0x1fc0);
    for (int i = 0; i < 64; i++) {
        Obj *o = lock(keys[i]);
        if (g) require(o->id && word(keys[i]) == o->id, "the first lookup writes the mutex's number in its word");
        if (!g && !sets) require(!o->id, "off, without the sets cache: objects are not numbered, as before");
    }
    if (g) require(marks == 64, "each word written is marked");
    for (int i = 0; i < 64; i++) hle(keys[i], g);
    /* (read once: the variable flipped after the first lookups; everything below checks the mode first read) */
#ifdef _WIN32
    _putenv(g ? "HOS_MUTEX_GUEST_ID=0" : "HOS_MUTEX_GUEST_ID=2");
#else
    setenv("HOS_MUTEX_GUEST_ID", g ? "0" : "2", 1);
#endif
    require(mutex_guest_id() == g, "HOS_MUTEX_GUEST_ID is read once: a flip after the first lookup changes nothing");
    long before = lookups_made;
    const uint64_t looks = obj_cache_tl_looks;
    for (int k = 0; k < 20000; k++) lock(keys[rnd() % 64]);
    if (g) require(lookups_made == before, "a word that names the mutex's object: no table lookup");
    if (g == 2) require(obj_cache_tl_looks == looks, "=2: the word answers before the per-thread cache");
    if (g) {
        for (int k = 0; k < 5000; k++) {   /* (words that do not name the mutex's object) */
            const int i = (int)(rnd() % 64);
            uint32_t bad;
            switch (k % 5) {
            case 0: bad = 0; break;
            case 1: bad = (uint32_t)rnd(); break;
            case 2: bad = obj_count + 1 + (uint32_t)(rnd() % 1000); break;
            case 3: bad = lock(keys[(i + 1) % 64])->id; break;
            default: bad = (uint32_t)(rnd() % (obj_count + 1)); break;
            }
            set_word(keys[i], bad);
            before = lookups_made;
            Obj *o = lock(keys[i]);
            require(word(keys[i]) == o->id, "a wrong word is fixed");
            if (g == 1 && no_cache) require(lookups_made == before + (bad != o->id), "=1, no cache: a table lookup when the word is wrong");
        }
    }
    /* objects finalized, made again, re-made as another kind: still the table's */
    for (int k = 0; k < 30000; k++) {
        const uint64_t key = rkeys[rnd() % 300];
        const uint64_t op = rnd() % 100;
        if (op < 3) finalize(key);
        else if (op < 6) {
            Obj *o = obj_nockpt(key, K_EVENT);   /* (the same memory as an event, as a game's stack reused) */
            require(o->key == key && o->kind == K_EVENT && o == table_of(key), "a lookup of another kind is the table's");
        } else {
            Obj *o = lock(key);
            if (g && o->id) require(word(key) == o->id, "the word names the mutex's object after its lookup");
        }
    }
    /* an object with no number: its word is left alone */
    numbered = 0;
    const uint64_t fresh_key = 0xF00000;   /* (above every address before) */
    const uint32_t keep = word(fresh_key);
    Obj *u = lock(fresh_key);
    require(!u->id && word(fresh_key) == keep, "an object with no number leaves the word alone");
    numbered = 1;
    /* outside the guest window, wrapping past 2^64, and off a 4-byte boundary (no atomic access): found all the same, the
       bytes left alone */
    lock(WINDOW + 0x40);
    lock((uint64_t)WINDOW - 0x18);   /* (its word would lie past the window's end) */
    lock(0xFFFFFFFFFFFFFFF0ull);     /* (its address plus MUTEX_GUEST_WORD wraps round to guest address 8) */
    lock(0xE00002);
    /* a null pointer and the rest of the first MiB (never committed: a read there faults): no guest byte read */
    const long reads = range_calls;
    lock(0);
    lock(0x40);
    lock(0xFFFC0);
    require(range_calls == reads, "a mutex in the first MiB: its guest bytes are never read");
    /* only the mutexes' words changed */
    if (g) {
        for (int i = 0; i < 64; i++) memcpy(shadow + keys[i] + MUTEX_GUEST_WORD, win + keys[i] + MUTEX_GUEST_WORD, 4);
        for (int i = 0; i < 300; i++) memcpy(shadow + rkeys[i] + MUTEX_GUEST_WORD, win + rkeys[i] + MUTEX_GUEST_WORD, 4);
    } else {
        require(marks == 0, "off: no guest write marked");
    }
    require(!memcmp(shadow, win, WINDOW), g ? "only the mutexes' words changed" : "off: guest memory untouched");
    return 0;
}
