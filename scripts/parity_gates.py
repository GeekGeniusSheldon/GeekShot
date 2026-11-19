"""The parity gates 3, 4 and 5 of the Modding API (the spec's section 16, the plan's M1; docs/parity-gates.md): a change to
the game's core is proven to change nothing a player could see by playing one fixed scripted run on two builds and comparing.

    python -I scripts/parity_gates.py ab --a main=GAME_A --b branch=GAME_B [--out DIR] [--no-aa] [--save NAME] [--boot-save]
                                         [--env NAME=VALUE ...] [--b-env NAME=VALUE ...] [--dry-run]
    python -I scripts/parity_gates.py run --game GAME --out DIR --name NAME [--save NAME] [--watch-from RESULT] [--boot-save]
                                          [--env NAME=VALUE ...] [--dry-run]
    python -I scripts/parity_gates.py compare RUN_A RUN_B [--noise FILE] [--json]
    python -I scripts/parity_gates.py noise RUN RUN [RUN ...] --out FILE
    python -I scripts/parity_gates.py nothing-started RUN [--json]
    python -I scripts/parity_gates.py plan

ab: the whole check, main against a branch: A, then B, then A again (--no-aa: not again), each one game through the PC's job
queue in --mode shared (scripts/job_queue.py; docs/development.md, *Sharing a PC*), one after the other. The two runs of A
measure what differs between two runs of one build (noise); B is compared with the first A within that noise; gate 5 is
checked on every run. It prints each gate's verdict with its differences, and writes them to <out>/verdict.txt and
verdict.json. Exit status: 0 every gate passed, 1 a gate failed, 2 bad usage or a run that could not be made, 3 inconclusive
(a run that did not finish on A's side, changed flags the bridge could not all report).

run: one game, the scenario below, from a save in the repository (assets/saves; kokiri-start by default) in a test profile of
its own (scripts/longshot_ctl.py start_session: --user in the run folder, so the player's saves and options are never read or
written), with no mods (HOS_MODS names an empty folder of the run's). It refuses to start a game outside a job of the queue
(LONGSHOT_JOB unset), and a run or game folder on a RAM file system. It writes <out>/<name>/: result.json (each checkpoint, the
save folder's listing, the process's threads and children for gate 5), steps.txt (what was sent, at which frame) and
session/ (longshot_ctl's run folder: the game's log.txt and the run's user folder with its saves). --watch-from: the result of
a run of the other build, whose changed flags this run reads at each checkpoint too, so both sides have a value for each.

The scenario (SCENARIO): through the title to the save's spawn (A pressed until Link stands in play, or with --boot-save the
game started straight in the save, HOS_OOT_BOOT_SAVE: pull request #1577), standing, a scripted walk in the house, the debug
teleport to Hyrule Field, a walk and a camera turn there, the teleport back to Kokiri Forest, and the save folder once the
game's autosaves have settled. Every press is timed in the game's frames (the bridge's sequence), and every frame is a 60th
of a second of game time (HOS_FPS_STEP=0, Game speed Per frame), so the same presses move Link the same way on any PC at any
frame rate. A checkpoint is taken once the game is calm (Link in a map, no event playing, nothing loading, a fresh sample),
never at a frame number: a load takes as many frames as the disk and the CPU make it.

compare, gate 3 (behaviour): per checkpoint, in order: the map, Link's age, life, maximum life and rupees exactly; his
position, facing and the camera's yaw within a tolerance (TOLERANCE, widened to NOISE_FACTOR times what two runs of A
differed by); the changed flags' values exactly, but those that differed between the two runs of A. Gate 4 (saves): the save
folders file by file, byte for byte, but caption.sav's six date fields and its picture (the date is the wall clock's, the
picture is a rendering: longshot_saves.py scrub's fields) and the bytes that differed between the two runs of A.
nothing-started, gate 5: the run's log, its folders and its process: NOTHING_STARTED below.

noise: what differs between runs of one build (positions, flags, save bytes), for compare --noise. ab writes it as
<out>/noise.json from the two runs of A.

plan: the scenario, the switches and the checks, printed; no game.

Linux (the bridge's Unix socket, /proc for gate 5's threads and children). Standard library only. The client is
scripts/longshot_ctl.py; the driving (the title, the teleport and its refusals, a calm game) is scripts/pipeline_tour.py's.
"""
import argparse
import hashlib
import importlib.util
import json
import math
import os
import re
import shutil
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCHEMA = 1

# ---- the run ----

# The game's settings for a run, over a fresh options file (the test profile's user folder holds none): no window, sound or
# controller (the test profile and HOS_NO_SDL); the bridge's input alone; no pacing; the cap Uncapped with every frame a 60th
# of a second of game time, so a press of N frames is the same game time on every PC (as the pipeline tour runs); the smallest
# output; text at once; no frame generation or Discord; each save request logged (gate 4 waits for the saves). Nothing here
# changes what the game does in a frame, only how fast frames come and how big they are.
BASE_ENV = {
    "HOS_NO_SDL": "1",
    "HOS_INPUT_EXCLUSIVE": "1",
    "HOS_INPUT_SCRIPT_BACKGROUND": "1",
    "HOS_NO_PACING": "1",
    "HOS_REALTIME_STEP": "0",         # (Game speed: Per frame)
    "HOS_FPS_MAX": "1000",            # (Uncapped's)
    "HOS_FPS_STEP": "0",              # (every frame a 60th of a second of game time: host/nn_vi.c)
    "HOS_OUTPUT_RES": "640x360",
    "HOS_RT_POOL_MB": "320",
    "HOS_TEXT_SPEED": "3",
    "HOS_DISCORD": "0",
    "HOS_OOT_TRACE_SAVES": "1",       # (save trace: a line each save request: when the game saved)
    "RX_VK_FRAMEGEN": "0",
}
SAVE = "kokiri-start"
FIRST_FRAME_S = 1800      # (a first start prepares the shaders before its first frame)
CALM_FRAMES = 60 * 60 * 3
SETTLE_FRAMES = 120       # (after control, before the first checkpoint: the arrival's camera and fade)
SCAN_LINE = re.compile(r"control: oot changes scan: .*presents=(\d+)")
FLAG_BATCH = 64           # (a subscription's watch list: docs/control.md, subscribe flags)

