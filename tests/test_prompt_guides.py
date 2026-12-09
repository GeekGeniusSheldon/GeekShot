"""Game-free: the System page's controller guide laid out from the controls (host/prompt_guides.c), on every face's
picture, under the game's own controls and under wild ones.

Each case must give: every bound label row one line, the rows bound to one group of controls (the face buttons, the d-pad,
L1/L2, R1/R2) or to one control one bar and one line, lines of horizontal and vertical pieces only that neither cross nor
run into each other nor through a control they do not go to, every line ending on its control or its group's frame, the
rows inside the page and apart, and the game's own rows for its own controls. --renders DIR writes one picture per face and
case (the face's picture where the repository has it, else its parts as circles; the rows' action names in English): data
only, nothing of the game's.

python -I -B tests/test_prompt_guides.py [--cc cc] [--renders DIR]
"""
import argparse
import ctypes
from contextlib import contextmanager
import random
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}"]
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
from compiler_command import compiler_command, parse_compiler  # noqa: E402

PADS = ["south", "east", "west", "north", "back", "guide", "start", "lstick", "rstick", "lshoulder", "rshoulder", "up", "down",
        "left", "right", "ltrigger", "rtrigger", "rpaddle1", "lpaddle1", "rpaddle2", "lpaddle2"]
SW = ["a", "b", "x", "y", "ls", "rs", "l", "r", "zl", "zr", "plus", "minus", "left", "up", "right", "down"]
DEFAULT = ["east", "south", "north", "west", "lstick", "rstick", "lshoulder", "rshoulder", "ltrigger", "rtrigger", "start", "back",
           "left", "up", "right", "down"]
AREA = (0, 316, 1555, 1430)   # (host/prompt_guides.h PG_AREA_*)
SHOWN = list(SW)   # (every row shows once its action is unlocked: the d-pad's up and down too)
GROUPS = {"face": {"south", "east", "west", "north"}, "dpad": {"up", "down", "left", "right"},
          "l": {"lshoulder", "ltrigger"}, "r": {"rshoulder", "rtrigger"}}
NAMES = {"a": "Actions", "b": "Put Away", "x": "Jump", "y": "Attack", "ls": "Move", "rs": "Rotate Camera", "l": "Quick Select",
         "r": "Quick Select", "zl": "Target", "zr": "Use Item", "plus": "Open Menu", "minus": "Open Map", "left": "Play Ocarina",
         "right": "Talk to Navi", "up": "Toggle Accessory", "down": "Toggle Boots"}
SCALE, AT = 1.1136, (131.3, 462.6)   # (guides.rs GUIDE_SCALE, GUIDE_AT: the picture's pixels to the guide's)
W, H = 1555, 1511
PG_SIDE = [1, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 0, 0, 0, 0, 0]   # (host/prompt_guides.c pg_row_side, pg_row_y: the game's page)
PG_Y = [140, -60, -160, -260, 140, -360, 340, 340, 440, 440, 240, 240, -85, 0, -170, -255]


class Part(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float), ("r", ctypes.c_float), ("on", ctypes.c_uint8),
                ("frm", ctypes.c_uint8)]


class Face(ctypes.Structure):
    _fields_ = [("part", Part * 21), ("nkeep", ctypes.c_int), ("keep", (ctypes.c_float * 4) * 8)]


class Box(ctypes.Structure):
    _fields_ = [("x0", ctypes.c_float), ("y0", ctypes.c_float), ("x1", ctypes.c_float), ("y1", ctypes.c_float)]


class Frame(ctypes.Structure):
    _fields_ = [("cx", ctypes.c_float), ("cy", ctypes.c_float), ("a", ctypes.c_float), ("b", ctypes.c_float),
                ("diamond", ctypes.c_uint8)]


class Layout(ctypes.Structure):
    _fields_ = [("row_y", ctypes.c_float * 16), ("row_side", ctypes.c_int8 * 16), ("strip_y", ctypes.c_float * 12), ("strip_h", ctypes.c_float * 12),
                ("nbox", ctypes.c_int), ("box", Box * 128), ("ndot", ctypes.c_int), ("dot", (ctypes.c_float * 2) * 16),
                ("nframe", ctypes.c_int), ("frame", Frame * 4), ("box_rows", ctypes.c_int * 128), ("dot_rows", ctypes.c_int * 16),
                ("frame_rows", ctypes.c_int * 4), ("hop_rows", ctypes.c_int * 32), ("nline", ctypes.c_int),
                ("line", ((ctypes.c_float * 2) * 25) * 16), ("line_n", ctypes.c_int * 16),
                ("line_cluster_rows", ctypes.c_int * 16), ("conflicts", ctypes.c_int), ("nhop", ctypes.c_int),
                ("hop", (ctypes.c_float * 2) * 32), ("as_game", ctypes.c_int)]


