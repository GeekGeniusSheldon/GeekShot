"""`dev.py fake-headset`: the fake OpenXR runtime (scripts/fake_headset/fake_openxr.cpp), so the headset's code runs and is
tested with no headset and no OpenXR runtime installed (docs/dev/reference/fake-headset.md). Linux only.

    dev.py fake-headset build [--force]     compile it into the development folder's fake-headset/ (a light job of the
                                            queue), with its runtime manifest and its loader link; only when it changed
    dev.py fake-headset env                 the environment a game run needs to use it, as shell lines
    dev.py smoke --headset                  a smoke run with it: the session, its frames, the controllers' presses as
                                            the game's pad, a dump of each eye (scripts/devtools/smoke.py)

A game finds it either way an app finds a runtime: XR_RUNTIME_JSON names its manifest, for an OpenXR loader; and
LD_LIBRARY_PATH lists a folder where it is libopenxr_loader.so.1 itself, for a game that opens the loader by that name
from the system (main's vk_headset.cpp). Its switches (FAKE_XR_*) are the game run's environment.
"""
import argparse
import contextlib
import hashlib
import importlib.util
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

from . import common, jobqueue

WHO = "dev.py fake-headset"
SOURCE = os.path.join(common.ROOT, "scripts", "fake_headset", "fake_openxr.cpp")
LIBRARY = "libfake_openxr.so"
MANIFEST = "fake_openxr.json"
LOADER = os.path.join("loader", "libopenxr_loader.so.1")
HEADSET_ON = "system/graphics:headset=1"


def say(text, err=False):
    common.say(WHO, text, err)


def folder():
    """Where its builds go: the development folder's fake-headset/, one folder in it per build (stamp_of's), so the
    checkouts of a PC each run their own source's"""
    return os.path.abspath(common.dev_path("fake-headset"))   # (absolute: a game run resolves it from its own folder)


def vulkan_headers():
    """The Vulkan headers' include folder: tests/test.py's (LONGSHOT_VULKAN_HEADERS, tools.lock's, _deps'), else the
    system's; "" for none"""
    try:   # (tests/test.py: the headers it finds, as scripts/replay_bench.py takes them)
        spec = importlib.util.spec_from_file_location("ls_suite", os.path.join(common.ROOT, "tests", "test.py"))
        suite = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(suite)
        found = suite.tools()["LS_VULKAN_HEADERS"]
    except (OSError, ImportError, KeyError, AttributeError):   # (a checkout without it: the system's headers alone)
        found = ""
    if found:
        return found
    return "/usr/include" if os.path.isfile("/usr/include/vulkan/vulkan.h") else ""


def compiler(cxx=None):
    """The C++ compiler's command (CXX may hold arguments)"""
    return shlex.split(cxx or os.environ.get("CXX") or "") or [shutil.which("clang++") or shutil.which("g++") or "c++"]


def compile_line(out, cxx=None, headers=None):
    """The compiler's command line for the library at out"""
    headers = vulkan_headers() if headers is None else headers
    line = compiler(cxx) + ["-std=c++20", "-O2", "-fPIC", "-shared", "-fvisibility=hidden", "-Wall", "-Wextra",
                            "-Wno-missing-field-initializers", "-I", os.path.join(common.ROOT, "third_party", "openxr", "include")]
    if headers and headers != "/usr/include":
        line += ["-isystem", headers]
    return line + ["-o", out, SOURCE, "-ldl", "-lpthread"]


def stamp_of(cxx=None, headers=None):
    """What a build is of, as a name: the source's bytes, the OpenXR and Vulkan headers it reads, the compiler's version
    and its command line (but where it writes); a change of any builds again"""
    headers = vulkan_headers() if headers is None else headers
    h = hashlib.sha256()
    for path in (SOURCE, os.path.join(common.ROOT, "third_party", "openxr", "include", "openxr", "openxr.h"),
                 os.path.join(common.ROOT, "third_party", "openxr", "include", "openxr", "openxr_platform.h"),
                 os.path.join(headers or "/usr/include", "vulkan", "vulkan_core.h")):
        try:
            with open(path, "rb") as f:
                h.update(f.read())
        except OSError:
            h.update(b"(none)")
    line = compile_line("OUT", cxx, headers)
    try:
        version = subprocess.run(compiler(cxx) + ["--version"], capture_output=True, text=True, timeout=60).stdout
    except (OSError, subprocess.SubprocessError):
        version = ""
    h.update("\0".join(line + [version]).encode())
    return h.hexdigest()[:16]


