"""`dev.py smoke`: does this runtime still start and play? One game run through the PC's job queue (shared mode),
headless, from a repository save, with the title skipped: it waits until the game is in play, lets it run, opens the
Insert menu, takes a screenshot and quits. It says PASS or FAIL with why, and keeps what it saw. The check every change
the game runs gets before its pull request, in one command instead of a script of your own.

    dev.py smoke [--runtime DIR] [--save NAME] [--frames N] [--window] [--headset] [--dry-run]

What it checks (each a FAIL when it does not hold):
  - the game starts and its bridge answers;
  - it reaches play from the save within --timeout seconds (the control bridge's `wait in_play`);
  - it presents --frames frames in play (900, 15 s at 60 fps) and is still in play then, not stalled;
  - Insert opens the menu (the status's overlays.menu_open), and the menu system mod hosts its page;
  - its log has no FATAL line, no unhandled exception and no system mod that did not start.
With --headset (Linux) the run has the VR Headset row on and the fake OpenXR runtime as its headset (dev.py fake-headset,
docs/dev/reference/fake-headset.md), and it also checks, once in play, that:
  - the game reached the runtime, its session got to FOCUSED and frames were ended, and the runtime refused no call;
  - the controllers were bound and the presses the runtime made (the right controller's A and trigger, the left stick
    up) reached the game as its pad: the run's input recording has them on controller No.1;
  - a dump of each eye, taken after the frames, was written and is right: the screen in it, the room round it black, the
    game's picture on it (not black, not one flat colour), and both eyes the same screen.
The headset's checks print as a report, a line each: ok, or FAIL with what was expected and what was seen.
The run's folder is the development folder's runs/smoke/<time>/: status.json and status-menu.json (the bridge's replies),
menu.png, the game's log; with --headset also fake_xr.txt (the runtime's log), dump1-left.ppm and dump1-right.ppm (what
each eye saw: game frames, they stay on your PC) and input.jsonl. Exit status: 0 PASS, 1 FAIL, 2 the game did not start
(or no runtime).
"""
import argparse
import json
import os
import re
import shutil
import time

from . import build, common, fakeheadset, gametests, runset

WHO = "dev.py smoke"
# (a run's log lines that fail it whatever the bridge said: the host's FATAL, an unhandled exception, a system mod
# that did not start, game/crates/api/src/loader)
BAD_LINE = re.compile(r"\bFATAL:|unhandled exception|script runtime: (?:the built-in mod )?\S+ did not start")
SKIP_TITLE = "system/skip-title:skip_title_screen=1"


def say(text, err=False):
    common.say(WHO, text, err)


def plan_of(a, fake=None):
    """The run's plan; fake: the fake headset's folder (a.headset: dev.py fake-headset's build)"""
    runtime = os.path.abspath(a.runtime or build.default_runtime())
    # (absolute: the game resolves the paths the run hands it, its input file and dumps, from its own folder)
    folder = os.path.abspath(os.path.join(common.dev_path("runs"), "smoke", time.strftime("%Y%m%d-%H%M%S-") + os.path.basename(runtime)))
    headset = bool(getattr(a, "headset", False))
    desc = a.desc or "smoke%s: %s, save %s" % (" with the fake headset" if headset else "", os.path.basename(runtime), a.save)
    env = dict(gametests.COMMON_ENV, LONGSHOT_SET=SKIP_TITLE, RX_VK_SHOT_MENU="1")
    if headset:
        env.update(fakeheadset.env_of(fake or os.path.join(fakeheadset.folder(), "<build>")))
        env.update(LONGSHOT_SET=runset.joined(SKIP_TITLE, [fakeheadset.HEADSET_ON]), FAKE_XR_LOG=os.path.join(folder, "fake_xr.txt"),
                   FAKE_XR_DUMP=folder, FAKE_XR_INPUT=os.path.join(folder, "fake_xr_input.txt"),
                   HOS_INPUT_RECORD=os.path.join(folder, "input.jsonl"))
    return {"runtime": runtime, "folder": folder, "save": a.save, "frames": a.frames, "timeout": a.timeout,
            "headless": not a.window, "desc": desc, "env": env, "headset": headset}


def bad_lines(log):
    """The log's lines that fail a run (BAD_LINE), at most five"""
    try:
        with open(log, encoding="utf-8", errors="replace") as f:
            return [line.strip() for line in f if BAD_LINE.search(line)][:5]
    except OSError:
        return []


def verdict(in_play, play, menu, bad, *, frames, shot):
    """The run's failures from what it saw: in_play (the wait's reply was ok), play and menu (the status replies after
    the frames and after Insert, or None), bad (bad_lines), frames and shot (the frame wait's and the screenshot's
    replies were ok). [] is a PASS"""
    fails = []
    if not in_play:
        fails.append("it did not reach play from the save")
    elif not frames:
        fails.append("it did not present the frames in time")
    elif not play or play.get("state") != "play" or play.get("stalled"):
        fails.append("it was not playing after the frames (state %s%s)" % (
            (play or {}).get("state"), ", stalled" if (play or {}).get("stalled") else ""))
    overlays = (menu or {}).get("overlays") or {}
    if in_play and not shot:
        fails.append("the screenshot was not taken")
    if in_play and not overlays.get("menu_open"):
        fails.append("Insert did not open the menu")
    elif in_play and overlays.get("hosted") != "system/menu":
        fails.append("the menu opened without its page (hosted: %s)" % overlays.get("hosted"))
    fails += ["its log: " + line for line in bad]
    return fails


