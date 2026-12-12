# scripts/re.py on fake windows (no game, no builder).
from tests.py.support import ROOT, load
import hashlib
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

re_tools = load(ROOT / "scripts" / "re.py", "re_tools")

MAIN, A, B, C = 0x80001000, 0x80002000, 0x80003000, 0x80004000
FACTS = {
    "functions": [f"{MAIN:x}\t4\t0\tmain\t{MAIN:x}-{MAIN + 16:x}", f"{A:x}\t3\t0\tmain\t{A:x}-{A + 12:x}",
                  f"{B:x}\t3\t0\tmain\t{B:x}-{B + 12:x}", f"{C:x}\t8\t1\tmain\t{C:x}-{C + 32:x}"],
    "calls": [f"{MAIN:x}\t{MAIN:x}\tbl\t{A:x}\t0", f"{MAIN:x}\t{MAIN + 4:x}\tbl\t{B:x}\t0",
              f"{A:x}\t{A + 8:x}\ttail\t{C:x}\t0", f"{B:x}\t{B + 4:x}\tvcall\t0\t18"],
    "refs": [f"{A:x}\t{A + 4:x}\taddr\t90001000", f"{C:x}\t{C:x}\tload\t90002000"],
    "consts": [f"{C:x}\t{C:x}\tdata4\t3f800000", f"{C:x}\t{C + 4:x}\timm\t123", f"{B:x}\t{B:x}\tmov\tffffffffffffffff"],
    "strings": ['90001000\t"Hello"'],
    "pointers": [f"90000000\t{B:x}\t90000000\t0", f"90000008\t{C:x}\t90000000\t8"],
    "symbols": [f"{MAIN:x}\tnnMain"],
    "stores": [f"{C:x}\t{C + 8:x}\t1", f"{C:x}\t{C + 0x10:x}\t2", f"{C:x}\t{C + 0x18:x}\t1"],
}

def write_facts(folder):
    for name, lines in FACTS.items():
        (Path(folder) / f"{name}.tsv").write_text("".join(line + "\n" for line in lines), encoding="utf-8")