def manifest(library):
    """The runtime's manifest (the OpenXR loader's runtime manifest, file format 1.0.0), its library beside it"""
    return {"file_format_version": "1.0.0",
            "runtime": {"name": "Longshot fake headset", "library_path": "./" + os.path.basename(library)}}


def env_of(d, current=None):
    """{name: value} a game run needs to use the runtime built in d: XR_RUNTIME_JSON and LD_LIBRARY_PATH (its loader link's
    folder first, then the environment's, without it again); the Headset row is a setting, HEADSET_ON"""
    current = os.environ if current is None else current
    lib = os.path.dirname(os.path.join(d, LOADER))
    rest = [p for p in current.get("LD_LIBRARY_PATH", "").split(":") if p and p != lib]
    return {"XR_RUNTIME_JSON": os.path.join(d, MANIFEST), "LD_LIBRARY_PATH": ":".join([lib] + rest)}


def built(d):
    """Whether d holds a whole build: the library, its manifest and its loader link"""
    return all(os.path.isfile(os.path.join(d, x)) for x in (LIBRARY, MANIFEST, LOADER))


def touch(link):
    """A build marked used now (its link's own time: prune keeps it, whatever the disk does with access times)"""
    try:
        os.utime(link, follow_symlinks=False)
    except OSError:
        pass


@contextlib.contextmanager
def published():
    """The lock publishing and pruning take, folder()/.lock: a link is made, switched, found and marked used, or judged
    and removed, by one run at a time, so prune never removes a link another run has just switched or is about to launch
    from, nor the build it names"""
    lock = common.Lock(os.path.join(folder(), ".lock"), waiting="%s: waiting for another run's build or prune" % WHO)
    try:
        lock.__enter__()
    except OSError as e:   # (a folder that cannot be written or locked: said plainly)
        common.die(WHO, "%s cannot be locked (%s): the development folder must be writable and lockable" % (folder(), e))
    try:
        yield
    finally:
        lock.__exit__(None, None, None)


def prune(keep, days=14, now=None):
    """prune_held, under the lock"""
    with published():
        prune_held(keep, days, now)


def prune_held(keep, days=14, now=None):
    """Out of folder() (the lock held): each build's link no build() has found or made for days, with its build; a build no link names, a
    day after it was made (one a --force replaced, which a run then may still have had open); keep stays"""
    now = time.time() if now is None else now
    root, builds = folder(), os.path.join(folder(), "builds")
    try:
        names = os.listdir(root)
    except OSError:
        return
    named = set()
    for name in names:
        path = os.path.join(root, name)
        if not os.path.islink(path):
            continue
        target = os.path.realpath(path)
        try:
            old = now - os.lstat(path).st_mtime > (86400 if ".new-" in name else days * 86400)
        except OSError:
            continue
        if old and path != keep:
            try:
                os.remove(path)
            except FileNotFoundError:   # (another build pruning it too)
                pass
            continue
        named.add(target)
    for name in names:   # (the layout before builds/: a build's own folder in folder(), and its leftovers)
        path = os.path.join(root, name)
        if os.path.islink(path) or not os.path.isdir(path) or name == "builds":
            continue
        try:
            if now - os.stat(path).st_mtime > 86400:
                shutil.rmtree(path, ignore_errors=True)
        except OSError:
            continue
    for name in os.listdir(builds) if os.path.isdir(builds) else []:
        path = os.path.join(builds, name)
        try:
            if os.path.realpath(path) not in named and now - os.stat(path).st_mtime > 86400:
                shutil.rmtree(path, ignore_errors=True)
        except OSError:
            continue


