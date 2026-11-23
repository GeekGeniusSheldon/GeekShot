"""Changes to the lifted C for Ocarina of Time, applied by lift.py after it writes the code (and by hand: python -I nx2/oot_patches.py).

Each is a runtime switch where it can be, so the game's own path stays reachable.

(Features moved from text patches here to hook sites, host/game/sites.toml and nx2/hooks.py: Text speed and Text
size (text.letterStep, host/oot_text_step.c), Skip opening (opening.*), the save requests' trace (save.request), Camera
speed (camera.*Speed), native mouse look (camera.update), the menus' mouse (menu.focus, menu.update), the button prompts changed while the game runs (text.boxDraw,
text.boxLayout, font.glyphRender), the zstd decodes on the host's libzstd (zstd.stream, zstd.frames), the cloth's solves at most 60 a second (cloth.solve), a movie's frame count by the frames' time (movie.frameCount), the scene buffer's format for native HDR (render.sceneFormat), the Debug tab's Damage taken and heart protection (player.lifeHit,
player.lifeWrite), Link's update and the Debug tab's flight (player.update, player.pose, player.flightRotation), the Debug tab's free camera (camera.view), the Debug tab's Movement speed (player.speed*), a horse's jump blend above 60 fps (horse.jumpStep), the texture heap's compaction once in a while (texture.compactAsk), the physics solver's steps above 60 fps (physics.solverSteps*), the sound job at 60 Hz and the music manager's time and flags above 60 fps (sound.*,
music.*), Link's driven body's target above 60 fps (physics.driveTarget*), the cloth's time below 60 fps (cloth.time), the counters cut to whole frames (frame.whole*), the Controls row Disable camera centering (camera.followYaw, a jump site), a moving floor's carry above 60 fps
(physics.floorCarry*, allow sites), the Voice Language option kept after a restart (options.voiceWritten, a
replaced call), the OptimizeChangeBank thread's allocations tried again when their heap is full (heap.*, replaced
calls), a song's notes once a note above 60 fps (song.noteCue*), the ocarina's note wait told to the host (ocarina.wait*), a loop of one frame kept on one pose above 60 fps (anim.loop*, replace
sites), the saved steering rate above 60 fps (steer.rate*), the job barriers waiting for their work (barrier.*) and dynamic resolution (dynres.*, with the fixed path's scale reaching the 3D:
render.fixedScale*), with host/oot_sites.c's callbacks; the frame's real time at the
step divides (frame.stepDivide, frame.globalStepDivide, frame.stepProbe), inline data rules over host/nn_vi.c's values; and the neighbouring map the
OptimizeChangeBank thread preloads, kept while the game's choice only flickers (preload.choice, host/oot_ocb_hold.c);
Sprint's dash input (sprint.link, sprint.stance) and a jump's takeoff above 60 fps (jump.takeoffSpeed, jump.takeoffVelocity).)

What is left here: the gameplay HUD wrapper (patch_file: code around a menu screen's whole update, which calls the update
itself; no site form does that) and the output size (OUT_EDITS, apply_output_size): nine exact texts looked for in each
whole file, places the supported build's lift requires, which the site table has no form for yet
(docs/dev/reference/hooks.md, "Not yet").
"""
import collections
import glob
import os
import re
import sys
import whole_write   # (rewrites written beside and moved over)

LIFE_BUILD_ID = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"

# The one edit inside a function left here: the gameplay HUD's placement (#1855) wraps a menu screen's update, f_802f1380, so
# the shared map's projection is scoped to the whole update, every way out of it included. The site table has no form that
# runs code around a function's body (docs/dev/reference/hooks.md, "Not yet"). The menu.update entry site's hook is spliced
# into the body at the emit, before this pass, so it runs inside the scope.
MENU_TICK_HEAD = "void f_802f1380(Ctx *__restrict A64_NOESC c) {\n"   # (a menu screen's update; its mouse is the menu.update site)


def patch_gameplay_hud_screen(source):
    """Wrap f_802f1380's body so the shared map's projection is scoped to its update, including all exits."""
    start = source.find(MENU_TICK_HEAD)
    if start < 0:
        return None
    if "hos_gameplay_hud_screen(c," in source:
        return source
    end = source.find("\n}", start)
    if end < 0:
        return None
    end += 2
    # Keep the game's body beside its original entry for the generated-code splitter and guest local checks.
    body = source[start:end].replace(MENU_TICK_HEAD, "void gameplay_hud_update_game(Ctx *__restrict A64_NOESC c) {\n", 1)
    wrapper = (MENU_TICK_HEAD +
               "    void gameplay_hud_update_game(Ctx *__restrict A64_NOESC c);\n"
               "    hos_gameplay_hud_screen(c, gameplay_hud_update_game);\n}\n\n")
    return (source[:start] + wrapper + body + source[end:]).replace(
        '#include "a64.h"\n', '#include "a64.h"\nextern void hos_gameplay_hud_screen(Ctx *c, A64Fn update);\n', 1)


