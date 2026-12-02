"""One-frame sound events above 60 fps, on the frames the sound job's gate holds (game/oot_high_fps.h, the hook sites sound.*:
game/sites/sites.toml, game/oot_sites.c; issue #2721).

Above a 60 fps cap the sound manager's job (f_80435300) runs at 60 Hz: its gate (hos_oot_sound_gate) runs it once a whole step has
built up. On the frames it held, the job returned at once, and a sound event the game queues for one frame was lost: at 144 fps the
Lens of Truth's on and off sounds (xlink's "GlassTruth_On" and "GlassTruth_Off", queued on the game thread) were often missing, and
an in-game run that let phase 0 run on held frames but skipped its two module loops still lost them. So on a held frame phase 0 runs
too, with a step of 0 handed to the engine, while the two modules that count notes and music time (the music manager and the song
playbacks' note module, in f_80435860's two loops) are skipped there and stay at 60 Hz; phases 1 and 2 stay held.

An authored job in the lift's form (no lifted body: the phase test, phase 0's step load into s0, f_80435860's two loops over the
modules calling vt+0x28, then vt+0x30, and the sound system's update), with the sites' hooks as the lift lowers them
(tests/sitehooks.py): sound.job at the entry, sound.jobStep after the step's load, and, where the table has them,
sound.moduleUpdate and sound.moduleUpdateLate before each loop's call, jumping past it (without them every module runs whenever
phase 0 does, as the game has it). It is compiled with game/oot_high_fps.c whole (guest memory, its lock and the switches as
stand-ins). The modules are three: the music manager and the note module (their vtables, the build's), and a stand-in for the rest,
which takes the frame's one-frame event. Each frame the game thread queues one event, then the job's three phases run. At 120, 144,
165 and 240 fps, uncapped with each frame's time varying, at 60 fps and about 60 under a cap above 60, on frames slower than 60 fps
and at a cap of 60:
- every event is taken (none lost), and phase 0 reaches the sound system on every frame;
- the engine is handed 0 on a frame the gate held and the step of a run otherwise, its clock the real one (within 1%);
- the music manager's and the note module's calls (both loops) happen only on the job's real runs, phase 1's: at 60 Hz when
  every step is under 1 (within one run of the frames' steps added up), on every frame when none is; their clocks and the
  song's note flag count real runs;
- phases 1 and 2 run only on the real runs.
Main fails the first at every partial step: the held frames' events are lost.

python -I -B tests/test_sound_held_frames.py [--cc clang] [--cargo cargo]
--cc is a clang, not $CC: the fixture links the hooks' object, which has native TLS that mingw's gcc does not link with
(tests/sitehooks.py). By default $CLANG (as tests/run_all.py's {clang}), else the checkout's tools/llvm clang, else PATH's.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{clang}", "--cargo", "{cargo}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import BUILD, load, site, callback, slot  # noqa: E402
import sitehooks  # noqa: E402

# (the job in the lift's form: phase 0's load of the step into s0 from the time object, then the engine's part; the other phases)
JOB_HEAD = "void f_80435300(Ctx *__restrict A64_NOESC c) {\n"
STEP_LOAD = "    { { uint64_t _v=recomp_load32(c,(c->x[10]+16ULL)); a64_vset64(c->vreg[0],_v); } }\n"
JOB = (JOB_HEAD
       + "if ((uint32_t)c->x[2] != 0) { goto L_1; }\n"
       + "    c->x[10]=recomp_load64(c,0x84c9e890ULL);\n"
       + "    c->x[10]=recomp_load64(c,c->x[10] + 0);\n"
       + STEP_LOAD
       + "    c->x[30] = 0x80435340ULL; f_80435860(c);\n"
       + "    return;\n"
       + "L_1:;\n"
       + "    other_phase((uint32_t)c->x[2]);\n"
       + "}\n")
# (phase 0's second half: the modules' two loops, each loading the module into x0 and calling through its vtable, then the sound
# system's update. @EARLY@ and @LATE@: the module sites' hooks before the calls; each jumps to the label after its call)
LOOPS = """void f_80435860(Ctx *__restrict A64_NOESC c) {
    for (int i = 0; i < MODULES; i++) {
        c->x[0] = module_at[i];
@EARLY@
        c->x[30] = 0x804358a8ULL; module_call(c, 0x28);
L_804358a8:;
    }
    for (int i = 0; i < MODULES; i++) {
        c->x[0] = module_at[i];
@LATE@
        c->x[30] = 0x804358d8ULL; module_call(c, 0x30);
L_804358d8:;
    }
    c->x[30] = 0x804358f0ULL; f_8012f9c0(c);
}
"""

# (stand-ins for the host file's and the lift's world: guest memory as one array with the time object's slot, a lock that is
# none, the switches on, no log)
RUNTIME = r'''#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "oot_high_fps.h"
typedef struct { uint64_t x[32]; uint64_t vreg[32][2]; } Ctx;
#define A64_NOESC
static uint8_t mem[0x3000];
static uint8_t *guest(uint64_t a) {
    if (a == 0x84c9e890ULL) return mem + 0x100;   /* (the time object's slot) */
    return a < sizeof mem ? mem + a : mem;
}
#define GP(a) ((void *)guest(a))
#define G64(a) (*(uint64_t *)GP(a))
#define HOS_HEAP_BASE 0x1000000000ULL   /* (host/hos.h's, for hos_oot_note_link: no address here is one) */
static void *hos_guest_range(uint64_t a, uint64_t n) { (void)n; return a < sizeof mem ? mem + a : NULL; }
static int env_value_off(const char *v) { (void)v; return 0; }
typedef int SRWLOCK;
#define SRWLOCK_INIT 0
static void AcquireSRWLockExclusive(SRWLOCK *l) { (void)l; }
static void ReleaseSRWLockExclusive(SRWLOCK *l) { (void)l; }
typedef long long LONG64;
static LONG64 InterlockedIncrement64(volatile LONG64 *p) { return ++*p; }
static void hos_log(const char *f, ...) { (void)f; }
static int env_on(const char *name) { (void)name; return 1; }
static void hos_guest_copy(uint64_t a, const void *src, uint64_t n) { memcpy(GP(a), src, (size_t)n); }
static int64_t hos_now_ns(void) { return 0; }
static uint64_t recomp_load64(Ctx *c, uint64_t a) { (void)c; return G64(a); }
static uint64_t recomp_load32(Ctx *c, uint64_t a) { uint32_t v; (void)c; memcpy(&v, guest(a), 4); return v; }
static void a64_vset64(uint64_t *v, uint64_t value) { v[0] = value; v[1] = 0; }
volatile uint32_t hos_frame_seconds_bits;
volatile uint64_t hos_step_probe;   /* (host/nn_vi.c's, which game/oot_high_fps.c's cloth solve reads: no time object here) */
#define MODULES 3
enum { MUSIC, NOTES, REST };
static const uint64_t module_at[MODULES] = {0x400, 0x440, 0x480};   /* (the modules' objects: each one's vtable first) */
static const uint64_t vtable[MODULES] = {
    0x84bf67c8ULL,   /* (the music manager's, game::Bgm: vt+0x28 its update f_83373400) */
    0x84bf6df0ULL,   /* (the song playbacks' note module's: vt+0x30 f_806aa3b0, which writes the note flag) */
    0x84bf7000ULL,   /* (made up: the other modules) */
};
static long long calls[MODULES][2], engine_runs, held_steps, phase_runs[3], queued, taken;
static double engine_steps;
static uint32_t step_seen;   /* (the step the sound system was handed on its last run) */
static int event;   /* (the frame's one-frame sound event, queued by the game thread, gone by the next frame) */
static void module_call(Ctx *c, int at) {
    for (int i = 0; i < MODULES; i++)
        if (c->x[0] == module_at[i]) {
            calls[i][at == 0x30]++;
            if (i == REST && at == 0x28 && event) taken++, event = 0;   /* (the event goes out to the sound system) */
        }
}
static void f_8012f9c0(Ctx *c) {   /* (the sound system's update, with the step phase 0 handed it in s0) */
    engine_runs++;
    engine_steps += oot_bits_float((uint32_t)c->vreg[0][0]);
    step_seen = (uint32_t)c->vreg[0][0];
}
static void other_phase(uint32_t phase) { phase_runs[phase < 3 ? phase : 2]++; }
void f_80435860(Ctx *__restrict A64_NOESC c);
'''

FRAMES = r'''
static Ctx ctx;
static int failures, checks;
static void phases(void) {
    for (uint32_t phase = 0; phase < 3; phase++) {
        ctx.x[2] = phase;
        f_80435300(&ctx);
    }
}
/* frames at a step (jitter: each frame's step varies around it by up to that much; with no frame time at a cap of 60) */
static void run(const char *what, float step, float jitter, int timed_now, int frames) {
    hos_frame_seconds_bits = 0;
    phases();   /* (the gate starts afresh) */
    memset(calls, 0, sizeof calls);
    memset(phase_runs, 0, sizeof phase_runs);
    engine_runs = held_steps = queued = taken = 0;
    engine_steps = 0;
    double real = 0;
    long long held_frames = 0, held_engine = 0;
    uint32_t seed = 1;
    for (int f = 0; f < frames; f++) {
        seed = seed * 1664525u + 1013904223u;
        const float s = step + jitter * ((float)(seed >> 8) / 8388608.0f - 1.0f);
        hos_frame_seconds_bits = timed_now ? oot_float_bits(s / 60.0f) : 0;
        memcpy(mem + 0x2010, &s, 4);
        real += s;
        event = 1, queued++;
        const long long ran = phase_runs[1], engine = engine_runs;
        step_seen = 0xffffffffu;
        phases();
        event = 0;
        if (phase_runs[1] == ran) {   /* (the gate held this frame) */
            held_frames++;
            if (engine_runs != engine) held_engine++;
            if (engine_runs != engine && step_seen != 0) held_steps++;
        }
    }
    const long long runs = phase_runs[1];
    checks++;
    if (taken != queued) {
        printf("FAIL: %s: %lld of %lld one-frame sound events lost (the gate held the job on %lld of %d frames; phase 0 reached "
               "the sound system on %lld of them)\n", what, queued - taken, queued, held_frames, frames, held_engine);
        failures++;
    }
    checks++;
    if (engine_runs != frames) {
        printf("FAIL: %s: phase 0 reached the sound system on %lld of %d frames\n", what, engine_runs, frames);
        failures++;
    }
    checks++;
    if (held_steps) {
        printf("FAIL: %s: the engine was handed a step other than 0 on %lld frames the gate held\n", what, held_steps);
        failures++;
    }
    checks++;
    if (engine_steps < real * 0.99 || engine_steps > real * 1.01) {
        printf("FAIL: %s: the engine was handed %.1f steps over %.1f real ones\n", what, engine_steps, real);
        failures++;
    }
    /* (every step under 1: once a whole step; none under 1: every frame; both, around 60 fps: the engine's clock above) */
    const int partial = timed_now && step + jitter < 1.0f, whole = !timed_now || step - jitter >= 1.0f;
    checks += partial || whole;
    if (partial ? runs < (long long)real - 1 || runs > (long long)real + 1 : whole && runs != frames) {
        printf("FAIL: %s: the job ran %lld times over %d frames of %.1f steps\n", what, runs, frames, real);
        failures++;
    }
    for (int i = MUSIC; i <= NOTES; i++)
        for (int at = 0; at < 2; at++) {
            checks++;
            if (calls[i][at] != runs) {
                printf("FAIL: %s: the %s's %s update ran %lld times, the job's real runs %lld\n", what,
                       i == MUSIC ? "music manager" : "note module", at ? "second" : "first", calls[i][at], runs);
                failures++;
            }
        }
    checks++;
    if (phase_runs[2] != runs) {
        printf("FAIL: %s: phase 2 ran %lld times, the job's real runs %lld\n", what, phase_runs[2], runs);
        failures++;
    }
}
int main(void) {
    const uint64_t time_at = 0x1000, time_obj = 0x2000;
    memcpy(mem + 0x100, &time_at, 8);
    memcpy(mem + 0x1000, &time_obj, 8);
    for (int i = 0; i < MODULES; i++) memcpy(mem + module_at[i], &vtable[i], 8);
    run("120 fps", 0.5f, 0.0f, 1, 2400);
    run("144 fps", 60.0f / 144.0f, 0.0f, 1, 2880);
    run("165 fps", 60.0f / 165.0f, 0.0f, 1, 3300);
    run("240 fps", 0.25f, 0.0f, 1, 4800);
    run("uncapped, each frame's time varying (100 to 300 fps)", 0.4f, 0.2f, 1, 6000);
    run("60 fps under a cap above 60", 1.0f, 0.0f, 1, 1200);
    run("about 60 fps under a cap above 60 (steps 0.98 to 1.02)", 1.0f, 0.02f, 1, 1200);
    run("a frame slower than 60 fps", 1.25f, 0.0f, 1, 1200);
    run("a cap of 60", 1.0f, 0.0f, 0, 1200);
    if (!failures) printf("PASS: one-frame sound events reach the sound system on every frame, music and notes at 60 Hz (%d checks)\n", checks);
    return failures != 0;
}
'''


def host_file(source):
    """game/oot_high_fps.c without its includes but the logic's header, for RUNTIME's stand-ins"""
    keep = ('#include "oot_high_fps.h"',)
    return "\n".join(line for line in source.split("\n") if not line.startswith("#include") or line in keep)


def module_sites():
    """The module loops' two sites, or None where the table has neither (main before #2721: every module runs whenever
    phase 0 does). Each jumps past its call, to the instruction after it (the fixture's label)"""
    names = {x.name for x in load(BUILD)}
    if "sound.moduleUpdate" not in names and "sound.moduleUpdateLate" not in names:
        return None
    early, late = site("sound.moduleUpdate", "f_80435860", "jump", 0x44), site("sound.moduleUpdateLate", "f_80435860", "jump", 0x74)
    for x, to in ((early, 0x48), (late, 0x78)):
        if x.to != to:
            raise SystemExit("FAIL: %s jumps to f_80435860+%#x, not past its call (+%#x)" % (x.name, x.to, to))
    return early, late


def hooked():
    """JOB and LOOPS with the sites' hooks as the lift lowers them, the callbacks and their slots before"""
    gate, step = site("sound.job", "f_80435300", can_return=True), site("sound.jobStep", "f_80435300", "after", 0x34)
    job = sitehooks.splice_entry(JOB.replace(STEP_LOAD, STEP_LOAD + sitehooks.line(step) + "\n", 1), 0x80435300,
                                 sitehooks.line(gate))
    sites, cuts = [gate, step], [callback("int hos_site_sound_job("), callback("int hos_site_sound_job_step(")]
    modules = module_sites()
    loops = LOOPS.replace("@EARLY@\n", "").replace("@LATE@\n", "")
    if modules:
        early, late = modules
        loops = (LOOPS.replace("@EARLY@", sitehooks.line(early).replace(sitehooks.GOTO, "goto L_804358a8;"))
                 .replace("@LATE@", sitehooks.line(late).replace(sitehooks.GOTO, "goto L_804358d8;")))
        sites += [early, late]
        cuts.append(callback("int hos_site_sound_module("))
    return ("\n".join(cuts) + "\n" + "".join(slot(x) for x in sites) + job + loops)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cc", help="a clang (default: $CLANG, else the checkout's tools/llvm one, else PATH's)")
    parser.add_argument("--cargo")
    args = parser.parse_args()
    args.cc = sitehooks.clang_program(args.cc or os.environ.get("CLANG"))
    if not args.cc:
        raise SystemExit("FAIL: no clang: give --cc, set CLANG or run mise run setup (tools/llvm)")
    sitehooks.use(args.cc, args.cargo)
    host = host_file((ROOT / "game" / "oot_high_fps.c").read_text(encoding="utf-8"))
    code = hooked()
    with tempfile.TemporaryDirectory(prefix="sound-held-frames-") as directory:
        source, binary = Path(directory) / "fixture.c", Path(directory) / "fixture.exe"
        text = RUNTIME + host + "\n" + code + FRAMES
        source.write_text(text, encoding="utf-8")
        made = subprocess.run([args.cc, "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-label",
                               "-I", str(ROOT / "host"), "-I", str(ROOT / "game"), str(source),
                               *sitehooks.objects(directory, text), "-o", str(binary), "-lm"], capture_output=True, text=True)
        if made.returncode:
            raise SystemExit("FAIL: the fixture does not build:\n" + made.stderr)
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=60)
    print(result.stdout, end="")
    if result.returncode != 0:
        raise SystemExit("FAIL: one-frame sound events above 60 fps (#2721)")


if __name__ == "__main__":
    main()
