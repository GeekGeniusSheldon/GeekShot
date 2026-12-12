/* The output preview's native window swap and its way back (host/nvn_native.c, cut), with no game: published at an idle
   acquisition and swapped back; a swap back that cannot be made (the owner's slots name neither window's textures) ends the
   trial's tag within a second, lets the game's rebuild run again, and the candidate is retired once the rebuilt window drops it.
   Before, the generation stayed published: every present of the preview dropped, the picture on its last frame. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rx_nvn.h"

enum { OUTPUT_TRIAL_EXPIRED, OUTPUT_TRIAL_PREPARING, OUTPUT_TRIAL_READY, OUTPUT_TRIAL_ACTIVE, OUTPUT_TRIAL_SHOWN };
typedef struct { uint64_t x[32]; } Ctx;
#define A64_NOESC
typedef uint32_t DWORD;
typedef long LONG;
typedef struct { int held; } SRWLOCK;
#define SRWLOCK_INIT {0}
static void AcquireSRWLockExclusive(SRWLOCK *s) { if (s->held) abort(); s->held = 1; }
static int TryAcquireSRWLockExclusive(SRWLOCK *s) { if (s->held) return 0; s->held = 1; return 1; }
static void ReleaseSRWLockExclusive(SRWLOCK *s) { if (!s->held) abort(); s->held = 0; }
static DWORD GetCurrentThreadId(void) { return 7; }
typedef struct HosThread HosThread;
static HosThread *hos_self(void) { return NULL; }
static const char *hos_thread_name(HosThread *t) { (void)t; return ""; }

/* Guest memory is the host's here: a guest address is the host pointer, but for the game's framework pointer */
static uint8_t framework[0x100];
static uint64_t h2g(const void *p) { return (uint64_t)(uintptr_t)p; }
#define GP(a) ((void *)(uintptr_t)(a))
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return GP(a); }
int hos_mem_mapped(uint64_t a, uint64_t n) { (void)n; return a != 0; }
/* the named locations: the framework's slot (present.framework) at a made-up guest address */
#define FRAMEWORK_SLOT 0x84000010ull
const char *const *hos_locations_resolved(const uint64_t **at) {
    static const char *const names[] = {"other.location", "present.framework", NULL};
    static const uint64_t where[] = {0x84000008ull, FRAMEWORK_SLOT};
    *at = where;
    return names;
}
static uint64_t recomp_load64(Ctx *c, uint64_t a) {
    (void)c;
    if (a == FRAMEWORK_SLOT) return h2g(framework);
    uint64_t v;
    memcpy(&v, GP(a), sizeof v);
    return v;
}
static uint8_t recomp_load8(Ctx *c, uint64_t a) { (void)c; return *(const uint8_t *)GP(a); }
static void recomp_store64(Ctx *c, uint64_t a, uint64_t v) { (void)c; memcpy(GP(a), &v, sizeof v); }
static void recomp_store8(Ctx *c, uint64_t a, uint8_t v) { (void)c; *(uint8_t *)GP(a) = v; }

static int64_t now = 1000000000;
static int sleeps;
static int64_t hos_now_ns(void) { return now; }
static void hos_sleep_ns(int64_t n) { now += n; sleeps++; }
static int hos_vcore_away(void) { return 0; }
static void hos_vcore_back(void) {}
static void hos_log(const char *fmt, ...) { (void)fmt; }

/* The renderer's trial: its phase, and its publication of the window at the acquisition */
static int phase = OUTPUT_TRIAL_EXPIRED;
static uint64_t generations;
int rx_output_trial_phase(uint64_t serial, int cancel) {
    (void)serial;
    if (cancel) phase = OUTPUT_TRIAL_EXPIRED;
    return phase;
}
int rx_output_trial_publish(uint64_t serial, void (*apply)(void *, uint64_t), void *state) {
    (void)serial;
    if (phase != OUTPUT_TRIAL_READY) return 0;
    phase = OUTPUT_TRIAL_ACTIVE;
    apply(state, ++generations);
    return 1;
}
#include "cut/output_rollback.inc"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static uint8_t owner[0x200], receiver[0x200], graphics[0x600];
static nvn_win stock, rebuilt;
static nvn_tex stock_tex[3], rebuilt_tex[3];
static detached_window candidate;
static SRWLOCK queue = SRWLOCK_INIT;
static unsigned life = 1;
static int queued;

static void owner_names(const nvn_win *w) {
    recomp_store64(NULL, h2g(owner) + 0x70, h2g(w));
    for (int i = 0; i < 3; ++i) recomp_store64(NULL, h2g(owner) + 0x88 + i * 8, w->tex[i]);
}