def patch_file(s, name, supported=False):
    """One lifted file's patches (apply(), and nx2/chunks.py edit_c, a process per file): (its text, the places counted in it, the
    lines to print). The counts add up over the files; report() decides from the sums. Every other per-function patch is a
    hook site now (docs/dev/reference/hooks.md): the gameplay HUD's placement, the supported build's, is the one left; the
    output size's edits are their own pass (apply_output_size)"""
    counts = collections.Counter()
    lines = []
    out = s
    hud = patch_gameplay_hud_screen(out) if supported else None
    if hud is not None:
        out = hud
        counts["gameplay HUD map hook"] += 1
        lines.append("oot_patches: the shared map's scoped gameplay HUD placement in " + name)
    return out, counts, lines


def report(paths, counts, supported=False):
    """The warnings from the files' counts (each file's patch_file counts, in the order of paths): the gameplay HUD's wrapper
    once in the supported build"""
    if supported:   # (the supported build's: f_802f1380 is its function)
        n = sum(c["gameplay HUD map hook"] for c in counts)
        if n != 1:
            print("oot_patches: WARNING: the gameplay HUD map hook was found %d times" % n)


def apply(gen, *, supported=False, required=False):
    """required: the lift of the supported build (LIFE_BUILD_ID), whole: a missing output-size edit stops it (apply_output_size).
    The other patches only warn when their place is not found once. (nx2/chunks.py edit_c makes the same edits, a process per
    file)"""
    paths = sorted(glob.glob(os.path.join(glob.escape(gen), "code_*.c")))
    counts = []
    for path in paths:
        with open(path, encoding="utf-8", newline="") as f:
            s = f.read()
        out, c, lines = patch_file(s, os.path.basename(path), supported)
        counts.append(c)
        if lines:
            print("\n".join(lines))
        if out != s:
            whole_write.write_whole(path, out, newline="")
    report(paths, counts, supported)
    apply_output_size(gen, required=required)


# Output size (host/nn_applet.c hos_output_size: the Insert menu's Output resolution, 2560 x 1440 as shipped):
# - nnMain (f_81222ce0) puts the display size in the framework's create arg (+20/+24, the framework's +156/+160); the window
#   textures are made at it.
# - f_810a7b70 sets up the display-size object (B = [[0x84ca29c0]+216]) from a config (x1): its docked size list (+8, first
#   2560 x 1440) is the frame's base (B+244; the frame is the base times the graphics scale's factor, f_806702e0, capped by the
#   scale's display class: docked 3840 x 2160 at scale 0). Its first entry asks the host when it differs.
OUT_DECL = "uint32_t hos_output_size(int height);\nuint64_t hos_rt_pool_size(uint64_t game);\nint hos_defer_native_output_rebuild(Ctx *c);\n"
# The hook site wide.outSize's line after the movk of the picture's height, as nx2/hooks.py line() emits it (the emit puts it
# on a line of its own after the instruction's C): the output size's edit of that size is found with it and keeps it after
# its own (tests/test_wide_sites.py checks the two are the same)
WIDE_OUT_HOOK = ("    { extern volatile uint8_t hos_site_on_wide_outSize; extern int (*volatile hos_site_fn_wide_outSize)(Ctx *A64_NOESC); "
                 "if (hos_site_on_wide_outSize) hos_site_fn_wide_outSize(c); }   /* (nx2/hooks.py: site wide.outSize) */")
