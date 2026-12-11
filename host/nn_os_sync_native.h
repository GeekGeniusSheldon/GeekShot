/* (longshot) HOS_NATIVE_SYNC_FAST (on unless set off): nn::os's mutexes, condition variables, events, semaphores and
   reader/writer locks on the Rust in game/crates/hos-sync, whose lib.rs says how. This header routes nn_os_sync.c's
   functions for those five kinds there without touching one of them; nn_os_sync_native_hle.h, at the end of the file,
   has what they run then.

   Why: the HLE's synchronization was the largest emulation cost outside the renderer, 1.85 to 3.70 CPU ms a frame in
   the Market, Hyrule Field, the Lost Woods and the Fire Temple (5.2 to 6.4 % of the process). Its objects are 300
   bytes with a lock's fields over three cache lines, every lookup but LockMutex's and UnlockMutex's goes through a
   256 KB cache a thread, and semaphores and reader/writer locks take a host lock at every call. (The five kinds share
   one native lookup cache of 64 KiB; a thread that touches a queue, a timer or a multi-wait still makes this file's
   cache for itself.)

   The two ways never share an object: the switch is read once, before the first object is made, and each kind lives
   on one side for the whole run. Message queues, timers and multi-wait stay here either way: WaitAny is one loop
   (wait_any), which reads an event or a semaphore a holder watches from the side that has it (holder_ready), and a
   signal there pokes WaitAny as one here does (nat_poke). An address is one object's all the same, as in main's one
   table: one of this file's kinds made or finalized at an address ends the native object there (obj_lookup, drop),
   and a native object made or finalized at an address ends this file's object there (hos_sync_native_drop_c).

   =0 (or false, off, no): every function runs as written in nn_os_sync.c. So do a Tracy build and the browser's (which
   say so in the log, once: native_sync_not_built_said), and a run that turns on one of the diagnostics that print
   from inside this file's own waits (native_sync_kept_for names
   them, each by the rule its own code reads it with: one set to 0 or off is off, and keeps nothing): what they log is
   this file's objects. HOS_CHAIN, the virtual cores and the 10 s mutex line are the same both ways. */
#ifndef NN_OS_SYNC_NATIVE_H
#define NN_OS_SYNC_NATIVE_H

#if !defined(__EMSCRIPTEN__) && !defined(TRACY_ENABLE)
#define NATIVE_SYNC_BUILT 1

/* ---- game/crates/hos-sync/src/ffi.rs: one function a nn::os call; key the guest address, me the calling thread:
   hos_self() as a number (nat_self), 0 for a thread with none. The Rust keeps it as a lock's owner and never reads
   through it ---- */
enum { HOS_SYNC_NO_HANDOFF = 1, HOS_SYNC_SIGNAL_ALWAYS = 2, HOS_SYNC_SPIN_ALWAYS = 4, HOS_SYNC_KEEP_DEAD = 8 };   /* (configure's flags) */
void hos_sync_configure(uint32_t flags);
void hos_sync_init(uint64_t key, uint32_t kind);
void hos_sync_drop(uint64_t key);
/* (word: the mutex's guest word or NULL, which the Rust never reads or writes: it comes back in
   hos_sync_native_store_word; hint: the number this side read in it just before; mode: HOS_MUTEX_GUEST_ID's, 1 the lookup
   cache before the hint, 2 the hint first. lock: 1 when its first attempt found the mutex owned by another thread) */
int32_t hos_sync_mutex_lock(uint64_t key, uint32_t *word, uint32_t hint, int32_t mode, uint64_t me, uint64_t lr);
void hos_sync_mutex_unlock(uint64_t key, uint32_t *word, uint32_t hint, int32_t mode, uint64_t me);
int32_t hos_sync_mutex_try_lock(uint64_t key, uint64_t me);
int32_t hos_sync_mutex_held(uint64_t key, uint64_t me);
void hos_sync_cv_signal(uint64_t key);
void hos_sync_cv_broadcast(uint64_t key);
int32_t hos_sync_cv_wait(uint64_t key, uint64_t mutex, uint64_t me, int64_t timeout_ns);
void hos_sync_event_init(uint64_t key, int32_t signaled, int32_t auto_clear);
int32_t hos_sync_event_signal(uint64_t key);
void hos_sync_event_clear(uint64_t key);
int32_t hos_sync_event_wait(uint64_t key, int64_t timeout_ns, int32_t try_only);
int32_t hos_sync_event_peek(uint64_t key);
void hos_sync_sema_init(uint64_t key, int32_t initial, int32_t max);
void hos_sync_sema_acquire(uint64_t key);
int32_t hos_sync_sema_acquire_for(uint64_t key, int64_t ns);
void hos_sync_sema_release(uint64_t key, int32_t n);
int32_t hos_sync_sema_ready(uint64_t key);
int32_t hos_sync_rw_read(uint64_t key, uint64_t me, int32_t try_only);
void hos_sync_rw_unread(uint64_t key);
int32_t hos_sync_rw_write(uint64_t key, uint64_t me, int32_t try_only);
void hos_sync_rw_unwrite(uint64_t key, uint64_t me);
int32_t hos_sync_rw_write_held(uint64_t key, uint64_t me);
/* (what the Rust asks back, nn_os_sync_native_hle.h: the log line of a mutex wait of over 10 s, its owner a number to
   look up among the live threads; a mutex's number stored in its guest word and the page marked, before it waits for
   the mutex; and this file's own object of an address ended, when it has made an object there. The native Finalizes
   call the last too) */