def build(force=False):
    """The runtime built for this checkout's source unless it is there already: folder()/<stamp_of>, a link to its build in
    folder()/builds/. A build is made whole in a folder of its own and never changed; the link is made or switched to it in
    one rename, so a game starting meanwhile finds the build before or the build after, whole, never none; a build another
    run published first is kept. Finding, publishing and pruning take one lock (published): the compile does not"""
    if common.WINDOWS or sys.platform == "darwin":
        common.die(WHO, "the fake headset is Linux's for now (docs/dev/reference/fake-headset.md#windows)")
    if not vulkan_headers():
        common.die(WHO, "no Vulkan headers: `mise run tools` (tools.lock's), or the system's vulkan/vulkan.h")
    root = folder()
    link = os.path.join(root, stamp_of())
    with published():
        if not force and built(link):
            touch(link)   # (used now: no prune takes it for 14 days, so the run that asked can launch from it)
            return link
        os.makedirs(os.path.join(root, "builds"), exist_ok=True)
        prune_held(keep=link)
    real = tempfile.mkdtemp(prefix=os.path.basename(link) + "-", dir=os.path.join(root, "builds"))
    try:
        out = os.path.join(real, LIBRARY)
        say("compiling %s" % os.path.relpath(SOURCE, common.ROOT), err=True)
        rc = jobqueue.run("fake-headset", "light", compile_line(out), environ=dict(os.environ), cwd=common.ROOT)
        if rc:
            common.die(WHO, "the compile failed (exit status %d)" % rc)
        with open(os.path.join(real, MANIFEST), "w", encoding="utf-8") as f:
            json.dump(manifest(out), f, indent=1)
        os.makedirs(os.path.join(real, "loader"))
        os.symlink(os.path.join("..", LIBRARY), os.path.join(real, LOADER))
    except BaseException:
        shutil.rmtree(real, ignore_errors=True)
        raise
    with published():
        return publish(link, real, force)


def publish(link, real, force):
    """A whole build made link's (the lock held): where the link is none, or names a build gone, it is made; else
    (another run published first) that run's stays, and this one's own goes; with force the link is switched to it in one
    rename and the build before stays a day from now, for a run that has it open"""
    root = folder()
    target = os.path.relpath(real, root)
    if not force and built(link):
        shutil.rmtree(real, ignore_errors=True)
        touch(link)
        return link
    before = os.path.realpath(link) if os.path.lexists(link) else None
    new = "%s.new-%d" % (link, os.getpid())
    if os.path.lexists(new):   # (left by a run that stopped with this process number)
        os.remove(new)
    os.symlink(target, new)
    os.replace(new, link)   # (one rename: the link names the build before or this one, whole)
    if before and os.path.isdir(before):
        os.utime(before)   # (a run may have it open: prune leaves it a whole day from now)
    say("built: %s" % real, err=True)
    return link


def cmd_build(a):
    build(a.force)
    return 0


def cmd_env(a):
    # (the build's lines, and the queue's, go to stderr: stdout is the shell lines alone, for eval)
    sys.stdout.flush()
    saved = os.dup(1)
    os.dup2(2, 1)
    try:
        d = build()
    finally:
        sys.stdout.flush()
        os.dup2(saved, 1)
        os.close(saved)
    for k, v in env_of(d).items():
        print("export %s=%s" % (k, shlex.quote(v)))
    print("# and the Headset row on for the run: LONGSHOT_SET=%s (or dev.py queue run --set %s)" % (HEADSET_ON, HEADSET_ON))
    return 0


def add_commands(sub):
    """`dev.py fake-headset`"""
    p = sub.add_parser("fake-headset", help="the fake OpenXR runtime: the headset's code with no headset (Linux)",
                       description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter, allow_abbrev=False)
    s = p.add_subparsers(dest="what", required=True, metavar="WHAT")
    b = s.add_parser("build", help="compile it into the development folder (only when it changed)")
    b.add_argument("--force", action="store_true", help="compile it even when it is built already")
    b.set_defaults(func=cmd_build)
    e = s.add_parser("env", help="the environment a game run needs to use it, as shell lines (builds it first)")
    e.set_defaults(func=cmd_env)


# ---- what a smoke run with it checks (scripts/devtools/smoke.py --headset) ----
# Each check is a row of the run's report: (passed, what it proves, what was expected and what was seen). A picture check
# reads the dump of each eye and the runtime's line about it (where each layer landed in it): docs/dev/reference/
# fake-headset.md, "Writing a VR test", says what a correct picture is and which of its properties are checked.

