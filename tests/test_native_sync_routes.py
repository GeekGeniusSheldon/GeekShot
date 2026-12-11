"""HOS_NATIVE_SYNC_FAST's routing (host/nn_os_sync_native.h) names exactly the nn::os functions of the five kinds whose
objects live in game/crates/hos-sync: mutexes, condition variables, events, semaphores and reader/writer locks.

With the switch on, each kind's objects are on one side for the whole run. A function of one of those kinds left out
of the list would run host/nn_os_sync.c's own object beside the native one of the same address: a SignalEvent overload
added there without its line would signal an event no native waiter sleeps on. A line for a function of another kind
(a queue, a timer, a multi-wait holder) would do the reverse. So, read from the source:

- every HLE in nn_os_sync.c that touches one of the five kinds (by its body: the kind, event_init, sema_init; a
  Finalize by the type it takes) has its NAT_<sym> line and its NAT(<sym>) function, and no other has;
- the seven functions other host files call for those kinds (hos.h) are renamed and defined over both ways;
- the form an unrouted function takes (HLE_C) is hos.h's HLE, word for word;
- WaitAny is one loop for both ways (wait_any, unrouted): it reads the switch once and its holder_ready polls an event
  or a semaphore on the side that has it; the native side has no loop, lock or sleep of WaitAny's own;
- a diagnostic keeps nn_os_sync.c's objects only when it is on by the rule its own code reads it with: one read with
  env_on there is read with env_on for the switch (HOS_WAKE_LAT=0 or HOS_WAIT_LOG=off is off, and takes nothing away),
  HOS_MUTEX_WATCH by watch_mutex's own address, and no rule is "set to anything";
- LockMutex and UnlockMutex hand HOS_MUTEX_GUEST_ID's mode (0, 1 or 2) to the native lookup with the guest word and
  the number read in it, and the word is stored and its page marked from the lookup's own call
  (hos_sync_native_store_word), not after the lock: every access to the guest word is the C's, and the crate makes no
  atomic over memory it is handed (no from_ptr): the renderer's capture copies guest pages as plain bytes meanwhile.

tests/test_native_sync_bridge.py runs the bridge itself, with the crate linked.

python -I -B tests/test_native_sync_routes.py
"""
import re
import sys
from pathlib import Path

RUN_ALL_READS = ["game/crates/hos-sync/src/**"]

ROOT = Path(__file__).resolve().parents[1]
NATIVE_TYPES = ("MutexType", "ConditionVariableType", "EventType", "LightEventType", "SystemEventType", "SemaphoreType",
                "LightSemaphoreType", "ReaderWriterLockType")
SHARED = ("hos_guest_mutex_lock", "hos_guest_mutex_unlock", "hos_event_signal", "hos_event_init", "hos_system_event_init",
          "hos_system_event_signal", "hos_system_event_clear")


def block(text, start):
    """The braces' block that opens at or after start, through its closing brace"""
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def macro(text, head):
    """A #define's lines after its first, without the continuation marks and the indentation"""
    lines = text[text.index(head):].split("\n")
    body = []
    for line in lines[1:]:
        body.append(line.rstrip("\\").strip())
        if not line.endswith("\\"):
            break
    return body


def native(sym, body):
    """Whether the HLE function sym, with that body, is one of the five kinds'"""
    if re.search(r"\bK_(MUTEX|COND|EVENT|SEMA|RWLOCK)\b|\b(event_init|sema_init)\(", body):
        return True
    if re.search(r"\bdrop\(ARG\(0\)\)", body):
        return "SystemEventD2" in sym or any(re.search(r"\d+%sE$" % t, sym) for t in NATIVE_TYPES)
    return False


