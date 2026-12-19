# `sites_port.py` (scripts/sites_port.py): reading a hook table's rows and entries the way `site-table` reads them.
from tests.py.support import ROOT, load, tmpdir
import os
import struct
import tomllib
import unittest

sites_port = load("scripts/sites_port.py", "sites_port")

SITES = os.path.join(ROOT, "game", "sites", "sites.toml")


class Signature(unittest.TestCase):
    """A signature's words, as `game/crates/site-table/src/signature.rs` reads them."""

    def test_exact_words(self):
        self.assertEqual(sites_port.parse_signature("f9400108 b8296902"), [(0xF9400108, 0xFFFFFFFF), (0xB8296902, 0xFFFFFFFF)])

    def test_whole_words_ignored(self):
        self.assertEqual(sites_port.parse_signature("f9400108 ???????? b8296902")[1], (0, 0))

    def test_nibble_wildcards(self):
        self.assertEqual(sites_port.parse_signature("3?000008"), [(0x30000008, 0xF0FFFFFF)])

    def test_value_over_mask(self):
        self.assertEqual(sites_port.parse_signature("37000008/fff8001f"), [(0x37000008, 0xFFF8001F)])

    def test_not_a_word(self):
        with self.assertRaises(ValueError):
            sites_port.parse_signature("3700008")

    def test_every_shipped_signature_reads(self):
        """The tables' own words, every one: a signature the tool cannot read is a signature the port skips."""
        files = [SITES] + [
            os.path.join(ROOT, "game", "mods", m, "sites.toml")
            for m in sorted(os.listdir(os.path.join(ROOT, "game", "mods")))
            if os.path.isfile(os.path.join(ROOT, "game", "mods", m, "sites.toml"))
        ]
        seen = 0
        for path in files:
            with open(path, "rb") as handle:
                doc = tomllib.loads(handle.read().decode())
            for kind in ("site", "location"):
                for row in doc.get(kind, []):
                    for text in [row.get("signature")] + [g.get("signature") for g in row.get("guards", [])]:
                        if text:
                            sites_port.parse_signature(text)
                            seen += 1
        self.assertGreater(seen, 300)


def image(test, words, base=0x1000):
    """A one-module image made of those words, enough of a layout for the searches to work in."""
    import json
    import struct
    d = tmpdir(test)
    blob = b"".join(struct.pack("<I", w) for w in words)
    (d / "image.bin").write_bytes(blob)
    (d / "image.json").write_text(json.dumps({
        "base": base, "end": base + 0x1000,
        "modules": [{
            "name": "main", "build_id": "abcd1234" * 10,
            "segments": [{"name": ".text", "addr": base, "size": len(blob)},
                         {"name": ".data", "addr": base + 0x800, "size": 0x100}],
        }],
    }))
    return sites_port.Image(str(d))


class Search(unittest.TestCase):
    """Finding a row's words in a build's code: the search anchors on the most specific word, which is not
    necessarily the first, and still has to answer where the whole run starts."""

    def image(self, words):
        return image(self, words)

    def test_a_run_is_found_from_a_word_in_its_middle(self):
        """The most specific word of a signature is often not its first. The search anchors there and still has to
        answer where the run starts, and to reject a place where only the anchor matches."""
        img = self.image([0x12999918, 0xD503237F, 0x910003FD, 0xAAAAAAAA, 0xD503237F, 0x11111111])
        words = sites_port.parse_signature("12345678/ff00001f d503237f 910003fd")
        self.assertEqual(words[0], (0x12345678, 0xFF00001F))
        self.assertEqual(img.find_sequence(words), [0x1000])

    def test_a_word_masked_in_the_row_still_ties_the_run_together(self):
        img = self.image([0x12AB3418, 0xD503237F, 0x910003FD])
        self.assertEqual(sites_port.parse_signature("12345678/ff00001f")[0], (0x12345678, 0xFF00001F))
        self.assertEqual(img.find_sequence(sites_port.parse_signature("12345678/ff00001f d503237f 910003fd")), [0x1000])


class Relocatable(unittest.TestCase):
    """Which bits of an instruction a recompiled build keeps. A branch or page immediate names a place that has
    moved, so the row that cares about the instruction, not its target, has to say so with a mask."""

    def test_a_branch_keeps_its_opcode(self):
        self.assertEqual(sites_port.reloc_mask(0x9429DE57), 0xFC000000)   # BL
        self.assertEqual(sites_port.reloc_mask(0x14000001), 0xFC000000)   # B

    def test_a_conditional_branch_keeps_the_condition(self):
        self.assertEqual(sites_port.mask_relocatable([(0x540004E1, 0xFFFFFFFF)])[0], (0x54000001, 0x7F00001F))

    def test_a_page_relative_address(self):
        self.assertEqual(sites_port.mask_relocatable([(0x90000008, 0xFFFFFFFF)])[0], (0x90000008, 0x9F00001F))

    def test_a_load_of_a_field_is_not_an_immediate_that_moves(self):
        self.assertEqual(sites_port.mask_relocatable([(0xF9444908, 0xFFFFFFFF)])[0], (0xF9444908, 0xFFFFFFFF))

    def test_an_ordinary_word_is_kept_whole(self):
        for word in (0xD11A43FF, 0x9100C280, 0xF9444908, 0xF9400108, 0xB94002A8, 0xAA0003F3):
            self.assertEqual(sites_port.reloc_mask(word), 0xFFFFFFFF, hex(word))

    def test_an_existing_mask_is_never_widened(self):
        """A row that already masked some operands keeps exactly what it asked for: the rule only takes further
        bits away when a word's immediate names a place, and a test-and-branch on a bit does not."""
        self.assertEqual(sites_port.mask_relocatable([(0x37000008, 0xFFF8001F)])[0], (0x37000008, 0xFFF8001F))

    def test_the_words_are_written_as_the_tables_write_them(self):
        self.assertEqual(
            sites_port.sig_text([(0xD63F0100, 0xFFFFFFFF), (0x94000000, 0xFC000000)]),
            "d63f0100 94000000/fc000000",
        )

    def test_a_light_box_signature_read_the_masked_way(self):
        """The row of a pool-acquire callback: its two branch words name places a patch build moves, and the
        words between them are what identifies the place."""
        row = "d63f0100 9100c280 9429de57 91002260 9429de55"
        self.assertEqual(
            sites_port.sig_text(sites_port.mask_relocatable(sites_port.parse_signature(row))),
            "d63f0100 9100c280 94000000/fc000000 91002260 94000000/fc000000",
        )


class Entry(unittest.TestCase):
    """One build's entry: the text a table line carries, and the masks a restated check keeps."""

    def test_the_simple_entry(self):
        self.assertEqual(
            sites_port.entry_items('{ fn = "f_80b1e140", offset = 0x74 }'),
            [("fn", '"f_80b1e140"'), ("offset", "0x74")],
        )

    def test_a_table_inside_it(self):
        items = sites_port.entry_items('{ fn = "f_1", point = { from = "a.b", vcall = 400, ordinal = 1, of = 2 } }')
        self.assertEqual([k for k, _ in items], ["fn", "point"])
        self.assertEqual(items[1][1], "{ from = " + '"a.b"' + ", vcall = 400, ordinal = 1, of = 2 }")

    def test_a_list_inside_it(self):
        items = sites_port.entry_items('{ fn = "f_1", args = ["x1:ptr:name", "w3:i32:count"] }')
        self.assertEqual([k for k, _ in items], ["fn", "args"])

    def test_a_comma_inside_a_string_is_not_a_separator(self):
        items = sites_port.entry_items('{ fn = "f_1", doc = "one, two" }')
        self.assertEqual(items[1], ("doc", '"one, two"'))

    def test_masks_are_kept_when_the_words_are_rewritten(self):
        """Restating a check for another build carries that build's words with the old mask, so only the bits the
        row cared about are kept: the bits the row ignores stay ignored."""
        old = sites_port.parse_signature("37000008/fff8001f 1f0420a4")
        new_words = [0x37010009, 0x1F0520A4]
        self.assertEqual(
            sites_port.Port.mask_words(new_words, old),
            "37000009/fff8001f 1f0520a4",
        )

    def test_every_shipped_entry_round_trips(self):
        """Each entry's own text, read back as key and value: the port rebuilds lines from this, so a key it loses
        would be a key silently dropped from a shipped table."""
        read = 0
        with open(SITES, "rb") as handle:
            doc = tomllib.loads(handle.read().decode())
        for kind in ("site", "location"):
            for row in doc.get(kind, []):
                for build, entry in row.get("builds", {}).items():
                    text = "{ " + ", ".join(f"{k} = {_as_toml(v)}" for k, v in entry.items()) + " }"
                    self.assertEqual([k for k, _ in sites_port.entry_items(text)], list(entry.keys()), build)
                    read += 1
        self.assertGreater(read, 300)


