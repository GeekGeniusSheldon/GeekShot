"""HOS_NATIVE_SYNC_FAST's bridge, run for real: host/nn_os_sync.c itself (with host/nn_os_sync_native.h and
host/nn_os_sync_native_hle.h) compiled whole around a stand-in host (tests/native_sync_bridge_test.c) and linked with
game/crates/hos-sync's library, built here as the game's Rust is. Every step goes through the entry points the game
calls (imp_<nn::os function>) and the host's own (hos_event_signal). No game, no window.

What it runs:

- WaitAny over an event holder and a semaphore holder, the events and the semaphore native: a thread asleep in WaitAny
  (its sleep given no end of its own, so only a notification wakes it) is woken once by SignalEvent, by hos_event_signal
  and by ReleaseSemaphore, and by no signal of an unwatched event; the auto-clear event's signal is consumed by the
  WaitAny it ended; the semaphore's count is left for an acquire; a manual event stays ready until it is cleared; a
  TimedWaitAny of the longest time there is sleeps (its end is not a sum that wrapped to the past). The same steps with
  HOS_NATIVE_SYNC_FAST=0: one loop, both ways.
- a mutex's number in its guest MutexType (HOS_MUTEX_GUEST_ID unset, =1 and =0): written at the first lock with its
  page marked, not again while it names the mutex, never with =0; and a lock that writes it and then waits for the
  mutex's owner has marked the page while it still waits. The read, the store and the mark are nn_os_sync_native_hle.h's:
  the Rust is given the number read and asks for the store.
- an address is one object's on both sides, as in main's one table: a manual event left signaled, its address made a
  message queue and the queue finalized, is not signaled when the address is next used as an event with no Initialize;
  a semaphore's count is gone after its address was a multi-wait; an event used at a live queue's address goes with
  the queue's Finalize; a message queue left alive, with no Finalize, at an address an event is then initialized
  at, or used at with no Initialize, has no buffer once the event is made and is no longer alive in nn_os_sync.c's
  table once the event is finalized; a message queue initialized and finalized has no buffer once an event is
  initialized at its address (its tombstone would keep it: a native Initialize looks for none); and an event's
  Finalize that comes after its address was made a message queue ends the queue: a message sent before it is not
  received after. With HOS_NATIVE_SYNC_FAST=0 and with the native objects, where the queue is nn_os_sync.c's and the
  event the Rust's.
- a native mutex's 10 s line names its owner only when it is a live thread: an owner that is no thread's (one that
  ended with the mutex, any number) is looked up, never read through.
- the switch itself, a fresh process for each environment: a diagnostic that is set and off (HOS_WAKE_LAT=0,
  HOS_WAIT_LOG=off, HOS_MUTEX_WATCH=0, HOS_MUTEX_TRACE=0 ...) leaves the native objects on; each one that is on, and
  HOS_NATIVE_SYNC_FAST=0, keeps nn_os_sync.c's own; and every run's log has the one line that says which
  ("sync: native objects on (HOS_NATIVE_SYNC_FAST=1" or "off (HOS_NATIVE_SYNC_FAST=0"), once though the process
  initializes two events.
- a build with no native objects in it (Tracy's, the browser's: here nn_os_sync_native.h's own condition turned off,
  NOT_BUILT) runs on nn_os_sync.c's objects whatever the switch says, and its log has that one line too
  ("sync: native objects off (built with ..."), once for the two events: said at an Initialize, by its own guard.

Each change of BROKEN and of BROKEN_NOT_BUILT to the sources must make it fail: the checks have teeth. The fixture runs
without the shell's HOS_ variables.

Windows only: the fixture compiles nn_os_sync.c against Win32's own locks and threads, with llvm-mingw's clang
(LONGSHOT_MINGW, which tests/run_all.py sets, or the checkout's tools/llvm-mingw), the one that links the crate's
x86_64-pc-windows-gnullvm library (run_all's {cc} is gcc where there is one, which does not: the check finds its
compiler itself, as tests/test_cv_handoff_threads.py does). With no such clang or no cargo it fails: nothing was checked.

python -I -B tests/test_native_sync_bridge.py [--cc clang] [--cargo cargo]
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = {"windows": ["--cargo", "{cargo}"]}
RUN_ALL_SKIP = {"linux": "the fixture compiles host/nn_os_sync.c against Win32's locks and threads: run on Windows"}
RUN_ALL_READS = ["game/crates/hos-sync/**", "game/crates/host-sys/**", "host/hos.h", "builder/rt/**"]

ROOT = Path(__file__).resolve().parents[1]
ENV_ON_H = ROOT / "gpu/vk/compat/longshot_env.h"   # (env_on, the switches' rule)
SOURCES = ("host/nn_os_sync.c", "host/nn_os_sync_native.h", "host/nn_os_sync_native_hle.h")
FIXTURE = "tests/native_sync_bridge_test.c"

# (the environment, the way the run must go: 1 the native objects) The scenarios, whole
RUNS = [({}, 1), ({"HOS_NATIVE_SYNC_FAST": "0"}, 0), ({"HOS_MUTEX_GUEST_ID": "1"}, 1), ({"HOS_MUTEX_GUEST_ID": "0"}, 1)]
# The switch alone. A diagnostic set and off does not take it away; one that is on does
SWITCH = [({"HOS_NATIVE_SYNC_FAST": "1"}, 1), ({"HOS_NATIVE_SYNC_FAST": "off"}, 0),
          ({"HOS_WAKE_LAT": "0"}, 1), ({"HOS_WAIT_LOG": "off"}, 1), ({"HOS_LONG_WAITS": "false"}, 1),
          ({"HOS_WAKE_LAT": "no", "HOS_WAIT_LOG": "0", "HOS_LONG_WAITS": "OFF"}, 1),
          ({"HOS_MUTEX_WATCH": "0"}, 1), ({"HOS_MUTEX_TRACE": "0"}, 1), ({"HOS_MUTEX_TRACE": "-1"}, 1),
          ({"HOS_MUTEX_TRACE": "5x"}, 1), ({"HOS_PROFILE_GATE": "Main"}, 1),
          ({"HOS_WAKE_LAT": "1"}, 0), ({"HOS_WAIT_LOG": "1"}, 0), ({"HOS_LONG_WAITS": "on"}, 0),
          ({"HOS_MUTEX_WATCH": "106a387d58"}, 0), ({"HOS_MUTEX_TRACE": "5"}, 0), ({"HOS_WAIT_WHO": "Main"}, 0),
          ({"HOS_PROFILE_GATE": "Main:7100001234"}, 0)]

# (what the change breaks, the file, the text, what it becomes: each must make the checks fail)
BROKEN = [
    ("WaitAny polls nn_os_sync.c's own event while the events are native", "host/nn_os_sync.c",
     "return native ? hos_sync_event_peek(h->event) : event_peek(obj_nockpt(h->event, K_EVENT));",
     "return event_peek(obj_nockpt(h->event, K_EVENT));"),
    ("WaitAny polls nn_os_sync.c's own semaphore while the semaphores are native", "host/nn_os_sync.c",
     "        if (native) return hos_sync_sema_ready(h->event);\n", ""),
    ("the native SignalEvent does not notify WaitAny", "host/nn_os_sync_native_hle.h",
     "    if (hos_sync_event_signal(key)) nat_poke(key);", "    hos_sync_event_signal(key);"),
    ("the native ReleaseSemaphore does not notify WaitAny", "host/nn_os_sync_native_hle.h",
     "    hos_sync_sema_release(key, n);\n    nat_poke(key);", "    hos_sync_sema_release(key, n);"),
    ("a timed WaitAny's end is its time added to the clock, whatever the sum", "host/nn_os_sync.c",
     "timeout_ns > INT64_MAX - start ? INT64_MAX : start + timeout_ns;", "(int64_t)((uint64_t)start + (uint64_t)timeout_ns);"),
    ("the guest word's page not marked when the mutex's number was stored in it", "host/nn_os_sync_native_hle.h",
     "    __atomic_store_n(word, id, __ATOMIC_RELAXED);\n    HOS_WRITTEN(word, 4);\n",
     "    __atomic_store_n(word, id, __ATOMIC_RELAXED);\n"),
    ("the mutex's number is not stored in its guest word", "host/nn_os_sync_native_hle.h",
     "    __atomic_store_n(word, id, __ATOMIC_RELAXED);\n    HOS_WRITTEN(word, 4);\n", "    (void)id;\n    HOS_WRITTEN(word, 4);\n"),
    ("LockMutex gives the Rust no number read in the guest word: every lock stores it again", "host/nn_os_sync_native_hle.h",
     "word ? __atomic_load_n(word, __ATOMIC_RELAXED) : 0, mode, nat_self(), lr);", "0, mode, nat_self(), lr);"),
    ("HOS_MUTEX_GUEST_ID=0 still gives the Rust the guest word", "host/nn_os_sync_native_hle.h",
     "    if (!mode || key < MUTEX_GUEST_LOW", "    if (key < MUTEX_GUEST_LOW"),
    ("a diagnostic that is set and off takes the switch away", "host/nn_os_sync_native.h",
     "        if (env_on(flags[i])) return flags[i];", "        if (getenv(flags[i]) && *getenv(flags[i])) return flags[i];"),
    ("HOS_MUTEX_WATCH=0 takes the switch away", "host/nn_os_sync_native.h",
     '    if (watch_mutex()) return "HOS_MUTEX_WATCH";', '    if (getenv("HOS_MUTEX_WATCH")) return "HOS_MUTEX_WATCH";'),
    ("HOS_WAKE_LAT=1 no longer keeps nn_os_sync.c's objects", "host/nn_os_sync_native.h",
     '"HOS_WAIT_LOG", "HOS_LONG_WAITS", "HOS_WAKE_LAT"};', '"HOS_WAIT_LOG", "HOS_LONG_WAITS"};'),
    ("a queue made at an address leaves the native event there as it was", "host/nn_os_sync.c",
     "    if (made && (kind == K_QUEUE || kind >= K_MULTIWAIT) && __atomic_load_n(&native_sync_mode, __ATOMIC_ACQUIRE) == 1)\n"
     "        hos_sync_drop(key);\n", "    (void)made;\n"),   # (made is read: no warning for the compile to fail on)
    ("a queue finalized at an address leaves the native event used there", "host/nn_os_sync.c",
     "    if (nat) hos_sync_drop(key);\n", ""),
    ("only a queue made at an address ends the native object there, not a multi-wait", "host/nn_os_sync.c",
     "if (made && (kind == K_QUEUE || kind >= K_MULTIWAIT) &&", "if (made && kind == K_QUEUE &&"),
    ("a native mutex's owner is read as a thread, live or not", "host/nn_os_sync_native_hle.h",
     "    if (owner && !hos_thread_name_live((const HosThread *)(uintptr_t)owner, holder, sizeof holder))\n"
     '        snprintf(holder, sizeof holder, "a thread that has ended (%#llx)", (unsigned long long)owner);\n',
     "    if (owner) hos_thread_name_copy((HosThread *)(uintptr_t)owner, holder, sizeof holder);\n"),
    ("the run's log line says the native objects are on whichever way it went", "host/nn_os_sync_native.h",
     'on ? "on" : "off", on, kept_for ? ", kept off by " : "",', '"on", on, kept_for ? ", kept off by " : "",'),
    ("a native event made at a live queue's address leaves the queue alive in nn_os_sync.c's table", "host/nn_os_sync_native_hle.h",
     "        obj_kind_set(o, 0);\n", ""),
    ("a native event made at a live queue's address leaves the queue's buffer allocated", "host/nn_os_sync_native_hle.h",
     "        retry_kind = obj_storage_free_locked(o, old_kind);\n        if (retry_kind) retry_obj = o;\n", ""),
    ("a queue's Finalize leaves its buffer on its tombstone, which a native object made at the address does not look for",
     "host/nn_os_sync.c",
     "    if (o && nat) {\n        retry_kind = obj_storage_free_locked(o, old_kind);\n        if (retry_kind) retry_obj = o;\n    }\n", ""),
    ("drop skips deferred storage cleanup after lock contention",
     "host/nn_os_sync.c",
     "    if (retry_obj) obj_storage_free_deferred(retry_obj, retry_kind);\n", "    (void)retry_obj; (void)retry_kind;\n"),
    ("obj_storage_free_locked skips deferred queue cleanup when o->lk is busy",
     "host/nn_os_sync.c",
     "        return 1;\n    }\n    if (old_kind != K_MULTIWAIT) return 0;\n",
     "        return 0;\n    }\n    if (old_kind != K_MULTIWAIT) return 0;\n"),
    ("UnlinkMultiWaitHolder leaves a finalized multi-wait's links allocated after its last unlink",
     "host/nn_os_sync.c",
     "        mw_free_dead_links_locked(mw);\n", ""),
    ("UnlinkAllMultiWaitHolder leaves a finalized multi-wait's links allocated",
     "host/nn_os_sync.c",
     "    mw->nlinks = 0;\n#if NATIVE_SYNC_BUILT\n    mw_free_dead_links_locked(mw);\n#endif\n",
     "    mw->nlinks = 0;\n"),
    ("MoveAllMultiWaitHolder leaves a finalized source multi-wait's links allocated",
     "host/nn_os_sync.c",
     "    from->nlinks = 0;\n#if NATIVE_SYNC_BUILT\n    mw_free_dead_links_locked(from);\n#endif\n",
     "    from->nlinks = 0;\n"),
    ("holder_ready reports a torn-down queue ready (missing q->kind == K_QUEUE check)",
     "host/nn_os_sync.c",
     "    const int live = __atomic_load_n(&q->kind, __ATOMIC_ACQUIRE) == K_QUEUE;\n",
     "    const int live = 1;\n"),
    ("queue_ready_obj skips shared table_lock, racing with table writers and slot-reuse memset",
     "host/nn_os_sync.c",
     "    AcquireSRWLockShared(&table_lock);\n"
     "    const int live = __atomic_load_n(&q->kind, __ATOMIC_ACQUIRE) == K_QUEUE;\n"
     "    const int cap = live ? __atomic_load_n(&q->qcap, __ATOMIC_ACQUIRE) : 0;\n"
     "    const int len = live ? __atomic_load_n(&q->qlen, __ATOMIC_ACQUIRE) : 0;\n"
     "    ReleaseSRWLockShared(&table_lock);\n",
     "    const int live = __atomic_load_n(&q->kind, __ATOMIC_ACQUIRE) == K_QUEUE;\n"
     "    const int cap = live ? __atomic_load_n(&q->qcap, __ATOMIC_ACQUIRE) : 0;\n"
     "    const int len = live ? __atomic_load_n(&q->qlen, __ATOMIC_ACQUIRE) : 0;\n"),
    ("obj_storage_free_locked tries mw_lock even for K_QUEUE finalizers",
     "host/nn_os_sync.c",
     "            return 0;\n        }\n        return 1;\n    }\n    if (old_kind != K_MULTIWAIT) return 0;\n",
     "        }\n    }\n"),
    ("drop reads native_sync_mode without resolving it first, missing startup FinalizeMessageQueue before any native call",
     "host/nn_os_sync.c",
     "    const int nat = native_sync();\n",
     "    const int nat = __atomic_load_n(&native_sync_mode, __ATOMIC_ACQUIRE) == 1;\n"),
    ("obj_storage_free_locked leaves an empty multi-wait's links array allocated on native reuse",
     "host/nn_os_sync.c",
     "    if (TryAcquireSRWLockExclusive(&mw_lock)) {\n"
     "        if (o->links && !o->nlinks) {\n"
     "            free(o->links);\n"
     "            o->links = NULL;\n"
     "            o->caplinks = 0;\n"
     "        }\n"
     "        ReleaseSRWLockExclusive(&mw_lock);\n"
     "        return 0;\n"
     "    }\n",
     "    return 0;\n"),
    ("a native Finalize leaves alive the queue made at its address since", "host/nn_os_sync_native_hle.h",
     "    hos_sync_drop(key);\n    hos_sync_native_drop_c(key);\n", "    hos_sync_drop(key);\n"),
    ("nn_os_sync.c's live objects are not counted: a native object made never looks for one of them", "host/nn_os_sync.c",
     "    if (!o->kind != !kind) __atomic_store_n(&c_live_entries, c_live_entries + (kind ? 1u : -1u), __ATOMIC_RELEASE);\n", ""),
]
# (nn_os_sync_native.h's condition for a build with the native objects in it, turned off: Tracy's build and the browser's)
NOT_BUILT = ("host/nn_os_sync_native.h", "#if !defined(__EMSCRIPTEN__) && !defined(TRACY_ENABLE)\n#define NATIVE_SYNC_BUILT 1\n",
             "#if 0\n#define NATIVE_SYNC_BUILT 1\n")
# (as BROKEN, for the build with none: each must make not_built fail)
BROKEN_NOT_BUILT = [
    ("a build with no native objects does not say which side's objects it runs on", "host/nn_os_sync.c",
     "    native_sync_not_built_said();   /* (longshot: a build with no native objects says so in the log, once) */\n", ""),
    ("a build with no native objects says which side's objects it runs on at every Initialize", "host/nn_os_sync_native.h",
     "    if (__atomic_load_n(&said, __ATOMIC_RELAXED) || __atomic_exchange_n(&said, 1, __ATOMIC_RELAXED)) return;\n",
     "    (void)said;\n"),
]


def run(command, **more):
    flags = subprocess.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS if os.name == "nt" else 0
    return subprocess.run(command, creationflags=flags, capture_output=True, text=True, encoding="utf-8",
                          errors="replace", **more)


def compiler(given):
    """--cc, else llvm-mingw's clang (LONGSHOT_MINGW, else checkout's tools/llvm-mingw) before ambient $CC
    because this fixture links Rust's x86_64-pc-windows-gnullvm staticlib; else $CC; None for none"""
    if given:
        return shutil.which(given) or given
    for mingw in (os.environ.get("LONGSHOT_MINGW", ""), str(ROOT / "tools" / "llvm-mingw")):
        clang = os.path.join(mingw, "bin", "clang.exe")
        if mingw and os.path.isfile(clang):
            return clang
    configured = os.environ.get("CC")
    if configured:
        return shutil.which(configured) or configured
    return None


