"""The follow camera's centering above 60 fps (issue 3618): the hook site camera.followSpeed as the lift lowers it, game-free.

In its state 3 the player camera's update (f_80644c80) takes the square root of how far Link moved since its last update
(fsqrt s0, s0) and divides it by its parameter (fdiv s0, s0, s4, the parameter loaded from +0x1c0 just before); that
speed's eases are scaled by the frame's step, the distance is not, so above 60 fps the camera turned behind Link slower.
The site is after the square root: its engine callback (game/crates/game-core/src/fixes/high_fps.rs, on_camera_follow_speed)
gives the divide a 60 fps frame's move, s0 over the frame's step, on a timed step under 1, and leaves s0 on any other.
That rule, and the callback with the time object it reads, are game-core's, tested in Rust (cargo test -p game-core
the_follow_speed_callback). This checks the other half, the hook between the two instructions:

- the table: camera.followSpeed is after f_80644c80+0x278c, found within camera.update, its arguments s0 (the
  distance), s4 (the parameter) and s10 (the camera's step), a data site on the worker thread; its guard holds the
  parameter's load, the fsqrt s0, s0 at the site and the fdiv s0, s0, s4 after it, each word exact, and the decoder
  reads those two as the square root and the divide; its row names its engine callback, which game-core installs;
- the hook as the lift lowers it (tests/sitehooks.py, longshot-builder dev site-hooks) in a synthetic function
  containing a square root, a divide and a return, with the site attached to the square root. A C stand-in applies
  game-core's rule to a step and a timed flag the fixture sets:
  the callback sees s0 as the square root left it and s4 and s10 as loaded; on a short timed step (0.5) the divide
  consumes the corrected s0 (twice the root); on a whole step (1), a longer one (2) and an untimed short one it consumes
  the root itself; with the site's flag off the callback is not called and the divide takes the root; q0 past s0, s4,
  s10 and the other registers are as they were. If the lifter puts the hook before the square root, both the callback's
  input and the short-step divide result fail their checks.
The values are chosen for the test, not measured in the game; no game files or lifted function body are used.

python -I -B tests/test_camera_follow_speed.py [--cc clang] [--cargo cargo]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{clang}", "--cargo", "{cargo}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
import sitehooks  # noqa: E402
from compiler_command import parse_compiler  # noqa: E402
from sitecheck import check, engine_fn, site, slot  # noqa: E402

LDR_S4, FSQRT, FDIV = 0xbd41c264, 0x1e21c000, 0x1e241800   # (ldr s4, [x19, #0x1c0]; fsqrt s0, s0; fdiv s0, s0, s4)

FIXTURE = r'''#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
/* (the lifted code's context, builder/rt/a64.h: the vector registers at 272) */
typedef struct {
    uint64_t x[32], pc;
    uint8_t n, z, c, v;
    int halted;
    uint64_t vreg[32][2];
    uint64_t tpidr_el0, tpidrro_el0, fpcr, fpsr, excl_addr, excl_lo, excl_hi;
    uint32_t excl_size;
    int excl_valid;
    void *thread;
    uint32_t poll, piece;
} Ctx;
_Static_assert(offsetof(Ctx, vreg) == 272 && sizeof(Ctx) == 864, "the lifted code's context layout");
static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

/* (a stand-in for game-core's on_camera_follow_speed: its rule, the frame's step and whether the frame is timed the
   fixture's own; game-core reads them from the time object) */
static float frame_step = 1.0f;
static int is_timed, calls;
static uint64_t seen_s0, seen_s4, seen_s10;
int hos_site_camera_follow_speed(Ctx *c) {
    calls++;
    seen_s0 = c->vreg[0][0], seen_s4 = c->vreg[4][0], seen_s10 = c->vreg[10][0];
    const float d = bf((uint32_t)c->vreg[0][0]);
    if (!is_timed || !(frame_step > 0.0f && frame_step < 1.0f) || !isfinite(d))
        return 0;
    c->vreg[0][0] = fb(d / frame_step);   /* (s0's low 32 bits; q0's upper half kept) */
    return 0;
}
@SLOT@
int follow(Ctx *c);
static int failures, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)
/* (one update: the divide's result, and the callback's view and the registers it must leave checked) */
static float update(const char *what, float moved_squared, float param, float cam_step, int want_call) {
    static Ctx c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < 32; i++) c.vreg[i][0] = 0x1111111100000000ULL * (uint64_t)(i % 15 + 1) + (uint64_t)i, c.vreg[i][1] = ~(uint64_t)i;
    for (int i = 0; i < 32; i++) c.x[i] = 0xa5a5000000000000ULL + (uint64_t)i;
    c.vreg[0][0] = fb(moved_squared), c.vreg[0][1] = 0x5a5a5a5a5a5a5a5aULL;
    c.vreg[4][0] = fb(param), c.vreg[4][1] = 0;
    c.vreg[10][0] = fb(cam_step), c.vreg[10][1] = 0;
    Ctx before = c;
    const int was = calls;
    seen_s0 = seen_s4 = seen_s10 = 0;
    follow(&c);
    const float out = bf((uint32_t)c.vreg[0][0]);
    CHECK(calls - was == want_call, "%s: the callback ran %d times, not %d", what, calls - was, want_call);
    if (want_call) {
        CHECK(seen_s0 == fb(sqrtf(moved_squared)), "%s: the callback saw s0 %#llx, not the square root's", what,
              (unsigned long long)seen_s0);
        CHECK(seen_s4 == fb(param) && seen_s10 == fb(cam_step), "%s: the callback saw s4 %#llx and s10 %#llx, not the "
              "parameter and the step", what, (unsigned long long)seen_s4, (unsigned long long)seen_s10);
    }
    CHECK(c.vreg[0][1] == 0, "%s: q0's upper half is not as the divide left it", what);
    CHECK(c.vreg[4][0] == fb(param) && c.vreg[4][1] == 0 && c.vreg[10][0] == fb(cam_step) && c.vreg[10][1] == 0,
          "%s: s4 or s10 changed", what);
    for (int i = 1; i < 32; i++)
        if (i != 4 && i != 10)
            CHECK(!memcmp(c.vreg[i], before.vreg[i], 16), "%s: q%d changed", what, i);
    CHECK(!memcmp(c.x, before.x, sizeof c.x), "%s: an integer register changed", what);
    return out;
}
int main(void) {
    const float d2 = 0.0025f, param = 0.5f, root = sqrtf(d2);
    const float game = root / param, short_step = (root / 0.5f) / param;
    float got;
    is_timed = 1, frame_step = 0.5f;
    got = update("a short timed step", d2, param, 0.5f, 1);
    CHECK(fb(got) == fb(short_step), "short step: a short timed step's divide took %.9g, not the corrected %.9g "
          "(the root %.9g over 0.5)", got, short_step, root);
    frame_step = 1.0f;
    got = update("a whole step", d2, param, 1.0f, 1);
    CHECK(fb(got) == fb(game), "a whole step: the divide took %.9g, not the game's %.9g", got, game);
    frame_step = 2.0f;
    got = update("a longer step", d2, param, 2.0f, 1);
    CHECK(fb(got) == fb(game), "a longer step: the divide took %.9g, not the game's %.9g", got, game);
    is_timed = 0, frame_step = 0.5f;
    got = update("an untimed short step", d2, param, 0.5f, 1);
    CHECK(fb(got) == fb(game), "an untimed step: the divide took %.9g, not the game's %.9g", got, game);
    is_timed = 1;
    hos_site_on_camera_followSpeed = 0;
    got = update("the site's flag off", d2, param, 0.5f, 0);
    CHECK(fb(got) == fb(game), "the flag off: the divide took %.9g, not the game's %.9g", got, game);
    hos_site_on_camera_followSpeed = 1;
    if (!failures) printf("PASS: camera.followSpeed's hook between the square root and the divide (%d checks)\n", checks);
    return failures != 0;
}
'''


def build_and_run(cc, x, directory):
    """Lift the synthetic function with the real site's placement and run it from C."""
    obj = sitehooks.build(directory, [f"{sitehooks.spec(x, 'follow')}+{FSQRT:08x},{FDIV:08x}"])
    source, binary = Path(directory) / "fixture.c", Path(directory) / "fixture.exe"
    source.write_text(FIXTURE.replace("@SLOT@", slot(x)), encoding="utf-8")
    made = subprocess.run([*parse_compiler(cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                           str(source), obj, "-o", str(binary)]
                          + ([] if os.name == "nt" else ["-lm"]),   # (Windows: no separate maths library)
                          capture_output=True, text=True)
    check(made.returncode == 0, "the fixture does not build:\n" + made.stderr)
    return subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)