class StartupPlacement(ctypes.Structure):
    _fields_ = [("row_y", ctypes.c_float * 16), ("strip_y", ctypes.c_float * 12), ("strip_h", ctypes.c_float * 12),
                ("row_side", ctypes.c_int8 * 16)]


def build(cc, tmp):
    lib = Path(tmp) / ("prompt_guides.dll" if sys.platform == "win32" else "prompt_guides.so")
    link = ["-static"] if sys.platform == "win32" else []
    subprocess.run([*cc, "-shared", *link, "-fPIC", "-O2", "-Wall", "-Wextra", "-Werror", str(ROOT / "host" / "prompt_guides.c"), "-o",
                    str(lib), "-lm"], check=True)
    so = ctypes.CDLL(str(lib))
    so.pg_solve.argtypes = [ctypes.POINTER(Face), ctypes.POINTER(ctypes.c_int), ctypes.c_void_p, ctypes.POINTER(Layout)]
    so.pg_draw.argtypes = [ctypes.POINTER(Layout), ctypes.c_char_p]
    so.pg_guide_y.restype = ctypes.c_float
    so.pg_guide_y.argtypes = [ctypes.c_float]
    so.pg_read_face.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(Face)]
    so.pg_bc4_size.argtypes = [ctypes.c_int] * 3
    so.pg_bc4_size.restype = ctypes.c_size_t
    so.pg_prepare_startup.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_int),
                                      ctypes.POINTER(StartupPlacement), ctypes.POINTER(ctypes.c_void_p),
                                      ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_int)]
    return so


def check_startup(so, face, bindings):
    # The Builder's HPGF fields, using its real face coordinates from read_faces.
    parts = b"".join(struct.pack("<fffBBBB", p.x, p.y, p.r, p.on, p.frm, 0, 0) for p in face.part)
    data = b"HPGF\x01\x00\x00\x00" + parts + struct.pack("<I", face.nkeep)
    data += b"".join(struct.pack("<4f", *box) for box in face.keep[:face.nkeep])
    parsed = Face()
    assert so.pg_read_face(data, len(data), ctypes.byref(parsed)), "Builder face rejected"
    assert [(p.x, p.y, p.r, p.on, p.frm) for p in parsed.part] == [(p.x, p.y, p.r, p.on, p.frm) for p in face.part]
    before = bytes(parsed)
    invalid = data[:8] + struct.pack("<f", float("nan")) + data[12:]
    assert not so.pg_read_face(invalid, len(invalid), ctypes.byref(parsed)) and bytes(parsed) == before
    assert not so.pg_read_face(data, len(data) - 1, ctypes.byref(parsed)) and bytes(parsed) == before

    bind = (ctypes.c_int * 16)(*[PADS.index(bindings[s]) if bindings.get(s) else -1 for s in SW])
    expected = Layout()
    assert so.pg_solve(ctypes.byref(face), bind, None, ctypes.byref(expected))
    gobs = (ctypes.c_int * 5)(*[4] * 5)
    lengths = (ctypes.c_size_t * 5)(*[so.pg_bc4_size(W, H, 4)] * 5)
    layers = [ctypes.create_string_buffer(n) for n in lengths]
    pointers = (ctypes.c_void_p * 5)(*[ctypes.addressof(layer) for layer in layers])
    result = StartupPlacement()
    assert so.pg_prepare_startup(data, len(data), bind, ctypes.byref(result), pointers, lengths, gobs)
    assert list(result.row_y) == list(expected.row_y) and list(result.row_side) == list(expected.row_side)
    assert any(any(layer.raw) for layer in layers), "the accepted page did not draw any guide lines"
    sealed = [layer.raw for layer in layers]
    before = bytes(result)
    lengths[-1] -= 1
    assert not so.pg_prepare_startup(data, len(data), bind, ctypes.byref(result), pointers, lengths, gobs)
    assert bytes(result) == before and [layer.raw for layer in layers] == sealed, "late rejection changed the accepted page"