# The test's presses (FAKE_XR_INPUT's line, written once the run is in play): the right controller's A and trigger, the
# left stick up, held 1.5 s; and later (DUMP, once the frames are presented: not the fade into play) a dump of each eye
INPUT = "press 0:RA+RTRIGGER+LUP/1500\n"
DUMP = "dump\n"

LIT = 16             # (a pixel is lit when a channel is over this: the room is 0)
SCREEN_MIN = 0.02    # (the screen covers at least this share of an eye: main's is 70 degrees wide, about 0.2)
ROOM_LIT_MAX = 0.005  # (round the screen's rectangle the room is black: at most this share lit)
PICTURE_LIT_MIN = 0.25  # (the game's picture lights at least this share of the screen; a fade from black lights almost none)
COLOURS_MIN = 16     # (and has at least this many colours, at 32 levels a channel: not one flat colour)
SPREAD_MIN = 6.0     # (and its brightness spreads at least this much, its standard deviation in 0-255)
ROOM_MIN = 0.10      # (the room is seen round the screen: at least this share of the eye outside its rectangle)
EYES_APART_MAX = 4.0  # (both eyes see the one screen: its cells this close a channel on average, 0-255; 0.3 seen)
CELL_APART_MAX = 24.0  # (and no cell further apart than this in any channel: a patch gone or changed in one eye)
SIZE_APART_MAX = 0.10  # (and the screen as wide and as high in both, within this share: sized alike)
PLACE_APART_MAX = 0.03  # (and its image's corner where it is in both, within this share of the eye: placed alike)
COMMON_MIN = 0.25    # (the part of the screen both eyes show, at least this share of its image each way, to compare)
CELLS = (12, 8)      # (the screen cut into these cells across and down to compare the eyes place by place)


_PPM = re.compile(rb"P6\s+(\d+)\s+(\d+)\s+255\s")   # (the header, and the one whitespace byte before the pixels)


def read_ppm(path):
    """A binary PPM: (width, height, its RGB bytes), or None"""
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return None
    m = _PPM.match(data)
    if not m:
        return None
    w, h = int(m.group(1)), int(m.group(2))
    px = data[m.end():m.end() + w * h * 3]
    return (w, h, px) if w and h and len(px) == w * h * 3 else None


_DUMP_LINE = re.compile(r"dump (\d+), the (left|right) eye: (.+?) \((\d+)x(\d+)\), head turned [-\d.]+ degrees(.*)$")
_LAYER = re.compile(r"; layer (\d+) (quad|projection): (\d+) pixels in x (\d+)\.\.(\d+), y (\d+)\.\.(\d+)"
                    r"(?:, its image u ([\d.]+)\.\.([\d.]+), v ([\d.]+)\.\.([\d.]+))?")


def dumps_of(fake_log, n=1):
    """The runtime's lines about dump n: {eye: {"file", "w", "h", "layers": [{"kind", "pixels", "x0", "x1", "y0", "y1"}]}}"""
    out = {}
    for line in fake_log.splitlines():
        m = _DUMP_LINE.search(line)
        if not m or int(m.group(1)) != n:
            continue
        layers = [{"kind": k, "pixels": int(p), "x0": int(a), "x1": int(b), "y0": int(c), "y1": int(d),
                   "u0": float(u0 or 0), "u1": float(u1 or 1), "v0": float(v0 or 0), "v1": float(v1 or 1)}
                  for _, k, p, a, b, c, d, u0, u1, v0, v1 in _LAYER.findall(m.group(6))]
        out[m.group(2)] = {"file": m.group(3), "w": int(m.group(4)), "h": int(m.group(5)), "layers": layers}
    return out