# The scenario. Each step ends in a checkpoint of its name. kind: what Link's position at the checkpoint comes from, which
# sets its tolerance: "spawn" (a save's or a teleport's arrival point), "still" (no input since one), "moved" (after a walk).
# Changing a step changes what is compared: SCENARIO_VERSION goes up, and runs of different versions are not compared.
SCENARIO_VERSION = 1
SCENARIO = (
    {"name": "start", "do": "control", "kind": "spawn"},
    {"name": "still", "do": "wait", "frames": 180, "kind": "still"},
    {"name": "walk", "do": "inputs", "kind": "moved", "after": 90, "steps": [
        {"at": 0, "stick": "L", "x": 0, "y": 1, "frames": 40},
        {"at": 40, "stick": "L", "x": 1, "y": 0, "frames": 20},
        {"at": 60, "stick": "L", "x": 0, "y": -1, "frames": 30}]},
    {"name": "field", "do": "teleport", "to": "HyruleField_Child", "kind": "spawn"},
    {"name": "field-walk", "do": "inputs", "kind": "moved", "after": 90, "steps": [
        {"at": 0, "stick": "L", "x": 0, "y": 1, "frames": 120},
        {"at": 120, "stick": "R", "x": 1, "y": 0, "frames": 60}]},
    {"name": "forest", "do": "teleport", "to": "KokiriForest_Child", "kind": "spawn"},
    {"name": "end", "do": "wait", "frames": 120, "kind": "still"},
)

# ---- what is compared, and how closely ----

# Exactly: the game's own values, which the same presses on the same save give on any build that plays the same.
EXACT = ("map", "age", "life", "max_life", "rupees")
# Within a tolerance, by the checkpoint's kind: metres for the position, degrees for Link's facing and the camera's yaw. A
# spawn is a fixed point; a walk can start a frame apart (the bridge starts a press at the first controller read after the
# request, and the game reads the controller from a job worker at times: the plan's S1), about 0.1 m at a run. The camera
# follows Link on its own and turns with the right stick. Widened to NOISE_FACTOR times what two runs of one build differed
# by (compare --noise), never narrowed.
TOLERANCE = {
    "spawn": {"pos": 0.05, "facing": 1.0, "camera": 10.0},
    "still": {"pos": 0.05, "facing": 1.0, "camera": 10.0},
    "moved": {"pos": 0.30, "facing": 5.0, "camera": 15.0},
}
NOISE_FACTOR = 3.0

# ---- gate 5: nothing started (docs/parity-gates.md#gate-5-nothing-started) ----

# With no mods the game starts nothing of the mod system. What a run shows of it:
#   - the log says the mods loader looked and found none: host/mods.c hos_mods_init's "mods: none in <HOS_MODS>" (the run's
#     HOS_MODS is an empty folder of its own) is REQUIRED, and its lines for mods found are MODS_LOADED;
#   - every later piece of the mod system says in the log when it starts, with a line that begins with one of RESERVED_LOG's
#     names ("script runtime: started ...", "modcache: wrote ...", "broker: started ..."), and none may appear;
#   - the merged-file cache is a folder named modcache (CACHE_NAMES): none in the game folder, the run's user folder or its
#     working folder;
#   - the mod system's threads are named lsmod-<what> (15 characters at most, Linux's limit) and its broker process
#     longshot-broker (RESERVED_THREADS, RESERVED_PROCESSES): neither among the game's threads or children at the run's end.
REQUIRED_LOG = (("the mods loader found no mods", re.compile(r"\bmods: none in ")),)
MODS_LOADED = re.compile(r"\bmods: (\d+ mods from |.+ <- |.+: \d+ RomFS files)")
RESERVED_LOG = re.compile(r"(?:^|\] |: )(script runtime|mod runtime|modcache|merged files|broker): ", re.I)
CACHE_NAMES = ("modcache",)
RESERVED_THREADS = ("lsmod",)
RESERVED_PROCESSES = ("longshot-broker", "lsmod")
CACHE_WALK_SKIP = ("romfs", "exefs")   # (the game's own files: large, read-only, never a cache)


class Failed(Exception):
    pass


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_MODS = {}


def module(name):
    """scripts/<name>.py, loaded once (the tour's Game catches the client's Failed: one load of longshot_ctl for both)"""
    if name not in _MODS:
        _MODS[name] = load(name, os.path.join(ROOT, "scripts", name + ".py"))
    return _MODS[name]


def tour():
    return module("pipeline_tour")


def ctl():
    return tour().ctl_module()


def scenario_hash():
    text = json.dumps({"version": SCENARIO_VERSION, "steps": SCENARIO, "env": BASE_ENV}, sort_keys=True)
    return hashlib.sha256(text.encode()).hexdigest()[:16]


def on_ram(path):
    return module("job_queue").on_ram(path)


def write_json(path, value):
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(value, f, indent=1, sort_keys=True)
        f.write("\n")
    os.replace(tmp, path)


def read_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def result_path(run):
    """A run's result.json from its folder or the file itself"""
    return run if os.path.isfile(run) else os.path.join(run, "result.json")


