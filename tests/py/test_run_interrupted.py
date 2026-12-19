# A measuring script (`dev.py ab`, release_bench.py) stopped in the middle of a run takes its game with it. The game, its
# supervisor and the signal are real processes' (the game a stand-in); the queue and the bridge's commands are left out.
from tests.py.support import ROOT, tmpdir
from tests.py.test_longshot_ctl import FAKE
import concurrent.futures
import os
import signal
import subprocess
import sys
import time
import unittest

# The script, in a process of its own: one run that stays at one stage until it is stopped. "queued": the job queue has not let
# the game start; "starting": the game is up, its first frame not; "playing": the game never gets into play; "failing": the run
# failed and its game is being stopped; "locked": Ctrl+C as the manifest's lock is let go, raised here at that very place; "stopping": the same, the game not answering the quit it was asked for
DRIVER = r'''
import argparse, json, os, sys, time
from unittest import mock
root, tool, stage, d = sys.argv[1:]
sys.path.insert(0, os.path.join(root, "scripts"))
import longshot_bridge, release_bench
from devtools import ab
from tours import drive
real = longshot_bridge.start_session
def start(runtime, *, run, env, **kw):
    env = {"FAKE_LOG": os.path.join(d, "requests.jsonl"), "FAKE_SESSION": "1", "FAKE_STAGE": stage}
    if stage == "starting":
        env["FAKE_PLAY_AFTER"] = "99"
    wrapper = [sys.executable, os.path.join(d, "queue.py"), "queued" if stage == "locked" else stage]
    return real(d, run=run, exe=sys.executable, image=os.path.join(d, "fake.py"), wrapper=wrapper, timeout=60, env=env,
                ready="play" if stage == "starting" else "bridge")
if stage == "locked":
    class Lock:
        real = staticmethod(longshot_bridge.run_lock)
        raised = False
        def __init__(self, folder):
            self.lock = self.real(folder)
        def __enter__(self):
            return self.lock.__enter__()
        def __exit__(self, *error):
            if not Lock.raised and json.load(open(os.path.join(run_folder, "manifest.json"))).get("launcher"):
                Lock.raised = True
                raise KeyboardInterrupt
            return self.lock.__exit__(*error)
    run_folder = os.path.join(d, "A1", "game")
    longshot_bridge.run_lock = Lock
def waiting():
    open(os.path.join(d, "waiting"), "w").close()
def status():
    if stage in ("failing", "stopping"):
        raise drive.Failed("the run failed")
    waiting()
    return {"map": None, "fresh": False, "event": False, "loading": False}
if stage == "failing":   # (stopped between the failure and the stop it asks for)
    def stop(self, **kw):
        waiting()
        time.sleep(60)
    longshot_bridge.Session.stop = stop
pinned = os.path.join(d, "pinned")
open(pinned, "w").close()
with mock.patch.object(longshot_bridge, "start_session", start), mock.patch.object(drive, "Game") as game:
    game.return_value.status.side_effect = status
    if tool == "ab":
        env, side = dict(ab.COMMON_ENV), {"A": "0" * 40, "B": "1" * 40}
        ab.run_one(ab.make_plan({}, {}, True, ab.scene_of("market"), 60, 1, 10, env, "separate", "", side,
                                {"A": d, "B": d}, d), "A", 1, pinned)
    else:
        a = argparse.Namespace(label_a="a", label_b="b", a=d, b=d, areas=["market"], seconds=45)
        release_bench.run(a, d, pinned, "A", 1)
'''


# A stand-in for `dev.py queue run`: a job that waits for its turn, or runs its command
QUEUE = r'''
import subprocess, sys, time
if sys.argv[1] == "queued":
    time.sleep(120)
sys.exit(subprocess.run(sys.argv[2:]).returncode)
'''

# The stand-in game; at the "stopping" stage it answers the quit it is asked for, and goes on
QUIT = '        elif cmd == "quit":\n'
GAME = FAKE.replace(QUIT, """        elif cmd == "quit" and os.environ["FAKE_STAGE"] == "stopping":
            open(os.path.join(os.path.dirname(os.environ["FAKE_LOG"]), "waiting"), "w").close()
""" + QUIT)


@unittest.skipIf(os.name == "nt", "signals: POSIX")
class Interrupted(unittest.TestCase):
    def stopped(self, tool, sig, stage):
        """The script's exit status, whether its game or its queue job runs on, and what it printed, after sig at that stage"""
        import longshot_bridge
        d = tmpdir(self)
        for name, text in (("fake.py", GAME), ("driver.py", DRIVER), ("queue.py", QUEUE)):
            (d / name).write_text(text, encoding="utf-8")
        with open(d / "out.txt", "w") as out:
            p = subprocess.Popen([sys.executable, "-B", str(d / "driver.py"), str(ROOT), tool, stage, str(d)], stdout=out,
                                 stderr=out, env=dict(os.environ, LONGSHOT_BRIDGE_POLL="0.01"))
        session = longshot_bridge.Session(d / "A1" / "game")

        def there():
            if stage in ("queued", "starting", "locked"):
                info = session.info() if session.manifest.exists() else {}
                return info.get("launcher") and (stage != "starting" or info["pid"])
            return (d / "waiting").exists()

        def running(info):
            game = info["pid"] and longshot_bridge.same_process(info["pid"], info["process_start"])
            return [name for name, alive in (("game", game), ("job", longshot_bridge.same_process(**info["launcher"]))) if alive]
        try:
            end = time.monotonic() + 30
            while not there():
                self.assertTrue((p.poll() is None or stage == "locked") and time.monotonic() < end, (d / "out.txt").read_text())
                time.sleep(0.02)
            if stage != "locked":
                p.send_signal(sig)
            code = p.wait(timeout=30)
            end = time.monotonic() + 2   # (a job ended by a signal is reaped a moment later)
            while running(session.info()) and time.monotonic() < end:
                time.sleep(0.02)
            return code, running(session.info()), (d / "out.txt").read_text()
        finally:
            p.kill()
            p.wait()
            left = session.info() if session.manifest.exists() else None
            if left and running(left):   # (the bug: the test leaves nothing behind either)
                (session.folder / "cancel").touch()
                if not left["pid"]:
                    os.killpg(left["launcher"]["pid"], signal.SIGKILL)

    def check(self, cases):
        with concurrent.futures.ThreadPoolExecutor(len(cases)) as pool:
            results = list(pool.map(lambda c: self.stopped(*c), cases))
        for (tool, sig, stage), (code, left, out) in zip(cases, results):
            with self.subTest(tool=tool, signal=sig.name, stage=stage):
                self.assertNotEqual(code, 0, out)
                self.assertEqual(left, [], "still running after the script ended\n" + out)

    def test_every_signal(self):
        self.check([(tool, sig, "playing") for tool in ("ab", "release_bench")
                    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)])

    def test_every_stage(self):
        self.check([(tool, signal.SIGINT, stage) for tool in ("ab", "release_bench")
                    for stage in ("queued", "starting", "locked", "failing", "stopping")])


if __name__ == "__main__":
    unittest.main()