OUT_EDITS = [
    ("void f_80547fc0(Ctx *__restrict A64_NOESC c) {\n",
     "void f_80547fc0(Ctx *__restrict A64_NOESC c) {\n"
     "    if (hos_defer_native_output_rebuild(c)) return;\n"),
    # (the picture's 2560 x 1440 at 0x81222ee4, not f_83213890's copy at +0xb68; the hook site wide.outSize's widescreen
    # size, after it, stays over it: host/hos_main.c makes that one at this height)
    ("    c->x[8] = 0xa00ULL;\n    c->x[8] = (c->x[8] & ~(0xFFFFULL<<32)) | (0x5a0ULL<<32);\n"
     + WIDE_OUT_HOOK + "\n"
     "    { uint64_t _b=c->x[21]; int64_t _o=20; recomp_store64(c,(_b+_o),c->x[8]); }",
     "    c->x[8] = hos_output_size(0) | ((uint64_t)hos_output_size(1) << 32);\n"
     + WIDE_OUT_HOOK + "\n"
     "    { uint64_t _b=c->x[21]; int64_t _o=20; recomp_store64(c,(_b+_o),c->x[8]); }"),
    ("    { uint64_t _a=c->x[0], _b=724ULL; uint64_t _r=_a+_b; c->x[21]=_r; }\n"
     "    { uint64_t _r = ((uint64_t)0 | ((c->x[1]) << 0)); c->x[20] = _r; }\n",
     "    { uint64_t _a=c->x[0], _b=724ULL; uint64_t _r=_a+_b; c->x[21]=_r; }\n"
     "    { uint64_t _r = ((uint64_t)0 | ((c->x[1]) << 0)); c->x[20] = _r; }\n"
     "    if ((hos_output_size(0) != 2560 || hos_output_size(1) != 1440) && recomp_load32(c, c->x[20] + 8) == 2560) { recomp_store32(c, c->x[20] + 8, hos_output_size(0)); recomp_store32(c, c->x[20] + 12, hos_output_size(1)); }\n"),
    # - f_80ea2f30: the 3D's largest size, ResolutionParam's BaseResolution (or 1920 x 1080 as constants), 3/4 of 2560 x 1440;
    #   above it the game takes a smaller upscale network (1/3: 1280 x 720 at 4K). Scaled with the output.
    ("c->x[30] = 0x80ea2ffcULL; f_831cca50(c);\n"
     "    { uint64_t _b=c->x[0]; int64_t _o=0; { uint64_t _p0,_p1; recomp_ldp32(c,(_b+_o),&_p0,&_p1); c->x[24]=_p0; c->x[25]=_p1; } }\n",
     "c->x[30] = 0x80ea2ffcULL; f_831cca50(c);\n"
     "    { uint64_t _b=c->x[0]; int64_t _o=0; { uint64_t _p0,_p1; recomp_ldp32(c,(_b+_o),&_p0,&_p1); c->x[24]=_p0; c->x[25]=_p1; } }\n"
     "    if (hos_output_size(0) != 2560 || hos_output_size(1) != 1440) { c->x[24] = (uint32_t)c->x[24] * hos_output_size(0) / 2560; c->x[25] = (uint32_t)c->x[25] * hos_output_size(1) / 1440; }\n"),
    ("    c->x[8] = 0x44f00000ULL;\n    c->x[8] &= 0xFFFFFFFFULL;\n    recomp_store32(c,c->x[19] + 3668,c->x[8]);\n"
     "    c->x[8] = 0x44870000ULL;\n    c->x[8] &= 0xFFFFFFFFULL;\n",
     "    c->x[8] = hos_output_size(0) * 3 / 4;\n    { float _f = (float)c->x[8]; uint32_t _u; memcpy(&_u, &_f, 4); c->x[8] = _u; }\n"
     "    recomp_store32(c,c->x[19] + 3668,c->x[8]);\n"
     "    c->x[8] = hos_output_size(1) * 3 / 4;\n    { float _f = (float)c->x[8]; uint32_t _u; memcpy(&_u, &_f, 4); c->x[8] = _u; }\n"),
    # - The render targets' GPU pool: 0x13100000 bytes (the graphics config's +1464, read in f_836ce9d0, which takes its storage from
    #   the "Graphics" heap and makes a physical pool and a virtual one over it: f_80c4a1c0 -> f_80c49070 -> f_80c49380 -> f_811c9ba0).
    #   Sized for 2560 x 1440: a 3840x2160 3D at the 4K output ran out of it and the next target came back null (crash in f_8005ed00,
    #   the pool's allocator, its +0x28 0x13100000). Scaled with the output's pixels (host/nn_applet.c
    #   hos_rt_pool_size: 687 MB at 3840 x 2160), at the config, so the storage and the pool agree.
    ("L_836cea54:;\n",
     "L_836cea54:;\n"
     "    if (recomp_load64(c, c->x[19] + 1464) == 0x13100000ULL) recomp_store64(c, c->x[19] + 1464, hos_rt_pool_size(0x13100000ULL));\n"),
    # - The "Graphics" heap holds it, made by f_83b7b340 with the other module heaps (twice: 0x34900000 bytes in f_83b7a2c0's first
    #   pass, then the heap kept, 0x348ffe20; it had under 16 MB to spare): grown by as much as the pool.
    ("c->x[30] = 0x83b7b440ULL; f_809df710(c);\n",
     "if (c->x[0] == 0x34900000ULL || c->x[0] == 0x348ffe20ULL) c->x[0] += hos_rt_pool_size(0x13100000ULL) - 0x13100000ULL;\n"
     "c->x[30] = 0x83b7b440ULL; f_809df710(c);\n"),
    # - f_83b7b340 then takes each module heap's use (its vtable +120) off the module's budget (the configured size, a table of slots)
    #   and aborts below zero (f_8351c280): the Graphics heap's use counts as the shipped one.
    ("{ uint64_t _t = c->x[8]; c->x[30] = 0x83b7b4e0ULL; A64_ICALL(c, _t); }\n",
     "{ uint64_t _t = c->x[8]; c->x[30] = 0x83b7b4e0ULL; A64_ICALL(c, _t); }\n"
     "{ const uint64_t _b = recomp_load64(c, c->x[21] + (c->x[22] << 3)), _g = hos_rt_pool_size(0x13100000ULL) - 0x13100000ULL; "
     "if ((_b == 0x34900000ULL || _b == 0x348ffe20ULL) && c->x[0] > _g) c->x[0] -= _g; }\n"),
    # - f_80b72340 (from the graphics init f_836cf4b0) makes a heap of what the Graphics heap can still give, which took the growth as
    #   well (0x1b6cb48 bytes as shipped, 0x1996cb48 grown) and left too little for the pool: it keeps its shipped size.
    ("c->x[30] = 0x80b723acULL; f_809df700(c);\n",
     "if (c->x[0] > hos_rt_pool_size(0x13100000ULL) - 0x13100000ULL) c->x[0] -= hos_rt_pool_size(0x13100000ULL) - 0x13100000ULL;\n"
     "c->x[30] = 0x80b723acULL; f_809df700(c);\n"),
]