class Flags:
    """The oot subscription's changed flags (docs/control.md, subscribe changes), on a connection of its own read on a thread:
    each flag's last value seen since the baseline, and how many changes the bridge could not report (more)"""

    def __init__(self, session):
        self.b = session.connect(30)
        self.lock = threading.Lock()
        self.values, self.more, self.frame, self.error = {}, 0, -1, None
        self.stop = threading.Event()
        self.b.send({"id": "parity-flags", "cmd": "subscribe", "events": ["oot"], "every": 1, "changes": True})
        self.thread = threading.Thread(target=self.read, daemon=True)
        self.thread.start()

    def read(self):
        while not self.stop.is_set():
            try:
                msg = self.b.line(1.0)
            except ctl().Failed as e:
                if getattr(e, "code", None) == 3:   # (no line this second)
                    continue
                self.error = str(e)
                return
            except (OSError, ValueError) as e:
                self.error = str(e)
                return
            if msg is None:
                self.error = "the game closed the flags' connection"
                return
            if msg.get("id") == "parity-flags" and msg.get("ok") is False:
                self.error = "subscribe: %s: %s" % (msg.get("error"), msg.get("message", ""))
                return
            if msg.get("event") != "oot" or msg.get("sub") != "parity-flags":
                continue
            game = msg.get("game") or {}
            with self.lock:
                self.values.update(game.get("changed") or {})
                self.more += int(game.get("more") or msg.get("more") or 0)
                if isinstance(game.get("frame"), int):
                    self.frame = max(self.frame, game["frame"])

    def reset(self):
        with self.lock:
            self.values, self.more = {}, 0

    def snapshot(self):
        with self.lock:
            return dict(self.values), self.more, self.frame

    def close(self):
        self.stop.set()
        self.thread.join(3)
        try:
            self.b.close()
        except OSError:
            pass


def lookup(session, keys, timeout=30):
    """The flags' values now ({"0x<hash>": value}), read through a subscription's watch list in batches of 64 (the first
    sample of each: Link's next update). A flag the game does not have reads null"""
    out = {}
    if not keys:
        return out
    b = session.connect(30)
    try:
        for i in range(0, len(keys), FLAG_BATCH):
            rid = "parity-lookup-%d" % i
            b.send({"id": rid, "cmd": "subscribe", "events": ["oot"], "every": 1, "flags": keys[i:i + FLAG_BATCH]})
            end = time.monotonic() + timeout
            while True:
                msg = b.line(max(0.1, end - time.monotonic()))
                if msg is None:
                    raise Failed("the game closed the lookup's connection")
                if msg.get("id") == rid and msg.get("ok") is False:
                    raise Failed("flags lookup: %s: %s" % (msg.get("error"), msg.get("message", "")))
                if msg.get("event") == "oot" and msg.get("sub") == rid:
                    out.update((msg.get("game") or {}).get("flags") or {})
                    break
        b.send({"id": "parity-lookup-end", "cmd": "unsubscribe"})
    finally:
        b.close()
    return out


def scan_presents(log_path, cursor, g, limit_frames=60 * 60):
    """The presents of one full pass of the flags' scan, from its log line (written once the four tables have a baseline:
    host/oot_state_tap.c state_log_scan), waited for from the log's byte cursor"""
    start = g.frame
    while True:
        with open(log_path, "rb") as f:
            f.seek(cursor)
            text = f.read().decode("utf-8", "replace")
        m = SCAN_LINE.search(text)
        if m:
            return int(m.group(1)), m.group(0)
        if g.frame - start > limit_frames:
            raise Failed("no 'control: oot changes scan:' line in %d frames: the flags' tables were not read" % limit_frames)
        g.frames(30)


def checkpoint(g, session, flags, step, scan, watch):
    """The game calm, the flags' scan a full pass past it, then: the bridge's sample of Link and the map, the changed flags
    since the baseline and their values now, with those the other build's run saw changed (watch)"""
    t = tour()
    t.calm_after(g, lambda st: True, g.frame, CALM_FRAMES)
    calm = g.frame
    g.frames(scan + 2)
    for _ in range(40):   # (the samples come every frame; one taken after the pass is enough)
        if flags.snapshot()[2] >= calm + scan or flags.error:
            break
        g.frames(5)
    if flags.error:
        raise Failed("flags: %s" % flags.error)
    changed, more, sample_frame = flags.snapshot()
    r = g.must("status")
    game = r.get("game") or {}
    keys = sorted(set(changed) | set(watch.get(step["name"], ())))
    values = lookup(session, keys)
    point = {"name": step["name"], "kind": step["kind"], "frame": r.get("frame"), "sample_frame": game.get("frame"),
             "changed": changed, "more": more, "values": values, "fresh": t.fresh(r)}
    for k in ("map", "pos", "facing", "camera", "age", "life", "max_life", "rupees", "event", "loading"):
        point[k] = game.get(k)
    g.note("checkpoint %s: %s %s, %d changed flags%s" % (step["name"], point["map"], point["pos"], len(changed),
                                                         ", %d not reported" % more if more else ""))
    return point


def save_listing(r):
    """The bridge's saves reply as what changes when the game writes: each slot's files with their sizes and times"""
    if not r.get("ok"):
        return None
    return [[s.get("slot"), [[f.get("name"), f.get("size"), f.get("mtime")] for f in s.get("files") or []]]
            for s in r.get("slots") or []] + [["account", r.get("account")], ["option", r.get("option")]]


def settle_saves(g, polls=3, limit_frames=60 * 60 * 2):
    """The save folder once the game has stopped writing it: the same listing `polls` times, a second of wall time and a
    second of frames apart (a file's time is in seconds; the bridge's quit does not wait for a save: docs/control.md)"""
    start, last, same, r = g.frame, None, 0, None
    while same < polls:
        r = g.ask("saves")
        listing = save_listing(r)
        same = same + 1 if listing is not None and listing == last else 0
        last = listing
        if g.frame - start > limit_frames:
            raise Failed("the save folder did not settle in %d frames" % limit_frames)
        g.frames(60)
        time.sleep(1.0)
    return r