def one_wait_any(src, hle):
    """WaitAny's loop is nn_os_sync.c's alone, and picks the side its events and semaphores are polled on"""
    bad = []
    loop = block(src, src.index("static uint64_t wait_any(uint64_t multiwait, int64_t timeout_ns) {"))
    ready = block(src, src.index("static int holder_ready(Obj *h, int native) {"))
    if "const int native = native_sync();" not in loop or loop.index("native_sync()") > loop.index("AcquireSRWLockExclusive(&mw_lock)"):
        bad.append("wait_any does not read the switch once, before it takes mw_lock")
    if "holder_ready(mw->links[i], native)" not in loop:
        bad.append("wait_any's scan does not pass the switch to holder_ready")
    for kind, poll in (("H_EVENT", "hos_sync_event_peek(h->event)"), ("H_SEMA", "hos_sync_sema_ready(h->event)")):
        case = ready[ready.index("case %s:" % kind):]
        if poll not in case[:case.index("case ", 5)]:
            bad.append("holder_ready's %s does not poll the native object when the switch is on" % kind)
    for word in ("mw_lock", "mw_cv", "hos_cv_sleep", "wait_any", "holder_ready"):
        if re.search(r"\b%s\b" % word, re.sub(r"/\*.*?\*/", " ", hle, flags=re.S)):
            bad.append("nn_os_sync_native_hle.h uses %s: WaitAny's loop is nn_os_sync.c's, one for both ways" % word)
    return bad


def diagnostics(src, top):
    """Each diagnostic that keeps nn_os_sync.c's objects is read for the switch by its own code's rule"""
    bad = []
    kept = block(top, top.index("static const char *native_sync_kept_for(void) {"))
    first = block(top, top.index("int native_sync_first(void) {"))
    names = set(re.findall(r'"(HOS_\w+)"', kept))
    want = {"HOS_MUTEX_WATCH", "HOS_MUTEX_TRACE", "HOS_WAIT_LOG", "HOS_LONG_WAITS", "HOS_WAIT_WHO", "HOS_PROFILE_GATE", "HOS_WAKE_LAT"}
    if names != want:
        bad.append("native_sync_kept_for names %s, not the seven diagnostics" % sorted(names ^ want))
    flags = re.search(r"flags\[\] = \{([^}]*)\}", kept)
    flags = set(re.findall(r'"(HOS_\w+)"', flags.group(1))) if flags else set()
    for name in sorted(names):
        if 'env_on("%s")' % name in src:
            if name not in flags or 'getenv("%s")' % name in kept:
                bad.append("%s is read with env_on in nn_os_sync.c and not for the switch: =0 would take the switch away" % name)
        elif name in flags or 'getenv("%s")' % name not in src:
            bad.append("%s is not read with env_on in nn_os_sync.c: the switch must use that code's own rule" % name)
    if 'getenv("HOS_MUTEX_WATCH")' in kept or "watch_mutex()" not in kept:
        bad.append("HOS_MUTEX_WATCH keeps the objects by watch_mutex's own address, 0 off")
    if "native_sync_kept_for()" not in first or "getenv(" in first:
        bad.append("native_sync_first decides by native_sync_kept_for alone, with no rule of its own")
    return bad


def mutex_word(hle):
    """The guest word's mode and number reach the native lookup, and the word is read, stored and marked in C alone"""
    bad = []
    for call in ("hos_sync_mutex_lock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self(), lr)",
                 "hos_sync_mutex_unlock(key, word, word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self())"):
        if call not in hle:
            bad.append("nn_os_sync_native_hle.h does not make the call %s" % call)
    if hle.count("uint32_t *const word = nat_mutex_word(key, mode);") != 2:
        bad.append("LockMutex's and UnlockMutex's native side take the guest word from nat_mutex_word, once each")
    if hle.count("const int mode = mutex_guest_id();") != 2 or hle.count("mutex_guest_id()") != 2:
        bad.append("LockMutex's and UnlockMutex's native side read HOS_MUTEX_GUEST_ID's mode once each, as a mode (not on or off)")
    store = "void hos_sync_native_store_word(uint32_t *word, uint32_t id) {\n    __atomic_store_n(word, id, __ATOMIC_RELAXED);\n    HOS_WRITTEN(word, 4);\n}"
    if store not in hle or hle.count("HOS_WRITTEN(") != 1 or hle.count("__atomic_store_n(") != 1:
        bad.append("the guest word is stored and its page marked in hos_sync_native_store_word alone (the store, then the "
                   "mark), which the lookup calls before the lock waits")
    for path in sorted((ROOT / "game" / "crates" / "hos-sync" / "src").glob("*.rs")):
        if "from_ptr" in path.read_text(encoding="utf-8"):
            bad.append("%s makes an atomic over memory it was handed (from_ptr): the guest word is read and written by "
                       "nn_os_sync_native_hle.h alone, the renderer's capture copies its page as plain bytes meanwhile" % path.name)
    return bad