def read_faces(rustc, cc, tmp):
    executable = Path(tmp) / ("guide_faces.exe" if sys.platform == "win32" else "guide_faces")
    args = [rustc, "--edition=2024", str(ROOT / "tests/prompt_guide_faces.rs"), "-o", str(executable)]
    if sys.platform == "win32":
        args += ["-C", f"linker={cc[0]}"]
    subprocess.run(args, check=True)
    faces = {}
    for line in subprocess.check_output([str(executable)], text=True).splitlines():
        name, kind, *values = line.split()
        f = faces.setdefault(name, Face())
        if kind == "keep":
            f.keep[f.nkeep][:] = [float(v) for v in values]
            f.nkeep += 1
        else:
            x, y, r, style = values
            f.part[PADS.index(kind)] = Part(float(x), float(y), float(r), 1, int(style))
    return faces


def rebind(binds, **changes):
    """binds with each change made as the Controls page makes it (host/nn_hid.c hos_bind): an input already bound to
    another button trades places with the one it replaces, so no input is on two buttons"""
    out = dict(binds)
    for s, p in changes.items():
        old = out[s]
        for o, q in out.items():
            if o != s and q == p:
                out[o] = old
        out[s] = p
    return out


def scenarios():
    """(name, {Switch button: pad input or None}): the game's controls, then wild ones; every one a page the Controls
    page can make (one input a button at most)"""
    d = dict(zip(SW, DEFAULT))
    out = [("default", d)]
    out.append(("secondary-cross-side", rebind(d, a="left", b="up", x="down")))
    out.append(("abxy-swapped", rebind(d, a="south", b="east", x="west", y="north")))
    out.append(("face-and-dpad-swapped", rebind(d, a="right", b="down", x="up", y="left")))
    out.append(("shoulders-on-face", rebind(d, zl="north", l="east", zr="west", r="south")))
    out.append(("split-face", rebind(d, zl="north", l="east", minus="south", zr="west")))
    out.append(("shoulders-crossed", rebind(d, zl="rtrigger", l="rshoulder", zr="ltrigger", r="lshoulder")))
    out.append(("upside-down", rebind(d, zl="down", l="left", minus="rstick", ls="south", zr="up", r="north", plus="lstick",
                                      a="back", b="start", rs="ltrigger", left="rtrigger", right="lshoulder")))
    out.append(("small-buttons", rebind(d, a="guide", b="back", x="start", y="lstick")))
    out.append(("paddles", rebind(d, a="rpaddle1", b="lpaddle1", zl="rpaddle2", minus="lpaddle2")))
    out.append(("sticks-on-face", rebind(d, ls="north", rs="south", a="lstick", y="rstick")))
    out.append(("mirrored", rebind(d, a="west", y="east", zl="rtrigger", zr="ltrigger", l="rshoulder", r="lshoulder",
                                   minus="start", plus="back", ls="rstick", left="right")))
    crazy = random.Random(2026)
    for i in range(8):   # (the paddles and the guide button always in: controls the picture may not have)
        pads = ["rpaddle1", "lpaddle1", "rpaddle2", "lpaddle2", "guide"] + crazy.sample(
            [p for p in PADS if "paddle" not in p and p != "guide"], len(SW) - 5)
        crazy.shuffle(pads)
        out.append((f"crazy-{i}", dict(zip(SW, pads))))
    rnd = random.Random(1211)
    for i in range(10):
        pads = rnd.sample(PADS, len(SW))   # (any of the 21 inputs, paddles too; each on one button)
        out.append((f"random-{i}", dict(zip(SW, pads))))
    return out


def reflected_face(face):
    """Put the right-stick anchor on the left without changing action identity."""
    reflected = Face.from_buffer_copy(face)
    for part in reflected.part:
        part.x = W - part.x
    for area in reflected.keep[:reflected.nkeep]:
        area[0], area[2] = W - area[2], W - area[0]
    return reflected