def _as_toml(value):
    if isinstance(value, str):
        return '"' + value + '"'
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return hex(value)
    if isinstance(value, list):
        return "[" + ", ".join(_as_toml(v) for v in value) + "]"
    if isinstance(value, dict):
        return "{ " + ", ".join(f"{k} = {_as_toml(v)}" for k, v in value.items()) + " }"
    raise AssertionError(f"not a table value: {value!r}")


class EntryWrittenAsATable(unittest.TestCase):
    """A few rows carry their entry as its own table (`[site.builds.<id>]`) instead of on one line. The port has to
    give those rows an entry too: a row it quietly skips is a site the next build cannot place, and the gate stops
    there with a message that says only that the build has no entry for it."""

    OLD, NEW = "e0f3ccfa", "b2881798"
    WORDS = [0xD65F03C0, 0xD503201F, 0x910003FD, 0x910003FD, 0xD65F03C0, 0xD503201F]

    def table(self, test):
        d = tmpdir(test)
        path = d / "sites.toml"
        path.write_text(
            "[[site]]\nname = \"jump.takeoffVelocity\"\nsignature_offset = 0x0\n"
            "signature = \"d65f03c0 d503201f\"\n"
            "[site.builds.e0f3ccfa]\nfn = \"f_1000\"\noffset = 4\nwithin = \"other.site\"\n"
        )
        return str(path)

    def port(self, path):
        class Index:
            def functions(self):
                return {0x1000: 3, 0x1010: 3}

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_build, p.new_build = self.OLD, self.NEW
        p.old_image = p.new_image = image(self, self.WORDS)
        p.old = p.new = Index()
        p.rows = [{"kind": "site", "name": "jump.takeoffVelocity", "file": path,
                   "signature_offset": 0x0, "signature": "d65f03c0 d503201f",
                   "builds": {self.OLD: {"fn": "f_1000", "offset": 4, "within": "other.site"}}}]
        p.fn_map = {0x1000: 0x1010}
        p.data_map, p.wrote, p.near_miss = {}, {}, {}
        p.off_shift, p.why_addr, p.fp_by_addr, p.sig_by_addr, p.reasons = {}, {}, {}, {}, {}
        return p

    def test_a_row_whose_entry_is_its_own_table_still_gets_one(self):
        path = self.table(self)
        self.assertEqual(self.port(path).write(), 1)
        with open(path, "rb") as handle:
            doc = tomllib.loads(handle.read().decode())
        new = doc["site"][0]["builds"][self.NEW]
        self.assertEqual(new["fn"], "f_00001010")
        self.assertEqual(new["within"], "other.site")
        self.assertEqual(new["offset"], 4)
        self.assertEqual(doc["site"][0]["builds"][self.OLD]["fn"], "f_1000")

    def test_the_new_line_goes_before_the_old_table_not_inside_it(self):
        """A line written after the header would land inside the old build's entry, which is another table."""
        path = self.table(self)
        self.port(path).write()
        with open(path) as handle:
            text = handle.read()
        self.assertLess(text.index(f"builds.{self.NEW}"), text.index("[site.builds."))



class Fingerprint(unittest.TestCase):
    """A row found by a fingerprint and by nothing else. An entry for a new build has to carry a fingerprint that
    reads there: the core merges the row's keys with the entry's, and with no signature on the row an entry without
    a fingerprint leaves the site with no way to name its function at all."""

    OLD, NEW = "e0f3ccfa", "b2881798"
    FP = '{ fn = "f_1000", fingerprint = { calls = ["camera.yawSpeed"], words = "9114e108 bd40010a" } }'

    def table(self, test):
        d = tmpdir(test)
        path = d / "sites.toml"
        path.write_text(f'[[site]]\nname = "camera.turnYaw"\nbuilds.{self.OLD} = {self.FP}\n')
        return str(path)

    def port(self, path, old_words, new_words):
        class Index:
            def functions(self):
                return {0x1000: 2, 0x1010: 2}

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_build, p.new_build = self.OLD, self.NEW
        p.old_image, p.new_image = image(self, old_words), image(self, new_words)
        p.old = p.new = Index()
        p.rows = [{"kind": "site", "name": "camera.turnYaw", "file": path,
                   "builds": {self.OLD: {"fn": "f_1000", "fingerprint": {
                       "calls": ["camera.yawSpeed"], "words": "9114e108 bd40010a"}}}}]
        p.fn_map, p.data_map = {0x1000: 0x1010}, {}
        p.wrote, p.near_miss, p.taken_back = {}, {}, []
        p.off_shift, p.why_addr = {}, {}
        p.fp_by_addr, p.sig_by_addr, p.reasons = {}, {}, {}
        p.checks_dropped = []
        return p

    def test_the_fingerprint_is_restated_from_that_build_at_the_same_part(self):
        path = self.table(self)
        old = [0x9114E108, 0xBD40010A, 0xD65F03C0, 0xD503201F, 0x9114E109, 0xBD40020B, 0xD65F03C0, 0xD503201F]
        self.assertEqual(self.port(path, old, old).write(), 1)
        with open(path, "rb") as handle:
            new = tomllib.loads(handle.read().decode())["site"][0]["builds"][self.NEW]
        self.assertEqual(new["fn"], "f_00001010")
        self.assertEqual(new["fingerprint"]["calls"], ["camera.yawSpeed"])
        self.assertNotEqual(new["fingerprint"]["words"], "9114e108 bd40010a")
        self.assertTrue(new["fingerprint"]["words"], "the entry has to carry a fingerprint that reads there")

    def test_an_entry_that_cannot_be_given_one_is_not_written(self):
        """A wrong or missing fingerprint would place the hook on another function: the row waits for a person."""
        path = self.table(self)
        old = [0x9114E108, 0xBD40010A, 0xD65F03C0, 0xD503201F]
        every_one = [0xD65F03C0] * 8
        p = self.port(path, old, every_one)
        self.assertEqual(p.write(), 0)
        self.assertEqual(p.taken_back, [("site", "camera.turnYaw")])
        with open(path) as handle:
            self.assertNotIn(f"builds.{self.NEW}", handle.read())