/* The presentation thread: it takes a present from its queue, presents it, then waits on the empty queue */
static uint64_t present_then_idle(nvn_win *o) {
    nvn_detached_present_received(&queue, life);
#include "cut/output_rollback_tag.inc"
    nvn_detached_present_wait(&queued, &queue, &life);
    return preview;
}

/* The game's thread, at its wait before the window's next acquisition (present.preAcquire) */
static void acquire(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[19] = h2g(receiver);
    nvn_detached_pre_acquire(&c);
}

static int game_rebuild_held(void) {
    Ctx c;
    memset(&c, 0, sizeof c);
    c.x[0] = h2g(owner);
    return hos_defer_native_output_rebuild(&c);
}

static uint64_t publish(void) {
    for (int i = 0; i < 3; ++i) {
        candidate.window.tex[i] = h2g(&candidate.textures[i]);
        candidate.textures[i].serial = 101 + i;
    }
    detached_candidate = &candidate;
    detached_retired = NULL;
    detached_activate_until = now + 2000000000LL;
    owner_names(&stock);
    owner[0xc8] = 0;
    phase = OUTPUT_TRIAL_READY;
    CHECK(present_then_idle(&stock) == 0);
    acquire();
    CHECK(detached_published);
    CHECK(recomp_load64(NULL, h2g(owner) + 0x70) == h2g(&candidate.window));
    CHECK(graphics[0x549] == 1);
    const uint64_t generation = present_then_idle(&candidate.window);
    CHECK(generation && generation == generations);
    return generation;
}

int main(void) {
    for (int i = 0; i < 3; ++i) {
        stock.tex[i] = h2g(&stock_tex[i]);
        rebuilt.tex[i] = h2g(&rebuilt_tex[i]);
    }
    stock.ntex = stock.active = rebuilt.ntex = rebuilt.active = 3;
    owner[0xaa] = 3;
    recomp_store64(NULL, h2g(framework) + 0xd8, h2g(graphics));
    recomp_store64(NULL, h2g(receiver) + 0x180, h2g(owner));
    detached_owner = h2g(owner);
    detached_original = detached_old_window = h2g(&stock);
    detached_boot_addr = h2g(&candidate);
    detached_boot_thread = GetCurrentThreadId();
    detached_idle_enabled = 1;

    /* Published, then No: the next idle acquisition swaps the stock window back */
    publish();
    phase = OUTPUT_TRIAL_EXPIRED;
    acquire();
    CHECK(!detached_published && !detached_published_generation);
    CHECK(recomp_load64(NULL, h2g(owner) + 0x70) == h2g(&stock) && graphics[0x549] == 0);
    CHECK(detached_retired == &candidate);
    CHECK(present_then_idle(&stock) == 0);

    /* Published, then the owner's slots change under it and the game asks for its rebuild: the swap back cannot be made */
    const uint64_t generation = publish();
    recomp_store64(NULL, h2g(owner) + 0x88, h2g(&rebuilt_tex[0]));
    owner[0xc8] = 1;
    CHECK(game_rebuild_held());
    phase = OUTPUT_TRIAL_EXPIRED;
    uint64_t tag = generation;
    for (int frame = 0; frame < 40; ++frame) {
        tag = present_then_idle(&candidate.window);
        acquire();
        now += 100000000;
    }
    if (tag) {
        fprintf(stderr, "FAIL: 4 s after its trial expired and the swap back failed, a present of the preview window still "
                        "carries generation %llu, which the renderer drops: the picture stays on its last frame\n",
                (unsigned long long)tag);
        return 1;
    }
    CHECK(!detached_published_generation);
    CHECK(!game_rebuild_held());   /* (the game's own rebuild runs again) */
    const int slept = sleeps;
    acquire();
    CHECK(sleeps == slept);   /* (no acquisition waits for a rollback given up) */
    CHECK(detached_published && detached_candidate == &candidate);   /* (its storage is still named by the owner) */

    /* The game rebuilt its window: once it names none of the candidate's textures, the candidate is retired */
    owner_names(&rebuilt);
    owner[0xc8] = 0;
    CHECK(present_then_idle(&rebuilt) == 0);
    acquire();
    CHECK(!detached_published && !detached_candidate && detached_retired == &candidate);
    puts("PASS: the preview window is published and swapped back; a swap back that fails ends the trial's tag and "
         "the held rebuild, and the candidate is retired once the rebuilt window drops it");
    return 0;
}
