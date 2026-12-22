"""The rooms of the outdoor maps, from the game's own interior models, into data/rooms.json: where the snow must not lie.

  <python with zstandard> -I tools/interiors.py <the game's .nup> <work folder> <pbt tools folder> <map>... [--json data/rooms.json]

Every room of a map is inside one of its Land_ models: a house's model holds the house and its inside. A model with an
inside has a shape named InnerMesh (the game's own, a closed mesh around the room's air). For each placed model with
one, the mesh is sliced on a grid of CELL metres: a vertical line through each cell crosses it in pairs, each pair a
floor and the ceiling over it. Some interiors are models of their own, named ..._Inside (the Market's houses and shops)
with no InnerMesh: all of such a model is its room, so in each cell its lowest surface is the floor and its highest
the ceiling. Cells side by side with floors within SAME_FLOOR are one room; each room becomes a box
in the model's own axes (houses are modelled square to them): its middle, its half sizes, the model's turn, its lowest
floor and its ceiling less TOP_MARGIN (the ceiling low by the walls, CEILING_SHARE of its cells lower still), so the
roof outside keeps its snow. A building's rooms that overlap (a floor and the gallery over it) are one box. The map's placements (Banc/<area>/<map>_{Static,Dynamic}) give each
model's place, turn and scale.

Reads the game's files from the .nup; writes the models it reads into the work folder (keep it on the PC). Needs the
phive-bfres-tools' pbt-bfres-info and pbt-shape-tris (and llvm-mingw's DLLs on PATH: they are Windows builds), and
Clawshot: set CLAWSHOT to your Clawshot checkout (the folder with src/clawshot in it), or keep it at
<the game's checkout>/src/clawshot.
"""
import argparse
import json
import math
import os
import re
import subprocess
import sys
from pathlib import Path

CLAWSHOT = Path(os.environ.get("CLAWSHOT") or Path(__file__).resolve().parents[4] / "src" / "clawshot")
sys.path.insert(0, str(CLAWSHOT / "src"))
from clawshot.formats import byml, sarc, zsdic  # noqa: E402
from clawshot.pack.source import NupRomfs  # noqa: E402

CELL = 0.5          # metres between the slicing lines
SAME_FLOOR = 0.6    # metres two neighbouring cells' floors may differ and be one room
MIN_HEIGHT = 1.5    # metres a floor-to-ceiling span must be to be a room's (less: a gap between two meshes)
MIN_CELLS = 8       # cells a room needs (2 m²)
TOP_MARGIN = 0.5    # metres under the ceiling a box ends (the roof is over it by its thickness)
MIN_HALF = 1.0      # metres a room's narrower half size must be (less: a window's alcove, a doorway's slot)
INSIDE = re.compile(r"_Inside(_[A-Z]|_[A-Z]_\d+|_Separate|_Subroom_[A-Z])?$")   # an interior model, not a prop of one
# Buildings whose interior is several models under one roof, made one room: the whole of these models' footprint, from
# their lowest floor. Its "top" is its lowest room's (what is kept bare seen from outside: the roofs over the aisles are
# lower than the middle's ceiling, and keep their snow), its "ceiling" the models' highest point (while the camera is
# inside: its ledges, its arches, the floor above the steps). PASSAGES: the shapes of the building's outer model that are
# its way in (model, a part of the shapes' names), with the hall it leads into: the room's "passage", a strip along its
# second axis past its end: how far (below 0: past the other end) and its half width. Beside it the walls keep their snow.
HALLS = [("Land_TempleOfTime_Inside_A_01", "Land_TempleOfTime_Inside_A_02", "Land_TempleOfTime_A_02_InnerMesh")]
PASSAGES = {"Land_TempleOfTime_Inside_A_01": ("Land_TempleOfTime_A_01", "__Mt_Land_TempleOfTime_Interior")}
CEILING_SHARE = 0.1  # the room's ceiling: this share of its cells have a lower one (a few odd cells do not lower it)


