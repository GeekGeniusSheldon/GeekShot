"""The host's log writer from host/hos_thread.c, with a gate at queue admission and CRT stream calls replaced by spies.

stderr is unbuffered, so each line was a write of its own: 30-90 a second in play, each extending the log file, which kept a
slow game disk busy. The writer now waits a little after a line and writes the lines of that time in one write
(HOS_LOG_BATCH_MS, default 250). Checked: the lines of that time go in one write, in order; with no setting a line waits about
250 ms; 0 keeps the old timing; a queue half full goes out without the wait; a way out (log_flush) writes what waits, once; a
flush that holds the write lock as the writer goes for it with a batch (forced by gates in the fixture's lock calls) hangs
on neither lock; a way out flushing over and over while the writer takes its batches loses no line and writes none twice;
HOS_LOG_SYNC=1 leaves each line to its caller and starts no writer; a crash report writes its own lines, then drains the
queue without allocating or using the CRT stream (on Linux report_crash is a signal handler).
A full stderr pipe cannot hang the report, whether the normal writer is idle
or already blocked on it. A producer paused after copying a line or just before queue admission uses crash output
when it resumes. The queue and report share one deadline even when stderr keeps making progress and the queued lines
alone would spend the entire budget.
A flush never asks the thread's id (on Linux that registers the thread); the last flush (log_close)
takes no line after its batch: a thread that logs while that batch is written writes its line itself, after it, and on
Linux the shim's real ExitProcess writes the queue, then that line if its log call returned, and exits with its code
(a child process, its stdout read here); HOS_LOG_BATCH_MS is read as the queue starts, not when its writer first
waits (the environment may have changed by then), as a number clamped to 0-2000 before it narrows, and the writer's
thread handle is closed; the writer is woken for the first line of a batch and when the queue is half full, not for
each line (on Linux a wake is a futex call on the thread that logs). On Linux the same block over host/posix's SRW
locks, condition variables and threads (win32_posix.c).

The cut does not depend on the block's platform guard, so --source can name an older hos_thread.c (main's, for one) to see
what the fixes change there.

python -I -B tests/test_log_batch.py [--cc <compiler command>] [--source host/hos_thread.c]   (CC, else gcc, else clang)
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from compiler_command import parse_compiler  # noqa: E402
from srccut import between  # noqa: E402

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
# (each case's HOS_LOG_BATCH_MS; the batch case on a 1 s wait: its 120 ms of lines and checks stay well inside it on a busy runner)
CASES = {"batch": "1000", "default": None, "off": "0", "burst": "2000", "flush": "2000", "order": "0", "race": "0",
         "sync": "2000", "crash": "2000", "crash-late": "2000", "crash-admission": "2000",
         "crash-deadline": "2000", "crash-pipe": "2000", "crash-stalled": "2000",
         "close": "2000", "env": "2000",
         "parse": None, "wakes": "2000"}
if os.name != "nt":   # (the shim's ExitProcess, which ends with _exit; Windows' writes no queue)
    CASES["exit"] = "2000"
LINES = "".join("[hos test] line %d\n" % i for i in range(10))
ENV = {"sync": {"HOS_LOG_SYNC": "1"}}


def log_block(source):
    """From the queue's first line to the other platforms' stand-ins, whatever guard or comment is above it"""
    return between(source, "static SRWLOCK log_lock", "\n#else\nstatic int log_queue(")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or "gcc")
    p.add_argument("--source", type=Path, default=ROOT / "host/hos_thread.c")
    a = p.parse_args()
    cc = parse_compiler(a.cc) or [a.cc]
    template = (ROOT / "tests/log_batch_test.c").read_text(encoding="utf-8")
    source = a.source.read_text(encoding="utf-8")
    block = log_block(source)
    crash_begin = "static int log_crash_begin(" in block or "static void log_crash_begin(" in block
    crash_init = "static void log_crash_init(" in block
    crash_end = "static void log_crash_end(" in block
    waits = between(source, "#ifdef _WIN32\ntypedef BOOL(WINAPI *HosWaitFn)",
                    "/* (game_host.h) the same") if crash_init else ""
    # Pause with log_lock held, after the old crash recheck and before the queue admission.
    enqueue = "        log_q[(log_head + log_count) % 2048] = s;"
    gated_block = block.replace(enqueue, "        pause_producer(&pause_enqueue);\n" + enqueue, 1)
    fixture = template.replace("/* ACTUAL_WAIT */", waits).replace("/* ACTUAL_LOG */", gated_block)
    # (what an older hos_thread.c lacks: its case fails as such rather than the fixture not building)
    features = ["-DLOG_CRASH=%d" % crash_begin,
                "-DLOG_CLOSE=%d" % ("static void log_close(" in block),
                "-DLOG_CRASH_INIT=%d" % crash_init,
                "-DLOG_CRASH_END=%d" % crash_end]
    failed = []
    with tempfile.TemporaryDirectory(prefix="longshot-log-batch-") as temp:
        c_file, exe = Path(temp) / "fixture.c", Path(temp) / "fixture.exe"
        c_file.write_text(fixture, encoding="utf-8")
        cmd = cc + features + ["-std=gnu11", "-O1", "-Wall", "-Wextra", "-Werror", "-include",
                               str(ROOT / "gpu/vk/compat/longshot_env.h")]
        if os.name != "nt":   # (the game's POSIX layer, its own warnings not the fixture's)
            shim = Path(temp) / "posix.o"
            built = subprocess.run(cc + ["-std=gnu11", "-I", str(ROOT / "host/posix"), "-c", str(ROOT / "host/posix/win32_posix.c"),
                                         "-o", str(shim)], capture_output=True, text=True, timeout=120)
            if built.returncode:
                print(built.stdout + built.stderr)
                return 1
            cmd += ["-I", str(ROOT / "host/posix"), str(c_file), str(shim), "-lpthread", "-ldl"]
        else:
            cmd += [str(c_file)]
        cmd += ["-o", str(exe)]   # (env_on, the switches' rule)
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        if result.returncode:
            print(result.stdout + result.stderr)
            return 1
        for case, ms in CASES.items():
            env = {k: v for k, v in os.environ.items() if k not in ("HOS_LOG_BATCH_MS", "HOS_LOG_SYNC")}
            if ms is not None:
                env["HOS_LOG_BATCH_MS"] = ms
            env.update(ENV.get(case, {}))
            # (each case a fresh process: the queue starts once)
            run = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=30, env=env)
            if case == "exit":   # (the queued lines, then the late line if its log call returned, and the exit code)
                late = LINES + "[hos test] late\n"
                ok = run.returncode == 7 and (run.stdout == late if "taken" in run.stderr else run.stdout in (LINES, late))
                print("PASS: exit" if ok else "FAIL: exit: code %d, stdout %r, stderr %r" % (run.returncode, run.stdout, run.stderr))
                if not ok:
                    failed.append(case)
                continue
            sys.stdout.write(run.stdout)
            if run.returncode:
                sys.stdout.write(run.stderr)
                failed.append(case)
    if failed:
        print("FAIL: " + ", ".join(failed))
        return 1
    print("all %d cases passed" % len(CASES))
    return 0


if __name__ == "__main__":
    sys.exit(main())