class GuardWords(unittest.TestCase):
    """A guard is a check the reader makes at a point beside the hook. Where that point changed kind, the restated
    guard can end up with every word masked, and a fully masked signature is not something the reader can search
    from (signature.rs: one whole word is what the search starts from)."""

    OLD, NEW = "e0f3ccfa", "b2881798"

    def table(self, test):
        d = tmpdir(test)
        path = d / "sites.toml"
        path.write_text(
            '[[site]]\nname = "actors.answers"\nsignature = "d65f03c0"\nguards = [\n'
            '    { offset = 0x8, signature = "aa1603e0" },\n]\n'
            'builds.' + self.OLD + ' = { fn = "f_1000", offset = 0 }\n'
        )
        return str(path)

    def port(self, path, old_words, new_words):
        class Index:
            def functions(self):
                return {0x1000: 3, 0x1010: 3}

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_build, p.new_build = self.OLD, self.NEW
        p.old_image, p.new_image = image(self, old_words), image(self, new_words)
        p.old = p.new = Index()
        p.rows = [{"kind": "site", "name": "actors.answers", "file": path, "signature": "d65f03c0",
                   "guards": [{"offset": 0x8, "signature": "aa1603e0"}],
                   "builds": {self.OLD: {"fn": "f_1000", "offset": 0}}}]
        p.fn_map, p.data_map = {0x1000: 0x1010}, {}
        p.wrote, p.near_miss, p.taken_back = {}, {}, []
        p.off_shift, p.why_addr = {}, {}
        p.fp_by_addr, p.sig_by_addr, p.reasons = {}, {}, {}
        p.checks_dropped = []
        return p

    def test_a_guard_that_changed_kind_leaves_the_row_to_a_person(self):
        """The mov became a branch: what the guard checked is not there any more, and a masked branch word cannot
        be read as a check."""
        path = self.table(self)
        # the new function at 0x1010: entry, one word, the guard point at +0x8
        old = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0xAA1603E0]
        new = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0x14000015]
        p = self.port(path, old, new)
        self.assertEqual(p.write(), 0)
        self.assertEqual(p.taken_back, [("site", "actors.answers")])
        with open(path) as handle:
            self.assertNotIn(f"builds.{self.NEW}", handle.read())

    def test_a_guard_whose_word_stays_a_whole_word_is_restated(self):
        path = self.table(self)
        old = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0xAA1603E0]
        new = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0xAA0803E0]
        p = self.port(path, old, new)
        self.assertEqual(p.write(), 1)
        with open(path, "rb") as handle:
            entry = tomllib.loads(handle.read().decode())["site"][0]["builds"][self.NEW]
        self.assertEqual(entry["guards"][0]["signature"], "aa0803e0")



    def test_a_guard_that_changed_kind_is_left_out_of_an_entry_that_words_pin(self):
        """The point is still pinned by the signature, so the entry keeps the guard that reads and says plainly
        which one this build's code does not leave; only a place nothing pins waits for a person."""
        old = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0xAA1603E0]
        new = [0xD65F03C0, 0, 0, 0, 0xD65F03C0, 0xD503201F, 0xAA1603E0]
        p = self.port(path := self.table(self), old, new)
        p.rows[0]["guards"] = [{"offset": 0x8, "signature": "aa1603e0"},
                               {"offset": 0x4, "signature": "14000000/fc000000"}]
        self.assertEqual(p.write(), 1)  # the entry is written
        self.assertEqual(p.taken_back, [])
        self.assertEqual(len(p.checks_dropped), 1)
        import tomllib
        with open(path, "rb") as handle:
            entry = next(r for r in tomllib.load(handle)["site"] if r["name"] == "actors.answers")["builds"][self.NEW]
        self.assertEqual([g["offset"] for g in entry["guards"]], [0x8])
        self.assertEqual(entry["guards"][0]["signature"], "aa1603e0")

class NamesCarriedAcross(unittest.TestCase):
    """A table can name a function that has no row of its own: a fingerprint asks who calls one, a point sits after
    a call to another. That name belongs to the build that wrote it, so an entry for another build has to carry that
    build's name for the same function, found through the placed function doing the calling."""

    OLD, NEW = "e0f3ccfa", "b2881798"

    class Index:
        def __init__(self, fns, calls):
            self.fns, self.calls = fns, calls

        def functions(self):
            return self.fns

        def calls_out(self, fn):
            return [(t, pc) for f, pc, t in self.calls if f == fn]

        def at(self, which, caller, pc):
            return next((t for f, at, t in self.calls if f == caller and at == pc), None)

    def setUp(self):
        p = sites_port.Port.__new__(sites_port.Port)
        p.old_build, p.new_build = self.OLD, self.NEW
        # no code behind these addresses on purpose: the counterpart route reads words and must answer nothing
        p.old_image, p.new_image = image(self, [0xD65F03C0] * 16), image(self, [0xD65F03C0] * 16)
        # the caller of 312 instructions and the callee of 231 it reaches at +0x20, and the same pair in the new build
        p.old = self.Index({0x801000: 312, 0x803000: 231}, [(0x801000, 0x801020, 0x803000)])
        p.new = self.Index({0x802000: 312, 0x804000: 230}, [(0x802000, 0x802020, 0x804000)])
        p.fn_map, p.data_map = {0x801000: 0x802000}, {}
        p.reasons, p.near_miss, p.wrote = {}, {}, {}
        p.off_shift, p.why_addr = {}, {}
        p.fp_by_addr, p.sig_by_addr, p.taken_back = {}, {}, []
        p.checks_dropped = []
        self.port = p

    def test_a_point_names_the_callee_this_build_has(self):
        got = self.port.point_restated('{ call = "f_803000", shift = 1 }', 0x802000, 0x801000)
        self.assertEqual(got, '{ call = "f_804000", shift = 1 }')

    def test_a_point_refuses_when_that_call_reaches_nothing_there(self):
        self.port.new = self.Index({0x802000: 312}, [])
        self.assertIsNone(self.port.point_restated('{ call = "f_803000", shift = 1 }', 0x802000, 0x801000))

    def test_a_point_refuses_when_the_function_there_is_not_of_a_like_size(self):
        self.port.new = self.Index({0x802000: 312, 0x804000: 12}, [(0x802000, 0x802020, 0x804000)])
        self.assertIsNone(self.port.point_restated('{ call = "f_803000", shift = 1 }', 0x802000, 0x801000))

    def test_a_fingerprints_caller_is_carried_with_that_builds_name(self):
        row = {"kind": "site", "name": "actors.guard",
               "fingerprint": {"calls": ["f_803000", "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"], "size": [180, 210]}}
        self.port.new = self.Index({0x802000: 192, 0x804000: 230},
                                   [(0x802000, 0x802020, 0x804000), (0x802000, 0x802030, 0x802990)])
        carried, why = self.port.fingerprint_carried(row, 0x802000, 0x801000)
        self.assertEqual(carried, '{ calls = ["f_804000", "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"], size = [180, 210] }')
        self.assertIn("callee", why or "")

    def test_a_fingerprint_refuses_when_that_build_calls_something_else(self):
        row = {"kind": "site", "name": "actors.guard", "fingerprint": {"calls": ["f_803000"], "size": [180, 210]}}
        self.port.new = self.Index({0x802000: 192, 0x804000: 230}, [(0x802000, 0x802090, 0x804000)])
        carried, why = self.port.fingerprint_carried(row, 0x802000, 0x801000)
        self.assertIsNone(carried)
        self.assertIn("nothing placed", why or "")


class NamelessCallee(unittest.TestCase):
    """A row can lean on a function that has no row of its own: a point sits after a call to one, a fingerprint
    asks who calls one. Nothing places such a function directly, so its counterpart in the other build has to be
    agreed by its own code, by being the only function whose code agrees, and by being called from the caller that
    does have a row."""

    BASE = 0x100000
    BODY = ([0xA9B77BFD, 0xA9B86BFC, 0xD10006FF, 0x910003FD, 0x90000008, 0xF9400108,
             0xB9400109, 0x3940010A, 0x94000015, 0x1E280922, 0x1E204120, 0xBD01326A]
            + [0xD65F03C0] * 4)   # sixteen words, so every fake function starts on a 0x40 boundary

    def new_image(self, tie=False):
        """The other build: a caller, a gap, the callee at +0x80, and at +0xC0 either something unrelated or, in
        the tie, the same code twice."""
        return image(self, [0xD65F03C0] * 16 + [0xD503201F] * 16 + self.BODY
                     + (self.BODY if tie else [0xAA0103E0] * 16), base=self.BASE)

    def setUp(self):
        class Index:
            def __init__(self, fns, calls):
                self.fns, self.calls = fns, calls

            def functions(self):
                return self.fns

            def calls_out(self, fn):
                return [(t, pc) for f, pc, t in self.calls if f == fn]

            def at(self, which, caller, pc):
                return next((t for f, at, t in self.calls if f == caller and at == pc), None)

        b = self.BASE
        self.caller, self.callee, self.counterpart, self.lookalike = b, b + 0x40, b + 0x80, b + 0xC0
        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image = image(self, [0xD65F03C0] * 16 + self.BODY + [0xD65F03C0] * 16, base=b)
        p.new_image = self.new_image()
        p.old = Index({self.caller: 16, self.callee: 16}, [])
        p.new = Index({self.caller: 16, self.counterpart: 16, self.lookalike: 16},
                      [(self.caller, b + 0x10, self.counterpart)])
        p.fn_map, p.data_map = {}, {}
        p.reasons, p.near_miss, p.wrote = {}, {}, {}
        p.off_shift, p.why_addr = {}, {}
        p.fp_by_addr, p.sig_by_addr, p.taken_back = {}, {}, []
        p.checks_dropped = []
        self.port = p

    def test_the_callee_is_the_function_whose_own_code_agrees_and_is_called(self):
        self.assertEqual(self.port.callee_counterpart(self.callee, self.caller), self.counterpart)

    def test_a_callee_nobody_there_calls_is_refused(self):
        self.port.new.calls = []
        self.assertIsNone(self.port.callee_counterpart(self.callee, self.caller))

    def test_two_functions_of_the_same_code_are_not_resolved_by_guessing(self):
        """The tie is the case the rule exists for: a family of look-alikes has no one answer, and a wrong one
        hooks a different function quietly."""
        self.port.new_image = self.new_image(tie=True)
        self.assertIsNone(self.port.callee_counterpart(self.callee, self.caller))

    def test_a_point_names_a_callee_found_this_way(self):
        got = self.port.point_restated('{ call = "f_%x", shift = 1 }' % self.callee, self.caller, self.caller)
        self.assertEqual(got, '{ call = "f_%x", shift = 1 }' % self.counterpart)