def output_size_file(s, name):
    """One lifted file's output-size edits: (its text, each place's count in it, the lines to print). apply_output_size(), and
    nx2/chunks.py edit_c, a process per file"""
    found = [0] * len(OUT_EDITS)
    hit = False
    for i, (old, new) in enumerate(OUT_EDITS):
        # (every place: each made one, and each old text outside a made one; a new text can hold its old one. A file with
        # both is counted for both, and its old ones are left: a second made place or a stray raw one is not once)
        made = s.count(new)
        raw = (s.replace(new, "\0") if made else s).count(old)
        found[i] += made + raw
        if raw and not made:
            s = s.replace(old, new)
            hit = True
    if hit:
        if OUT_DECL not in s:
            s = s.replace('#include "a64.h"\n', '#include "a64.h"\n' + OUT_DECL, 1)
        return s, found, ["oot_patches: output size in " + name]
    return s, found, []


def touches(text):
    """(nx2/guest_locals.py) Whether the edits here would change this text: one lifted function, written with its registers and
    flags in the context, which is the text the patches find their places in and the context the host code they call
    reads. Such a function is left that way by the lift; the rest get locals. Asked of every function as it is
    written (about 40 microseconds each: a second of a lift), so no list of patched functions is kept by hand"""
    text = '#include "a64.h"' + "\n" + text   # (as a file of its own: some edits want the line their declaration goes under)
    return patch_file(text, "", True)[0] != text or output_size_file(text, "")[0] != text


# (a function by its own head, a label, a hex address; not a function merely called: "f_<address>(c)" names the callee,
# and the call's place is its return address, which is named too)
_ADDRESS = re.compile(r"(?:void f_|L_|0x)(8[0-9a-fA-F]{7})(?![0-9a-fA-F])")


def mentioned_addresses():
    """(nx2/guest_locals.py) Every guest code address this file names: a function's head (void f_8...), a label (L_8...), a hex
    address (a call's return address 0x8...ULL, the tables of sites, an entry given as a number). An edit here pins its place by such an address, so a function that
    holds one is a function an edit may change, whatever else that edit wants to see before it acts (the line its
    declaration goes under, its other functions): the lift leaves each such function as the edits expect it. An address
    named for another reason costs one function its locals"""
    with open(os.path.abspath(__file__[:-1] if __file__.endswith(".pyc") else __file__), encoding="utf-8") as f:
        return {int(a, 16) for a in _ADDRESS.findall(f.read())}


def check_output_size(found, required=False):
    """found: each place's count over all the files"""
    if found != [1] * len(OUT_EDITS):
        if required:
            raise SystemExit("oot_patches: the output size places were found %s times, not once each (OUT_EDITS %s): the "
                             "lifted C no longer has the text they match" % (found, [i for i, n in enumerate(found) if n != 1]))
        print("oot_patches: WARNING: the output size places were found %s times" % found)


def apply_output_size(gen, required=False):
    """required (the supported build's whole lift): each edit must be made, or found made, exactly once, else SystemExit: without
    one the Insert menu's Output resolution is ignored, or a 4K output runs out of the render targets' pool. Elsewhere (another
    build, part of a lift, by hand) a warning"""
    found = [0] * len(OUT_EDITS)
    for path in sorted(glob.glob(os.path.join(glob.escape(gen), "code_*.c"))):
        with open(path, encoding="utf-8", newline="") as f:
            s = f.read()
        out, here, lines = output_size_file(s, os.path.basename(path))
        found = [a + b for a, b in zip(found, here)]
        if out != s:
            whole_write.write_whole(path, out, newline="")
            print("\n".join(lines))
    check_output_size(found, required)


if __name__ == "__main__":
    apply(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "work", "sa", "gen"))