def library(cargo):
    """The crate as a static library, built as the game's Rust is: its file"""
    command = [cargo, "rustc", "--locked", "-p", "hos-sync", "--lib", "--profile", "game", "--crate-type", "staticlib",
               "--target", "x86_64-pc-windows-gnullvm", "--message-format=json"]
    result = run(command, cwd=ROOT, timeout=1800)
    found = None
    for line in result.stdout.splitlines():
        try:
            message = json.loads(line)
        except ValueError:
            continue
        if message.get("reason") == "compiler-artifact" and message.get("target", {}).get("name") in ("hos_sync", "hos-sync"):
            found = next((name for name in message["filenames"] if name.endswith((".a", ".lib"))), found)
    if result.returncode or not found:
        print(result.stderr, end="", file=sys.stderr)
        raise SystemExit("game/crates/hos-sync did not build: " + " ".join(command))
    return found


def environment(cc, more):
    """The shell's without its HOS_ switches, with the compiler's DLL directory on PATH, and the case's own"""
    env = {name: value for name, value in os.environ.items() if not name.upper().startswith("HOS_")}
    cc_dir = str(Path(cc).resolve().parent)
    path_key = next((k for k in env if k.upper() == "PATH"), "PATH")
    env[path_key] = cc_dir + os.pathsep + env.get(path_key, "")
    env.update(more)
    return env