class RowKeys(unittest.TestCase):
    """What the row reader hands on. A row's `fingerprint` is how it tells its function from the look-alikes
    beside it; a tool that reads the rows but drops that key plans around fingerprints without saying so."""

    TEXT = ("[[site]]\nname = \"actors.guard\"\n"
            'fingerprint = { calls = ["f_80addea0", "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"], size = [180, 210] }\n'
            "builds.e0f3ccfa = { fn = \"f_80addb90\", offset = 0x1c }\n")

    def game(self):
        d = tmpdir(self)
        (d / "sites").mkdir()
        (d / "sites" / "sites.toml").write_text(self.TEXT)
        return str(d)

    def test_a_rows_fingerprint_reaches_the_tool(self):
        rows = sites_port.read_tables(self.game())
        self.assertEqual(len(rows), 1)
        self.assertEqual(rows[0]["fingerprint"]["calls"], ["f_80addea0", "_ZN2nn2os9LockMutexEPNS0_9MutexTypeE"])
        self.assertEqual(rows[0]["fingerprint"]["size"], [180, 210])

    def test_the_shipped_tables_fingerprints_are_all_visible(self):
        seen = [r for r in sites_port.read_tables(os.path.join(ROOT, "game")) if r.get("fingerprint")]
        self.assertGreaterEqual(len(seen), 1)
        for r in seen:
            self.assertTrue(r["fingerprint"], r["name"])


class EntryOffsets(unittest.TestCase):
    """Every offset an entry carries has to sit inside the function the entry names. A measured place outside it
    means the measurement went wrong, and a wrong number in a table is worse than a row left as it was."""

    def bare(self, fns):
        class Index:
            def functions(self):
                return fns

        p = sites_port.Port.__new__(sites_port.Port)
        p.new = Index()
        return p

    def test_a_place_before_the_function_is_refused(self):
        p = self.bare({0x2000: 100})
        self.assertFalse(p.keys_sane(0x2000, ['fn = "f_00002000"', "offset = -0x70", "signature_offset = 0x4"]))

    def test_a_place_past_the_end_of_the_function_is_refused(self):
        p = self.bare({0x2000: 100})   # 100 instructions is 0x190 bytes
        self.assertFalse(p.keys_sane(0x2000, ["offset = 0x190"]))
        self.assertFalse(p.keys_sane(0x2000, ['fn = "f_00002000"', "offset = 0x10", "guards = [{ offset = 0x190 }]"]))

    def test_a_place_inside_the_function_is_written(self):
        p = self.bare({0x2000: 100})
        self.assertTrue(p.keys_sane(0x2000, ['fn = "f_00002000"', "offset = 0x18c", "guards = [{ offset = 0x10 }]"]))

    def test_a_data_entry_names_no_place_in_a_function(self):
        p = self.bare({})
        self.assertTrue(p.keys_sane(0x84BAAA20, ['data = 0x84baaa20', 'to = 0x80001234']))


