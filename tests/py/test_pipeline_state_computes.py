# scripts/pipeline_states.py's compute records (#14's lists): layout, describe, merge, the checks that stop it, and a
# sent list taken only when it is exactly a list. The game's side: gpu/vk/tests/pipeline/pipeline_state_computes.cpp.
from tests.py import support
from tests.py.support import ROOT
import contextlib
import io
import os
import re
import struct
import subprocess
import sys
import tempfile
import unittest

TOOL = ROOT / "scripts" / "pipeline_states.py"
K1, K2, K3 = 0x1111222233334444, 0xAAAABBBBCCCCDDDD, 0x0123456789ABCDEF

def load(name, path):
    return support.load(path, name)

def stops(fn, *args):
    try:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            fn(*args)
    except SystemExit as e:
        return str(e)
    return None

def graphics(tool, vs, fs=0):
    r = bytearray(tool.SIZE2)
    struct.pack_into("<QQ", r, 0, vs, fs)
    struct.pack_into("<4I", r, 44, 3, 1, 1, 0)   # (topology, one target, one sample, no depth)
    return bytes(r)

def check_tool(tool, draw):
    if not re.search(r"static constexpr uint32_t kCompute = %d;" % tool.COMPUTE, draw):
        raise SystemExit("the back end's StateRec2::kCompute and the tool's COMPUTE differ")
    if not re.search(r"uint8_t questions\[32\];\s*uint32_t kind;[^\n]*\n\s*uint32_t pad;", draw) or tool.KIND_AT != tool.SIZE2 - 8:
        raise SystemExit("StateRec2's kind is not the record's second last word, where the tool reads it")
    c = tool.compute_record(K1)
    if len(c) != tool.SIZE2 or c[:8] != struct.pack("<Q", K1) or c[tool.KIND_AT:] != struct.pack("<II", 1, 0) or any(c[8:tool.KIND_AT]):
        raise SystemExit("a compute record is not its key, its kind and zeros")
    g = graphics(tool, 5, 6)
    if tool.kind(c) != tool.COMPUTE or tool.kind(g) != 0 or tool.kind(bytes(tool.SIZE)) != 0:
        raise SystemExit("kind(): a compute record, a version 2 pipeline, a version 1 record")
    recs = [g, c, tool.compute_record(K2), c]
    if tool.compute_keys(recs) != [K1, K2] or tool.compute_keys([g]) != []:
        raise SystemExit("compute_keys: each program once, in order")
    said = tool.describe(tool.unique([recs]))
    if "3 pipelines (compute 2, graphics 1) of 3 programs" not in said:
        raise SystemExit("describe: %s" % said)
    more = bytearray(c)
    struct.pack_into("<I", more, 52, 1)   # (a sample count: a compute record has none)
    unknown = bytearray(g)
    struct.pack_into("<I", unknown, tool.KIND_AT, 7)
    for bad, why in ((bytes(more), "holds more than its key"), (tool.compute_record(0), "holds more than its key"),
                     (bytes(unknown), "kind 7")):
        if why not in (stops(tool.check_kinds, [g, bad], "x") or ""):
            raise SystemExit("check_kinds let through a record that %s" % why)
    if stops(tool.check_kinds, recs, "x") is not None:
        raise SystemExit("check_kinds stopped on records the game writes")
    with tempfile.TemporaryDirectory() as d:
        v1 = bytearray(tool.SIZE)
        struct.pack_into("<QQ", v1, 0, 1, 2)
        struct.pack_into("<6I", v1, 40, 0, 3, 1, 1, 0, 0)
        struct.pack_into("<I", v1, 64, 37)   # (RGBA8)
        a, b, old, out, bad = (os.path.join(d, n) for n in ("a.bin", "b.bin", "old.bin", "out.bin.xz", "bad.bin"))
        open(old, "wb").write(tool.MAGIC + struct.pack("<I", tool.SIZE) + bytes(v1))
        tool.write(a, [g, c])
        tool.write(b, [tool.compute_record(K2), c])
        ran = subprocess.run([sys.executable, "-I", str(TOOL), "--out", out, old, a, b], capture_output=True, text=True)
        if ran.returncode:
            raise SystemExit(ran.stdout + ran.stderr)
        merged = tool.read(out)
        if tool.load(out)[:8] != tool.MAGIC2 or merged[1:] != [g, c, tool.compute_record(K2)] or len(merged) != 4:
            raise SystemExit("merge: %d records, expected the version 1 pipeline converted, the pipeline and the two programs" % len(merged))
        ran = subprocess.run([sys.executable, "-I", str(TOOL), "--check", out], capture_output=True, text=True)
        if ran.returncode or "compute 2" not in ran.stdout:
            raise SystemExit("--check of a list with compute records: %s%s" % (ran.stdout, ran.stderr))
        open(bad, "wb").write(tool.MAGIC2 + struct.pack("<I", tool.SIZE2) + g + bytes(more))
        ran = subprocess.run([sys.executable, "-I", str(TOOL), "--check", bad], capture_output=True, text=True)
        if not ran.returncode or "holds more than its key" not in ran.stderr:
            raise SystemExit("--check let through a compute record that holds more than its key")
        src = os.path.join(d, "sources")
        fields = {"Who": "a test", "GPU and driver": "none", "Build": "none", "Settings": "none", "Route": "none"}
        with contextlib.redirect_stdout(io.StringIO()):
            tool.tour(src, [a], fields)
            tool.contribute(src, "someone-played", [b], fields)
            recs = tool.check_sources(src)
        if recs != [g, c, tool.compute_record(K2)]:
            raise SystemExit("the sources' merge: %d records, expected the tour's two and the contributed list's new program" % len(recs))
        if tool.read(os.path.join(src, tool.CONTRIB, "someone-played" + tool.EXT)) != [tool.compute_record(K2), c]:
            raise SystemExit("a contributed list keeps its own records, the tour's too (the tour's list is replaced whole)")
        os.makedirs(os.path.join(d, tool.SOURCES[0]))
        os.replace(src, os.path.join(d, *tool.SOURCES))
        src = os.path.join(d, *tool.SOURCES)
        many = [tool.compute_record(k) for k in range(1, tool.COMPUTE_MOST + 1)]
        path = os.path.join(src, tool.CONTRIB, "too-many" + tool.EXT)
        tool.write(path, many)
        tool.write_note(tool.note_path(path), "too-many", fields, many)
        said = stops(tool.check_sources, src) or ""
        if "more than COMPUTE_MOST" not in said or "Nothing is dropped" not in said:
            raise SystemExit("check let through a shipped list that names %d compute programs" % (tool.COMPUTE_MOST + 2))
        with contextlib.redirect_stdout(io.StringIO()):
            kept = len(tool.compute_keys(tool.merged(src)))
        if kept != tool.COMPUTE_MOST + 2:
            raise SystemExit("the merge dropped compute programs")

