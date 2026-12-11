/* (longshot) HOS_NATIVE_SYNC_FAST's side of nn_os_sync.c's functions (nn_os_sync_native.h says what and why): each
   NAT(sym) is the HLE(sym) of that name over game/crates/hos-sync's objects. Included at the end of nn_os_sync.c, whose
   multi-wait, kinds and guest-word rules it uses. The virtual cores' checkpoint is made here, before the call, as obj()
   makes it: a wait in the Rust gives the core up and takes it back itself. */
#if NATIVE_SYNC_BUILT
#undef hos_guest_mutex_lock
#undef hos_guest_mutex_unlock
#undef hos_event_signal
#undef hos_event_init
#undef hos_system_event_init
#undef hos_system_event_signal
#undef hos_system_event_clear

#define NAT_CHECKPOINT() hos_vcore_checkpoint()   /* (virtual cores: every nn::os call, where a better waiter takes the core) */
static inline uint64_t nat_self(void) { return (uint64_t)(uintptr_t)hos_self(); }

/* ---- mutex: its number in the guest's own MutexType, as obj_by_word keeps it, in HOS_MUTEX_GUEST_ID's mode, which
   goes to the Rust's lookup: 1 the lookup cache before the number, 2 the number first; 0, the guest struct is left
   alone. The word only where obj_by_word would touch it: in the guest window, on a 4-byte boundary, above the null
   pointer's pages. Every access to it is made here, in C, with obj_by_word's own __atomic load and store on a
   uint32_t, as on main: the Rust gets the number read (hint) and the word's address only to give it back with the
   number to store (hos_sync_native_store_word), and never reads or writes guest memory itself. The renderer's capture
   copies guest pages as plain bytes on other threads meanwhile (gpu/vk/vk_memory.cpp, copy_part), which a Rust atomic
   made over the word does not allow; C's store is what obj_by_word has always made beside that copy, which reads the
   old or the new number as it reads any guest byte the game's threads write meanwhile */
static uint32_t *nat_mutex_word(uint64_t key, int mode) {
    if (!mode || key < MUTEX_GUEST_LOW || ((key + MUTEX_GUEST_WORD) & 3)) return NULL;
    char *m = (char *)hos_guest_range(key, MUTEX_GUEST_WORD + 4);
    return m ? (uint32_t *)(m + MUTEX_GUEST_WORD) : NULL;
}
static int nat_mutex_lock(uint64_t key, uint64_t lr) {   /* 1: the first attempt found it owned by another thread */
    NAT_CHECKPOINT();
    const int mode = mutex_guest_id();
    uint32_t *const word = nat_mutex_word(key, mode);
    return hos_sync_mutex_lock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self(), lr);
}
static void nat_mutex_unlock(uint64_t key) {
    NAT_CHECKPOINT();
    const int mode = mutex_guest_id();
    uint32_t *const word = nat_mutex_word(key, mode);
    hos_sync_mutex_unlock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self());
}
/* (the Rust's lookup, when the number read was not the mutex's, before it tries for the mutex: word is nat_mutex_word's,
   given back. obj_by_word's store and mark, the write then the mark, so a capture taken while the lock sleeps behind
   the mutex's owner has the change) */
void hos_sync_native_store_word(uint32_t *word, uint32_t id) {
    __atomic_store_n(word, id, __ATOMIC_RELAXED);
    HOS_WRITTEN(word, 4);
}
/* (the Rust's table, when it has made an object at key, by its Initialize or on first use, with its own lock let go;
   and a native Finalize, nat_drop.
   On main one table has every kind, and an address made an object of another kind replaces what was there
   (obj_lookup: "memory reused for another kind of object"). With the switch on a queue, a timer, a multi-wait or a
   holder the game left at key without a Finalize is in this file's table, which the native lookup does not see: it
   would stay alive there for the run, a queue with its buffer. So it is ended here, as drop ends it: a tombstone. A
   queue's buffer is freed here too, as obj_lookup frees it on main when the address is made an object again: the
   address is the native object's from here on, so this table may never make it again, and the tombstone keeps its
   slot, and would keep the buffer, until another address or a rehash takes the slot (bury_locked):
   queue_free_locked, which says what a thread in the queue finds. c_live_entries is 0 while this table has no live
   object: nothing to end, and no lock taken. A tombstone is not looked for: a queue the game did finalize gave its
   buffer back at that Finalize (drop). Under mw_lock when WaitAny's scan makes a watched event or semaphore on first
   use: table_lock, as obj_lookup takes it there) */