class Family(unittest.TestCase):
    """A run of look-alike functions: each member does the same thing for a different owner, and their signatures are
    the same words once the branch immediates are masked. The run says which member is which, and it has to agree
    member by member: the same count, the same place in it, the same lengths, the same spacing."""

    RUN = [0x94002018, 0xD503201F, 0x910003FD]   # (a call whose target differs member by member)
    SIG = "94002018/ff00001f d503201f 910003fd"

    @staticmethod
    def layout(starts, insns=16, base=0x1000):
        words = [0] * (((max(starts) - base) // 4) + insns)
        for n, s in enumerate(starts):
            at = (s - base) // 4 + 2   # (the run sits at +0x8 in every member)
            for i, w in enumerate(Family.RUN):
                words[at + i] = w ^ (0x00000000 if i else n)   # (each member branches somewhere else)
        return words

    def port(self, old_starts, new_starts, old_insns: int | list[int] = 16, new_insns: int | list[int] = 16,
             new_patch=None):
        class Index:
            def __init__(self, starts, insns):
                if isinstance(insns, int):
                    insns = [insns] * len(starts)
                self.fns = dict(zip(starts, insns))

            def functions(self):
                return self.fns

        def made_of(starts, insns, patch):
            words = self.layout(starts, insns if isinstance(insns, int) else max(insns))
            for where, word in (patch or {}).items():
                words[(where - 0x1000) // 4] = word
            return image(self, words)

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image = made_of(old_starts, old_insns, None)
        p.new_image = made_of(new_starts, new_insns, new_patch)
        p.old, p.new = Index(old_starts, old_insns), Index(new_starts, new_insns)
        p.sig_by_addr = {0x1100: sites_port.parse_signature(self.SIG)}
        p.reasons = {}
        return p

    def test_a_run_whose_members_are_otherwise_alike_is_left_for_a_person(self):
        """The run says which member is which, but the row still has to name its place in words the table may
        carry. When only the branch addresses told the members apart, that is a person's call."""
        p = self.port([0x1000, 0x1100, 0x1200], [0x1000, 0x1120, 0x1240])
        got = p.family_anchor(0x1100)
        self.assertIsNone(got, "no words there name the member on its own")
        self.assertIn("no words there name it on its own", "; ".join(p.reasons.get(0x1100, [])))

    def test_a_member_with_words_of_its_own_is_placed_by_its_place_in_the_run(self):
        p = self.port([0x1000, 0x1100, 0x1200], [0x1000, 0x1120, 0x1240],
                      new_patch={0x1120 + 0x14: 0x2A0103E0})
        got = p.family_anchor(0x1100)
        self.assertIsNotNone(got, "the run says which member, and words there name it once")
        self.assertEqual(got[0], 0x1120)

    def test_a_run_spaced_otherwise_says_nothing(self):
        p = self.port([0x1000, 0x1100, 0x1200], [0x1000, 0x1100, 0x1900])
        self.assertIsNone(p.family_anchor(0x1100))
        self.assertIn("spaced differently", "; ".join(p.reasons.get(0x1100, [])))

    def test_a_member_of_a_different_length_says_nothing(self):
        p = self.port([0x1000, 0x1100, 0x1200], [0x1000, 0x1120, 0x1240], new_insns=[16, 16, 40])
        self.assertIsNone(p.family_anchor(0x1100))
        self.assertIn("family reads differently", "; ".join(p.reasons.get(0x1100, [])))

    def test_a_single_hit_is_not_a_run(self):
        p = self.port([0x1000, 0x1100, 0x1200], [0x1000])
        self.assertIsNone(p.family_anchor(0x1100))



class DataShape(unittest.TestCase):
    """A run of pointers whose targets all moved on their own: only the distances between them say what it is."""

    def setUp(self):
        old = [0] * 32
        old[0:8] = [0x100000, 0x100008, 0x200000, 0x300000, 0x200348, 0x900000, 0x100150, 0x100158]
        new = [0] * 32
        # the same run, its pointers aimed at other places, keeping each one's distance from its neighbours, and
        # a decoy near the start whose distances do not hold
        new[0:8] = [0x400000, 0x400008, 0x700000, 0x800000, 0x700348, 0x950000, 0x400150, 0x400158]
        new[16:24] = [0x400000, 0x400010, 0x700000, 0x800000, 0x700348, 0x950000, 0x400150, 0x400158]

        class Image:
            base = 0x1000
            data_ranges = [(0x1000, 0x1100)]

            def __init__(self, words):
                self.data = b"".join(struct.pack("<Q", w) for w in words)

            def bytes_at(self, addr, size):
                off = addr - self.base
                return self.data[max(off, 0) : max(off, 0) + size] if 0 <= off < len(self.data) else b""

            def in_data(self, addr):
                return any(lo <= addr < hi for lo, hi in self.data_ranges)

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image, p.new_image = Image(old), Image(new)
        p.fn_map, p.data_map, p.rows, p.reasons = {}, {}, {}, {}
        self.port = p

    def test_a_run_of_pointers_is_found_by_its_own_distances(self):
        got = self.port.data_cluster_anchor(0x1000)
        self.assertIsNotNone(got, self.port.reasons)
        self.assertEqual(0x1000, got[0])

    def test_a_run_whose_distances_do_not_hold_anywhere_is_left_out(self):
        self.assertIsNone(self.port.data_cluster_anchor(0x1080), self.port.reasons)




class DataString(unittest.TestCase):
    """A datum that is a piece of text: its text is what says what it is, and where the text repeats, the shift that
    section's other datums took picks the one out."""

    def img(self, test, places):
        import json
        d = tmpdir(test)
        blob = bytearray(b"\0" * 0x5000)
        for at in places:
            blob[at - 0x1000 : at - 0x1000 + 7] = b"Script\0"
        (d / "image.bin").write_bytes(bytes(blob))
        (d / "image.json").write_text(json.dumps({
            "base": 0x1000, "end": 0x6000,
            "modules": [{"name": "main", "build_id": "abcd1234" * 10, "segments": [
                {"name": ".text", "addr": 0x1000, "size": 0x1000},
                {"name": ".rodata", "addr": 0x2000, "size": 0x4000},
                {"name": ".data", "addr": 0x6000, "size": 0x100}]}]}))
        return sites_port.Image(str(d))

    def port(self, here, there, shifts):
        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image, p.new_image = self.img(self, here), self.img(self, there)
        p.fn_map, p.data_map, p.reasons = {}, shifts, {}
        return p

    def test_a_datum_that_is_text_is_found_by_its_text(self):
        p = self.port([0x2100], [0x2600], {0x2110: 0x2610})
        got = p.data_string_anchor(0x2100)
        self.assertIsNotNone(got, p.reasons)
        self.assertEqual(0x2600, got[0])

    def test_a_text_that_appears_a_different_number_of_times_says_nothing(self):
        p = self.port([0x2100, 0x2120], [0x2600], {0x2110: 0x2610})
        self.assertIsNone(p.data_string_anchor(0x2100))
        self.assertIn("times", list(p.reasons.values())[0][0])

    def test_a_repeated_text_in_a_section_that_kept_its_order_is_the_same_one(self):
        p = self.port([0x2100, 0x2120], [0x2600, 0x2640], {})
        got = p.data_string_anchor(0x2120)
        self.assertIsNotNone(got, p.reasons)
        self.assertEqual(0x2640, got[0])

    def test_a_repeated_text_that_does_not_repeat_there_is_left_for_a_person(self):
        p = self.port([0x2100, 0x2120], [0x2600, 0x7640], {})
        self.assertIsNone(p.data_string_anchor(0x2100), p.reasons)



class TableTwins(unittest.TestCase):
    """A function recognised at its start. A table's counterpart in the other build is found through its slots, and
    when none of the slot functions are placed yet, the slots are still recognised one for one by how they start."""

    START = [0xA9BF7BFD, 0x910003FD, 0xF9400A68, 0xB940126C]

    def bare(self, old_words, new_words, old_fns, new_fns):
        class Index:
            def __init__(self, fns):
                self.fns = fns

            def functions(self):
                return self.fns

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image = image(self, old_words)
        p.new_image = image(self, new_words)
        p.old, p.new = Index(old_fns), Index(new_fns)
        p._twins, p.reasons = None, {}
        return p

    def test_a_function_that_starts_alike_and_is_about_as_long(self):
        """The immediates moved with the patch and the function grew by an instruction; its start still says what
        it is, and the other function in the build does not answer."""
        start = self.START
        moved = [0xA9BF7BFD, 0x910043FD, 0xF9401A68, 0xB940126C]
        old = start + [0xD503201F] * 12 + [0xAA0003E0] * 8
        new = moved + [0xD503201F] * 14 + [0x4B0101A8] * 8 + [0x11000108] * 8
        p = self.bare(old, new, {0x1000: 20, 0x1050: 8}, {0x1000: 22, 0x1080: 8})
        self.assertEqual(p.twins(0x1000), [0x1000])

    def test_a_start_too_many_functions_share_says_nothing(self):
        start = self.START
        old = start + [0xD503201F] * 12
        new = sum([start + [0xD503201F] * 12 for _ in range(9)], [])
        p = self.bare(old, new, {0x1000: 16}, {0x1000 + 0x40 * i: 16 for i in range(9)})
        self.assertEqual(p.twins(0x1000), [])
        self.assertIn("opening reads like 9 functions", "; ".join(p.reasons.get(0x1000, [])))


class PointAlignment(unittest.TestCase):
    """Where a point sits inside the other build's function. A patch that inserted instructions in the middle of a
    long function moved the point's code along inside it, so an entry that copied the last build's offset now names
    the wrong instruction: the point's own words say where it sits, and the copies of its block are told apart by how
    many of them agree."""

    BLOCK = [0xA9BF7BFD, 0x910003FD, 0xF9400A68, 0xB9400A69, 0x7100013F,
             0x540000A0, 0xF9401A6A, 0x9AC82408, 0xF9401E6B, 0xB940126C,
             0x7100053F, 0x54000120, 0xF940226D, 0x9AC82C09, 0xD65F03C0]
    LONG = [0xA9BF7BFD, 0x910003FD, 0xF9400A68, 0xB9400A69, 0x7100013F,
            0x540000A0, 0xF9401A6A, 0x9AC82408, 0xF9401E6B, 0xB940126C,
            0x7100053F, 0x54000120, 0xF940226D, 0x9AC82C09, 0xF8402A6E,
            0xB8403A6F, 0x11000108, 0x7100093F, 0x54000260, 0xF9404270,
            0xB9404A71, 0x8B1303E0, 0xD10083FF, 0xB9405272, 0xD65F03C0]

    @staticmethod
    def block(changed=(), moved=()):
        words = list(PointAlignment.BLOCK)
        for i, word in changed:
            words[i] = word
        for i in moved:  # the same instruction with a distance or an immediate that moved
            words[i] = {1: 0x910043FD, 5: 0x54000340}[i]
        return words

    def port(self, old_words, new_words):
        class Index:
            def __init__(self, words):
                self.fns = {0x1000: len(words)}

            def functions(self):
                return self.fns

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image = image(self, old_words)
        p.new_image = image(self, new_words)
        p.old, p.new = Index(old_words), Index(new_words)
        return p

    def test_a_point_moves_along_inside_the_function_with_it(self):
        """The first copy of the block was rewritten, the point is in the third: the words at the point say which
        copy, and the immediates that moved with the patch do not count against it."""
        old = self.block() * 4
        new = [0xD503201F] * 4 + self.block(changed=((8, 0xAA0203E2), (10, 0xEB01003F), (12, 0x4B0101A8),
                                                     (13, 0x8B010129), (14, 0xAA1303E0)),
                                            moved=(1, 5)) + self.block(moved=(1, 5)) * 3
        # an entry that copied the last build's offset still names index 35
        pc, why = self.port(old, new).point_align(0x1000, 35 * 4, 0x1000, 0x1000 + 35 * 4, 0.0)
        self.assertEqual(pc, 0x1000 + 39 * 4, "the point sits four instructions further along, not in the rewritten copy")
        self.assertIn("read alike", why)

    def test_two_copies_that_read_alike_answer_nothing(self):
        """Where the block really is repeated and both copies agree entirely, the point's words cannot say which one
        it is: the answer is no answer, and the row stays for a person."""
        old = self.LONG * 3
        new = [0xD503201F] * 4 + self.LONG * 3
        pc, why = self.port(old, new).point_align(0x1000, 62 * 4, 0x1000, 0x1000 + 62 * 4, 0.0)
        self.assertIsNone(pc)
        self.assertIn("more than one place", why)

    def test_a_block_that_changed_outside_is_not_the_same_place(self):
        old = self.LONG * 2
        changed = [w for w in self.LONG]
        for i in (2, 5, 8, 11, 14, 17, 20, 23):
            changed[i] = 0xAA1303E0 if changed[i] != 0xAA1303E0 else 0x4B0101A8
        new = self.LONG + changed
        # the words at the point read half alike where the entry puts it: that is code that was edited there, and a
        # window of it still matches the earlier copy of the block exactly
        pc, why = self.port(old, new).point_align(0x1000, 37 * 4, 0x1000, 0x1000 + 37 * 4, 0.62)
        self.assertIsNone(pc, "no offset should be invented for code a patch changed")
        self.assertIn("changed", why)


class PointHolds(unittest.TestCase):
    """Whether the instruction a build has at a point is still the instruction the other build has there. A check
    restated from the bytes at a candidate holds there by construction and names no place, so the point's own
    instruction is what says whether the candidate is the point at all."""

    def port(self, old_words, new_words):
        p = sites_port.Port.__new__(sites_port.Port)
        p.old_image, p.new_image = image(self, old_words), image(self, new_words)
        return p

    def test_the_same_word_there_holds(self):
        words = [0xA9BF7BFD, 0xBD4D9284, 0xD65F03C0]
        self.assertTrue(self.port(words, words).point_holds(0x1000, 4, 0x1000, 4)[0])

    def test_a_word_whose_movable_fields_changed_still_holds(self):
        # (the same load of the same register pair with a displacement that grew, and the same call to a target that
        #  moved: both are the instruction the row's form hooks, only further along)
        self.assertTrue(self.port([0xF9400A68], [0xF9401268]).point_holds(0x1000, 0, 0x1000, 0)[0])
        self.assertTrue(self.port([0x94000015], [0x940FFFE5]).point_holds(0x1000, 0, 0x1000, 0)[0])

    def test_a_point_whose_instruction_was_renamed_does_not_hold(self):
        """The two builds' foliage flags: the same block with its pair of registers renamed. A signature written off
        the new bytes would hold there, and the row's arguments would still name the old registers: a person has to
        say which registers the pair became."""
        holds, why = self.port([0x32100129], [0x3210014a]).point_holds(0x1000, 0, 0x1000, 0)
        self.assertFalse(holds, "an orr of another register is not the same word")
        self.assertIn("its point reads", why)

    def test_a_point_that_became_another_kind_does_not_hold(self):
        # (the flags' first site of review: the entry put its point on a load, and the offset there names a branch)
        self.assertFalse(self.port([0xF9400A68], [0x14000053]).point_holds(0x1000, 0, 0x1000, 0)[0])


class PointKind(unittest.TestCase):
    """The kind of instruction a point sits on is part of the row, not an accident of the offset: the builder refuses
    a hook whose point is not the kind its form hooks (builder/crates/sites/src/place.rs, `needs`), and a build stops
    there. So a port that writes or moves a point has to keep that true, and an entry that already got it wrong has
    to be moved to where the row's own check says the code went."""

    OLD, NEW = "e0f3ccfa", "b2881798"
    BODY = [0xD503237F, 0xD100C3FF, 0xA9017BFD, 0xB9402001, 0xF9400114, 0x94000020,
            0xB9400A88, 0xF9402A69, 0xAA0003F3, 0xB9401A6A, 0xF100015F, 0xD65F03C0]
    SIG = "d100c3ff a9017bfd b9402001"

    def table(self, test, entry, signature=True):
        d = tmpdir(test)
        path = d / "sites.toml"
        head = '[[site]]\nname = "save.list"\nat = "after"\n'
        if signature:
            head += f'signature_offset = 0x4\nsignature = "{self.SIG}"\n'
        path.write_text(head + f"builds.{self.OLD} = {{ fn = \"f_1000\", offset = 0xc }}\n"
                               f"builds.{self.NEW} = {entry}\n")
        return str(path)

    def port(self, path, new_words, new_entry, signature=True):
        class Index:
            def functions(self):
                return {0x1000: len(self.words)}

            words = PointKind.BODY

        p = sites_port.Port.__new__(sites_port.Port)
        p.old_build, p.new_build = self.OLD, self.NEW
        p.old_image, p.new_image = image(self, self.BODY), image(self, new_words)
        p.old = p.new = Index()
        row = {"kind": "site", "name": "save.list", "file": path, "at": "after",
               "builds": {self.OLD: {"fn": "f_1000", "offset": 0xc}, self.NEW: dict(new_entry)}}
        if signature:
            row["signature"], row["signature_offset"] = self.SIG, 0x4
        p.rows = [row]
        p.fn_map, p.data_map = {0x1000: 0x1000}, {}
        p.wrote, p.near_miss, p.taken_back = {}, {}, []
        p.off_shift, p.why_addr = {}, {}
        p.fp_by_addr, p.sig_by_addr, p.reasons = {}, {}, {}
        p.checks_dropped, p.point_faults = [], []
        return p

    def entry(self, path):
        with open(path, "rb") as handle:
            return next(r for r in tomllib.load(handle)["site"] if r["name"] == "save.list")["builds"][self.NEW]

    def test_a_word_is_read_as_the_kind_its_form_hooks(self):
        for word, kind in ((0x94000020, "bl"), (0x14000015, "b"), (0x540004E1, "b.cond"), (0x35000140, "cbz"),
                           (0x36000140, "tbz"), (0xD63F0100, "blr"), (0xD61F0000, "br"), (0xD65F03C0, "ret"),
                           (0xD4200000, "trap"), (0xB9402001, "op"), (0xD503237F, "op"), (0xF9400114, "op")):
            self.assertEqual(sites_port.insn_kind(word), kind, hex(word))

    def test_a_point_on_a_call_is_not_a_match_even_when_its_words_are(self):
        """The words at the other build's point read exactly the same, and it is still the wrong place: the row
        hooks after an instruction, and a call is not one."""
        path = self.table(self, '{ fn = "f_1000", offset = 0x14 }')
        p = self.port(path, self.BODY, {"fn": "f_1000", "offset": 0x14})
        self.assertTrue(p.at_fits(p.rows[0], p.new_image, 0x1000 + 0xC)[0])
        fits, why = p.at_fits(p.rows[0], p.new_image, 0x1000 + 0x14)
        self.assertFalse(fits)
        self.assertIn("bl", why)
        ok, why = p.point_shape(0x1000, 0x14, 0x1000, row=p.rows[0])
        self.assertFalse(ok, "identical words at a place the form cannot hook are not a match")
        self.assertIn("plain instruction", why)
        # the same place is a perfectly good point for a row that replaces a call
        self.assertTrue(p.at_fits({"at": "replace"}, p.new_image, 0x1000 + 0x14)[0])

    def test_a_point_past_the_instruction_count_is_still_inside_the_function(self):
        """The lift counts instructions and a table counts bytes: a function of 12 instructions holds a point at
        +0x18, and reading the two units as one sent a whole class of real points to "outside one of the two"."""
        path = self.table(self, '{ fn = "f_1000", offset = 0x18 }')
        p = self.port(path, self.BODY, {"fn": "f_1000", "offset": 0x18})
        ok, why = p.point_shape(0x1000, 0x18, 0x1000, row=p.rows[0])
        self.assertTrue(ok, why)

    def test_a_measured_point_wins_over_the_number_the_entry_happens_to_carry(self):
        """The point's own words name one place in that function, and the entry carries another that is not even
        the wrong kind of instruction: the measurement is the answer, and the entry is restated to it."""
        path = self.table(self, '{ fn = "f_1000", offset = 0x10 }')
        p = self.port(path, self.BODY, {"fn": "f_1000", "offset": 0x10})
        self.assertTrue(p.at_fits(p.rows[0], p.new_image, 0x1000 + 0x10)[0], "only the measurement can catch this one")
        self.assertEqual(p.repair(), 1)
        entry = self.entry(path)
        self.assertEqual(entry["offset"], 0xC, "back to where its words name the point, not where the entry had it")
        self.assertIn("name it once", p.wrote[("site", "save.list")][0])

    def test_a_point_on_a_call_is_moved_to_where_the_rows_signature_puts_it(self):
        """The code at the point itself changed, so its words measure nothing. The signature is the check the core
        reads there, and the old build says how far the point sat past it: that distance is where the point went."""
        new = list(self.BODY)
        new[3] = 0xB9402101      # the point's own instruction rewritten: its words name nothing now
        entry = {"fn": "f_1000", "offset": 0x14, "signature": "d100c3ff a9017bfd b9402101", "signature_offset": 0x4}
        text = '{ fn = "f_1000", offset = 0x14, signature = "d100c3ff a9017bfd b9402101", signature_offset = 0x4 }'
        p = self.port(path := self.table(self, text), new, entry)
        self.assertEqual(p.repair(), 1)
        self.assertEqual(self.entry(path)["offset"], 0xC)
        note = p.wrote[("site", "save.list")][0]
        self.assertIn("bl", note, "the fault that had to be fixed is named in the report")
        self.assertIn("signature matches once", note)
        self.assertEqual(p.point_faults, [])

    def test_a_point_that_cannot_be_moved_is_named_rather_than_left_quiet(self):
        """Nothing measures the place and the row carries no signature: the entry stays as it is, because taking it
        back would blame the row for a question only a person can answer, and the report says plainly what is wrong."""
        new = list(self.BODY)
        new[3] = 0xB9402101
        p = self.port(path := self.table(self, '{ fn = "f_1000", offset = 0x14 }', signature=False),
                      new, {"fn": "f_1000", "offset": 0x14}, signature=False)
        self.assertEqual(p.repair(), 0)
        self.assertEqual(self.entry(path)["offset"], 0x14)
        self.assertEqual(len(p.point_faults), 1)
        self.assertEqual(p.point_faults[0][:2], ("site", "save.list"))
        self.assertIn("bl", p.point_faults[0][2])


class ClassTableNames(unittest.TestCase):
    """A function with no signature, no words that travel and nobody calling it, reached only through a table the
    game built for one of its own classes.  None of that table's other slots has a row to align it on, but its
    accessor slots answer names, and names are text the recompile keeps."""

    TARGET, OLD_TBL, NEW_TBL, RIVAL = 0x803000, 0x9000, 0x9100, 0x9200

    class Index:
        """The parts of a build's code index the class-table route asks about."""

        def __init__(self, fns, slots, refs, strings):
            self.fns, self.slots, self.refs, self.strings = fns, slots, refs, strings

        def functions(self):
            return self.fns

        def fn_slots(self, fn):
            return [(tbl, slot) for tbl, per in self.slots.items() for slot, f in per.items() if f == fn]

        def tbl_slots(self, tbl):
            return self.slots.get(tbl, {})

        def stored(self, tbl, slot):
            return self.slots.get(tbl, {}).get(slot)

        def refs_from(self, fn):
            return [(pc, t) for f, pc, t in self.refs if f == fn]

        def to_of(self, which, target):
            return [(f, pc) for f, pc, t in self.refs if t == target]

        def string_at(self, addr):
            return self.strings.get(addr)

        def strings_named(self, text):
            return [a for a, t in self.strings.items() if t == text]

    def setUp(self):
        p = sites_port.Port.__new__(sites_port.Port)
        # old build: one class table whose slot 40 answers what every class answers, slot 152 its own name,
        # slot 160 what it derives from, and slot 312 the function the row is looking for
        self.old_strings = {0x83000: "ExecuteEveryFrame", 0x83100: "SeqOneShotSortShortCut", 0x83200: "Sequence"}
        p.old = self.Index(
            {0x801000: 3, 0x801010: 3, 0x801020: 3, self.TARGET: 32},
            {self.OLD_TBL: {40: 0x801000, 152: 0x801010, 160: 0x801020, 312: self.TARGET}},
            [(0x801000, 0, 0x83000), (0x801010, 0, 0x83100), (0x801020, 0, 0x83200)],
            self.old_strings)
        # new build: the same table at another address, and a second class table that shares only the
        # answer-every-frame accessor
        self.new_strings = {0x84000: "ExecuteEveryFrame", 0x84100: "SeqOneShotSortShortCut", 0x84200: "Sequence"}
        self.new_slots = {self.NEW_TBL: {40: 0x901000, 152: 0x901010, 160: 0x901020, 312: 0x903000},
                          self.RIVAL: {40: 0x901000, 312: 0x904000}}
        p.new = self.Index(
            {0x901000: 3, 0x901010: 3, 0x901020: 3, 0x903000: 32, 0x904000: 30},
            self.new_slots,
            [(0x901000, 0, 0x84000), (0x901010, 0, 0x84100), (0x901020, 0, 0x84200)],
            self.new_strings)
        p.reasons, p.near_miss = {}, {}
        p.fn_set = {0x901000, 0x901010, 0x901020, 0x903000, 0x904000}
        self.port = p

    NEW_FNS = {0x901000: 3, 0x901010: 3, 0x901020: 3, 0x903000: 32, 0x904000: 30}
    NEW_REFS = [(0x901000, 0, 0x84000), (0x901010, 0, 0x84100), (0x901020, 0, 0x84200)]
    OLD_REFS = [(0x801000, 0, 0x83000), (0x801010, 0, 0x83100), (0x801020, 0, 0x83200)]

    def rebuilt(self, slots=None, strings=None, refs=None, fns=None):
        self.port.new = self.Index(
            {**self.NEW_FNS, **(fns or {})},
            slots if slots is not None else self.new_slots,
            refs if refs is not None else list(self.NEW_REFS),
            strings if strings is not None else self.new_strings)

    def rebuilt_old(self, slots=None, strings=None, refs=None, fns=None, extra=()):
        """The old build, with `extra` slots each holding a function of a given size: (slot, address, instructions)"""
        fns = {0x801000: 3, 0x801010: 3, 0x801020: 3, self.TARGET: 32, **dict(fns or {})}
        slots_here = {40: 0x801000, 152: 0x801010, 160: 0x801020, 312: self.TARGET}
        for slot, fn, size in extra:
            fns[fn] = size
            slots_here[slot] = fn
        self.port.old = self.Index(
            fns,
            {self.OLD_TBL: slots_here} if slots is None else slots,
            refs if refs is not None else list(self.OLD_REFS),
            strings if strings is not None else self.old_strings)

    def test_the_class_is_found_by_the_names_its_table_answers(self):
        got, why = self.port.name_anchor(self.TARGET)
        self.assertEqual(got, 0x903000)
        self.assertIn("names", why or "")

    def test_a_name_the_parent_class_shares_still_counts_where_it_is_said_twice(self):
        """A recompile can keep the same text and move where it is said: what it is said at is not the point, the
        accessor answering it is. Only the class's own name has to be one class's own."""
        self.rebuilt(strings={**self.new_strings, 0x84500: "Sequence"})
        self.rebuilt_old(strings={**self.old_strings, 0x83500: "Sequence"})
        self.assertEqual(self.port.name_anchor(self.TARGET)[0], 0x903000)

    def test_a_name_every_class_answers_does_not_name_a_table(self):
        """Nothing here is one class's own name: every text is said in two places in both builds, so the table that
        wins the slots is still not identified, and the row waits for a person."""
        self.rebuilt(strings={**self.new_strings, 0x84300: "SeqOneShotSortShortCut",
                              0x84400: "Sequence", 0x84500: "ExecuteEveryFrame"})
        self.rebuilt_old(strings={**self.old_strings, 0x83300: "SeqOneShotSortShortCut",
                                  0x83400: "Sequence", 0x83500: "ExecuteEveryFrame"})
        self.assertIsNone(self.port.name_anchor(self.TARGET))
        self.assertIn("other classes answer too", "; ".join(self.port.reasons[self.TARGET]))

    def test_the_table_answered_only_by_every_classs_name_is_not_enough(self):
        """The update renamed the node and dropped what it derives from: only the name every class shares still
        answers there, and it answers at every class table, so nothing is settled."""
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 312: 0x903000}, self.RIVAL: {40: 0x901000, 312: 0x904000}},
                     strings={0x84000: "ExecuteEveryFrame"})
        self.assertIsNone(self.port.name_anchor(self.TARGET))
        self.assertIn("2 tables answer the same names at the same slots there",
                      "; ".join(self.port.reasons[self.TARGET]))

    def test_a_slot_naming_no_function_there_is_reported_not_guessed(self):
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 152: 0x901010, 160: 0x901020, 312: None},
                            self.RIVAL: {40: 0x901000}})
        self.assertIsNone(self.port.name_anchor(self.TARGET))
        self.assertIn("no function", "; ".join(self.port.reasons[self.TARGET]))

    def test_a_long_function_there_is_not_one_that_answers_a_name(self):
        """The route reads the three-instruction accessors that answer a name and do nothing else.  Widen that and
        any method that merely mentions a string lends its table a vote, which is how a rival wins."""
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 152: 0x901010, 312: 0x903000},
                            self.RIVAL: {312: 0x904000}},
                     fns={0x901010: 200})
        self.assertIsNone(self.port.name_anchor(self.TARGET))
        self.assertIn("fewer than 2", "; ".join(self.port.reasons[self.TARGET]))

    def test_a_long_function_here_does_not_lend_its_table_a_name(self):
        """The same rule on the side being ported from.  The update lost the class's own name, so the tables that
        line up do so on the names every class shares plus a debug string a long method happens to mention: only
        the true table lines up on two of its slots, and it is the one the row should take."""
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 160: 0x901020, 312: 0x903000},
                            self.RIVAL: {40: 0x901000, 400: 0x901200, 312: 0x904000}},
                     strings={0x84000: "ExecuteEveryFrame", 0x84200: "Sequence", 0x84600: "DebugTag"},
                     refs=[*self.NEW_REFS, (0x901200, 0, 0x84600)],
                     fns={0x901200: 3})
        self.rebuilt_old(strings={**self.old_strings, 0x83600: "DebugTag"},
                         extra=((400, 0x801100, 200),),
                         refs=[*self.OLD_REFS, (0x801100, 0, 0x83600)])
        self.assertEqual(self.port.name_anchor(self.TARGET)[0], 0x903000)

    def test_one_name_votes_once_however_often_it_is_said(self):
        """A function that points at the same text twice is still one accessor answering one name, so it votes once
        and the report says how many slots answered, not how many times they were said."""
        self.rebuilt(refs=[(0x901000, 0, 0x84000), (0x901010, 0, 0x84100), (0x901020, 0, 0x84200),
                           (0x901020, 4, 0x84200)])
        got, why = self.port.name_anchor(self.TARGET)
        self.assertEqual(got, 0x903000)
        self.assertIn("3 of its 3 slots", why or "")

    def test_one_answering_slot_is_not_enough_to_call_it_the_same_class(self):
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 312: 0x903000}, self.RIVAL: {312: 0x904000}})
        self.assertIsNone(self.port.name_anchor(self.TARGET))
        self.assertIn("fewer than 2", "; ".join(self.port.reasons[self.TARGET]))

    def test_a_rival_holding_the_same_accessors_at_other_slots_gets_no_vote(self):
        """It is the slot that has to match, not only the accessor: a class table that took the same three accessors
        into different slots is not this class, and must not be counted against it."""
        self.rebuilt(slots={self.NEW_TBL: {40: 0x901000, 152: 0x901010, 160: 0x901020, 312: 0x903000},
                            self.RIVAL: {400: 0x901000, 408: 0x901010, 416: 0x901020, 312: 0x904000}})
        got, why = self.port.name_anchor(self.TARGET)
        self.assertEqual(got, 0x903000)
        self.assertIn("ahead of 0 others", why or "")