def screen_picture(pic, screen):
    """An eye's picture against the screen's rectangle in it: inside, its lit share of the screen's pixels, its colours at 32
    levels a channel, its brightness's spread, its cells (cells_of) and its size; outside (a pixel's margin left out), the room's lit share"""
    w, h, px = pic
    inside = lit_in = lit_out = out_n = 0
    colours, total, sq = set(), 0.0, 0.0
    for y in range(h):
        row = y * w * 3
        in_y, near_y = screen["y0"] <= y <= screen["y1"], screen["y0"] - 1 <= y <= screen["y1"] + 1
        for x in range(w):
            i = row + x * 3
            r, g, b = px[i], px[i + 1], px[i + 2]
            lit = max(r, g, b) > LIT
            if in_y and screen["x0"] <= x <= screen["x1"]:
                inside += 1
                lit_in += lit
                colours.add((r >> 3, g >> 3, b >> 3))
                luma = 0.299 * r + 0.587 * g + 0.114 * b
                total += luma
                sq += luma * luma
            elif not (near_y and screen["x0"] - 1 <= x <= screen["x1"] + 1):   # (the room: a pixel's margin left to the edge)
                out_n += 1
                lit_out += lit
    n = max(1, inside)
    spread = max(0.0, sq / n - (total / n) ** 2) ** 0.5
    return {"lit": lit_in / max(1, screen["pixels"]), "room": out_n / (w * h), "room_lit": lit_out / max(1, out_n),
            "colours": len(colours), "spread": spread,
            # (the whole screen's size in this eye: its rectangle over the part of the screen it shows, cut or not)
            "size": ((screen["x1"] - screen["x0"] + 1) / max(1e-6, screen["u1"] - screen["u0"]),
                     (screen["y1"] - screen["y0"] + 1) / max(1e-6, screen["v1"] - screen["v0"]))}


def cells_of(pic, screen, part):
    """The part of the screen both eyes show (part: u0, u1, v0, v1 of its image) cut into CELLS, each cell's mean colour
    (red, green, blue, 0-255) in this eye, left to right, top to bottom: what the two eyes are compared by, place by place.
    A cell's place in the screen's image is found in the eye by the part of the image the eye's rectangle shows, so a
    screen one eye's edge cuts more than the other's still compares like with like. The map from the image to the eye is
    taken as straight (exact for a screen square to the eye): a turned screen bends it a little, alike in both eyes"""
    w, h, px = pic
    nx, ny = CELLS
    sw, sh = screen["x1"] - screen["x0"] + 1, screen["y1"] - screen["y0"] + 1
    du, dv = max(1e-6, screen["u1"] - screen["u0"]), max(1e-6, screen["v1"] - screen["v0"])
    pu0, pu1, pv0, pv1 = part
    out = []
    for cy in range(ny):
        for cx in range(nx):
            ua, ub = pu0 + (pu1 - pu0) * cx / nx, pu0 + (pu1 - pu0) * (cx + 1) / nx
            va, vb = pv0 + (pv1 - pv0) * cy / ny, pv0 + (pv1 - pv0) * (cy + 1) / ny
            x0, x1 = screen["x0"] + int((ua - screen["u0"]) / du * sw), screen["x0"] + int((ub - screen["u0"]) / du * sw)
            y0, y1 = screen["y0"] + int((va - screen["v0"]) / dv * sh), screen["y0"] + int((vb - screen["v0"]) / dv * sh)
            total, n = [0, 0, 0], 0
            for y in range(max(0, y0), min(h, y1)):
                for x in range(max(0, x0), min(w, x1)):
                    i = (y * w + x) * 3
                    total[0] += px[i]
                    total[1] += px[i + 1]
                    total[2] += px[i + 2]
                    n += 1
            out.append([t / n for t in total] if n else None)   # (None: the cell has no pixel in this eye)
    return out