def check_sent(tool):
    g, c = graphics(tool, 5, 6), tool.compute_record(K1)
    head2 = tool.MAGIC2 + struct.pack("<I", tool.SIZE2)
    more = bytearray(c)
    struct.pack_into("<I", more, 52, 1)
    unknown = bytearray(g)
    struct.pack_into("<I", unknown, tool.KIND_AT, 2)
    v1 = bytearray(tool.SIZE)
    struct.pack_into("<QQ", v1, 0, 1, 2)
    struct.pack_into("<6I", v1, 40, 0, 3, 1, 1, 0, 0)
    struct.pack_into("<I", v1, 64, 37)
    xz = tool.compress(head2 + g + c)
    bad = {
        "cut short in a record": (head2 + g + c[:-1], "cut short"),
        "cut short in a compute record's key": (head2 + g + c[:4], "cut short"),
        "bytes after the last record": (head2 + g + c + b"\0", "cut short"),
        "a kind no build knows": (head2 + g + bytes(unknown), "kind 2"),
        "a compute record with more than its key": (head2 + bytes(more), "holds more than its key"),
        "a compute record with no key": (head2 + tool.compute_record(0), "holds more than its key"),
        "more compute programs than the game has":
            (head2 + b"".join(tool.compute_record(k) for k in range(1, tool.SENT_COMPUTE_MOST + 2)), "more than the game has"),
        "another version": (b"HKSTATE3" + struct.pack("<I", tool.SIZE2) + g, "not a pipeline state list"),
        "another record size": (tool.MAGIC2 + struct.pack("<I", 560) + bytes(560), "not a pipeline state list"),
        "no records": (head2, "holds no pipelines"),
        "not a list": (b"PK\x03\x04" + bytes(600), "not a pipeline state list"),
        "nothing": (b"", "not a pipeline state list"),
        "an xz file cut short": (xz[:-8], "damaged xz"),
        "an xz file with more after it": (xz + b"more", "damaged xz"),
        "an xz file of something else": (tool.compress(b"x" * 4000), "not a pipeline state list"),
    }
    good = {
        "pipelines and programs": (head2 + g + c + tool.compute_record(K2), 3),
        "the same program twice": (head2 + c + g + c, 2),   # (folded: each record once)
        "a list from before the kinds": (head2 + g + graphics(tool, 7, 8), 2),
        "a version 1 list": (tool.MAGIC + struct.pack("<I", tool.SIZE) + bytes(v1), 1),
        "an xz list": (xz, 2),
    }
    fields = {"Who": "a test", "GPU and driver": "none", "Build": "none", "Settings": "none", "Route": "none"}
    with tempfile.TemporaryDirectory() as d:
        src, sent = os.path.join(d, "sources"), os.path.join(d, "sent.bin")
        contrib = os.path.join(src, tool.CONTRIB)
        for name, (data, why) in bad.items():
            open(sent, "wb").write(data)
            said = stops(tool.contribute, src, "someone", [sent], fields)
            if why not in (said or ""):
                raise SystemExit("add took a sent list that is %s (%s)" % (name, said))
            if os.path.isdir(contrib) and os.listdir(contrib):
                raise SystemExit("add wrote %s for a sent list that is %s" % (os.listdir(contrib), name))
            ran = subprocess.run([sys.executable, "-I", str(TOOL), "--check", sent], capture_output=True, text=True)
            if not ran.returncode or why not in ran.stderr:
                raise SystemExit("--check took a sent list that is %s: %s%s" % (name, ran.stdout, ran.stderr))
        most = tool.SENT_MOST
        try:
            tool.SENT_MOST = 64 * tool.SIZE2
            big = head2 + b"".join(graphics(tool, k, 1) for k in range(1, 400))
            for name, data in (("a file larger than a list", big), ("an xz file that unpacks to more than a list", tool.compress(big))):
                open(sent, "wb").write(data)
                if len(data) > tool.SENT_MOST and name.startswith("an xz"):
                    raise SystemExit("the test's xz file is not smaller than the limit")
                said = stops(tool.contribute, src, "someone", [sent], fields)
                if "more than a pipeline state list holds" not in (said or "") or (os.path.isdir(contrib) and os.listdir(contrib)):
                    raise SystemExit("add took %s (%s)" % (name, said))
        finally:
            tool.SENT_MOST = most
        with open(sent, "wb") as f:   # (the real limit, on a file with nothing in it: a hole of that size, never read)
            f.truncate(tool.SENT_MOST + 1)
        if "more than a pipeline state list holds" not in (stops(tool.read_sent, sent) or ""):
            raise SystemExit("a sent file past %d bytes was read" % tool.SENT_MOST)
        if "no such file" not in (stops(tool.read_sent, os.path.join(d, "none.bin")) or ""):
            raise SystemExit("a sent list that is not there")
        for i, (name, (data, n)) in enumerate(good.items()):
            open(sent, "wb").write(data)
            if stops(tool.contribute, src, "sender-%d" % i, [sent], fields) is not None:
                raise SystemExit("add refused a sent list that is %s" % name)
            got = tool.read(os.path.join(contrib, "sender-%d%s" % (i, tool.EXT)), strict=True) if i in (0, 3) else None
            if got is not None and len(got) != n:
                raise SystemExit("add of %s: %d records, expected %d" % (name, len(got), n))
        with contextlib.redirect_stdout(io.StringIO()):
            recs = tool.check_sources(src)
        if len(recs) != 5 or tool.compute_keys(recs) != [K1, K2]:
            raise SystemExit("the sent lists' merge: %d records, programs %s" % (len(recs), tool.compute_keys(recs)))

class PipelineStateComputes(unittest.TestCase):
    def setUp(self):
        self.tool = load("pipeline_states", TOOL)

    def test_tool_and_sources(self):
        draw = (ROOT / "gpu" / "vk" / "vk_draw.cpp").read_text(encoding="utf-8")
        check_tool(self.tool, draw)

    def test_sent_lists(self):
        check_sent(self.tool)