class PlacesInsideAFunction(unittest.TestCase):
    """A `[[location]]` entry that names an instruction inside a function (`{ fn = ..., offset = ... }`) has to stay
    with the hook site it belongs to: the out-of-memory retry matches a live link register against those places, so a
    site that moves and a return place that does not leaves the retry knowing no allocation at all."""

    # (the retry's own seven, in `CPU_SITES`' order, plus the call its fill knob names by default)
    PAIRS = [
        ("heap.cpuAlloc", "heap.cpuAllocReturn", 4),
        ("heap.cpuAllocOther", "heap.cpuAllocOtherReturn", 4),
        ("heap.objectAlloc", "heap.objectAllocCall", 0),
        ("heap.objectAlloc", "heap.objectAllocReturn", 4),
        ("heap.objectBuffer", "heap.objectBufferReturn", 4),
        ("heap.objectBufferOther", "heap.objectBufferOtherReturn", 4),
        ("heap.blockBuffer", "heap.blockBufferReturn", 4),
        ("heap.blockObject", "heap.blockObjectReturn", 4),
    ]

    def setUp(self):
        with open(SITES, "rb") as handle:
            doc = tomllib.load(handle)
        self.sites = {r["name"]: r for r in doc.get("site", [])}
        self.locations = {r["name"]: r for r in doc.get("location", [])}

    def test_the_retry_names_a_site_of_each_of_its_places(self):
        for site_name, location_name, _ in self.PAIRS:
            self.assertIn(site_name, self.sites, f"no hook site {site_name} for {location_name}")
            self.assertIn(location_name, self.locations, f"no named location {location_name}")

    def test_each_place_is_its_sites_instruction_or_the_one_after(self):
        for site_name, location_name, after in self.PAIRS:
            site, loc = self.sites[site_name], self.locations[location_name]
            for build, entry in sorted(loc["builds"].items()):
                self.assertIn(build, site["builds"], f"{location_name}: {build} has no {site_name} site to follow")
                held = site["builds"][build]
                self.assertEqual(entry["fn"], held["fn"], f"{location_name}: {build} sits in another function")
                self.assertEqual(
                    entry["offset"],
                    held.get("offset", 0) + after,
                    f"{location_name}: {build} is not {site_name}'s instruction + {after}",
                )

    def test_every_location_has_its_line_in_the_games_list(self):
        """`named` refuses a row the game's Rust has no line for; this catches it without an image: the ident is the
        name with its dots made underscores."""
        with open(os.path.join(ROOT, "game", "crates", "game-core", "src", "locations.rs")) as handle:
            listed = set()
            for line in handle:
                line = line.split("//")[0].strip()
                if " = \"" in line:
                    ident, _, name = line.partition(" = \"")
                    listed.add((ident.strip(), name.strip().rstrip('",')))
        for name in sorted(self.locations):
            ident = name.replace(".", "_")
            self.assertIn((ident, name), listed, f"game/crates/game-core/src/locations.rs has no {ident} = \"{name}\"")

    def test_every_such_entry_follows_some_site_of_the_same_table(self):
        """Each of the retry's places is its hook site's instruction or the one after, in the same function. A site that
        gets moved and leaves its return address behind makes the retry deaf again, which is what happened here once."""
        for loc in sorted(self.locations.values(), key=lambda r: r["name"]):
            if not loc["name"].startswith("heap."):
                continue
            for build, entry in sorted(loc["builds"].items()):
                if "offset" not in entry:
                    continue
                want = {entry["offset"], entry["offset"] - 4}
                near = [
                    s["name"]
                    for s in self.sites.values()
                    if build in s["builds"]
                    and s["builds"][build].get("fn") == entry["fn"]
                    and s["builds"][build].get("offset", 0) in want
                ]
                self.assertTrue(
                    near,
                    f"{loc['name']}: {build} +{entry['offset']:#x} is no site's place in {entry['fn']}",
                )


if __name__ == "__main__":
    unittest.main()