void hos_sync_native_drop_c(uint64_t key) {
    if (!__atomic_load_n(&c_live_entries, __ATOMIC_ACQUIRE)) return;
    Obj *retry_obj = NULL;
    int retry_kind = 0;
    AcquireSRWLockExclusive(&table_lock);
    Obj *o = find_locked(key);
    if (o) {
        const int old_kind = o->kind;
        obj_kind_set(o, 0);
        retry_kind = obj_storage_free_locked(o, old_kind);
        if (retry_kind) retry_obj = o;
    }
    ReleaseSRWLockExclusive(&table_lock);
    if (retry_obj) obj_storage_free_deferred(retry_obj, retry_kind);
}
/* (every native Finalize. A Finalize ends whatever its address has, as drop does in main's one table: the native
   object, and one of this file's kinds made at the address since, which ended the native object when it was made
   (obj_lookup). A game that initializes an event, reuses its memory as a message queue and only then finalizes the
   event has ended the queue on main; left alive here, its messages would still be received) */
static void nat_drop(uint64_t key) {
    hos_sync_drop(key);
    hos_sync_native_drop_c(key);
}
/* (the Rust's mutex_lock. owner is the number a lock gave as its thread, nat_self, kept since: its thread may have ended
   with the mutex still its own and been freed, so it is named only when it is one of the live threads'
   (hos_thread_name_live, which compares it and reads nothing through it until then), and by its number otherwise) */
void hos_sync_native_stuck(uint64_t key, uint64_t owner, uint32_t waiters) {
    char holder[48] = "nobody", waiter[48];
    if (owner && !hos_thread_name_live((const HosThread *)(uintptr_t)owner, holder, sizeof holder))
        snprintf(holder, sizeof holder, "a thread that has ended (%#llx)", (unsigned long long)owner);
    hos_thread_name_copy(hos_self(), waiter, sizeof waiter);
    hos_log("mutex %#llx: %s waiting 10 s; held by %s (%u waiting)", (unsigned long long)key, waiter, holder, (unsigned)waiters);
}

/* ---- events and semaphores: a change pokes WaitAny as event_signal and sema_release do (poke_multiwait reads the
   changed object's address alone) */
static void nat_poke(uint64_t key) {
    if (!__atomic_load_n(&mw_waiting, __ATOMIC_SEQ_CST)) return;
    Obj changed;
    changed.key = key;
    poke_multiwait(&changed);
}
static void nat_event_init(uint64_t key, int signaled, int clear_mode) {
    NAT_CHECKPOINT();
    hos_sync_event_init(key, signaled != 0, clear_mode == 1);
}
static void nat_event_signal(uint64_t key) {
    NAT_CHECKPOINT();
    if (hos_sync_event_signal(key)) nat_poke(key);
}
static void nat_event_clear(uint64_t key) {
    NAT_CHECKPOINT();
    hos_sync_event_clear(key);
}
static int nat_event_wait(uint64_t key, int64_t timeout_ns, int try_only) {
    NAT_CHECKPOINT();
    return hos_sync_event_wait(key, timeout_ns, try_only);
}
static void nat_sema_init(uint64_t key, int initial, int max) {
    NAT_CHECKPOINT();
    hos_sync_sema_init(key, initial, max);
}
static void nat_sema_release(uint64_t key, int n) {
    NAT_CHECKPOINT();
    hos_sync_sema_release(key, n);
    nat_poke(key);
}
static int nat_sema_acquire_for(uint64_t key, int64_t ns) {
    NAT_CHECKPOINT();
    return hos_sync_sema_acquire_for(key, ns);
}