def check(so, face, name, case, binds, lay):
    """the rules above; returns a list of failures"""
    bad = []
    if lay.conflicts:
        bad.append(f"{lay.conflicts} conflicts (crossing, touching or through a control)")
    for i in range(lay.nline):
        pts = [tuple(lay.line[i][k]) for k in range(lay.line_n[i])]
        for a, b in zip(pts, pts[1:]):
            if a[0] != b[0] and a[1] != b[1]:
                bad.append(f"line {i}: a slanted piece {a} -> {b}")
        segs = list(zip(pts, pts[1:]))   # (a line never meets itself again: no loop, no piece back over another)
        for j in range(len(segs)):
            for k in range(j + 2, len(segs)):
                (a0, a1), (b0, b1) = segs[j], segs[k]
                if (min(a0[0], a1[0]) - 6 <= max(b0[0], b1[0]) and min(b0[0], b1[0]) - 6 <= max(a0[0], a1[0]) and
                        min(a0[1], a1[1]) - 6 <= max(b0[1], b1[1]) and min(b0[1], b1[1]) - 6 <= max(a0[1], a1[1])):
                    bad.append(f"line {i}: pieces {j} and {k} meet (a loop)")
        for (a, b), (_, e) in zip(segs, segs[1:]):
            if (b[0] - a[0]) * (e[0] - b[0]) < 0 or (b[1] - a[1]) * (e[1] - b[1]) < 0:
                bad.append(f"line {i}: turns back on itself at {b}")
    shown = [s for s in SHOWN]
    ys = {s: lay.row_y[SW.index(s)] for s in shown}
    for side in (0, 1):
        col = sorted([ys[s] for s in shown if lay.row_side[SW.index(s)] == side] +
                     [ys[s] - 100 for s in ("a", "rs") if lay.row_side[SW.index(s)] == side], reverse=True)
        for a, b in zip(col, col[1:]):
            if a - b < 84.5:   # (the game's stacks: 85 apart)
                bad.append(f"rows on side {side} overlap: {a} and {b}")
        if col and (col[0] > 440.5 or col[-1] < -460.5):
            bad.append(f"rows on side {side} leave the page: {col[0]}..{col[-1]}")
    bound = [s for s in shown if binds[s] is not None]
    lines_rows = 0
    for i in range(lay.nline):
        lines_rows |= lay.line_cluster_rows[i]
    if case == "default" and lay.nhop:
        bad.append(f"{lay.nhop} jumps on the game's own controls")
    if case == "default" and name == "switch" and not lay.as_game:
        bad.append("the game's own controls do not give the game's own rows")
    if case == "default":
        for s in shown:
            if lay.row_side[SW.index(s)] != (s in ("a", "b", "x", "y", "rs", "r", "zr", "plus")):
                bad.append(f"default: row {s} moved to the other side")
    if case == "default" and name == "switch":
        for s in shown:
            if abs(ys[s] - so_row_y[SW.index(s)]) > 0.01:
                bad.append(f"default: row {s} at {ys[s]}, the game's {so_row_y[SW.index(s)]}")
    return bad


so_row_y = None