def process_evidence(pid):
    """(Linux) the game's threads by name and its child processes, from /proc: gate 5 reads them"""
    out = {"threads": [], "children": [], "read": False}
    task = "/proc/%d/task" % pid
    try:
        tids = os.listdir(task)
    except OSError as e:
        out["why"] = str(e)
        return out
    children = set()
    for tid in tids:
        try:
            with open(os.path.join(task, tid, "comm"), encoding="utf-8", errors="replace") as f:
                out["threads"].append(f.read().strip())
            with open(os.path.join(task, tid, "children")) as f:
                children.update(int(c) for c in f.read().split())
        except (OSError, ValueError):
            continue
    for c in sorted(children):
        try:
            with open("/proc/%d/comm" % c, encoding="utf-8", errors="replace") as f:
                out["children"].append({"pid": c, "name": f.read().strip()})
        except OSError:
            out["children"].append({"pid": c, "name": None})
    out["threads"].sort()
    out["read"] = True
    return out


def run_env(args):
    env = dict(BASE_ENV)
    for kv in args.env:
        k, sep, v = kv.partition("=")
        if not sep or not k:
            raise SystemExit("parity_gates: --env NAME=VALUE, not %r" % kv)
        env[k] = v
    if args.boot_save:
        env["HOS_OOT_BOOT_SAVE"] = "1"
    return env


def queue_refusal():
    """Why a game may not start here: outside a job of the PC's queue (AGENTS.md: game runs go through it, --mode shared)"""
    if not os.environ.get("LONGSHOT_JOB"):
        return ("a game run goes through the PC's job queue: python -I scripts/job_queue.py run parity --mode shared -- "
                "python -I scripts/parity_gates.py run ... (ab does it for you)")
    mode = os.environ.get("LONGSHOT_JOB_MODE")
    if mode not in ("shared", "gpu"):
        return "a game run is a --mode shared job (this job's mode is %s)" % mode
    return None


def ram_refusal(paths):
    for what, path in paths:
        if path and on_ram(path):
            return "%s %s is on a RAM file system (tmpfs): game runs and their output go on a disk" % (what, path)
    return None