class Index(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="re-index-")
        write_facts(cls.tmp.name)
        db = re_tools.load(cls.tmp.name, Path(cls.tmp.name) / "index.sqlite", {"image": "/nowhere", "build": "00"})
        cls.ix = re_tools.Index(db)

    @classmethod
    def tearDownClass(cls):
        cls.ix.db.close()
        cls.tmp.cleanup()

    def test_a_function_is_named_by_its_entry_or_its_export(self):
        for name in ("f_80001000", "0x80001000", "80001000", "nnMain"):
            self.assertEqual(self.ix.function(name), MAIN)
        with self.assertRaisesRegex(re_tools.Failed, "inside f_80004000"):
            self.ix.function("80004004")
        with self.assertRaisesRegex(re_tools.Failed, "no function or export"):
            self.ix.function("nope")

    def test_callers_and_callees_to_a_depth(self):
        down = re_tools.q_calls(self.ix, MAIN, False, 2)
        self.assertEqual([(r["depth"], r["function"]) for r in down],
                         [(1, "f_80002000"), (1, "f_80003000"), (2, "f_80004000")])

    def test_a_vcall_and_the_tables_holding_a_function(self):
        self.assertEqual(re_tools.q_calls(self.ix, B, False, 1)[0]["kind"], "vcall slot 18")
        self.assertEqual(re_tools.q_vcalls(self.ix, 0x18), [{"function": "f_80003000", "pc": "80003004"}])
        self.assertEqual(re_tools.q_vslot(self.ix, C), [{"table": "90000000", "slot": "8", "vcalls_of_slot": 0}])
        self.assertEqual([r["function"] for r in re_tools.q_vtable(self.ix, 0x90000000)], ["f_80003000", "f_80004000"])
        up = re_tools.q_calls(self.ix, C, True, 3)
        self.assertEqual([(r["depth"], r["function"], r["kind"]) for r in up],
                         [(1, "f_80002000", "tail"), (2, "nnMain", "bl")])

    def test_xrefs_strings_and_values(self):
        kinds = sorted(r["kind"] for r in re_tools.q_xrefs(self.ix, C))
        self.assertEqual(kinds, ["pointer", "tail"])
        self.assertEqual(re_tools.q_strings(self.ix, "ell", False)[0]["functions"], ["f_80002000"])
        self.assertEqual(re_tools.q_strings(self.ix, "^H.l+o$", True)[0]["addr"], "90001000")
        bits = re_tools.float_bits(1.0)
        self.assertEqual([r["function"] for r in re_tools.q_values(self.ix, sorted(bits), str)], ["f_80004000"])
        self.assertEqual([r["pc"] for r in re_tools.q_values(self.ix, [0x123], str)], ["80004004"])
        self.assertEqual([r["function"] for r in re_tools.q_values(self.ix, [(-1) & (2**64 - 1)], str)],
                         ["f_80003000"], "a value past 2^63 is found")

    def test_the_call_paths_between_two_functions(self):
        self.assertEqual(re_tools.q_path(self.ix, MAIN, C, 8), [["nnMain", "f_80002000", "f_80004000"]])
        self.assertEqual(re_tools.q_path(self.ix, C, MAIN, 8), [])

    def test_a_watched_store_is_found_by_its_block_and_place(self):
        self.assertEqual(re_tools.store_pc(self.ix, C, C, 0), C + 8)
        self.assertEqual(re_tools.store_pc(self.ix, C, C, 1), C + 0x10)
        self.assertEqual(re_tools.store_pc(self.ix, C, C, 2), C + 0x10, "the pair's second")
        self.assertEqual(re_tools.store_pc(self.ix, C, C + 0x14, 0), C + 0x18)
        self.assertIsNone(re_tools.store_pc(self.ix, C, C + 0x14, 5))

    def test_the_commands_print_json(self):
        with mock.patch.object(sys, "stdout", new=Capture()) as out:
            rc = re_tools.main(["--json", "--db", str(Path(self.tmp.name) / "index.sqlite"), "fn", "nnMain"])
        self.assertEqual(rc, 0)
        d = json.loads(out.text)
        self.assertEqual((d["function"], d["calls"][0]["target"]), ("nnMain", "f_80002000"))

    def test_an_index_names_the_image_it_is_of(self):
        # (the SHA-256 of image.json and image.bin, when re.py had the facts made from them: given facts may be another image's)
        # (in a folder whose name a URI would cut short)
        with tempfile.TemporaryDirectory(prefix="re-image #2 100%25-") as t, mock.patch.dict(os.environ, {"XDG_CACHE_HOME": t}):
            meta = '{"modules": [{"name": "main", "build_id": "0badf00d"}]}'
            (Path(t) / "image.json").write_bytes(meta.encode())
            (Path(t) / "image.bin").write_bytes(b"abc")

            def facts(cmd, **_):
                write_facts(cmd[-1])
                return mock.Mock(returncode=0)

            seen = []
            for how in (["--builder", __file__], ["--facts", self.tmp.name]):
                with mock.patch.object(sys, "stdout", new=Capture()) as out, mock.patch.object(re_tools.subprocess, "run", facts):
                    self.assertEqual(re_tools.main(["index", "--image", t, *how, "--json"]), 0)
                ix = re_tools.Index(json.loads(out.text)["index"])
                ix.db.close()
                seen.append((ix.meta["build"], ix.meta.get("image_sha256")))
            # (a build that replaces the image meanwhile: no index of the one under the other's name)
            def rebuilt(cmd, **_):
                (Path(t) / "image.bin").write_bytes(b"abd")
                return mock.Mock(returncode=0)

            with mock.patch.object(re_tools.subprocess, "run", rebuilt), mock.patch.object(sys, "stderr", new=Capture()) as err:
                self.assertEqual(re_tools.main(["index", "--image", t, "--builder", __file__]), 1)
            self.assertIn("image changed", err.text)
        self.assertEqual(seen, [("0badf00d", hashlib.sha256(meta.encode() + b"abc").hexdigest()), ("0badf00d", None)])

    def test_two_images_of_a_build_indexed_at_once(self):
        # (each index has its own image's facts: the second image is indexed whole between the first's facts and their loading)
        with tempfile.TemporaryDirectory(prefix="re-image-") as t, mock.patch.dict(os.environ, {"XDG_CACHE_HOME": t}):
            images = [Path(t) / "one", Path(t) / "two"]
            for i, image in enumerate(images):
                image.mkdir()
                (image / "image.json").write_text('{"modules": [{"name": "main", "build_id": "0badf00d"}]}', encoding="utf-8")
                (image / "image.bin").write_bytes(bytes([i]))
            seen = []

            def index(image):
                with mock.patch.object(sys, "stdout", new=Capture()) as out:
                    self.assertEqual(re_tools.main(["index", "--image", str(image), "--builder", __file__, "--json"]), 0)
                ix = re_tools.Index(json.loads(out.text)["index"])
                seen.append((ix.meta["image_sha256"], ix.q("SELECT runs FROM functions")[0][0]))
                ix.db.close()

            def facts(cmd, **_):
                which = images.index(Path(cmd[4]))
                write_facts(cmd[-1])
                (Path(cmd[-1]) / "functions.tsv").write_text(f"{MAIN:x}\t4\t0\tmain\timage {which}\n", encoding="utf-8")
                if which == 0:
                    index(images[1])
                return mock.Mock(returncode=0)

            with mock.patch.object(re_tools.subprocess, "run", facts):
                index(images[0])
            self.assertEqual(seen, [(re_tools.image_digest(images[1]), "image 1"), (re_tools.image_digest(images[0]), "image 0")])
            self.assertEqual([p.name for p in (Path(t) / "longshot-dev/re/0badf00d").iterdir()], ["index.sqlite"])

