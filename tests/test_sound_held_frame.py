"""What the sound job's phase 0 runs on a frame the 60 Hz sound gate holds (game/crates/game-core/src/fixes/high_fps.rs,
the sound.* sites of game/sites/sites.toml), game-free.

Above a cap of 60 the gate holds the sound job to 60 Hz; phase 0 still runs on a held frame, with a step of 0. Its
second half (f_80435860) calls the sound system's update (f_8012f9c0, xlink's), which takes the commands the game
thread queued for the sound system (f_80130600 with 0, a ring of 512 at +0x70 to +0x88), then the flush (f_80130600
with 1, when a wait for it is set), the engine's own calls (the object at 0x84ea4120, its vt+16 and vt+24) and its call
count (+0x998). #3308 skipped the whole update on a held frame: the commands then waited for the next run, up to two
frames at 144 fps, and the Goron City idol's drag sound played for its first two or three pulls and never again (the
queue never filled: 96 of 512 at most). Checked here, over the table, on a held frame:

- phase 0 calls the update, and the update takes the queued commands (as at 60 fps, on the frame they were queued);
- the flush, the engine's calls, the count's load and the rest of f_80435860 after the update (the engine's calls, the
  third module loop) are jumped past. The epilogue still adds and stores the count, using w8 from the jump
  callback (game-core's tests);
- on a frame the job runs, a site of the gate jumps nowhere (the callbacks answer 0: game-core's tests).

A jump site of the gate (the sound.* sites in these two functions, not the module sites, which pick by the module) is
taken as jumping on a held frame; its callback's rule (held, and only for the sound system's xlink, not the effects')
is game-core's test.

python -I -B tests/test_sound_held_frame.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import BUILD, check, load   # noqa: E402

PHASE0 = "f_80435860"   # (phase 0's second half: the module loops, then the sound system's update)
UPDATE = "f_8012f9c0"   # (the sound system's update)
MODULE_SITES = ("sound.moduleUpdate", "sound.moduleUpdateLate")

# (what, function, offset, whether it runs on a held frame)
POINTS = (
    ("phase 0's call of the sound system's update (bl f_8012f9c0)", PHASE0, 0xc4, True),
    ("the update's taking of the queued commands (bl f_80130600, w1 0)", UPDATE, 0x1e0, True),
    ("the update's flush (b.eq to bl f_80130600 with w1 1)", UPDATE, 0x21c, False),
    ("the engine's vt+16 call in the update", UPDATE, 0x250, False),
    ("the engine's vt+24 call in the update", UPDATE, 0x270, False),
    ("the load of the update's call count (ldr w8, [x19, #2456])", UPDATE, 0x288, False),
    ("the epilogue's count add (add w8, w8, #1)", UPDATE, 0x294, True),
    ("the epilogue's count store (str w8, [x19, #2456])", UPDATE, 0x2a4, True),
    ("the engine's vt+24 call after the update", PHASE0, 0xf0, False),
    ("the third module loop's call", PHASE0, 0x118, False),
)


def jumps():
    return [s for s in load(BUILD) if s.at == "jump" and s.function in (PHASE0, UPDATE) and s.name.startswith("sound.")
            and s.name not in MODULE_SITES]


def runs_held(fn, offset, sites):
    if fn == UPDATE and not runs_held(PHASE0, 0xc4, sites):
        return False
    return not any(s.function == fn and s.offset <= offset < s.to for s in sites)


def main():
    sites = jumps()
    for what, fn, offset, held in POINTS:
        got = runs_held(fn, offset, sites)
        check(got == held, "on a held frame %s %s (it should %s)" % (what, "runs" if got else "is skipped",
                                                                       "run" if held else "not"))
    for s in sites:
        check(s.to > s.offset, "%s jumps back" % s.name)
    phase0 = next(s for s in sites if s.name == "sound.systemUpdate")
    call = (0xc4 - phase0.signature_offset) // 4
    check(phase0.signature[call] == (0x97f3e827, 0xffffffff), "phase 0's call target must be checked exactly")
    update = next(s for s in sites if s.name == "sound.systemHeld")
    for offset, word in [(0x294, 0x11000508), (0x2a4, 0xb9099a68)]:
        check((offset, ((word, 0xffffffff),)) in update.guards, "the held jump must guard the epilogue at +%#x" % offset)
    print("ok: a held frame takes the sound system's queued commands; its flush, engine calls and count wait for a run")


if __name__ == "__main__":
    main()