def fixture(cc, lib, folder, texts):
    """The fixture built from texts (path -> source) in folder: its program, and None or why there is none"""
    for path, text in texts.items():
        (folder / path).parent.mkdir(parents=True, exist_ok=True)
        (folder / path).write_text(text, encoding="utf-8", newline="\n")
    exe = folder / "fixture.exe"
    # (the sources' other headers from the checkout: hos.h, the lift runtime's a64.h)
    built = run([cc, "-std=gnu11", "-O1", "-Wall", "-Wextra", "-Wno-unused-function", "-include", str(ENV_ON_H),
                 "-I" + str(ROOT / "host"), "-I" + str(ROOT / "builder" / "rt"), str(folder / FIXTURE), lib,
                 "-lntdll", "-luserenv", "-lws2_32", "-lbcrypt", "-o", str(exe)], timeout=600)
    return exe, ("the fixture did not compile:\n" + built.stdout + built.stderr if built.returncode else None)


def not_built(cc, lib, folder, texts):
    """The fixture built from texts in folder with no native objects in it (NOT_BUILT) and asked which side it is on:
    None, or what failed"""
    path, old, new = NOT_BUILT
    if texts[path].count(old) != 1:
        return "nn_os_sync_native.h's condition for a build with the native objects is in it %d times, not once" % texts[path].count(old)
    exe, failed = fixture(cc, lib, folder, {**texts, path: texts[path].replace(old, new)})
    if failed:
        return "with no native objects in the build, " + failed
    for env in ({}, {"HOS_NATIVE_SYNC_FAST": "1"}):
        said = run([str(exe), "switch"], env=environment(cc, env), timeout=60)
        logged = [line for line in said.stdout.splitlines() if line.startswith("log: sync: native objects ")]
        if said.returncode or "native 0" not in said.stdout.splitlines() or len(logged) != 1 or not logged[0].startswith(
                "log: sync: native objects off (built with "):
            return "a build with no native objects, with %s: not on nn_os_sync.c's own objects, or its log does not say so once (%s)" % (
                env, (said.stdout + said.stderr).strip().splitlines() or said.returncode)
    print("  a build with no native objects: on nn_os_sync.c's own, and its log says so once")
    return None