/* (WaitAny, TimedWaitAny and TryWaitAny are not routed: nn_os_sync.c's wait_any is the one loop for both ways, and its
   holder_ready reads a watched event or semaphore from the Rust when the switch is on) */

/* ---- the functions, in nn_os_sync.c's order ---------------------------------------------------------------- */
NAT(_ZN2nn2os15InitializeMutexEPNS0_9MutexTypeEbi) { NAT_CHECKPOINT(); hos_sync_init(ARG(0), K_MUTEX); }
NAT(_ZN2nn2os13FinalizeMutexEPNS0_9MutexTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os9LockMutexEPNS0_9MutexTypeE) { nat_mutex_lock(ARG(0), c->x[30]); }
NAT(_ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE) { nat_mutex_unlock(ARG(0)); }
NAT(_ZN2nn2os12TryLockMutexEPNS0_9MutexTypeE) { NAT_CHECKPOINT(); RET(hos_sync_mutex_try_lock(ARG(0), nat_self())); }
NAT(_ZN2nn2os28IsMutexLockedByCurrentThreadEPKNS0_9MutexTypeE) { NAT_CHECKPOINT(); RET(hos_sync_mutex_held(ARG(0), nat_self())); }
NAT(_ZN2nn2os27InitializeConditionVariableEPNS0_21ConditionVariableTypeE) { NAT_CHECKPOINT(); hos_sync_init(ARG(0), K_COND); }
NAT(_ZN2nn2os25FinalizeConditionVariableEPNS0_21ConditionVariableTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os23SignalConditionVariableEPNS0_21ConditionVariableTypeE) { NAT_CHECKPOINT(); hos_sync_cv_signal(ARG(0)); }
NAT(_ZN2nn2os26BroadcastConditionVariableEPNS0_21ConditionVariableTypeE) { NAT_CHECKPOINT(); hos_sync_cv_broadcast(ARG(0)); }
NAT(_ZN2nn2os21WaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeE) { NAT_CHECKPOINT(); hos_sync_cv_wait(ARG(0), ARG(1), nat_self(), -1); }
NAT(_ZN2nn2os15InitializeEventEPNS0_9EventTypeEbNS0_14EventClearModeE) { nat_event_init(ARG(0), (int)(ARG(1) & 1), (int)ARG(2)); }
NAT(_ZN2nn2os13FinalizeEventEPNS0_9EventTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os11SignalEventEPNS0_9EventTypeE) { nat_event_signal(ARG(0)); }
NAT(_ZN2nn2os10ClearEventEPNS0_9EventTypeE) { nat_event_clear(ARG(0)); }
NAT(_ZN2nn2os20InitializeLightEventEPNS0_14LightEventTypeEbNS0_14EventClearModeE) { nat_event_init(ARG(0), (int)(ARG(1) & 1), (int)ARG(2)); }
NAT(_ZN2nn2os18FinalizeLightEventEPNS0_14LightEventTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os16SignalLightEventEPNS0_14LightEventTypeE) { nat_event_signal(ARG(0)); }
NAT(_ZN2nn2os15ClearLightEventEPNS0_14LightEventTypeE) { nat_event_clear(ARG(0)); }
NAT(_ZN2nn2os14WaitLightEventEPNS0_14LightEventTypeE) { nat_event_wait(ARG(0), 0, 0); }
NAT(_ZN2nn2os19TimedWaitLightEventEPNS0_14LightEventTypeENS_8TimeSpanE) { RET(nat_event_wait(ARG(0), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0)); }
NAT(_ZN2nn2os18DestroySystemEventEPNS0_15SystemEventTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os16ClearSystemEventEPNS0_15SystemEventTypeE) { nat_event_clear(ARG(0)); }
NAT(_ZN2nn2os15WaitSystemEventEPNS0_15SystemEventTypeE) { nat_event_wait(ARG(0), 0, 0); }
NAT(_ZN2nn2os18TryWaitSystemEventEPNS0_15SystemEventTypeE) { RET(nat_event_wait(ARG(0), 0, 1)); }
NAT(_ZN2nn2os19InitializeSemaphoreEPNS0_13SemaphoreTypeEii) { nat_sema_init(ARG(0), (int)ARG(1), (int)ARG(2)); }
NAT(_ZN2nn2os17FinalizeSemaphoreEPNS0_13SemaphoreTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os16AcquireSemaphoreEPNS0_13SemaphoreTypeE) { NAT_CHECKPOINT(); hos_sync_sema_acquire(ARG(0)); }
NAT(_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeEi) { nat_sema_release(ARG(0), (int)ARG(1)); }
NAT(_ZN2nn2os24InitializeLightSemaphoreEPNS0_18LightSemaphoreTypeEii) { nat_sema_init(ARG(0), (int)ARG(1), (int)ARG(2)); }
NAT(_ZN2nn2os22FinalizeLightSemaphoreEPNS0_18LightSemaphoreTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os21AcquireLightSemaphoreEPNS0_18LightSemaphoreTypeE) { NAT_CHECKPOINT(); hos_sync_sema_acquire(ARG(0)); }
NAT(_ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeE) { nat_sema_release(ARG(0), 1); }
NAT(_ZN2nn2os21ReleaseLightSemaphoreEPNS0_18LightSemaphoreTypeEi) { nat_sema_release(ARG(0), (int)ARG(1)); }
NAT(_ZN2nn2os21TimedAcquireSemaphoreEPNS0_13SemaphoreTypeENS_8TimeSpanE) { RET(nat_sema_acquire_for(ARG(0), (int64_t)ARG(1))); }
NAT(_ZN2nn2os26TimedAcquireLightSemaphoreEPNS0_18LightSemaphoreTypeENS_8TimeSpanE) { RET(nat_sema_acquire_for(ARG(0), (int64_t)ARG(1))); }
NAT(_ZN2nn2os24TryAcquireLightSemaphoreEPNS0_18LightSemaphoreTypeE) { RET(nat_sema_acquire_for(ARG(0), 0)); }
NAT(_ZN2nn2os26InitializeReaderWriterLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); hos_sync_init(ARG(0), K_RWLOCK); }
NAT(_ZN2nn2os24FinalizeReaderWriterLockEPNS0_20ReaderWriterLockTypeE) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os15AcquireReadLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); hos_sync_rw_read(ARG(0), nat_self(), 0); }
NAT(_ZN2nn2os18TryAcquireReadLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); RET(hos_sync_rw_read(ARG(0), nat_self(), 1)); }
NAT(_ZN2nn2os15ReleaseReadLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); hos_sync_rw_unread(ARG(0)); }
NAT(_ZN2nn2os16AcquireWriteLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); hos_sync_rw_write(ARG(0), nat_self(), 0); }
NAT(_ZN2nn2os19TryAcquireWriteLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); RET(hos_sync_rw_write(ARG(0), nat_self(), 1)); }
NAT(_ZN2nn2os16ReleaseWriteLockEPNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); hos_sync_rw_unwrite(ARG(0), nat_self()); }
NAT(_ZN2nn2os30IsWriteLockHeldByCurrentThreadEPKNS0_20ReaderWriterLockTypeE) { NAT_CHECKPOINT(); RET(hos_sync_rw_write_held(ARG(0), nat_self())); }
NAT(_ZN2nn2os17CreateSystemEventEPNS0_15SystemEventTypeENS0_14EventClearModeEb) { nat_event_init(ARG(0), 0, (int)ARG(1)); RET(0); }
NAT(_ZN2nn2os17SignalSystemEventEPNS0_15SystemEventTypeE) { nat_event_signal(ARG(0)); }
NAT(_ZN2nn2os20TimedWaitSystemEventEPNS0_15SystemEventTypeENS_8TimeSpanE) { RET(nat_event_wait(ARG(0), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0)); }
NAT(_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE) { nat_event_init(ARG(0), 0, (int)ARG(3)); }
NAT(_ZN2nn2os33AttachWritableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE) { nat_event_init(ARG(0), 0, (int)ARG(3)); }
NAT(_ZN2nn2os17AttachSystemEventEPNS0_15SystemEventTypeEjbjbNS0_14EventClearModeE) { nat_event_init(ARG(0), 0, (int)ARG(5)); }
NAT(_ZN2nn2os11SystemEventC2ENS0_14EventClearModeEb) { nat_event_init(ARG(0), 0, (int)ARG(1)); }
NAT(_ZN2nn2os11SystemEventD2Ev) { nat_drop(ARG(0)); }
NAT(_ZN2nn2os9WaitEventEPNS0_9EventTypeE) { nat_event_wait(ARG(0), 0, 0); }
NAT(_ZN2nn2os12TryWaitEventEPNS0_9EventTypeE) { RET(nat_event_wait(ARG(0), 0, 1)); }
NAT(_ZN2nn2os14TimedWaitEventEPNS0_9EventTypeENS_8TimeSpanE) { RET(nat_event_wait(ARG(0), (int64_t)ARG(1) > 0 ? (int64_t)ARG(1) : 1, (int64_t)ARG(1) <= 0)); }
NAT(_ZN2nn2os17TryWaitLightEventEPNS0_14LightEventTypeE) { RET(nat_event_wait(ARG(0), 0, 1)); }
NAT(_ZN2nn2os26TimedWaitConditionVariableEPNS0_21ConditionVariableTypeEPNS0_9MutexTypeENS_8TimeSpanE) { NAT_CHECKPOINT(); RET(hos_sync_cv_wait(ARG(0), ARG(1), nat_self(), (int64_t)ARG(2) > 0 ? (int64_t)ARG(2) : 0)); }
NAT(_ZN2nn2os16ReleaseSemaphoreEPNS0_13SemaphoreTypeE) { nat_sema_release(ARG(0), 1); }
NAT(_ZN2nn2os19TryAcquireSemaphoreEPNS0_13SemaphoreTypeE) { RET(nat_sema_acquire_for(ARG(0), 0)); }
/* ---- what other host files call (hos.h): over both ways ----------------------------------------------------- */
int hos_guest_mutex_lock(uint64_t guest, uint64_t lr) {
    return native_sync() ? nat_mutex_lock(guest, lr) : c_hos_guest_mutex_lock(guest, lr);
}
void hos_guest_mutex_unlock(uint64_t guest, uint64_t lr) {
    if (native_sync()) nat_mutex_unlock(guest);
    else c_hos_guest_mutex_unlock(guest, lr);
}
void hos_event_signal(uint64_t guest_event) {
    if (native_sync()) nat_event_signal(guest_event);
    else c_hos_event_signal(guest_event);
}
void hos_event_init(uint64_t guest_event, int signaled, int clear_mode) {
    if (native_sync()) nat_event_init(guest_event, signaled, clear_mode);
    else c_hos_event_init(guest_event, signaled, clear_mode);
}
void hos_system_event_init(uint64_t key, int autoclear) {
    if (native_sync()) nat_event_init(key, 0, autoclear);
    else c_hos_system_event_init(key, autoclear);
}
void hos_system_event_signal(uint64_t key) {
    if (native_sync()) nat_event_signal(key);
    else c_hos_system_event_signal(key);
}
void hos_system_event_clear(uint64_t key) {
    if (native_sync()) nat_event_clear(key);
    else c_hos_system_event_clear(key);
}
#endif