void hos_sync_native_stuck(uint64_t key, uint64_t owner, uint32_t waiters);
void hos_sync_native_store_word(uint32_t *word, uint32_t id);
void hos_sync_native_drop_c(uint64_t key);

/* ---- the switch, read once through an atomic word (as obj_cache_mode): -1 not read yet, then 0 or 1 ---------------- */
static int native_sync_mode = -1;
static uint64_t watch_mutex(void);   /* (HOS_MUTEX_WATCH's address, nn_os_sync.c) */
/* The diagnostic that is on for this run and logs from inside this file's waits, locks or signals (the run then keeps
   this file's objects), or NULL. Each by the rule its own code turns it on with, so one that is set and off (=0,
   =off, an address of 0, a time that is no number) does not take the switch away: HOS_WAIT_LOG, HOS_LONG_WAITS and
   HOS_WAKE_LAT by env_on (logged_wait, wake_lat_on); HOS_MUTEX_WATCH a hex address that is not 0 (watch_mutex);
   HOS_MUTEX_TRACE a whole number of ms from 1 to 2147483647 (mutex_lock); HOS_WAIT_WHO set at all, a thread's name
   (who_note_wait); HOS_PROFILE_GATE a name of under 64 characters, a colon, a caller (prof_gate_match) */
static const char *native_sync_kept_for(void) {
    static const char *const flags[] = {"HOS_WAIT_LOG", "HOS_LONG_WAITS", "HOS_WAKE_LAT"};
    const char *v, *colon;
    char *end = NULL;
    for (size_t i = 0; i < sizeof flags / sizeof flags[0]; i++)
        if (env_on(flags[i])) return flags[i];
    if (watch_mutex()) return "HOS_MUTEX_WATCH";
    if ((v = getenv("HOS_MUTEX_TRACE"))) {
        const long long ms = strtoll(v, &end, 10);
        if (end != v && !*end && ms > 0 && ms <= INT32_MAX) return "HOS_MUTEX_TRACE";
    }
    if (getenv("HOS_WAIT_WHO")) return "HOS_WAIT_WHO";
    if ((v = getenv("HOS_PROFILE_GATE")) && (colon = strchr(v, ':')) && colon - v < 64) return "HOS_PROFILE_GATE";
    return NULL;
}
static __attribute__((noinline, cold)) int native_sync_first(void) {
    int on = env_on_or("HOS_NATIVE_SYNC_FAST", 1);
    const char *const kept_for = on ? native_sync_kept_for() : NULL;
    if (kept_for) on = 0;
    if (on)
        hos_sync_configure((env_on("HOS_NO_HANDOFF") ? HOS_SYNC_NO_HANDOFF : 0) |
                           (env_on("HOS_CV_SIGNAL_ALWAYS") ? HOS_SYNC_SIGNAL_ALWAYS : 0) |
                           (env_on("HOS_SPIN_ALWAYS") ? HOS_SYNC_SPIN_ALWAYS : 0) |
                           (env_on("HOS_KEEP_DEAD_OBJECTS") ? HOS_SYNC_KEEP_DEAD : 0));
    /* (two first calls at once both read the same environment and configure the same; one of them logs. The mode is
       stored with release, after the configure, and read with acquire: a thread that reads the native objects on has
       the switches they were configured with, hos-sync's CONFIG, a plain store before this one)
       The one line of every run, on or off, by the switch or by a diagnostic: "sync: native objects on" or "off" with
       the value the run went by, so a log says which side's objects it ran on */
    int unread = -1;
    if (__atomic_compare_exchange_n(&native_sync_mode, &unread, on, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED))
        hos_log("sync: native objects %s (HOS_NATIVE_SYNC_FAST=%d%s%s): mutexes, condition variables, events, semaphores "
                "and reader/writer locks are %s", on ? "on" : "off", on, kept_for ? ", kept off by " : "",
                kept_for ? kept_for : "", on ? "game/crates/hos-sync's" : "nn_os_sync.c's own");
    return on;
}
static inline int native_sync(void) {
    const int m = __atomic_load_n(&native_sync_mode, __ATOMIC_ACQUIRE);
    return __builtin_expect(m >= 0, 1) ? m : native_sync_first();
}

