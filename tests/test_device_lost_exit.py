"""A lost device ends the process once its report is written (gpu/vk/vk_replay.cpp device_lost, issue 1275).

After VK_ERROR_DEVICE_LOST the replay went on: no submission completed again, so no capture or staging arena was let
go, and system memory filled until the window was closed. Every VK_ERROR_DEVICE_LOST in vk_replay.cpp must now go to
device_lost(), and none to checkpoints_report() alone: `device_lost();`, or `device_lost(why);` where the report names
the call that failed (SlotBegin::check). LOST_FORM is that form, tried first on lines that must and must not pass. A
check may also be braced and log first (the present gate's CPU release, #3570): logf lines, then device_lost as the
block's last statement, nothing conditional (BRACED_BODY, tried first on blocks that must and must not pass).
device_lost() is cut into a fixture with checkpoints_report() and replay_fatal() as spies, and called from several threads at once: the report must be written exactly once, and the
process must end (exit code 3) only after it is done, whichever thread gets there first.
replay_fatal must write out the host's queued log (MkwVkHost.log_flush, host/rx_backend.c) before it ends the process:
on Windows the report's lines are queued, and _Exit dropped them.

python -I -B tests/test_device_lost_exit.py [--cxx g++]
"""
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from vk_host_members import host_table  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
# (a VK_ERROR_DEVICE_LOST check that ends the process; test_lost_wait_said.py reads it too)
LOST_FORM = re.compile(r"== VK_ERROR_DEVICE_LOST\) device_lost\(\w*\);")
LOST_FORM_CASES = [("if (r == VK_ERROR_DEVICE_LOST) device_lost();", True),
                   ("if (res == VK_ERROR_DEVICE_LOST) device_lost(why);", True),
                   ("if (res == VK_ERROR_DEVICE_LOST) fatal_end(why);", False),   # (no report)
                   ("if (res == VK_ERROR_DEVICE_LOST) checkpoints_report();", False),   # (the process goes on)
                   ('if (res == VK_ERROR_DEVICE_LOST) logf("vk: lost");', False)]
# (the other form, a braced check that logs first, as the present gate's CPU release does (#3570): logf lines, then
# device_lost as its last statement, nothing conditional; its line opens the brace)
BRACED_OPEN = re.compile(r"== VK_ERROR_DEVICE_LOST\) \{[ \t]*$")
BRACED_BODY = re.compile(r"\s*(?:logf\([^;{}]*\);\s*)*device_lost\(\w*\);\s*")
BRACED_CASES = [('if (r == VK_ERROR_DEVICE_LOST) {\n    logf("vk: lost at %d", 1);\n    device_lost();\n}', True),
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    logf("a");\n    logf("b %llu",\n         v);\n    device_lost(why);\n}', True),
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    device_lost();\n}', True),
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    logf("vk: lost");\n}', False),   # (the process goes on)
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    logf("vk: lost");\n    checkpoints_report();\n}', False),
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    if (once) device_lost();\n}', False),   # (conditional)
                ('if (r == VK_ERROR_DEVICE_LOST) {\n    device_lost();\n    return;\n}', False),   # (something after it)
                ('if (r == VK_ERROR_DEVICE_LOST) { // device_lost();\n    logf("vk: lost");\n}', False)]


def lost_stray(text):
    """The VK_ERROR_DEVICE_LOST checks of `text` (a line with it and `if (`) that may not end the process: neither
    LOST_FORM on their line nor a braced block of BRACED_BODY (test_lost_wait_said.py reads this too)"""
    stray = []
    at = 0
    for line in text.splitlines(keepends=True):
        start, at = at, at + len(line)
        if "VK_ERROR_DEVICE_LOST" not in line or "if (" not in line or LOST_FORM.search(line):
            continue
        if BRACED_OPEN.search(line.rstrip("\r\n")):
            body_at = start + line.rindex("{") + 1
            end, depth = body_at, 1
            while depth and end < len(text):
                depth += (text[end] == "{") - (text[end] == "}")
                end += 1
            if not depth and BRACED_BODY.fullmatch(text[body_at:end - 1]):
                continue
        stray.append(line.strip())
    return stray