def main():
    src = (ROOT / "host" / "nn_os_sync.c").read_text(encoding="utf-8")
    top = (ROOT / "host" / "nn_os_sync_native.h").read_text(encoding="utf-8")
    hle = (ROOT / "host" / "nn_os_sync_native_hle.h").read_text(encoding="utf-8")
    bad = []
    want = {m.group(1) for m in re.finditer(r"^HLE\((\w+)\)", src, re.M) if native(m.group(1), block(src, m.start()))}
    routed = set(re.findall(r"^#define NAT_(\w+) ~,$", top, re.M))
    made = set(re.findall(r"^NAT\((\w+)\) \{", hle, re.M))
    for sym in sorted(want - routed):
        bad.append("%s is one of the five kinds' and has no NAT_ line in nn_os_sync_native.h" % sym)
    for sym in sorted(routed - want):
        bad.append("nn_os_sync_native.h routes %s, which is no function of the five kinds in nn_os_sync.c" % sym)
    for sym in sorted(routed ^ made):
        bad.append("%s: a NAT_ line and a NAT() function go together" % sym)
    if len(want) < 58:
        bad.append("only %d functions of the five kinds found in nn_os_sync.c: this check no longer reads it" % len(want))
    for name in SHARED:
        if not re.search(r"^(int|void) %s\(" % name, src, re.M):
            bad.append("nn_os_sync.c no longer defines %s" % name)
        if "#define %s c_%s\n" % (name, name) not in top or "#undef %s\n" % name not in hle:
            bad.append("%s is not renamed for nn_os_sync.c's own definition and put back after it" % name)
        if not re.search(r"^(int|void) %s\([^)]*\) \{\n    (return |if \()native_sync\(\)" % name, hle, re.M):
            bad.append("nn_os_sync_native_hle.h does not define %s over both ways" % name)
    if src.count('#include "nn_os_sync_native.h"') != 1 or src.index('#include "nn_os_sync_native.h"') > src.index("\nHLE("):
        bad.append("nn_os_sync.c includes nn_os_sync_native.h once, before its first HLE")
    if not src.rstrip().endswith("/* (longshot, HOS_NATIVE_SYNC_FAST: the routed functions' other side) */"):
        bad.append("nn_os_sync.c ends with its include of nn_os_sync_native_hle.h")
    if macro((ROOT / "host" / "hos.h").read_text(encoding="utf-8"), "#define HLE(sym)") != macro(top, "#define HLE_C(sym)"):
        bad.append("nn_os_sync_native.h's HLE_C is no longer host/hos.h's HLE: an unrouted function must be as hos.h makes it")
    bad += one_wait_any(src, hle) + diagnostics(src, top) + mutex_word(hle)
    if bad:
        print("FAIL: HOS_NATIVE_SYNC_FAST's routing\n  " + "\n  ".join(bad))
        return 1
    print("PASS: %d nn::os functions of the five kinds routed, each with its native side; %d shared host functions over "
          "both ways; an unrouted function is hos.h's own; one WaitAny loop; the diagnostics by their own rules; the guest "
          "word's mode and mark" % (len(routed), len(SHARED)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
