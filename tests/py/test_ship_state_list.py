# The pipeline state list a release ships (merged from the sources in assets/pipeline_states/): the repository's
# sources read, and every release path carries them.
from tests.py import support
from tests.py.support import ROOT
import lzma
import shutil
import struct
import tempfile
import unittest
from pathlib import Path

def load(name, path):
    return support.load(path, name)

class ShippedList(unittest.TestCase):
    def setUp(self):
        self.tool = load("pipeline_states", ROOT / "scripts" / "pipeline_states.py")
        self.src = ROOT.joinpath(*self.tool.SOURCES)
        self.tmp = Path(tempfile.mkdtemp(prefix="longshot-ship-states-"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def fake_list(self, n, magic=None):
        return lzma.compress((magic or self.tool.MAGIC) + struct.pack("<I", self.tool.SIZE) + b"".join(
            struct.pack("<Q", i + 1) + bytes(self.tool.SIZE - 8) for i in range(n)))

    def fake_sources(self, d, data):
        c = d / self.tool.CONTRIB
        c.mkdir(parents=True)
        (c / ("someone" + self.tool.EXT)).write_bytes(data)
        try:
            n = len(self.tool.parse(lzma.decompress(data), "fake"))
        except (lzma.LZMAError, SystemExit):
            n = 0
        self.tool.write_note(str(c / "someone.md"), "someone", {k: "x" for k in self.tool.FIELDS}, [b""] * n)

    def test_committed_sources_read(self):
        self.assertTrue(self.src.is_dir(), "assets/pipeline_states/ is not in the repository")
        paths = self.tool.sources(str(self.src))
        self.assertTrue(paths)
        for p in paths:
            self.assertEqual(Path(p).read_bytes()[:6], self.tool.XZ_MAGIC, "%s is not xz-compressed" % p)
        recs = self.tool.check_sources(str(self.src))
        self.assertGreater(len(recs), 0)