class Capture:
    def __init__(self):
        self.text = ""

    def write(self, s):
        self.text += s

    def flush(self):
        pass

class Trace(unittest.TestCase):
    MAP = "build 00\nu lifted_1\nf 80001000 00\nb 80001000 0\nb 80001010 1\nt 80001010 2\nf 80002000 00\nb 80002000 3\n" \
          "u lifted_2\nf 80003000 00\nb 80003004 0\n"

    def test_a_window_s_counts_are_each_function_s(self):
        units = re_tools.parse_map(self.MAP)
        hits = re_tools.trace_hits("unit lifted_1\n0 5\n1 7\n2 3\n3 1\nunit lifted_2\n0 4\n", units)
        self.assertEqual(hits, {0x80001000: {"entries": 5, "weight": 12}, 0x80002000: {"entries": 1, "weight": 1},
                                0x80003000: {"entries": 0, "weight": 4}})

    def test_two_windows_diffed(self):
        a = {1: {"entries": 2, "weight": 2}, 2: {"entries": 9, "weight": 9}, 3: {"entries": 10, "weight": 40},
             4: {"entries": 5, "weight": 5}}
        b = {3: {"entries": 10, "weight": 10}, 4: {"entries": 5, "weight": 5}}
        only, more = re_tools.trace_diff(a, b, 10)
        self.assertEqual([r["entry"] for r in only], [2, 1], "only in a, most entered first")
        self.assertEqual([(r["entry"], r["ratio"]) for r in more], [(3, 4.0)], "the same counts are not listed")

    def test_a_stopped_window_s_file_is_moved_out_of_the_game_s_folder(self):
        with tempfile.TemporaryDirectory(prefix="re-take-") as tmp:
            staged = Path(tmp) / "re-x.trace"
            staged.write_text("unit u\n", encoding="utf-8")
            with mock.patch.dict(os.environ, {"XDG_CACHE_HOME": str(Path(tmp) / "cache")}):
                dest = re_tools.take({"game_path": str(staged)}, "x", "trace")
                self.assertEqual(dest, Path(tmp) / "cache" / "longshot-dev" / "re" / "runs" / "x.trace")
                self.assertEqual(re_tools.run_file("x", "trace"), dest)
            self.assertFalse(staged.exists())

class Watch(unittest.TestCase):
    def test_the_hits_grouped_by_writer(self):
        text = ("longshot-watch 1 10000 8 3 3\n"
                f"40 {C:x} {C:x} 1 10000 8 2a\n41 {C:x} {C:x} 1 10000 8 2b\n45 {B:x} {B:x} 0 10004 4 3f800000\n")
        info, hits = re_tools.parse_watch(text)
        self.assertEqual((info["addr"], info["size"], info["hits"]), (0x10000, 8, 3))
        rows = re_tools.watch_rows(None, hits)
        self.assertEqual([(r["function"], r["count"], r["first_frame"], r["last_frame"]) for r in rows],
                         [("f_80004000", 2, 40, 41), ("f_80003000", 1, 45, 45)])
        self.assertEqual([v["value"] for v in rows[0]["values"]], ["2a", "2b"])
        with self.assertRaises(re_tools.Failed):
            re_tools.parse_watch("unit x\n")