def checked(cc, lib, folder, texts):
    """The fixture built from texts in folder and run through SWITCH and RUNS: None, or what failed"""
    exe, failed = fixture(cc, lib, folder, texts)
    if failed:
        return failed
    for env, native in SWITCH:
        said = run([str(exe), "switch"], env=environment(cc, env), timeout=60)
        if said.returncode or "native %d" % native not in said.stdout.splitlines():
            return "with %s the run is on %s (%s)" % (
                env, "nn_os_sync.c's own objects, not the native ones" if native else "the native objects, not nn_os_sync.c's own",
                (said.stdout + said.stderr).strip().splitlines()[-1:] or said.returncode)
        line = "log: sync: native objects %s (HOS_NATIVE_SYNC_FAST=%d" % ("on" if native else "off", native)
        if sum(logged.startswith(line) for logged in said.stdout.splitlines()) != 1:
            return "with %s the log does not say once which side's objects the run is on ('%s...'): %s" % (
                env, line, [logged for logged in said.stdout.splitlines() if logged.startswith("log: ")])
    for env, native in (({}, 1), ({"HOS_NATIVE_SYNC_FAST": "0"}, 0)):
        sr = run([str(exe), "startup_reuse", str(native)], env=environment(cc, env), timeout=60)
        if sr.returncode or "PASS: startup_reuse" not in sr.stdout:
            return "startup_reuse with %s: %s" % (env, (sr.stderr.strip().splitlines() or ["exit %d" % sr.returncode])[-1])
    out = []
    for env, native in RUNS:
        try:
            result = run([str(exe), "run", str(native)], env=environment(cc, env), timeout=120)
        except subprocess.TimeoutExpired:
            return "with %s the fixture did not end" % env
        if result.returncode or "PASS" not in result.stdout:
            return "with %s: %s" % (env, (result.stderr.strip().splitlines() or ["exit %d" % result.returncode])[-1])
        out += ["  %s: %s" % (env or "the defaults", line) for line in result.stdout.splitlines() if line.startswith(("ok", "PASS"))]
    print("\n".join(out))
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=None)
    parser.add_argument("--cargo", default=None)
    args = parser.parse_args()
    if os.name != "nt":
        print("SKIP: " + RUN_ALL_SKIP["linux"])
        return
    cc = compiler(args.cc)
    cargo = args.cargo or os.environ.get("LONGSHOT_CARGO") or shutil.which("cargo")
    # (nothing was checked: a failure, not a skip that exits 0 and reads as a pass)
    if not cc or not (os.path.isfile(cc) or shutil.which(cc)):
        raise SystemExit("FAIL: no llvm-mingw clang to build the fixture with (%s): pass --cc, or set CC or LONGSHOT_MINGW "
                         "(llvm-mingw's folder; tests/run_all.py sets it to the checkout's tools/llvm-mingw)" % (cc or "none found"))
    if not cargo:
        raise SystemExit("FAIL: no cargo to build game/crates/hos-sync with: pass --cargo, or set LONGSHOT_CARGO")
    texts = {path: (ROOT / path).read_text(encoding="utf-8") for path in SOURCES + (FIXTURE,)}
    lib = library(cargo)
    with tempfile.TemporaryDirectory(prefix="native-sync-bridge-") as temporary:
        failed = checked(cc, lib, Path(temporary) / "real", texts) or not_built(cc, lib, Path(temporary) / "none", texts)
        if failed:
            raise SystemExit("FAIL: " + failed)
        variants = [(checked, variant) for variant in BROKEN] + [(not_built, variant) for variant in BROKEN_NOT_BUILT]
        with open(os.devnull, "w") as quiet:
            for number, (check, (what, path, old, new)) in enumerate(variants):
                if texts[path].count(old) != 1:
                    raise SystemExit("broken variant %r: its text is in %s %d times, not once" % (what, path, texts[path].count(old)))
                stdout, sys.stdout = sys.stdout, quiet
                try:
                    failed = check(cc, lib, Path(temporary) / ("broken%d" % number), {**texts, path: texts[path].replace(old, new)})
                finally:
                    sys.stdout = stdout
                if not failed or "did not compile" in failed:
                    raise SystemExit("broken variant %r %s" % (what, "passed: the checks do not see it" if not failed else failed))
                print("  caught: %s (%s)" % (what, failed.splitlines()[0]))
    print("PASS: the native bridge through nn_os_sync.c's entry points, %d environments of the switch, a build with no "
          "native objects, %d broken variants caught" % (len(SWITCH), len(variants)))


if __name__ == "__main__":
    main()
