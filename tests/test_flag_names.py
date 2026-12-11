"""The flag name list (game/modapi/flag-names.tsv, Modding API spec 9.2) stays one a mod and `mod data` can read: four
columns a line, names sorted and each once, no two names of one hash (MurmurHash3, x86, 32 bits, seed 0: the game's
hash of a flag's name; two names of one hash are a collision, and only one of them can be the game's), no number of
the game's files in a name (a placement's id), a kind and a category of the documented sets, every category explained
in docs/modding/flag-names.md and every flag it names in the list.

    python -I -B tests/test_flag_names.py
"""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
LIST = ROOT / "game/modapi/flag-names.tsv"
DOC = ROOT / "docs/modding/flag-names.md"
HEADER = ["name", "kind", "category", "meaning"]
# (what the game keeps: its GameDataList's kinds, lower case; the four `get` reads, boolexp, string, then the rest)
KINDS = {"bool", "int", "uint", "enum", "boolexp", "string", "float", "struct", "intarray", "uintarray", "floatarray",
         "boolarray", "enumarray", "vector3", "uint64", "uint64array", "int64", "int64array", "string16", "string32",
         "string64array", "wstring16", "wstring16array", "binary", "binaryarray"}
NAME = re.compile(r"[\x21-\x7e]+")


def murmur3(data):
    c1, c2, h, n = 0xCC9E2D51, 0x1B873593, 0, len(data)
    mix = lambda k: ((((k * c1) & 0xFFFFFFFF) << 15 | ((k * c1) & 0xFFFFFFFF) >> 17) & 0xFFFFFFFF) * c2 & 0xFFFFFFFF
    for i in range(0, n - n % 4, 4):
        h ^= mix(int.from_bytes(data[i:i + 4], "little"))
        h = ((((h << 13) | (h >> 19)) & 0xFFFFFFFF) * 5 + 0xE6546B64) & 0xFFFFFFFF
    if n % 4:
        h ^= mix(int.from_bytes(data[n - n % 4:], "little"))
    h ^= n
    h = ((h ^ (h >> 16)) * 0x85EBCA6B) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 0xC2B2AE35) & 0xFFFFFFFF
    return h ^ (h >> 16)


def rows():
    lines = [l for l in LIST.read_bytes().decode("utf-8").split("\n") if l and not l.startswith("#")]
    return lines[0].split("\t"), [l.split("\t") for l in lines[1:]]


class FlagNames(unittest.TestCase):
    def test_murmur3_is_the_games(self):
        # (the Voice Language option's hash, as issue #125 gives it)
        self.assertEqual(murmur3(b""), 0)
        self.assertEqual(murmur3(b"OptionData.VoiceLanguage"), 0xA2DCDC9D)

    def test_each_line_is_a_name_a_kind_a_category_and_a_meaning(self):
        header, body = rows()
        self.assertEqual(header, HEADER)
        self.assertGreater(len(body), 10000)
        categories = set(re.findall(r"^\| `(\w+)` \|", DOC.read_text(encoding="utf-8"), re.M))
        self.assertTrue(categories, "the doc's table of categories")
        for r in body:
            self.assertEqual(len(r), 4, r)
            name, kind, category, meaning = r
            self.assertTrue(NAME.fullmatch(name), name)
            # (a placement's id, or another number of the game's files: a mod makes such a name at run time)
            self.assertIsNone(re.search(r"[0-9]{9,}", name), name)
            self.assertIn(kind, KINDS, name)
            self.assertIn(category, categories, name)
            self.assertNotIn("\r", meaning, name)

    def test_every_flag_the_doc_names_is_in_the_list(self):
        names = {r[0] for r in rows()[1]}
        cited = {m for m in re.findall(r"`([A-Z][\w.]*)`", DOC.read_text(encoding="utf-8")) if "_" in m or "." in m}
        # (and the strings of its examples; one ending in "." is a prefix a mod completes)
        cited |= {m for m in re.findall(r'"([A-Z]\w*[._][\w.]*)"', DOC.read_text(encoding="utf-8")) if m[-1] != "."}
        self.assertGreater(len(cited), 30)
        self.assertEqual(sorted(cited - names), [])

    def test_names_are_sorted_once_and_no_two_share_a_hash(self):
        _, body = rows()
        names = [r[0] for r in body]
        self.assertEqual(names, sorted(set(names)))
        seen = {}
        for n in names:
            h = murmur3(n.encode())
            self.assertNotIn(h, seen, "%s and %s hash alike: one is a collision" % (n, seen.get(h)))
            seen[h] = n


if __name__ == "__main__":
    unittest.main()