def run(args):
    out = os.path.abspath(args.out)
    run_dir = os.path.join(out, args.name)
    game = os.path.abspath(args.game)
    env = run_env(args)
    watch = {}
    if args.watch_from:
        other = read_json(result_path(args.watch_from))
        for p in other.get("checkpoints") or []:
            watch[p["name"]] = sorted(set(p.get("changed") or {}) | set(p.get("values") or {}))
    if args.dry_run:
        print("run %s: %s in %s, save %s, scenario %d (%s)" % (args.name, game, run_dir, args.save, SCENARIO_VERSION,
                                                               scenario_hash()))
        print("environment: %s" % " ".join("%s=%s" % kv for kv in sorted(env.items())))
        print("watched flags from the other run: %d" % sum(len(v) for v in watch.values()))
        why = queue_refusal() or ram_refusal((("the run folder", out), ("the game folder", game)))
        print("would start: %s" % ("no: " + why if why else "yes"))
        return 0
    why = queue_refusal() or ram_refusal((("the run folder", out), ("the game folder", game)))
    if why:
        print("parity_gates: %s" % why, file=sys.stderr)
        return 2
    if os.path.exists(run_dir) and os.listdir(run_dir):
        print("parity_gates: %s is not empty: give another --name or --out" % run_dir, file=sys.stderr)
        return 2
    os.makedirs(run_dir, exist_ok=True)
    no_mods = os.path.join(run_dir, "no-mods")
    os.makedirs(no_mods, exist_ok=True)
    env["HOS_MODS"] = no_mods
    t, c = tour(), ctl()
    result = {"schema": SCHEMA, "scenario": SCENARIO_VERSION, "scenario_hash": scenario_hash(), "name": args.name,
              "game": game, "save": args.save, "boot_save": bool(args.boot_save), "environment": env,
              "started_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "checkpoints": [], "error": None}
    session = flags = None
    try:
        session = c.start_session(game, run=os.path.join(run_dir, "session"), profile="test", repo_save=args.save,
                                  repo=ROOT, env=env, ready="bridge", timeout=FIRST_FRAME_S)
        info = session.info()
        result.update(session=os.path.relpath(info["run"], run_dir), user=info["user"], cwd=info["cwd"],
                      log=os.path.relpath(info["log"], run_dir), pid=info["pid"])
        g = t.Game(session.connect(30), run_dir, os.devnull)
        st = g.status()
        result.update(version=st.get("version"), renderer=st.get("renderer"))
        for step in SCENARIO:
            g.note("step %s: %s" % (step["name"], step["do"]))
            if step["do"] == "control":
                if args.boot_save:   # (the game loads the save itself: no presses; HOS_OOT_BOOT_SAVE, #1577)
                    first = g.ask("wait", timeout=FIRST_FRAME_S, event="frame", frame=1)
                    if not first.get("ok"):
                        raise Failed("no first frame in %d s" % FIRST_FRAME_S)
                else:                # (A at the title, the save list and its question, until Link stands in play)
                    t.new_game(g, first_frame_s=FIRST_FRAME_S)
                t.calm_after(g, lambda s: True, g.frame, CALM_FRAMES)
                g.frames(SETTLE_FRAMES)
                cursor = os.path.getsize(info["log"])
                flags = Flags(session)
                scan, line = scan_presents(info["log"], cursor, g)
                result["scan"] = {"presents": scan, "line": line}
                g.frames(scan + 2)
                flags.reset()   # (changes from here on: the baseline is the save's state, settled)
            elif step["do"] == "wait":
                g.frames(step["frames"])
            elif step["do"] == "inputs":
                r = g.ask("sequence", steps=step["steps"], exclusive=True)
                if not r.get("ok"):
                    raise Failed("sequence: %s: %s" % (r.get("error"), r.get("message", "")))
                g.note("inputs %d-%d" % (r.get("start", -1), r.get("end", -1)))
                g.frames(step["after"])
            elif step["do"] == "teleport":
                t.map_change(g, "teleport", lambda s, to=step["to"]: s["map"] == to, to=step["to"])
            result["checkpoints"].append(checkpoint(g, session, flags, step, result["scan"]["presents"], watch))
        r = settle_saves(g)
        path = r.get("path")
        result["saves"] = {"path": os.path.relpath(path, run_dir) if path else None, "listing": save_listing(r)}
        result["evidence"] = process_evidence(info["pid"])
        result["evidence"]["cwd"] = info["cwd"]
    except (Failed, t.Failed, c.Failed, OSError) as e:
        result["error"] = "%s: %s" % (type(e).__name__, e)
        print("parity_gates: run %s: %s" % (args.name, result["error"]), file=sys.stderr)
    finally:
        if flags:
            flags.close()
        if session:
            try:
                stopped = session.stop(timeout=30, terminate=True)
                result["exit_code"] = stopped.get("exit_code")
            except c.Failed as e:
                result["stop_error"] = str(e)
        result["ended_at"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        write_json(os.path.join(run_dir, "result.json"), result)
    print("run %s: %s, %d checkpoints: %s" % (args.name, "failed" if result["error"] else "done",
                                              len(result["checkpoints"]), os.path.join(run_dir, "result.json")))
    return 2 if result["error"] else 0


# ---- comparing ----

def angle_diff(a, b):
    d = abs(a - b) % 360.0
    return min(d, 360.0 - d)


def distance(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def number_diff(a, b, kind):
    """The distance between two sampled values of a kind (pos, facing, camera); None when either is unreadable (null)"""
    if kind == "pos":
        ok = isinstance(a, list) and isinstance(b, list) and len(a) == len(b) == 3
        return distance(a, b) if ok and all(isinstance(v, (int, float)) for v in a + b) else None
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return angle_diff(a, b)
    return None


def flag_values(point):
    """A checkpoint's flags: the values read now, over the last value its changes reported"""
    out = dict(point.get("changed") or {})
    out.update({k: v for k, v in (point.get("values") or {}).items() if v is not None})
    return out


def compare_behaviour(a, b, noise=None):
    """Gate 3: (verdict, lines). verdict is pass, fail or inconclusive"""
    noise = noise or {}
    lines, verdict = [], "pass"
    worst = {"fail": 2, "inconclusive": 1, "pass": 0}

    def bad(level, text):
        nonlocal verdict
        lines.append(text)
        if worst[level] > worst[verdict]:
            verdict = level

    if a.get("scenario_hash") != b.get("scenario_hash"):
        bad("inconclusive", "the runs played different scenarios (%s, %s): run both with this script" % (
            a.get("scenario_hash"), b.get("scenario_hash")))
        return verdict, lines
    if a.get("error"):
        bad("inconclusive", "A did not finish: %s" % a["error"])
    if b.get("error"):
        bad("fail" if not a.get("error") else "inconclusive", "B did not finish: %s" % b["error"])
    volatile = set(noise.get("flags") or ())
    pa = {p["name"]: p for p in a.get("checkpoints") or []}
    compared = ignored = 0
    for pb in b.get("checkpoints") or []:
        p = pa.get(pb["name"])
        if p is None:
            continue
        name = pb["name"]
        for k in EXACT:
            if p.get(k) != pb.get(k):
                bad("fail", "%s: %s %r in A, %r in B" % (name, k, p.get(k), pb.get(k)))
        base = TOLERANCE[p["kind"]]
        seen = (noise.get("checkpoints") or {}).get(name) or {}
        for k, unit in (("pos", "m"), ("facing", "deg"), ("camera", "deg")):
            tol = max(base[k], NOISE_FACTOR * float(seen.get(k) or 0))
            d = number_diff(p.get(k), pb.get(k), k)
            if d is None:
                if (p.get(k) is None) != (pb.get(k) is None):
                    bad("fail", "%s: %s %r in A, %r in B" % (name, k, p.get(k), pb.get(k)))
            elif d > tol:
                bad("fail", "%s: %s %.3f %s apart (tolerance %.3f): %r in A, %r in B" % (name, k, d, unit, tol, p.get(k),
                                                                                       pb.get(k)))
        if p.get("more") or pb.get("more"):
            bad("inconclusive", "%s: the bridge left out %s changed flags in A and %s in B (more): flags not compared" % (
                name, p.get("more") or 0, pb.get("more") or 0))
            continue
        fa, fb = flag_values(p), flag_values(pb)
        for key in sorted(set(fa) | set(fb)):
            if key in volatile:
                ignored += 1
                continue
            compared += 1
            if key not in fa or key not in fb:
                side = "A" if key in fa else "B"
                bad("fail", "%s: flag %s changed only in %s (to %r)" % (name, key, side, fa.get(key, fb.get(key))))
            elif fa[key] != fb[key]:
                bad("fail", "%s: flag %s is %r in A, %r in B" % (name, key, fa[key], fb[key]))
    reached = {pb["name"] for pb in b.get("checkpoints") or []}
    for name in pa:
        if name not in reached:
            if b.get("error"):   # (said above, with why)
                lines.append("%s: reached in A, not in B" % name)
            else:
                bad("fail", "%s: reached in A, not in B" % name)
    lines.insert(0, "%d checkpoints in A, %d in B; %d flag values compared, %d left out as noise" % (
        len(pa), len(b.get("checkpoints") or []), compared, ignored))
    return verdict, lines


def caption_mask(data):
    """caption.sav's bytes that are not the game's state: its six date values (the wall clock) and its picture (a
    rendering), as longshot_saves.py scrub finds them; [] when the layout is not the one known (compared whole)"""
    saves = module("longshot_saves")
    try:
        dates = saves.caption_dates(data)
        saves.caption_layout(data)
    except saves.Fail:
        return []
    return [(off + 4, off + 8) for off, _ in dates.values()] + [(saves.CAPTION_JPEG_LEN, len(data))]


def caption_picture_size(data):
    saves = module("longshot_saves")
    try:
        return saves.jpeg_size(saves.caption_layout(data)["jpeg"])
    except saves.Fail:
        return None


def diff_ranges(a, b, gap=8):
    """The byte ranges [start, end) where a and b differ (over the shorter's length), runs closer than gap joined"""
    out = []
    for i in range(min(len(a), len(b))):
        if a[i] != b[i]:
            if out and i - out[-1][1] <= gap:
                out[-1][1] = i + 1
            else:
                out.append([i, i + 1])
    return out


def inside(r, masks):
    return any(m0 <= r[0] and r[1] <= m1 for m0, m1 in masks)


def save_files(folder):
    """{relative path: bytes} of a save folder (one level of slots), or None when there is none"""
    if not folder or not os.path.isdir(folder):
        return None
    out = {}
    for top, dirs, files in os.walk(folder):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(top, f)
            with open(p, "rb") as fh:
                out[os.path.relpath(p, folder).replace(os.sep, "/")] = fh.read()
    return out


def save_folder(result, run_dir):
    rel = (result.get("saves") or {}).get("path")
    return os.path.join(run_dir, rel) if rel else None


def compare_saves(a, a_dir, b, b_dir, noise=None):
    """Gate 4: (verdict, lines)"""
    noise = (noise or {}).get("saves") or {}
    fa, fb = save_files(save_folder(a, a_dir)), save_files(save_folder(b, b_dir))
    if fa is None:
        return "inconclusive", ["A has no save folder%s" % (": " + a["error"] if a.get("error") else "")]
    if fb is None:
        return "fail", ["B has no save folder%s" % (": " + b["error"] if b.get("error") else "")]
    lines, verdict = [], "pass"
    for rel in sorted(set(fa) | set(fb)):
        if rel not in fa or rel not in fb:
            lines.append("%s: only in %s" % (rel, "A" if rel in fa else "B"))
            verdict = "fail"
            continue
        da, db = fa[rel], fb[rel]
        if da == db:
            lines.append("%s: identical (%d bytes)" % (rel, len(da)))
            continue
        masks = [tuple(m) for m in noise.get(rel, ())]
        why = []
        if rel.endswith("caption.sav"):
            ma, mb = caption_mask(da), caption_mask(db)
            if ma and mb and ma[:-1] == mb[:-1]:   # (the same layout: the dates at the same places; the picture's
                cut = module("longshot_saves").CAPTION_JPEG_LEN   # length and bytes are the rendering's, so compared
                da, db = da[:cut], db[:cut]                       # as a size alone)
                masks += ma[:-1]
                why.append("its date and picture")
                if caption_picture_size(fa[rel]) != caption_picture_size(fb[rel]):
                    lines.append("%s: the picture is %s in A, %s in B" % (rel, caption_picture_size(fa[rel]),
                                                                           caption_picture_size(fb[rel])))
                    verdict = "fail"
        if len(da) != len(db):
            lines.append("%s: %d bytes in A, %d in B" % (rel, len(da), len(db)))
            verdict = "fail"
            continue
        if noise.get(rel):
            why.append("%d ranges that differ between runs of A" % len(noise[rel]))
        left = [r for r in diff_ranges(da, db) if not inside(r, masks)]
        if left:
            verdict = "fail"
            lines.append("%s: %d ranges differ: %s%s" % (rel, len(left), ", ".join(
                "%d-%d" % (r0, r1 - 1) for r0, r1 in left[:12]), " ..." if len(left) > 12 else ""))
        else:
            lines.append("%s: the same but for %s" % (rel, " and ".join(why)))
    return verdict, lines


def nothing_started(result, run_dir):
    """Gate 5: (verdict, lines) for one run: NOTHING_STARTED's rules"""
    lines, verdict = [], "pass"

    def fail(text, level="fail"):
        nonlocal verdict
        lines.append(text)
        if level == "fail" or verdict == "pass":
            verdict = level

    log = os.path.join(run_dir, result["log"]) if result.get("log") else None
    if not log or not os.path.isfile(log):
        fail("no log", "inconclusive")
        return verdict, lines
    with open(log, encoding="utf-8", errors="replace") as f:
        text = f.read().splitlines()
    for what, pattern in REQUIRED_LOG:
        if not any(pattern.search(line) for line in text):
            fail("the log does not say %s (%s)" % (what, pattern.pattern))
    loaded = [line for line in text if MODS_LOADED.search(line)]
    if loaded:
        fail("mods were loaded, so this is not a run with none: %s" % loaded[0].strip(), "inconclusive")
    for line in text:
        if RESERVED_LOG.search(line):
            fail("started: %s" % line.strip())
    roots = [("the game folder", result.get("game")), ("the user folder", result.get("user")),
             ("the working folder", (result.get("evidence") or {}).get("cwd"))]
    seen = set()
    for what, top in roots:
        if not top or not os.path.isdir(top) or os.path.realpath(top) in seen:
            continue
        seen.add(os.path.realpath(top))
        for here, dirs, files in os.walk(top):
            dirs[:] = [d for d in dirs if d.lower() not in CACHE_WALK_SKIP and not os.path.islink(os.path.join(here, d))]
            for name in dirs + files:
                if name.lower() in CACHE_NAMES:
                    fail("a merged-file cache in %s: %s" % (what, os.path.join(here, name)))
    ev = result.get("evidence") or {}
    if not ev.get("read"):
        fail("the game's threads and children were not read (%s)" % ev.get("why", "the run did not reach its end"),
             "inconclusive")
    for name in ev.get("threads") or ():
        if name.lower().startswith(RESERVED_THREADS):
            fail("a mod system thread: %s" % name)
    for child in ev.get("children") or ():
        name = (child.get("name") or "").lower()
        if name.startswith(RESERVED_PROCESSES):
            fail("a mod system process: %s (pid %s)" % (child.get("name"), child.get("pid")))
        else:
            lines.append("a child process, not the mod system's: %s (pid %s)" % (child.get("name"), child.get("pid")))
    if verdict == "pass":
        lines.insert(0, "the mods loader found none; no runtime, cache or broker line, folder, thread or process "
                        "(%d threads read)" % len(ev.get("threads") or ()))
    return verdict, lines


def load_run(run):
    path = result_path(run)
    return read_json(path), os.path.dirname(os.path.abspath(path))


def make_noise(runs):
    """What differs between runs of one build: per checkpoint the largest pos/facing/camera distance, the flags whose values
    differ, and per save file the byte ranges that differ"""
    results = [load_run(r) for r in runs]
    hashes = {r.get("scenario_hash") for r, _ in results}
    if len(hashes) != 1:
        raise Failed("the runs played different scenarios: %s" % sorted(map(str, hashes)))
    noise = {"scenario_hash": hashes.pop(), "runs": [os.path.abspath(r) for r in runs], "checkpoints": {},
             "flags": [], "saves": {}, "unfinished": [d for r, d in results if r.get("error")]}
    flags = set()
    first, first_dir = results[0]
    for other, other_dir in results[1:]:
        pa = {p["name"]: p for p in first.get("checkpoints") or []}
        for pb in other.get("checkpoints") or []:
            p = pa.get(pb["name"])
            if p is None:
                continue
            spread = noise["checkpoints"].setdefault(pb["name"], {})
            for k in ("pos", "facing", "camera"):
                d = number_diff(p.get(k), pb.get(k), k)
                if d is not None:
                    spread[k] = max(spread.get(k, 0.0), round(d, 4))
            fa, fb = flag_values(p), flag_values(pb)
            flags.update(k for k in set(fa) | set(fb) if fa.get(k) != fb.get(k))
        sa, sb = save_files(save_folder(first, first_dir)), save_files(save_folder(other, other_dir))
        for rel in sorted(set(sa or {}) & set(sb or {})):
            if len(sa[rel]) == len(sb[rel]) and sa[rel] != sb[rel]:
                noise["saves"].setdefault(rel, []).extend(diff_ranges(sa[rel], sb[rel]))
    noise["flags"] = sorted(flags)
    return noise


def gate_lines(title, verdict, lines):
    return ["%s: %s" % (title, verdict.upper())] + ["  " + line for line in lines]


def verdict_code(verdicts):
    if "fail" in verdicts:
        return 1
    if "inconclusive" in verdicts:
        return 3
    return 0


def compare(args):
    a, a_dir = load_run(args.run_a)
    b, b_dir = load_run(args.run_b)
    noise = read_json(args.noise) if args.noise else None
    report = compare_runs(a, a_dir, b, b_dir, noise)
    if args.json:
        print(json.dumps(report, indent=1))
    else:
        print("\n".join(report["text"]))
    return verdict_code([g["verdict"] for g in report["gates"]])


def compare_runs(a, a_dir, b, b_dir, noise, extra=()):
    gates = []
    for gate, title, (verdict, lines) in (
            (3, "gate 3, behaviour", compare_behaviour(a, b, noise)),
            (4, "gate 4, saves", compare_saves(a, a_dir, b, b_dir, noise)),
            (5, "gate 5, nothing started (B: %s)" % b.get("name"), nothing_started(b, b_dir))) + tuple(extra):
        gates.append({"gate": gate, "title": title, "verdict": verdict, "lines": lines})
    text = ["A: %s (%s), B: %s (%s); noise from %s" % (a.get("name"), a.get("version"), b.get("name"), b.get("version"),
                                                       "%d runs of A" % len(noise["runs"]) if noise else "none")]
    for g in gates:
        text += gate_lines(g["title"], g["verdict"], g["lines"])
    verdicts = [g["verdict"] for g in gates]
    text.append("parity: %s" % ("PASS" if verdict_code(verdicts) == 0 else
                                "FAIL" if verdict_code(verdicts) == 1 else "INCONCLUSIVE"))
    return {"gates": gates, "text": text}


def noise_cmd(args):
    if len(args.runs) < 2:
        print("parity_gates: noise needs two runs of one build at least", file=sys.stderr)
        return 2
    noise = make_noise(args.runs)
    write_json(args.out, noise)
    print("noise of %d runs: %d checkpoints, %d flags differ, %d save files differ: %s" % (
        len(args.runs), len(noise["checkpoints"]), len(noise["flags"]), len(noise["saves"]), args.out))
    return 0


def nothing_started_cmd(args):
    result, run_dir = load_run(args.run)
    verdict, lines = nothing_started(result, run_dir)
    if args.json:
        print(json.dumps({"verdict": verdict, "lines": lines}, indent=1))
    else:
        print("\n".join(gate_lines("gate 5, nothing started (%s)" % result.get("name"), verdict, lines)))
    return verdict_code([verdict])


# ---- the whole check ----

def side(text, flag):
    label, sep, game = text.partition("=")
    if not sep or not re.fullmatch(r"[a-z0-9][a-z0-9-]{0,31}", label) or not game:
        raise SystemExit("parity_gates: %s LABEL=GAME_FOLDER (a label of a-z, 0-9 and -), not %r" % (flag, text))
    return label, os.path.abspath(game)


def run_command(game, out, name, args, env, watch_from=None):
    """One run as a job of the PC's queue, in --mode shared"""
    inner = [sys.executable, "-I", "-B", os.path.abspath(__file__), "run", "--game", game, "--out", out, "--name", name,
             "--save", args.save]
    if watch_from:
        inner += ["--watch-from", watch_from]
    if args.boot_save:
        inner.append("--boot-save")
    for kv in env:
        inner += ["--env", kv]
    return [sys.executable, "-I", "-B", os.path.join(ROOT, "scripts", "job_queue.py"), "run", "parity-" + name,
            "--mode", "shared", "--"] + inner


def ab(args):
    (la, ga), (lb, gb) = side(args.a, "--a"), side(args.b, "--b")
    if la == lb:
        raise SystemExit("parity_gates: --a and --b need different labels")
    out = os.path.abspath(args.out or os.path.join(ROOT, "work", "parity", "%s-%s-%s" % (
        la, lb, time.strftime("%Y%m%d-%H%M%S"))))
    why = ram_refusal((("the output folder", out), ("A's game folder", ga), ("B's game folder", gb)))
    if why:
        print("parity_gates: %s" % why, file=sys.stderr)
        return 2
    a1, b1, a2 = la + "-1", lb, la + "-2"
    first = os.path.join(out, a1, "result.json")
    plan = [(a1, ga, args.env, None), (b1, gb, args.env + args.b_env, first)]
    if not args.no_aa:
        plan.append((a2, ga, args.env, first))
    if args.dry_run:
        for name, game, env, watch in plan:
            print(" ".join(run_command(game, out, name, args, env, watch)))
        print("then: compare %s %s%s" % (first, os.path.join(out, b1), "" if args.no_aa else
                                          " --noise %s (from %s and %s)" % (os.path.join(out, "noise.json"), a1, a2)))
        return 0
    if os.path.exists(out) and os.listdir(out):
        print("parity_gates: %s is not empty: give another --out" % out, file=sys.stderr)
        return 2
    os.makedirs(out, exist_ok=True)
    for name, game, env, watch in plan:
        cmd = run_command(game, out, name, args, env, watch)
        print("$ " + " ".join(cmd), flush=True)
        code = subprocess.call(cmd)
        if not os.path.isfile(os.path.join(out, name, "result.json")):
            print("parity_gates: run %s left no result (exit %d)" % (name, code), file=sys.stderr)
            return 2
    noise = None
    if not args.no_aa:
        noise = make_noise([os.path.join(out, a1), os.path.join(out, a2)])
        write_json(os.path.join(out, "noise.json"), noise)
    a, a_dir = load_run(os.path.join(out, a1))
    b, b_dir = load_run(os.path.join(out, b1))
    extra = [(5, "gate 5, nothing started (A: %s)" % a.get("name"), nothing_started(a, a_dir))]
    report = compare_runs(a, a_dir, b, b_dir, noise, extra)
    write_json(os.path.join(out, "verdict.json"), report)
    with open(os.path.join(out, "verdict.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(report["text"]) + "\n")
    print("\n".join(report["text"]))
    return verdict_code([g["verdict"] for g in report["gates"]])


def plan(_args):
    print("scenario %d (%s), from the repository's save %s" % (SCENARIO_VERSION, scenario_hash(), SAVE))
    for step in SCENARIO:
        tol = TOLERANCE[step["kind"]]
        what = {"control": "the title pressed through (or --boot-save) to the save's spawn, settled",
                "wait": "%d frames with no input" % step.get("frames", 0),
                "inputs": "presses: %s, then %d frames" % (json.dumps(step.get("steps")), step.get("after", 0)),
                "teleport": "the debug teleport to %s" % step.get("to")}[step["do"]]
        print("  %-11s %s; checkpoint: %s exactly, pos within %.2f m, facing %.0f deg, camera %.0f deg, changed flags" % (
            step["name"], what, "/".join(EXACT), tol["pos"], tol["facing"], tol["camera"]))
    print("  then the save folder once it has settled (gate 4), the game's threads and children (gate 5), quit")
    print("environment: %s, HOS_MODS=<an empty folder of the run's>" % " ".join(
        "%s=%s" % kv for kv in sorted(BASE_ENV.items())))
    print("gate 5 log: required %s; forbidden %s and %s" % (
        ", ".join(p.pattern for _, p in REQUIRED_LOG), MODS_LOADED.pattern, RESERVED_LOG.pattern))
    return 0


def main(argv=None):
    p = argparse.ArgumentParser(prog="parity_gates.py", description=__doc__.split("\n\n")[0],
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    def run_flags(q):
        q.add_argument("--save", default=SAVE, help="a save in assets/saves (default %s)" % SAVE)
        q.add_argument("--boot-save", action="store_true", help="HOS_OOT_BOOT_SAVE=1: no presses at the title (#1577)")
        q.add_argument("--env", action="append", default=[], metavar="NAME=VALUE", help="a switch for the run(s)")
        q.add_argument("--dry-run", action="store_true", help="say what would run; start nothing")

    q = sub.add_parser("ab", help="A, B and A again through the job queue, then every gate")
    q.add_argument("--a", required=True, metavar="LABEL=GAME", help="the build compared against (main)")
    q.add_argument("--b", required=True, metavar="LABEL=GAME", help="the build checked (the branch)")
    q.add_argument("--out", help="a new folder for the runs (default work/parity/<a>-<b>-<time>)")
    q.add_argument("--no-aa", action="store_true", help="no second run of A: no noise measured")
    q.add_argument("--b-env", action="append", default=[], metavar="NAME=VALUE",
                   help="a switch for B only (a side made different on purpose: the gates' own check)")
    run_flags(q)
    q.set_defaults(func=ab)

    q = sub.add_parser("run", help="one game: the scenario, its checkpoints and saves (inside a job of the queue)")
    q.add_argument("--game", required=True)
    q.add_argument("--out", required=True)
    q.add_argument("--name", required=True)
    q.add_argument("--watch-from", help="the other build's run: its changed flags are read here too")
    run_flags(q)
    q.set_defaults(func=run)

    q = sub.add_parser("compare", help="gates 3, 4 and 5 for two runs")
    q.add_argument("run_a")
    q.add_argument("run_b")
    q.add_argument("--noise", help="noise.json: what differs between runs of A")
    q.add_argument("--json", action="store_true")
    q.set_defaults(func=compare)

    q = sub.add_parser("noise", help="what differs between runs of one build")
    q.add_argument("runs", nargs="+")
    q.add_argument("--out", required=True)
    q.set_defaults(func=noise_cmd)

    q = sub.add_parser("nothing-started", help="gate 5 for one run")
    q.add_argument("run")
    q.add_argument("--json", action="store_true")
    q.set_defaults(func=nothing_started_cmd)

    q = sub.add_parser("plan", help="the scenario and the checks; no game")
    q.set_defaults(func=plan)

    args = p.parse_args(argv)
    try:
        return args.func(args)
    except (Failed, OSError, ValueError, KeyError) as e:
        print("parity_gates: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
