# The pipeline state list (scripts/pipeline_states.py): its layout and magics are the back end's (vk_draw.cpp) and the
# builder's, version 1 records convert to version 2 by vk_formats.cpp's table, lists merge (also into .xz).
import re
import struct
import subprocess
import sys
import unittest
from pathlib import Path

from tests.py.support import ROOT, load, tmpdir

TOOL = ROOT / "scripts" / "pipeline_states.py"
tool = load("scripts/pipeline_states.py")
DRAW = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")


def vulkan_headers():
    return load("tests/test.py", "ls_test_driver").tools()["LS_VULKAN_HEADERS"]


def v1(colors, depth, mesh=0, topo=3, task=0, answers=()):
    r = bytearray(tool.SIZE)
    struct.pack_into("<4Q", r, 0, 0x11, 0x22, task, 0)
    struct.pack_into("<Q", r, 32, tool.answers_hash(answers))
    struct.pack_into("<6I", r, 40, mesh, topo, len(colors), 1, depth, 1 if depth else 0)
    struct.pack_into("<%dI" % len(colors), r, 64, *colors)
    struct.pack_into("<II", r, 388, len(answers), 0)
    struct.pack_into("<%dI" % len(answers), r, 396, *answers)
    return bytes(r)


def v2_fields(r):
    f = tool._V2.unpack(r)
    return {"variant": f[4], "mesh": f[5], "topo": f[6], "n": f[7], "has_depth": f[9], "depth": f[10], "color": f[11:19],
            "view": f[19:27], "answers": f[91:91 + f[89]]}


def rec(vs, fs, topo):
    r = bytearray(tool.SIZE)
    struct.pack_into("<QQ", r, 0, vs, fs)
    struct.pack_into("<I", r, 44, topo)
    return bytes(r)


class PipelineStates(unittest.TestCase):
    def merge(self, *args):
        r = subprocess.run([sys.executable, "-I", str(TOOL), *map(str, args)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout

    def test_layout_is_the_back_ends_and_the_builders(self):
        for name, size in (("StateRec", tool.SIZE), ("StateRec2", tool.SIZE2)):
            self.assertRegex(DRAW, r"static_assert\(sizeof\(%s\) == %d\b" % (name, size))
        for name, want in (("kStateMagic", tool.MAGIC), ("kStateMagic2", tool.MAGIC2)):
            magic = re.search(r"%s\[8\] = \{([^}]*)\}" % name, DRAW).group(1)
            self.assertEqual("".join(re.findall(r"'(.)'", magic)).encode(), want)
        rust = (ROOT / "builder/crates/build-assets/src/pipelines.rs").read_text(encoding="utf-8")
        for const in ('MAGIC1: &[u8; 8] = b"%s"' % tool.MAGIC.decode(), 'MAGIC2: &[u8; 8] = b"%s"' % tool.MAGIC2.decode(),
                      "SIZE1: usize = %d;" % tool.SIZE, "SIZE2: usize = %d;" % tool.SIZE2):
            self.assertIn("pub const " + const, rust)
        self.assertIn("longshot_pipeline_states_shipped.bin", DRAW)

    def test_v1_table_is_vk_formats(self):
        formats = (ROOT / "gpu/vk/vk_formats.cpp").read_text(encoding="utf-8")
        nvn_h = (ROOT / "gpu/render/nvn_api.h").read_text(encoding="utf-8")
        nvn = {m.group(1): int(m.group(2), 0) for m in re.finditer(r"(NVN_FORMAT_\w+)\s*=\s*(0x[0-9a-fA-F]+|\d+)", nvn_h)}
        to_vk = {nvn[n]: v for n, v in re.findall(r"case (NVN_FORMAT_\w+):\s*return \{(?:\w+\(\) \? )?(VK_FORMAT_\w+)(?:,| :)",
                                                  formats)}
        headers = vulkan_headers()
        core = (Path(headers) / "vulkan" / "vulkan_core.h").read_text(encoding="utf-8") if headers else None
        for vk_value, nvn_value in tool.V1_NVN.items():
            name = to_vk.get(nvn_value)
            self.assertTrue(name and "BLOCK" not in name, hex(nvn_value))
            if core:
                self.assertEqual(int(re.search(r"\b%s = (\d+)," % name, core).group(1)), vk_value)
        self.assertEqual(len(tool.V1_NVN), len({v for v in to_vk.values() if "BLOCK" not in v}))

    def test_v1_to_v2(self):
        a = tool.v1_to_v2(v1([122, 97], 126))
        f = v2_fields(a)
        self.assertEqual((f["color"][:2], f["view"][:2], f["depth"], f["has_depth"]), ((0x3f, 0x29), (0x3f, 0x29), 0x34, 1))
        self.assertIsNone(tool.v1_to_v2(v1([1000156000], 0)))
        frag_fb, frag, mesh_ans = (2 << 28) | (1 << 12) | 2, (1 << 28) | (1 << 12) | 2, 1
        fb = v2_fields(tool.v1_to_v2(v1([37], 0, mesh=1, topo=0, answers=(mesh_ans, frag_fb))))
        native = v2_fields(tool.v1_to_v2(v1([37], 0, mesh=1, topo=3, answers=(mesh_ans, frag))))
        self.assertEqual(fb, native)
        self.assertEqual((fb["topo"], fb["answers"]), (3, (mesh_ans, frag)))
        self.assertIsNone(tool.v1_to_v2(v1([37], 0, mesh=1, topo=0)))
        d = tmpdir(self)
        p1, p2, out = d / "v1.bin", d / "v2.bin", d / "out.bin"
        p1.write_bytes(tool.MAGIC + struct.pack("<I", tool.SIZE) + v1([122, 97], 126) + v1([1000156000], 0))
        p2.write_bytes(tool.MAGIC2 + struct.pack("<I", tool.SIZE2) + a)
        self.assertIn("1 version 1 pipelines not converted", self.merge("--out", out, p1, p2))
        self.assertEqual(tool.load(str(out))[:8], tool.MAGIC2)
        self.assertEqual(tool.read(str(out)), [a])
        self.assertIn("1 version 1 pipelines not converted", self.merge("--v2", "--out", out, p1))
        self.assertEqual(tool.read(str(out)), [a])

    def test_merge_and_xz(self):
        d = tmpdir(self)
        head = tool.MAGIC + struct.pack("<I", tool.SIZE)
        (d / "a.bin").write_bytes(head + rec(1, 2, 3) + rec(1, 2, 4))
        (d / "b.bin").write_bytes(head + rec(1, 2, 4) + rec(5, 0, 3))
        self.merge("--out", d / "out.bin", d / "a.bin", d / "b.bin")
        merged = tool.read(str(d / "out.bin"))
        self.assertEqual(merged, [rec(1, 2, 3), rec(1, 2, 4), rec(5, 0, 3)])
        self.merge("--out", d / "out.bin.xz", d / "out.bin")
        self.assertEqual((d / "out.bin.xz").read_bytes()[:6], tool.XZ_MAGIC)
        self.assertEqual(tool.read(str(d / "out.bin.xz")), merged)