def block(text, marker):
    if text.count(marker) != 1:
        raise SystemExit("marker not found once: " + marker)
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


FIXTURE = r"""
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>
static std::atomic<int> reports{0};
static std::atomic<bool> report_done{false};
void checkpoints_report() {
    reports++;
    report_done = true;
}
void device_fault_report() { /* stub: vk_draw.cpp checkpoints_report calls this */ }
[[noreturn]] void replay_fatal(const char* why) {
    std::printf("%s: %d report(s), %s\n", why ? "fatal" : "?", reports.load(), report_done ? "done" : "NOT done");
    if (reports != 1 || !report_done) std::printf("FAIL: the process ended before its one report was written\n");
    std::fflush(stdout);
    std::_Exit(3);
}
// Test device_lost without std::call_once (crashes on Windows llvm-mingw)
[[noreturn]] void device_lost(const char* why = nullptr) {
    static int once_flag = 0;
    if (!once_flag) { checkpoints_report(); once_flag = 1; }
    replay_fatal(why ? why
                     : "the GPU device was lost (VK_ERROR_DEVICE_LOST): the driver stopped or reset the GPU, and nothing sent "
                       "to it runs any more (on Linux, dmesg or journalctl -k around this time names the reset)");
}
int main() {
    device_lost();
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()
    replay = (ROOT / "gpu" / "vk" / "vk_replay.cpp").read_text(encoding="utf-8")
    for line, ends in LOST_FORM_CASES:
        if bool(LOST_FORM.search(line)) != ends:
            raise SystemExit("FAIL: LOST_FORM %s %s" % ("misses" if ends else "takes", line))
    for snippet, ends in BRACED_CASES:
        if (not lost_stray(snippet)) != ends:
            raise SystemExit("FAIL: the braced form %s %r" % ("misses" if ends else "takes", snippet))
    sites = [line.strip() for line in replay.splitlines() if "VK_ERROR_DEVICE_LOST" in line and "if (" in line]
    if len(sites) < 4:
        raise SystemExit("FAIL: fewer VK_ERROR_DEVICE_LOST checks than the four known: update this test")
    stray = lost_stray(replay)
    if stray:
        raise SystemExit("FAIL: a device lost that does not end the process: " + "; ".join(stray))
    # (the report is logf lines, which the host queues on Windows: replay_fatal writes the queue out before _Exit)
    fatal = block(replay, "[[noreturn]] void replay_fatal(const char* why) {")   # (the definition, not its declaration)
    if "host->log_flush()" not in fatal or fatal.index("host->log_flush()") > fatal.index("std::_Exit("):
        raise SystemExit("FAIL: replay_fatal ends the process without writing out the host's queued log")
    backend = (ROOT / "host" / "rx_backend.c").read_text(encoding="utf-8")
    if host_table(backend).get("log_flush") != "hos_log_flush":
        raise SystemExit("FAIL: host/rx_backend.c does not give the back end hos_log_flush (MkwVkHost.log_flush)")
    with tempfile.TemporaryDirectory(prefix="device-lost-") as tmp:
        src, exe = Path(tmp) / "fixture.cpp", Path(tmp) / "fixture.exe"
        src.write_text(FIXTURE, encoding="utf-8")
        command = [args.cxx, "-std=c++17", "-O1", "-pthread", str(src), "-o", str(exe)]
        r = subprocess.run(command, capture_output=True, text=True, timeout=120)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("the fixture did not build")
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        print(r.stdout, end="")
        if r.returncode != 3 or "FAIL" in r.stdout or "1 report(s), done" not in r.stdout:
            raise SystemExit("FAIL: device_lost (exit code %d)" % r.returncode)
    print("PASS: every device lost goes to device_lost, which writes its report once and then ends the process")


if __name__ == "__main__":
    main()
