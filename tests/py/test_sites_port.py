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


if __name__ == "__main__":
    unittest.main()