def picture_rows(fake_log, folder):
    """The report's rows for the dumps of each eye (dumps_of, the PPMs in folder)"""
    rows = []
    seen = {}
    info = dumps_of(fake_log)
    for eye in ("left", "right"):
        d = info.get(eye)
        path = os.path.join(folder, "dump1-%s.ppm" % eye)
        pic = read_ppm(path)
        rows.append((bool(d and pic), "the %s eye's dump was written" % eye,
                     "expected %s and the runtime's line about it, saw %s" % (path, "the file" if pic else "no file")
                     + ("" if d else ", no line")))
        if not (d and pic):
            continue
        quads = [x for x in d["layers"] if x["kind"] == "quad"]   # (the screen: the largest quad the eye sees)
        screen = max(quads, key=lambda x: x["pixels"]) if quads else {"pixels": 0, "x0": 0, "x1": 0, "y0": 0, "y1": 0}
        share = screen["pixels"] / (d["w"] * d["h"])
        rows.append((share >= SCREEN_MIN, "the %s eye sees the screen" % eye,
                     "expected it over %.0f%% of the eye, saw %.1f%% (x %d..%d, y %d..%d)"
                     % (SCREEN_MIN * 100, share * 100, screen["x0"], screen["x1"], screen["y0"], screen["y1"])))
        if share < SCREEN_MIN:
            continue
        p = screen_picture(pic, screen)
        p["pic"], p["screen"] = pic, screen
        seen[eye] = p
        rows.append((p["room"] >= ROOM_MIN, "the %s eye: the room is seen round the screen" % eye,
                     "expected at least %.0f%% of the eye outside the screen's rectangle, saw %.1f%%" % (ROOM_MIN * 100, p["room"] * 100)))
        rows.append((p["room_lit"] <= ROOM_LIT_MAX, "the %s eye: the room round the screen is black" % eye,
                     "expected at most %.1f%% lit, saw %.2f%%" % (ROOM_LIT_MAX * 100, p["room_lit"] * 100)))
        rows.append((p["lit"] >= PICTURE_LIT_MIN, "the %s eye: the game's picture is on the screen, not black" % eye,
                     "expected at least %.0f%% of the screen lit, saw %.1f%%" % (PICTURE_LIT_MIN * 100, p["lit"] * 100)))
        rows.append((p["colours"] >= COLOURS_MIN and p["spread"] >= SPREAD_MIN,
                     "the %s eye: the picture is a picture, not one flat colour" % eye,
                     "expected %d colours or more and a brightness spread of %.0f or more, saw %d and %.1f"
                     % (COLOURS_MIN, SPREAD_MIN, p["colours"], p["spread"])))
    if len(seen) == 2:
        (lw, lh), (rw, rh) = seen["left"]["size"], seen["right"]["size"]
        size_apart = max(abs(lw - rw) / max(lw, rw), abs(lh - rh) / max(lh, rh))
        rows.append((size_apart <= SIZE_APART_MAX, "both eyes see the screen the same size",
                     "expected its width and height within %.0f%% of the other eye's, saw %.0fx%.0f against %.0fx%.0f"
                     % (SIZE_APART_MAX * 100, lw, lh, rw, rh)))
        ls, rs = seen["left"]["screen"], seen["right"]["screen"]
        # (where each eye puts the corner of the screen's image: its rectangle less the part of the image cut off)
        corner = {e: (seen[e]["screen"]["x0"] - seen[e]["screen"]["u0"] * seen[e]["size"][0],
                      seen[e]["screen"]["y0"] - seen[e]["screen"]["v0"] * seen[e]["size"][1]) for e in ("left", "right")}
        ew, eh = info["left"]["w"], info["left"]["h"]
        place_apart = max(abs(corner["left"][0] - corner["right"][0]) / ew, abs(corner["left"][1] - corner["right"][1]) / eh)
        rows.append((place_apart <= PLACE_APART_MAX, "both eyes see the screen in the same place",
                     "expected the corner of its image within %.0f%% of the eye of the other eye's, saw it at %.0f,%.0f "
                     "against %.0f,%.0f" % (PLACE_APART_MAX * 100, *corner["left"], *corner["right"])))
        part = (max(ls["u0"], rs["u0"]), min(ls["u1"], rs["u1"]), max(ls["v0"], rs["v0"]), min(ls["v1"], rs["v1"]))
        left, right = cells_of(seen["left"]["pic"], ls, part), cells_of(seen["right"]["pic"], rs, part)
        if part[1] - part[0] < COMMON_MIN or part[3] - part[2] < COMMON_MIN or None in left or None in right:
            rows.append((False, "both eyes see the same screen, place by place",
                         "expected both eyes to show a common part of the screen, at least %.0f%% of its image each way, "
                         "saw left u %.3f..%.3f v %.3f..%.3f, right u %.3f..%.3f v %.3f..%.3f"
                         % (COMMON_MIN * 100, ls["u0"], ls["u1"], ls["v0"], ls["v1"], rs["u0"], rs["u1"], rs["v0"], rs["v1"])))
            return rows
        diffs = [max(abs(a - b) for a, b in zip(lc, rc)) for lc, rc in zip(left, right)]   # (each cell's largest channel apart)
        apart, worst = sum(diffs) / len(diffs), max(range(len(diffs)), key=diffs.__getitem__)
        rows.append((apart <= EYES_APART_MAX and diffs[worst] <= CELL_APART_MAX, "both eyes see the same screen, place by place",
                     "expected its %dx%d cells' colours within %.0f a channel of the other eye's on average and %.0f at most, "
                     "saw %.1f on average, %.0f at most (cell %d across and %d down: %s against %s)"
                     % (CELLS[0], CELLS[1], EYES_APART_MAX, CELL_APART_MAX, apart, diffs[worst], worst % CELLS[0], worst // CELLS[0],
                        ",".join("%.0f" % v for v in left[worst]), ",".join("%.0f" % v for v in right[worst]))))
    return rows