def placements(rf, dicts, map_name):
    paths = sorted(p for p in rf.files if p.startswith("Banc/") and f"/{map_name}_" in p and ".bcett." in p)
    if not paths:
        raise SystemExit(f"{map_name}: no placement files found in the game data")
    out = []
    for p in paths:
        doc = byml.read(dicts.decompress(Path(p).name, rf.read(p)))
        for a in doc.get("Actors", []):
            g = str(a.get("Gyaml"))
            if g.startswith("Land_"):
                f = lambda k, d: [float(v) for v in a.get(k, d)]
                out.append((g, f("Translate", [0, 0, 0]), f("Rotate", [0, 0, 0]), f("Scale", [1, 1, 1])))
    return out


def model_file(rf, dicts, name):
    """The romfs path of an actor's model: its pack's ModelInfo names it (Model/<project>.<fmdb>.bfres.zs); else the
    model named after the actor."""
    pack = f"Pack/Actor/{name}.pack.zs"
    if rf.has(pack):
        try:
            files = sarc.read(dicts.decompress(Path(pack).name, rf.read(pack)))
            for member, data in files.items():
                if member.startswith("Component/ModelInfo/"):
                    info = byml.read(data)
                    path = f"Model/{info.get('ModelProjectName')}.{info.get('FmdbName')}.bfres.zs"
                    if rf.has(path):
                        return path
        except Exception:
            pass
    found = [p for p in rf.files if p.startswith("Model/") and p.endswith(f".{name}.bfres.zs")]
    return found[0] if found else None