def decoded(cargo, word):
    """the builder's decoder's reading of an instruction word"""
    out = subprocess.run([cargo or "cargo", "run", "-q", "-p", "longshot-builder", "--", "dev", "decode", "%08x" % word],
                         cwd=ROOT, capture_output=True, text=True)
    check(out.returncode == 0, "longshot-builder dev decode %08x: %s" % (word, out.stderr))
    return out.stdout


def check_table(cargo):
    x = site("camera.followSpeed", "f_80644c80", "after", 0x278c)
    check(x.args == ("s0:f32:distance", "s4:f32:param", "s10:f32:step"),
          "camera.followSpeed's arguments are %s, not s0 (the distance), s4 (the parameter) and s10 (the step)" % (x.args,))
    check(x.inside == "camera.update", "camera.followSpeed is not found within camera.update (%s)" % x.inside)
    check((x.shape, x.thread) == ("data", "worker"), "camera.followSpeed is not a data site on the worker thread")
    # (the guard: the parameter's load just before the site's instruction, the square root at it, the divide after it)
    words = {}
    for at, sig in x.guards:
        for i, (w, m) in enumerate(sig):
            words[at + 4 * i] = (w, m)
    for at, want, what in ((x.offset - 4, LDR_S4, "ldr s4, [x19, #0x1c0]"), (x.offset, FSQRT, "fsqrt s0, s0"),
                           (x.offset + 4, FDIV, "fdiv s0, s0, s4")):
        check(words.get(at) == (want, 0xffffffff), "camera.followSpeed's guard does not hold %s (%08x) exactly at +%#x"
              % (what, want, at))
    for word, mnemonic, operands in ((FSQRT, "fsqrt", ("s0", "s0")), (FDIV, "fdiv", ("s0", "s0", "s4"))):
        text = decoded(cargo, word).lower()
        check(re.search(r"\b%s\b" % mnemonic, text) and all(re.search(r"\b%s\b" % r, text) for r in operands),
              "the decoder does not read %08x as %s %s: %s" % (word, mnemonic, ", ".join(operands), text.strip()))
    check(engine_fn(x) == "hos_site_camera_follow_speed", "camera.followSpeed's row names %s" % engine_fn(x))
    rust = (ROOT / "game" / "crates" / "game-core" / "src" / "fixes" / "high_fps.rs").read_text(encoding="utf-8")
    check('("camera.followSpeed", on_camera_follow_speed)' in rust, "game-core does not install on_camera_follow_speed "
          "on camera.followSpeed")
    print("PASS: camera.followSpeed is after f_80644c80+%#x (fsqrt s0, s0), before fdiv s0, s0, s4, within camera.update"
          % x.offset)
    return x


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", default=sitehooks.clang_program() or "clang")
    parser.add_argument("--cargo")
    args = parser.parse_args()
    sitehooks.use(args.cc, args.cargo)
    x = check_table(args.cargo)
    with tempfile.TemporaryDirectory(prefix="camera-follow-speed-") as directory:
        ran = build_and_run(args.cc, x, directory)
        print(ran.stdout, end="")
        check(ran.returncode == 0, "camera.followSpeed's hook between the square root and the divide\n" + ran.stderr)


if __name__ == "__main__":
    main()