def pad_presses(lines):
    """From an input recording's lines (ls-input-recording: JSON a line), the pad lines with a face button and ZR held and
    the left stick pushed up: what the test's presses make of the game's controller No.1. The right controller's lower
    button is the pad's south button, whichever of A and B the Button mapping makes it (B by default: the game's buttons
    by their place)"""
    out = []
    for line in lines:
        try:
            r = json.loads(line)
        except ValueError:
            continue
        if not isinstance(r, dict) or r.get("cmd") != "pad":
            continue
        held = set((r.get("buttons") or "").split("+"))
        if "ZR" in held and held & {"A", "B"} and (r.get("ly") or 0) > 0:
            out.append(r)
    return out


def report(fake_log, game_log, recording, folder):
    """A headset smoke run's report, game-free: fake_log and game_log the text of the runtime's and the game's logs,
    recording the input recording's lines, folder where the dumps are. A list of (passed, what, expected and seen)"""
    totals = [line for line in fake_log.splitlines() if " frames ended (" in line]
    ended = 0
    if totals:   # (every 10 s and when the session ends; a short run that ends untidily may have none: the first frame's line)
        try:
            ended = int(totals[-1].split(" frames ended (")[0].rsplit(" ", 1)[-1])
        except ValueError:
            ended = 0
    if not ended and "the first frame ended" in fake_log:
        ended = 1
    refused = [line.split("] ", 1)[-1] for line in fake_log.splitlines() if " refused: XR_" in line]
    pressed = pad_presses(recording)
    rows = [
        ("Longshot fake headset" in game_log, "the game reached the fake runtime",
         "expected `vk: headset: OpenXR runtime Longshot fake headset` in its log, saw none"),
        ("session state FOCUSED" in fake_log, "the headset's session reached FOCUSED",
         "expected `session state FOCUSED` in the runtime's log, saw none"),
        (ended > 0, "frames were ended", "expected 1 or more, saw %d" % ended),
        (not refused, "the runtime refused no call",
         "expected none, saw %d: %s" % (len(refused), "; ".join(refused[:3]))),
        ("controllers bound: /interaction_profiles/" in fake_log, "the controllers were bound",
         "expected `controllers bound: /interaction_profiles/...` (the game's bindings for the fake's profile), saw none"),
        ("hid: VR controllers in use, as a pad" in game_log, "the game took the controllers as a pad",
         "expected `hid: VR controllers in use, as a pad` in its log, saw none"),
        (bool(pressed), "the presses reached the game's controller No.1",
         "expected a face button, ZR and the left stick up together in its input recording, saw %s"
         % ("%d lines" % len(pressed) if pressed else "none")),
    ]
    return rows + picture_rows(fake_log, folder)


def verdict(fake_log, game_log, recording, folder):
    """The report's failures, each "<what>: <expected and seen>"; [] is a PASS"""
    return ["%s: %s" % (what, detail) for ok, what, detail in report(fake_log, game_log, recording, folder) if not ok]