def rotation(r):
    """The placement's rotation matrix (x, then y, then z, in radians: R = Rz Ry Rx)."""
    cx, sx, cy, sy, cz, sz = math.cos(r[0]), math.sin(r[0]), math.cos(r[1]), math.sin(r[1]), math.cos(r[2]), math.sin(r[2])
    rx = [[1, 0, 0], [0, cx, -sx], [0, sx, cx]]
    ry = [[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]]
    rz = [[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]]
    mul = lambda a, b: [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mul(rz, mul(ry, rx))


def geometry_output(tools, program, *args):
    cmd = [str(tools / program), *map(str, args)]
    try:
        return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout
    except subprocess.CalledProcessError as e:
        detail = f": {e.stderr.strip()}" if e.stderr.strip() else ""
        raise SystemExit(f"{' '.join(cmd)}: geometry extraction failed (exit {e.returncode}){detail}") from None
    except (OSError, UnicodeError) as e:
        raise SystemExit(f"{' '.join(cmd)}: could not run or read geometry tool: {e}") from None


def model_shapes(tools, bfres):
    info = geometry_output(tools, "pbt-bfres-info.exe", "--brief", bfres)
    shapes = re.findall(r'shape (\d+) "([^"]+)"', info)
    if not shapes:
        raise SystemExit(f"pbt-bfres-info.exe: {bfres}: no shapes in tool output")
    return shapes


def shape(tools, bfres, i):
    out = geometry_output(tools, "pbt-shape-tris.exe", bfres, i)
    where = f"pbt-shape-tris.exe: {bfres} shape {i}"
    try:
        d = json.loads(out)
    except ValueError:
        raise SystemExit(f"{where}: invalid geometry JSON") from None
    pos, tris = (d.get("positions"), d.get("triangles")) if isinstance(d, dict) else (None, None)
    if (not isinstance(pos, list) or not pos or not isinstance(tris, list) or not tris
            or any(not isinstance(p, list) or len(p) < 3
                   or any(type(v) not in (int, float) or not -math.inf < v < math.inf for v in p[:3]) for p in pos)
            or any(not isinstance(t, list) or len(t) != 3
                   or any(type(v) is not int or not 0 <= v < len(pos) for v in t) for t in tris)):
        raise SystemExit(f"{where}: no usable geometry (expected positions and indexed triangles)")
    return pos, tris


def inner_mesh(tools, bfres, name):
    """(positions, triangles, shell): the InnerMesh, or for an interior model without one all its shapes (shell)"""
    shapes = model_shapes(tools, bfres)
    for i, n in shapes:
        if re.search(r"inn+er_?mesh", n, re.I):
            return (*shape(tools, bfres, i), False)
    if not INSIDE.search(name):
        return None
    pos, tris = [], []
    for i, _ in shapes:
        p, t = shape(tools, bfres, i)
        tris += [[a + len(pos), b + len(pos), c + len(pos)] for a, b, c in t]
        pos += p
    return pos, tris, True


def spans(tris, x, z):
    """Where a vertical line at (x, z) crosses the mesh, low to high."""
    ys = []
    for a, b, c in tris:
        (x1, y1, z1), (x2, y2, z2), (x3, y3, z3) = a, b, c
        d = (z2 - z3) * (x1 - x3) + (x3 - x2) * (z1 - z3)
        if abs(d) < 1e-9:
            continue
        l1 = ((z2 - z3) * (x - x3) + (x3 - x2) * (z - z3)) / d
        l2 = ((z3 - z1) * (x - x3) + (x1 - x3) * (z - z3)) / d
        l3 = 1 - l1 - l2
        if min(l1, l2, l3) >= -1e-6:
            ys.append(l1 * y1 + l2 * y2 + l3 * y3)
    ys.sort()
    merged = []
    for y in ys:                      # (an edge shared by two triangles is met twice)
        if not merged or y - merged[-1] > 0.02:
            merged.append(y)
    return [(merged[i], merged[i + 1]) for i in range(0, len(merged) - 1, 2)]


def rooms_of(mesh):
    """The rooms of an InnerMesh, in model space: [(x0, x1, z0, z1, floor, ceiling)]."""
    pos, idx, shell = mesh
    tris = [tuple(tuple(pos[v][:3]) for v in t) for t in idx]
    xs, zs = [p[0] for p in pos], [p[2] for p in pos]
    # each triangle listed under the cells its footprint covers, so a line tests only those
    bx, bz = min(xs), min(zs)
    bucket = {}
    for t in tris:
        i0, i1 = int((min(v[0] for v in t) - bx) / CELL), int((max(v[0] for v in t) - bx) / CELL)
        j0, j1 = int((min(v[2] for v in t) - bz) / CELL), int((max(v[2] for v in t) - bz) / CELL)
        for bi in range(i0, i1 + 1):
            for bj in range(j0, j1 + 1):
                bucket.setdefault((bi, bj), []).append(t)
    cells = {}
    i = 0
    x = min(xs) + CELL / 2
    while x < max(xs):
        j = 0
        z = min(zs) + CELL / 2
        while z < max(zs):
            found = spans(bucket.get((i, j), ()), x, z)
            if shell and found:                       # the whole model is the room: its lowest and highest surfaces
                found = [(found[0][0], max(c for _, c in found))]
            for f, c in found:
                if c - f >= MIN_HEIGHT:
                    cells.setdefault((i, j), []).append((f, c))
            z += CELL
            j += 1
        x += CELL
        i += 1
    x0, z0 = min(xs) + CELL / 2, min(zs) + CELL / 2
    seen, rooms = set(), []
    for key, lst in cells.items():
        for span in lst:
            if (key, span) in seen:
                continue
            group, todo = [], [(key, span)]
            seen.add((key, span))
            while todo:
                k, s = todo.pop()
                group.append((k, s))
                for n in ((k[0] + 1, k[1]), (k[0] - 1, k[1]), (k[0], k[1] + 1), (k[0], k[1] - 1)):
                    for t in cells.get(n, ()):
                        if (n, t) not in seen and abs(t[0] - s[0]) <= SAME_FLOOR:
                            seen.add((n, t))
                            todo.append((n, t))
            if len(group) < MIN_CELLS:
                continue
            ii = [k[0] for k, _ in group]
            jj = [k[1] for k, _ in group]
            ceilings = sorted(s[1] for _, s in group)
            rooms.append((x0 + (min(ii) - 0.5) * CELL, x0 + (max(ii) + 0.5) * CELL,
                          z0 + (min(jj) - 0.5) * CELL, z0 + (max(jj) + 0.5) * CELL,
                          min(s[0] for _, s in group), ceilings[int(len(ceilings) * CEILING_SHARE)], len(group)))
    return rooms


def merged(rooms):
    """Rooms of one model whose footprints overlap by at least half the smaller's, as one: both footprints, the lower
    floor, the lower ceiling."""
    rooms = list(rooms)
    changed = True
    while changed:
        changed = False
        for i in range(len(rooms)):
            for j in range(i + 1, len(rooms)):
                a, b = rooms[i], rooms[j]
                w = min(a[1], b[1]) - max(a[0], b[0])
                d = min(a[3], b[3]) - max(a[2], b[2])
                small = min((a[1] - a[0]) * (a[3] - a[2]), (b[1] - b[0]) * (b[3] - b[2]))
                if w > 0 and d > 0 and w * d >= 0.5 * small:
                    rooms[i] = (min(a[0], b[0]), max(a[1], b[1]), min(a[2], b[2]), max(a[3], b[3]),
                                min(a[4], b[4]), min(a[5], b[5]), a[6] + b[6])
                    del rooms[j]
                    changed = True
                    break
            if changed:
                break
    return rooms


def passage(tools, bfres, name):
    """The points of a model's shapes that PASSAGES names; none for any other model."""
    parts = [part for model, part in PASSAGES.values() if model == name]
    if not parts:
        return []
    indices = [i for i, n in model_shapes(tools, bfres) if any(q in n for q in parts)]
    if not indices:
        raise SystemExit(f"pbt-bfres-info.exe: {bfres}: no passage shapes matching {', '.join(parts)}")
    return [p for i in indices for p in shape(tools, bfres, i)[0]]


def extent(parts, bounds, R0):
    """The sides of placed models [(name, t, R, s)] along R0's two level axes and up: ((u0, u1), (v0, v1), (y0, y1))."""
    ax, az = (R0[0][0], R0[2][0]), (-R0[2][0], R0[0][0])     # the box's two axes on (x, z)
    us, vs, ys = [], [], []
    for name, t, R, s in parts:
        lo, hi = bounds[name]
        for k in range(8):
            m = [(hi if k >> i & 1 else lo)[i] * s[i] for i in range(3)]
            x, y, z = (t[i] + sum(R[i][j] * m[j] for j in range(3)) for i in range(3))
            us.append(x * ax[0] + z * ax[1])
            vs.append(x * az[0] + z * az[1])
            ys.append(y)
    return tuple((min(k), max(k)) for k in (us, vs, ys))


def hall(parts, bounds, way=None):
    """One room of a hall's placed models: [(name, t, R, s)], all turned alike, and each model's bounds (lo, hi). way:
    the placed model whose bounds are its passage."""
    R0 = parts[0][2]
    ax, az = (R0[0][0], R0[2][0]), (-R0[2][0], R0[0][0])     # the box's two axes on (x, z)
    us, vs, ys = extent(parts, bounds, R0)
    u, v = (min(us) + max(us)) / 2, (min(vs) + max(vs)) / 2
    strip = {}
    if way:
        pu, pv, _ = extent([way], bounds, R0)
        length = pv[1] - vs[1] if pv[1] - vs[1] > vs[0] - pv[0] else pv[0] - vs[0]
        strip = {"passage": {"length": round(length, 2), "half": round(max(abs(k - u) for k in pu), 2)}}
    return {**strip, "at": [round(u * ax[0] + v * az[0], 2), round(u * ax[1] + v * az[1], 2)],
            "half": [round((max(us) - min(us)) / 2, 2), round((max(vs) - min(vs)) / 2, 2)],
            "turn": round(math.atan2(R0[2][0], R0[0][0]), 4), "floor": round(min(ys), 2), "ceiling": round(max(ys), 2)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("nup", type=Path)
    ap.add_argument("work", type=Path)
    ap.add_argument("tools", type=Path)
    ap.add_argument("maps", nargs="+")
    ap.add_argument("--json", type=Path)
    a = ap.parse_args()
    a.work.mkdir(parents=True, exist_ok=True)
    rf = NupRomfs(a.nup)
    dicts = zsdic.Dictionaries.from_pack(rf.read("Pack/ZsDic.pack.zs"))
    meshes, bounds = {}, {}
    result = {}
    for map_name in a.maps:
        boxes, parts = [], {}
        for name, t, r, s in placements(rf, dicts, map_name):
            if name not in meshes:
                meshes[name] = None
                found = model_file(rf, dicts, name)
                if found:
                    f = a.work / f"{name}.bfres"
                    if not f.exists():
                        f.write_bytes(dicts.decompress(Path(found).name, rf.read(found)))
                    m = inner_mesh(a.tools, f, Path(found).name.removesuffix(".bfres.zs"))
                    meshes[name] = rooms_of(m) if m else None
                    pos = m[0] if m and any(name in h for h in HALLS) else passage(a.tools, f, name)
                    if pos:
                        bounds[name] = tuple([f(p[i] for p in pos) for i in range(3)] for f in (min, max))
            if name in bounds:
                parts[name] = (name, t, rotation(r), s)
            if not meshes[name]:
                continue
            rooms = [r for r in merged(meshes[name]) if min(r[1] - r[0], r[3] - r[2]) / 2 >= MIN_HALF]
            R = rotation(r)
            turn = math.atan2(R[2][0], R[0][0])   # the model's x axis in the world: x' = (cos, sin) on (x, z)
            for x0, x1, z0, z1, f, c, n in rooms:
                mx, mz = (x0 + x1) / 2 * s[0], (z0 + z1) / 2 * s[2]
                wx = t[0] + R[0][0] * mx + R[0][2] * mz
                wz = t[2] + R[2][0] * mx + R[2][2] * mz
                floor, ceiling = t[1] + R[1][1] * f * s[1], t[1] + R[1][1] * (c - TOP_MARGIN) * s[1]
                box = {"at": [round(wx, 2), round(wz, 2)],
                              "half": [round((x1 - x0) / 2 * s[0], 2), round((z1 - z0) / 2 * s[2], 2)],
                              "turn": round(turn, 4), "floor": round(min(floor, ceiling), 2),
                              "top": round(max(floor, ceiling), 2), "from": name}
                if any(all(b[k] == box[k] for k in ("at", "half", "floor", "top")) for b in boxes):
                    continue                          # (a model placed twice in one spot: the map's two files)
                boxes.append(box)
                print(f"{map_name}: {name} room at {boxes[-1]['at']} half {boxes[-1]['half']} turn "
                      f"{math.degrees(turn):.0f} floor {boxes[-1]['floor']} top {boxes[-1]['top']} ({n} cells)")
        for names in HALLS:
            mine = [b for b in boxes if b["from"] in names]
            if not mine:
                continue
            way = next((parts.get(PASSAGES[n][0]) for n in names if n in PASSAGES), None)
            box = {**hall([parts[n] for n in names if n in parts], bounds, way), "top": min(b["top"] for b in mine), "from": names[0]}
            boxes[:] = [b for b in boxes if b["from"] not in names] + [box]
            print(f"{map_name}: {len(mine)} rooms are one hall: {box}")
        result[map_name] = boxes
        print(f"{map_name}: {len(boxes)} rooms")
    rf.close()
    if a.json:
        data = json.loads(a.json.read_text(encoding="utf-8")) if a.json.exists() else {}
        # Some maps have no rooms, but do not clear a map that had rooms in the existing file.
        for map_name, boxes in result.items():
            if not boxes and data.get(map_name):
                raise SystemExit(f"{map_name}: no room boxes extracted; leaving {a.json} unchanged")
        data.update({m: [{k: b[k] for k in ("at", "half", "turn", "floor", "top", "ceiling", "passage") if k in b} for b in v] for m, v in result.items()})
        a.json.write_bytes((json.dumps(data, indent=1) + "\n").encode())


if __name__ == "__main__":
    main()
