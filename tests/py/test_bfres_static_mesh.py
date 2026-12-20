"""Game-free static mesh import: independent synthetic BFRES, actual geometry, bounds and relocations.

No game data. Run the production writer, read its output here, and reject malformed mesh/template inputs.
"""
import argparse
import math
from pathlib import Path
import struct
import subprocess
import sys
import shutil
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def u32_of(data, at):
    return struct.unpack_from('<I', data, at)[0]


def fixture(rigid_lods=False, name_after=False):
    """rigid_lods: Body is rigid with two LODs, laid out as the game's rigid multi-LOD shapes are: one bounding sphere,
    then the LODs' sub-mesh tables right after it (the sphere at 0x760, the tables at 0x770 and 0x778).
    name_after: the file's name is past the data, before the relocation table, as a skin's rename puts it when the string
    pool has no room: the header's 64-bit pointer (0x20) and its 32-bit offset (0x10, in no relocation table) name it."""
    end = 0x3140 if name_after else 0x3120
    b = bytearray(end)
    ptrs = [[] for _ in range(6)]
    def w(fmt, at, *v): struct.pack_into('<' + fmt, b, at, *v)
    def ptr(at, value, section=0):
        w('Q', at, value)
        ptrs[section].append(at)
    b[:8] = b'FRES    '
    w('IHH', 8, 0xa0400, 0xfeff, 12)
    ptr(0x28, 0x100)
    ptr(0xb0, 0x780)
    ptr(0xa8, 0x3000, 4)
    b[0x100:0x104] = b'FMDL'
    ptr(0x118, 0x180)
    ptr(0x120, 0x500)
    ptr(0x128, 0x400)
    ptr(0x138, 0x280)
    w('3H', 0x168, 1, 2, 1)
    b[0x180:0x184] = b'FSKL'
    ptr(0x190, 0x200)
    ptr(0x198, 0x260)
    ptr(0x1a0, 0x330)
    w('H', 0x1b8, 1)
    w('H', 0x1ba, 1)
    w('12f', 0x330, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
    w('h', 0x222, -1)
    w('3f', 0x230, 1, 1, 1)
    w('f', 0x248, 1)
    b[0x280:0x284] = b'FMAT'
    for i, name in enumerate(('Body', 'Hidden')):
        s, m, sub = 0x400 + 0x60 * i, 0x660 + 0x38 * i, 0x700 + 8 * i
        lods = [(m, sub)]
        if rigid_lods and i == 0:
            lods = [(0xc00, 0x770), (0xc38, 0x778)]
        b[s:s+4] = b'FSHP'
        ptr(s + 16, 0x500)
        ptr(s + 24, lods[0][0])
        ptr(s + 32, 0x270)
        ptr(s + 56, 0xc80 if rigid_lods and i == 0 else 0x720)
        ptr(s + 64, 0x760)
        if rigid_lods and i == 0:
            w('HBB', s + 0x58, 0, 0, len(lods))
        else:
            w('HBB', s + 0x58, 1, 4, 1)
        for m, sub in lods:
            ptr(m, sub)
            ptr(m + 8, 0x3000, 4)
            ptr(m + 24, 0x790)
            w('4IH', m + 0x24, 3, 1, 3, 0, 1)
            w('II', sub, 0, 3)
    b[0x500:0x504] = b'FVTX'
    ptr(0x508, 0x580)
    ptr(0x518, 0x3000, 4)
    ptr(0x530, 0x620)
    ptr(0x538, 0x630)
    w('IBBHIB', 0x548, 0x1000, 6, 1, 0, 3, 0 if rigid_lods else 4)
    w('I', 0x620, 96)
    w('I', 0x630, 32)
    w('I', 0x790, 6)
    w('II', 0x780, 0, 0x2000)
    ptr(0x788, 0x1000, 1)
    pool = 0x800
    b[pool:pool+4] = b'_STR'
    strings, at = {}, pool + 0x18
    for s in ('Template', 'Root', 'Body', 'Hidden', 'Mat', '_p0', '_n0', '_t0', '_u0', '_i0', '_w0'):
        strings[s] = at
        raw = struct.pack('<H', len(s)) + s.encode() + b'\0'
        b[at:at+len(raw)] = raw
        at = (at + len(raw) + 1) & ~1
    for loc, s in ((0x20, 'Template'), (0x108, 'Template'), (0x200, 'Root'), (0x288, 'Mat'),
                   (0x408, 'Body'), (0x468, 'Hidden')):
        if name_after and loc == 0x20:
            raw = struct.pack('<H', 7) + b'Renamed\0'
            b[0x3120:0x3120+len(raw)] = raw
            ptr(0x20, 0x3120)
            w('I', 0x10, 0x3122)
            continue
        ptr(loc, strings[s])
    for i, (name, fmt, offset) in enumerate((('_p0', 0x1805, 0), ('_n0', 0xe02, 12), ('_t0', 0xe02, 16),
                                           ('_u0', 0x1201, 20), ('_i0', 0xb03, 24), ('_w0', 0xb01, 28))):
        ptr(0x580 + 16 * i, strings[name])
        w('4H', 0x588 + 16 * i, fmt, 0, offset, 0)
    ptr(0xd0, pool + 0x14)
    w('I', 0xd8, at - pool)
    w('H', 0xdc, 1)
    w('I', pool + 8, end - pool)
    w('I', pool + 16, len(strings))
    w('I', 0x18, end)
    b += struct.pack('<4sIII', b'_RLT', end, 6, 0)
    first = 0
    for i, (pos, size) in enumerate(((0, at), (0x1000, 0x1000), (0x2000, 0x1000), (0x3000, 0), (0x3000, 0x120), (end, 0))):
        b += struct.pack('<QIIii', 0, pos, size, first, len(ptrs[i]))
        first += len(ptrs[i])
    for locs in ptrs:
        for loc in locs:
            b += struct.pack('<IHBB', loc, 1, 1, 0)
    w('I', 0x1c, len(b))
    return b


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--tool', type=Path, help='path to a built cargo example mesh-tool')
    a = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='static-mesh-') as td:
        tmp = Path(td)
        cmd = [str(a.tool.resolve())] if a.tool else ['cargo','run','--quiet','-p','content','--example','mesh-tool','--']
        original = fixture()
        verts = [(0, 0, 0), (2, 0, 0), (0, 3, 0)]
        mesh = bytearray(struct.pack('<8sII', b'LSMESH1\0', 3, 3))
        for i, pos in enumerate(verts):
            mesh += struct.pack('<12f', *pos, 0, 0, 1, 1, 0, 0, -1, i / 2, .25)
        mesh += struct.pack('<3I', 2, 0, 1)
        def run(template, source):
            (tmp / 'in').write_bytes(template)
            (tmp / 'mesh').write_bytes(source)
            result = subprocess.run([*cmd, str(tmp / 'in'), str(tmp / 'mesh'), 'Body', str(tmp / 'out')], capture_output=True, text=True, cwd=ROOT)
            if result.returncode not in (0, 1):
                raise RuntimeError(result.stderr)
            return 'ok' if result.returncode == 0 else 'refused:' + result.stderr
        assert run(original, mesh) == 'ok'
        made = (tmp / 'out').read_bytes()
        u32 = lambda at: struct.unpack_from('<I', made, at)[0]
        u64 = lambda at: struct.unpack_from('<Q', made, at)[0]
        assert len(made) == len(original) + 4096
        assert u32(0x18) == 0x4120 and u32(0x1c) == len(made)
        assert u64(0xa8) == 0x4000 and u64(0x518) == 0x4000 and u64(0x788) == 0x1000
        assert u32(0x784) == 0x3000
        assert u32(0x660 + 44) == 3 and u32(0x698 + 44) == 0
        assert made[0x45a] == 4 and made[0x554] == 4, 'preserve the material shader skinning layout'
        assert struct.unpack_from('<3I', made, 0x3000) == (2, 0, 1)
        for i, pos in enumerate(verts):
            assert struct.unpack_from('<3f', made, 0x3010 + 32 * i) == pos
            assert struct.unpack_from('<2H', made, 0x3010 + 32 * i + 20) == (round(i / 2 * 65535), round(.25 * 65535))
        assert struct.unpack_from('<6f', made, 0x720) == (1, 1.5, 0, 1, 1.5, 0)
        assert abs(struct.unpack_from('<f', made, 0x76c)[0] - math.sqrt(3.25)) < 1e-6
        assert made[0x280:0x330] == original[0x280:0x330], 'material data must remain unchanged'
        assert made[0x180:0x258] == original[0x180:0x258], 'skeleton must remain unchanged'
        rigid = bytearray(original)
        struct.pack_into('<HB', rigid, 0x458, 0, 0)
        rigid[0x554] = 0
        assert run(rigid, mesh) == 'ok'
        # A template whose first matrix belongs to an animated child: bind the imported mesh to Root while preserving
        # the child's transform and the shader's original four-weight layout. Also exercise a one-weight rigid matrix.
        for weights in (4, 1):
            skinned = bytearray(original)
            skinned[0xa00:0xa58] = skinned[0x200:0x258]
            skinned[0xa58:0xab0] = skinned[0x200:0x258]
            struct.pack_into('<Q', skinned, 0x190, 0xa00)
            struct.pack_into('<3H', skinned, 0x1b8, 2, 1 if weights == 4 else 0, 1 if weights == 1 else 0)
            struct.pack_into('<hh', skinned, 0xa24, -1, -1)
            struct.pack_into('<hh', skinned, 0xa7c, 0 if weights == 4 else -1, 0 if weights == 1 else -1)
            struct.pack_into('<3f', skinned, 0xaa4, 2, 3, 4)
            struct.pack_into('<H', skinned, 0x260, 1)
            struct.pack_into('<H', skinned, 0x270, 1)
            struct.pack_into('<f', skinned, 0x33c, -2)
            skinned[0x45a] = skinned[0x554] = weights
            assert run(skinned, mesh) == 'ok'
            rebound = (tmp / 'out').read_bytes()
            assert struct.unpack_from('<H', rebound, 0x260)[0] == 0
            assert struct.unpack_from('<H', rebound, 0x270)[0] == 0
            assert struct.unpack_from('<h', rebound, 0xa24 if weights == 4 else 0xa26)[0] == 0
            assert struct.unpack_from('<h', rebound, 0xa7c if weights == 4 else 0xa7e)[0] == -1
            assert struct.unpack_from('<3f', rebound, 0xaa4) == (2, 3, 4)
            if weights == 4:
                assert struct.unpack_from('<12f', rebound, 0x330) == (1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0)
        # A rigid shape with two LODs: its one sphere holds the mesh's bounds, and the sub-mesh tables after it keep
        # each LOD's draw (a sphere written per LOD once overwrote them: the table vanished up close in the game).
        assert run(fixture(rigid_lods=True), mesh) == 'ok'
        lodded = (tmp / 'out').read_bytes()
        assert struct.unpack_from('<4I', lodded, 0x770) == (0, 3, 0, 3), 'each LOD draws the imported triangle'
        assert u32_of(lodded, 0xc00 + 44) == 3 and u32_of(lodded, 0xc38 + 44) == 3
        assert struct.unpack_from('<3f', lodded, 0x760) == (1, 1.5, 0)
        assert abs(struct.unpack_from('<f', lodded, 0x76c)[0] - math.sqrt(3.25)) < 1e-6
        assert struct.unpack_from('<6f', lodded, 0xc80 + 48) == (1, 1.5, 0, 1, 1.5, 0), 'the second LOD has its boxes'
        # A mesh with another index count than the template's 3 (two triangles, six indices): every draw of the chosen
        # shape takes the new count, in its mesh record, its sub-mesh table and its index buffer's size.
        quad = bytearray(struct.pack('<8sII', b'LSMESH1\0', 4, 6))
        for i, pos in enumerate(((0, 0, 0), (2, 0, 0), (0, 3, 0), (2, 3, 0))):
            quad += struct.pack('<12f', *pos, 0, 0, 1, 1, 0, 0, -1, i % 2, i // 2)
        quad += struct.pack('<6I', 0, 1, 2, 2, 1, 3)
        assert run(original, quad) == 'ok'
        six = (tmp / 'out').read_bytes()
        assert u32_of(six, 0x660 + 0x2c) == 6 and u32_of(six, 0x790) == 24, 'the record and the buffer size take six'
        assert struct.unpack_from('<6I', six, 0x3000) == (0, 1, 2, 2, 1, 3)
        assert struct.unpack_from('<2I', six, 0x700) == (0, 6), 'the sub-mesh table draws six indices'
        assert u32_of(six, 0x698 + 0x2c) == 0 and struct.unpack_from('<2I', six, 0x708) == (0, 0), 'Hidden draws none'
        assert run(fixture(rigid_lods=True), quad) == 'ok'
        six = (tmp / 'out').read_bytes()
        assert struct.unpack_from('<4I', six, 0x770) == (0, 6, 0, 6), 'each LOD draws the six indices'
        assert u32_of(six, 0xc00 + 0x2c) == 6 and u32_of(six, 0xc38 + 0x2c) == 6
        # The file's name past the data (a skin's rename with no room in the pool): both of the header's references to
        # it move with it, the 32-bit one too.
        named = fixture(name_after=True)
        assert run(named, mesh) == 'ok'
        moved = (tmp / 'out').read_bytes()
        name_at = struct.unpack_from('<Q', moved, 0x20)[0]
        assert name_at == 0x3120 + 4096 and moved[name_at + 2:name_at + 9] == b'Renamed'
        assert u32_of(moved, 0x10) == name_at + 2, 'the header\'s 32-bit name offset follows the name'
        bad_sources = [mesh[:8], mesh[:-1], mesh + b'x']
        for off, fmt, value in ((8, 'I', 200001), (12, 'I', 2), (16, 'f', math.nan), (16, 'f', math.inf), (len(mesh) - 4, 'I', 3)):
            bad = bytearray(mesh)
            struct.pack_into('<' + fmt, bad, off, value)
            bad_sources.append(bad)
        for bad in bad_sources:
            assert run(original, bad).startswith('refused:')
        # (a root rotation that is no turn: a quaternion's w must be 1 or -1, a NaN fails; Euler angles have no w)
        for off, fmt, value in ((0x588, 'H', 0xffff), (0x230, 'f', 2), (0x678, 'Q', len(original) + 1),
                                (0x198, 'Q', len(original) + 1), (0x248, 'f', 0), (0x248, 'f', math.nan)):
            bad = bytearray(original)
            struct.pack_into('<' + fmt, bad, off, value)
            assert run(bad, mesh).startswith('refused:'), off
        euler = bytearray(original)
        struct.pack_into('<I', euler, 0x22c, 1 << 12)
        struct.pack_into('<f', euler, 0x248, 0)
        assert run(euler, mesh) == 'ok', 'Euler angles have no w'
    print('PASS: static mesh geometry, bounds, disabled draws, index counts, material/skeleton preservation, relocations, '
          'the header\'s name offset, root rotations and invalid inputs')


class StaticMesh(unittest.TestCase):
    """The suite's entry (tests/test.py runs tests/py/test_*.py): the script's checks, through cargo's mesh-tool example.
    Skipped where cargo is not on the path; `python -I tests/py/test_bfres_static_mesh.py --tool <mesh-tool>` runs them
    on a built tool."""

    def test_static_mesh_import(self):
        if shutil.which('cargo') is None:
            self.skipTest('cargo is not on the path')
        sys.argv = [sys.argv[0]]
        main()


if __name__ == '__main__':
    main()