/* ---- the routing: a function of the list below runs its nat_ twin (NAT(sym), nn_os_sync_native_hle.h) when the switch
   is on. HLE(sym) picks the routed form at compile time for a name with a NAT_<sym> line, and is hos.h's own, word for
   word, for every other (the queues, the timers, the multi-wait's holders): NAT_<sym> is "~," so the name's HLE_PICK
   sees one argument more and takes HLE_NATIVE. */
#define HLE_PICK_(a, b, ...) b
#define HLE_PICK(...) HLE_PICK_(__VA_ARGS__)
#define HLE_C(sym) \
    static void hle_##sym(Ctx *c __attribute__((unused))); \
    void imp_##sym(Ctx *c) { \
        static HleCount h = {.name = #sym}; \
        if (hos_hle_stats) hos_hle_counted(&h, hle_##sym, c); \
        else hle_##sym(c); \
    } \
    static void hle_##sym(Ctx *c __attribute__((unused)))
#define HLE_NATIVE(sym) \
    static void hle_##sym(Ctx *c __attribute__((unused))); \
    static void nat_##sym(Ctx *c __attribute__((unused))); \
    void imp_##sym(Ctx *c) { \
        static HleCount h = {.name = #sym}; \
        if (hos_hle_stats) hos_hle_counted(&h, native_sync() ? nat_##sym : hle_##sym, c); \
        else if (native_sync()) nat_##sym(c); \
        else hle_##sym(c); \
    } \
    static void hle_##sym(Ctx *c __attribute__((unused)))
#undef HLE
#define HLE(sym) HLE_PICK(NAT_##sym HLE_NATIVE, HLE_C, ~)(sym)
#define NAT(sym) static void nat_##sym(Ctx *c __attribute__((unused)))

#define NAT__ZN2nn2os15InitializeMutexEPNS0_9MutexTypeEbi ~,
#define NAT__ZN2nn2os13FinalizeMutexEPNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os9LockMutexEPNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os12TryLockMutexEPNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os28IsMutexLockedByCurrentThreadEPKNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os27InitializeConditionVariableEPNS0_21ConditionVariableTypeE ~,
#define NAT__ZN2nn2os25FinalizeConditionVariableEPNS0_21ConditionVariableTypeE ~,
#define NAT__ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE ~,
#define NAT__ZN2nn2os26BroadcastConditionVariableEPNS0_21ConditionVariableTypeE ~,
#define NAT__ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE ~,
#define NAT__ZN2nn2os15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE ~,
#define NAT__ZN2nn2os13FinalizeEventEPNS0_9EventTypeE ~,
#define NAT__ZN2nn2os11SignalEventEPNS0_9EventTypeE ~,
#define NAT__ZN2nn2os10ClearEventEPNS0_9EventTypeE ~,
#define NAT__ZN2nn2os20InitializeLightEventEPNS0_14LightEventTypeEbNS0_14EventClearModeE ~,
#define NAT__ZN2nn2os18FinalizeLightEventEPNS0_14LightEventTypeE ~,
#define NAT__ZN2nn2os16SignalLightEventEPNS0_14LightEventTypeE ~,
#define NAT__ZN2nn2os15ClearLightEventEPNS0_14LightEventTypeE ~,
#define NAT__ZN2nn2os14WaitLightEventEPNS0_14LightEventTypeE ~,
#define NAT__ZN2nn2os19TimedWaitLightEventEPNS0_14LightEventTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os18DestroySystemEventEPNS0_15SystemEventTypeE ~,
#define NAT__ZN2nn2os16ClearSystemEventEPNS0_15SystemEventTypeE ~,
#define NAT__ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE ~,
#define NAT__ZN2nn2os18TryWaitSystemEventEPNS0_15SystemEventTypeE ~,
#define NAT__ZN2nn2os19InitializeSemaphoreEPNS0_13SemaphoreTypeEii ~,
#define NAT__ZN2nn2os17FinalizeSemaphoreEPNS0_13SemaphoreTypeE ~,
#define NAT__ZN2nn2os16AcquireSemaphoreEPNS0_13SemaphoreTypeE ~,
#define NAT__ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeEi ~,
#define NAT__ZN2nn2os24InitializeLightSemaphoreEPNS0_18LightSemaphoreTypeEii ~,
#define NAT__ZN2nn2os22FinalizeLightSemaphoreEPNS0_18LightSemaphoreTypeE ~,
#define NAT__ZN2nn2os21AcquireLightSemaphoreEPNS0_18LightSemaphoreTypeE ~,
#define NAT__ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeE ~,
#define NAT__ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeEi ~,
#define NAT__ZN2nn2os21TimedAcquireSemaphoreEPNS0_13SemaphoreTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os26TimedAcquireLightSemaphoreEPNS0_18LightSemaphoreTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os24TryAcquireLightSemaphoreEPNS0_18LightSemaphoreTypeE ~,
#define NAT__ZN2nn2os26InitializeReaderWriterLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os24FinalizeReaderWriterLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os15AcquireReadLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os18TryAcquireReadLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os15ReleaseReadLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os16AcquireWriteLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os19TryAcquireWriteLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os16ReleaseWriteLockEPNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os30IsWriteLockHeldByCurrentThreadEPKNS0_20ReaderWriterLockTypeE ~,
#define NAT__ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb ~,
#define NAT__ZN2nn2os17SignalSystemEventEPNS0_15SystemEventTypeE ~,
#define NAT__ZN2nn2os20TimedWaitSystemEventEPNS0_15SystemEventTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE ~,
#define NAT__ZN2nn2os33AttachWritableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE ~,
#define NAT__ZN2nn2os17AttachSystemEventEPNS0_15SystemEventTypeEjbjbNS0_14EventClearModeE ~,
#define NAT__ZN2nn2os11SystemEventC2ENS0_14EventClearModeEb ~,
#define NAT__ZN2nn2os11SystemEventD2Ev ~,
#define NAT__ZN2nn2os9WaitEventEPNS0_9EventTypeE ~,
#define NAT__ZN2nn2os12TryWaitEventEPNS0_9EventTypeE ~,
#define NAT__ZN2nn2os14TimedWaitEventEPNS0_9EventTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os17TryWaitLightEventEPNS0_14LightEventTypeE ~,
#define NAT__ZN2nn2os26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE ~,
#define NAT__ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeE ~,
#define NAT__ZN2nn2os19TryAcquireSemaphoreEPNS0_13SemaphoreTypeE ~,
/* The functions other host files call (hos.h) are routed the same way: nn_os_sync.c's definition of each becomes
   c_<name>, as written, and nn_os_sync_native_hle.h defines the name itself over both. */
static int c_hos_guest_mutex_lock(uint64_t guest, uint64_t lr);
static void c_hos_guest_mutex_unlock(uint64_t guest, uint64_t lr);
static void c_hos_event_signal(uint64_t guest_event);
static void c_hos_event_init(uint64_t guest_event, int signaled, int clear_mode);
static void c_hos_system_event_init(uint64_t key, int autoclear);
static void c_hos_system_event_signal(uint64_t key);
static void c_hos_system_event_clear(uint64_t key);
#define hos_guest_mutex_lock c_hos_guest_mutex_lock
#define hos_guest_mutex_unlock c_hos_guest_mutex_unlock
#define hos_event_signal c_hos_event_signal
#define hos_event_init c_hos_event_init
#define hos_system_event_init c_hos_system_event_init
#define hos_system_event_signal c_hos_system_event_signal
#define hos_system_event_clear c_hos_system_event_clear

#else
#define NATIVE_SYNC_BUILT 0
/* (no native objects in this build: wait_any's and holder_ready's choice is always this file's own) */
#define native_sync() 0
#define hos_sync_event_peek(key) 0
#define hos_sync_sema_ready(key) 0
/* The one line of every run (native_sync_first's, in a build that has the native objects) for a build that has none,
   where HOS_NATIVE_SYNC_FAST is not read: a log says which side's objects it ran on all the same. Said once, by the
   run's first Initialize (fresh, nn_os_sync.c: under no lock, and on no lookup's path) */
#ifdef __EMSCRIPTEN__
#define NATIVE_SYNC_NOT_BUILT_FOR "__EMSCRIPTEN__"
#else
#define NATIVE_SYNC_NOT_BUILT_FOR "TRACY_ENABLE"
#endif
static void native_sync_not_built_said(void) {
    static int said;
    if (__atomic_load_n(&said, __ATOMIC_RELAXED) || __atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) return;
    hos_log("sync: native objects off (built with " NATIVE_SYNC_NOT_BUILT_FOR ", HOS_NATIVE_SYNC_FAST is not read): mutexes, "
            "condition variables, events, semaphores and reader/writer locks are nn_os_sync.c's own");
}
#endif
#endif