def run(plan):
    """The run, through the queue; returns the exit status"""
    import longshot_bridge
    os.makedirs(plan["folder"])
    say("queued (shared); %s" % plan["desc"])
    with gametests.without_switches() as left_out:
        if left_out:
            say("left out of the run (set in this shell): %s" % ", ".join(left_out), err=True)
        try:
            session = longshot_bridge.start_session(
                plan["runtime"], run=os.path.join(plan["folder"], "game"), repo_save=plan["save"], env=plan["env"],
                ready="present", headless=plan["headless"], timeout=1800,
                wrapper=gametests.queue_wrapper(plan["desc"], "smoke"))
        except longshot_bridge.Failed as e:
            say("FAIL: the game did not start: %s" % e, err=True)
            return 2
    in_play, frames, shot, play, menu = False, False, False, None, None
    try:
        def ask(cmd, timeout=None, **args):
            try:
                return session.request(cmd, timeout=timeout, **args)
            except longshot_bridge.Failed as e:
                say("%s: %s" % (cmd, e), err=True)
                return None
        in_play = ask("wait", timeout=plan["timeout"], event="in_play") is not None
        if in_play and plan["headset"]:   # (the fake's presses, from now: its input file, read at its next frame)
            fake_input(plan, fakeheadset.INPUT)
            ask("wait", timeout=30, event="present", frames=180)
        if in_play:
            frames = ask("wait", timeout=plan["frames"] / 10, event="present", frames=plan["frames"]) is not None
            if plan["headset"]:   # (a dump of each eye, in play: past the fade into it)
                fake_input(plan, fakeheadset.DUMP)
                ask("wait", timeout=30, event="present", frames=30)
            play = ask("status")
            ask("menu_key", key="insert")
            ask("wait", timeout=30, event="present", frames=60)
            menu = ask("status")
            shot_path = os.path.join(plan["folder"], "menu.png")
            shot = ask("shot", path=shot_path) is not None and os.path.isfile(shot_path)
        for name, reply in (("status.json", play), ("status-menu.json", menu)):
            if reply is not None:
                with open(os.path.join(plan["folder"], name), "w", encoding="utf-8") as f:
                    json.dump(reply, f, indent=1)
    finally:
        try:
            info = session.stop(timeout=30, terminate=True)
        except longshot_bridge.Failed as e:
            say("could not stop it: %s" % e, err=True)
            info = session.info()
    log = info.get("log")
    if log and os.path.isfile(log):
        shutil.copyfile(log, os.path.join(plan["folder"], "longshot_log.txt"))
    fails = verdict(in_play, play, menu, bad_lines(log) if log else [], frames=frames, shot=shot)
    if plan["headset"] and in_play:   # (the headset's checks, a line each, and where the pictures are)
        failed = 0
        for ok, what, detail in headset_report(plan["folder"]):
            say("ok: %s" % what if ok else "FAIL: %s: %s" % (what, detail), err=not ok)
            failed += not ok
        say("the pictures: %s (dump1-left.ppm, dump1-right.ppm: game frames, they stay on this PC)" % plan["folder"])
        if failed:
            fails.append("%d of the headset's checks above" % failed)
    for f in fails:
        say("FAIL: " + f, err=True)
    if not fails:
        say("PASS: in play from %s, %d frames, the menu opened%s (%s)" % (
            plan["save"], plan["frames"], "; the headset's session, frames, presses and dumps" if plan["headset"] else "",
            plan["folder"]))
    return 1 if fails else 0


def fake_input(plan, text):
    """The fake headset's input file replaced whole (it reads a new one at its next frame)"""
    path = plan["env"]["FAKE_XR_INPUT"]
    with open(path + ".new", "w", encoding="utf-8") as f:
        f.write(text)
    os.replace(path + ".new", path)


def headset_report(folder):
    """A --headset run's own checks, from what it left in its folder (fakeheadset.report): (passed, what, expected and seen)"""
    def text(name):
        try:
            with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
                return f.read()
        except OSError:
            return ""
    return fakeheadset.report(text("fake_xr.txt"), text("longshot_log.txt"), text("input.jsonl").splitlines(), folder)


def cmd_smoke(a):
    fake = fakeheadset.build() if a.headset and not a.dry_run else None
    plan = plan_of(a, fake)
    if a.dry_run:
        print("\n".join("%s: %s" % kv for kv in sorted(plan.items())))
        return 0
    if not os.path.isfile(gametests.longshot_exe(plan["runtime"])):
        say("no runtime at %s: make one with `dev.py rt`, or name one with --runtime" % plan["runtime"], err=True)
        return 2
    if not os.path.isdir(os.path.join(gametests.SAVES, a.save)):
        say("--save %s: no such repository save (assets/saves/)" % a.save, err=True)
        return 2
    return run(plan)


def add_commands(sub):
    """`dev.py smoke`"""
    p = sub.add_parser("smoke", help="does a runtime start and play? one headless run through the queue",
                       description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter, allow_abbrev=False)
    p.add_argument("--runtime", metavar="DIR", help="the runtime to run (default rt-<checkout>, else rt-base)")
    p.add_argument("--save", default=gametests.DEFAULT_SAVE, help="the repository save it starts from (default %(default)s)")
    p.add_argument("--frames", type=int, default=900, help="frames presented in play before the menu (default %(default)s)")
    p.add_argument("--timeout", type=int, default=300, help="seconds to reach play (default %(default)s)")
    p.add_argument("--desc", help="the queue job's description (default: the runtime and the save)")
    p.add_argument("--window", action="store_true", help="a window to watch (default: none, HOS_HEADLESS=1)")
    p.add_argument("--headset", action="store_true", help="the VR Headset row on, the fake OpenXR runtime its headset, "
                                                         "and its session, presses and dumps checked too (Linux)")
    p.add_argument("--dry-run", action="store_true", help="print the plan, run nothing")
    p.set_defaults(func=cmd_smoke)