def render(so, path, face, name, binds, lay, img):
    from PIL import Image, ImageDraw
    page = Image.new("RGB", (W, H), (126, 92, 44))
    hand = ROOT / "assets/prompt_faces" / name / "Controller_Pro.png"
    if hand.is_file():
        pic = Image.open(hand).convert("RGBA")
        pic = pic.resize((round(pic.width * SCALE), round(pic.height * SCALE)))
        page.paste(pic, (round(AT[0]), round(AT[1])), pic)
    else:   # (a picture made from the game's: its parts only)
        d = ImageDraw.Draw(page)
        for i in range(21):
            q = face.part[i]
            if q.on:
                r = max(q.r, 6)
                d.ellipse((q.x - r, q.y - r, q.x + r, q.y + r), outline=(40, 30, 20), width=4)
    d = ImageDraw.Draw(page)
    a = AREA   # (where lines may go: dashed; the title's box above it)
    for x in range(int(a[0]), int(a[2]), 24):
        d.line((x, a[1], x + 12, a[1]), fill=(200, 170, 120), width=2)
        d.line((x, a[3], x + 12, a[3]), fill=(200, 170, 120), width=2)
    d.rectangle((111, 193, 1444, 309), outline=(90, 60, 30), width=2)
    d.text((W / 2 - 30, 240), "title", fill=(90, 60, 30))
    for i in range(11):   # (the strips' places: the label boxes the game draws)
        if lay.strip_h[i] <= 0:
            continue
        side = 0 if i < 5 else 1
        y = so.pg_guide_y(lay.strip_y[i])
        h = lay.strip_h[i] * 1.1107 / 2
        x0, x1 = (0, 146) if side == 0 else (1410, W)
        d.rectangle((x0, y - h, x1, y + h), fill=(70, 50, 25))
    for s in SHOWN:
        r = SW.index(s)
        y = so.pg_guide_y(lay.row_y[r])
        side = lay.row_side[SW.index(s)]
        pad = binds[s] or "-"
        text = f"{NAMES[s]} [{pad}]" if side == 0 else f"[{pad}] {NAMES[s]}"
        x = 130 - d.textlength(text) if side == 0 else 1425
        d.text((x, y - 6), text, fill=(250, 240, 220))
        if s in ("a", "rs"):
            sub = "Dash (Hold)" if s == "a" else "Reset Camera (Press)"
            sx = 130 - d.textlength(sub) if side == 0 else 1425
            d.text((sx, so.pg_guide_y(lay.row_y[r] - 100) - 6), sub, fill=(200, 190, 170))
    white = Image.frombytes("L", (W, H), img)
    page.paste((255, 255, 255), (0, 0), white)
    d.text((20, 20), f"{name} / {path.stem.split('.', 1)[1]}  conflicts {lay.conflicts}", fill=(255, 255, 255))
    page.resize((W // 2, H // 2)).save(path)


@contextmanager
def solver_library(cc, rustc):
    with tempfile.TemporaryDirectory() as tmp:
        library = build(cc, tmp)
        try:
            yield library, read_faces(rustc, cc, tmp)
        finally:
            if sys.platform == "win32":
                # Windows cannot remove the fixture while its DLL is loaded.
                from _ctypes import FreeLibrary
                FreeLibrary(library._handle)


def main():
    global so_row_y
    ap = argparse.ArgumentParser()
    ap.add_argument("--cc")
    ap.add_argument("--rustc", default=shutil.which("rustc"))
    ap.add_argument("--renders")
    a = ap.parse_args()
    cc = parse_compiler(a.cc) if a.cc else compiler_command("CC", "gcc", "clang")
    if not cc or not cc[0] or not a.rustc:
        raise SystemExit("The guide fixture needs a C compiler and rustc")
    fails = 0
    with solver_library(cc, a.rustc) as (so, faces):
        so_row_y = (ctypes.c_float * 16).in_dll(so, "pg_row_y")
        out = Path(a.renders) if a.renders else None
        if out:
            out.mkdir(parents=True, exist_ok=True)
        img = ctypes.create_string_buffer(W * H)
        normal_cases = scenarios()
        for face in faces.values():
            check_startup(so, face, dict(normal_cases)["secondary-cross-side"])
        left_anchor = [('right-stick-on-left', dict(normal_cases)['secondary-cross-side'])]
        fixtures = [(name, face, normal_cases) for name, face in faces.items()]
        fixtures.extend((f'reflected-{name}', reflected_face(face), left_anchor) for name, face in faces.items())
        for name, face, cases in fixtures:
            for case, binds in cases:
                bind = (ctypes.c_int * 16)(*[PADS.index(binds[s]) if binds.get(s) else -1 for s in SW])
                binds = {**binds, "ls": "lstick", "rs": "rstick"}   # (as the page has them: Move and Rotate Camera, the sticks)
                lay = Layout()
                if not so.pg_solve(ctypes.byref(face), bind, None, ctypes.byref(lay)):
                    print(f"FAIL {name}/{case}: no layout")
                    fails += 1
                    continue
                bad = check(so, face, name, case, {s: binds.get(s) for s in SW}, lay)
                if name == "xbox" and case == "default":
                    # The game controls the visibility of the named backdrops. The Open Menu
                    # row stays visible while either shoulder action can be locked.
                    plus_strip, face_upper_strip = 7, 8
                    if lay.strip_y[plus_strip] != lay.row_y[SW.index("plus")] or lay.strip_h[plus_strip] != 90:
                        bad.append("Open Menu lost its own P_LinePlus_01 background")
                    if lay.strip_h[face_upper_strip] != 0:
                        bad.append("an idle shoulder group used the visible upper face-button background")
                if case == 'right-stick-on-left' and lay.row_side[SW.index('rs')] != 0:
                    bad.append('the Rotate Camera and Reset Camera row did not move to the left')
                for b in bad:
                    print(f"FAIL {name}/{case}: {b}")
                wrong = [s for s in SHOWN if binds.get(s) and face.part[PADS.index(binds[s])].on and
                         (face.part[PADS.index(binds[s])].x > W / 2) != bool(lay.row_side[SW.index(s)])]
                if wrong:
                    print(f"note {name}/{case}: {len(wrong)} labels away from their control's side ({' '.join(wrong)})")
                if lay.nhop:
                    print(f"note {name}/{case}: {lay.nhop} jumps (no clean page found: the last resort)")
                fails += bool(bad)
                if out:
                    so.pg_draw(ctypes.byref(lay), img)
                    render(so, out / f"{name}.{case}.png", face, name, binds, lay, img.raw)
    if fails:
        print(f"FAIL: {fails} cases")
        return 1
    print("prompt guides: every face and case laid out clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
