"""Finding a hook site by what is there (nx2/hooks.py: anchors, `in`, fingerprints, the definitions apart from a build's
locations, the reports; docs/dev/reference/hooks.md#anchors), game-free, on made-up code and a made-up lift:

  - the reader: point, in, fingerprint and require read, and each broken rule stops naming the site; a build's locations
    join the definitions in their order, a location with no definition, a required site left out, a definition's key in a
    location (or a location's in the definitions) and arguments that are not the definition's stop it, require = false
    lets a build leave a site out, and a location may give the same arguments in other registers;
  - anchors in a function's body: words (the point a word of them), a call by function, by site and by symbol through a
    PLT stub, a call through a vtable's slot (its register's nearest load), a string's address, a slice from and to another
    site's point or an anchor, an ordinal, a shift; each found other than once stops naming what it found, as do a slice's
    end in another function, a cycle of sites and a site that names one that does not resolve;
  - the shape jump.takeoffVelocity is in: the same call four times, the site's the second after another site's point;
  - fingerprints: by calls, strings and words, narrowed by size and blocks, exactly once; several, or none, stop with the
    candidates or the nearest misses and which test each fails; beside a signature, the two must agree;
  - a signature found nowhere names its nearest misses (all its words but one, and which differs);
  - a site in another's function at an offset is found without the lift (resolve(), patch_clashes());
  - apply()'s line per site says how it was found, and a summary follows; hooks.py check from an earlier lift's image
    files does the same without a lift; hooks.py review writes each hooked function's C with its sites marked.

python -I -B tests/test_hook_anchors.py
"""
import json
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import kit  # noqa: E402,F401  (a64-kit on the path)
import a64_lift  # noqa: E402
import hooks  # noqa: E402

BUILD = "0123456789abcdef0123456789abcdef01234567"
F, G, H = 0x80001000, 0x80002000, 0x80003000
NOP, RET, BLR8 = 0xd503201f, 0xd65f03c0, 0xd63f0100
LDR8_OBJ, LDR8_SLOT = 0xf9400008, 0xf940c908   # (ldr x8, [x0]; ldr x8, [x8, #0x190])


def bl(pc, t):
    return 0x94000000 | (((t - pc) // 4) & 0x3ffffff)


def adrp(pc, addr, rd=1):
    imm = ((addr & ~0xfff) - (pc & ~0xfff)) >> 12
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7ffff) << 5) | rd


def add_lo(addr, rd=1, rn=1):
    return 0x91000000 | ((addr & 0xfff) << 10) | (rn << 5) | rd


class Lift:
    """What locate() and place() read of a64_lift.Lifter: functions' bodies from their words, as the lift classifies them"""

    def __init__(self, funcs, plt=None):
        self.funcs = {}
        for e, words in funcs.items():
            body = {e + 4 * i: (a64_lift.classify(w, e + 4 * i), w) for i, w in enumerate(words)}
            labels = {k[1] for k, _ in body.values() if k[0] in ("b", "bcond", "cbz", "tbz") and k[1] in body}
            self.funcs[e] = (body, labels)
        self.plt = plt or {}
        self.entries = set(funcs) | set(self.plt)
        self.after, self.jt, self.no_local = {}, {}, set()

    def callee(self, t):
        seen = 0
        while t in self.plt and seen < 4:
            t, seen = self.plt[t][0], seen + 1
        return t


def code_of(lift, lo=F, hi=0x80004000):
    """main's code as words from lo, each function's words in place, zeros between"""
    words = [0] * ((hi - lo) // 4)
    for e, (body, _) in lift.funcs.items():
        for pc, (_, w) in body.items():
            words[(pc - lo) // 4] = w
    return struct.pack("<%dI" % len(words), *words)


HEAD = 'format = 1\nbuild = "%s"\n' % BUILD


def one(name="test.site", function=F, at="before", shape="event", **keys):
    lines = ['[[site]]', 'name = "%s"' % name, 'doc = "d"', 'function = "f_%08x"' % function, 'at = "%s"' % at,
             'shape = "%s"' % shape, 'thread = "worker"']
    lines += ["%s = %s" % kv for kv in keys.items()]
    return "\n".join(lines) + "\n"


def sites(*texts, engine=None):
    return hooks.parse_table(HEAD + "".join(texts), "t", BUILD, engine)


def locate(texts, lift, space=None, found=None):
    s = sites(*texts)
    space = space or hooks.Space(code_of(lift), F)
    found = hooks.resolve(s, space.code, space.base) if found is None else found
    hooks.locate(s, lift, found, space)
    return {x.name: x for x in s}, found


SIG_F = '"d10043ff"'   # (f's first word, sub sp, sp, #0x10: what finds it)


class Reader(unittest.TestCase):
    def bad(self, text, *words):
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_table(HEAD + text, "t", BUILD)
        for w in words:
            self.assertIn(w, str(e.exception))

    def test_the_new_keys_read(self):
        a, b, c = sites(one("a.b", signature=SIG_F, point='{ words = "d503201f d65f03c0", at = 1, from = "a.c", ordinal = 0, '
                                                          'shift = -1 }'),
                        one("a.c", at="after", **{"in": '"a.b"', "offset": "4"}),
                        one("a.d", at="entry", fingerprint='{ calls = ["a.b", "_Znwm"], strings = ["x y"], size = [1, 9] }',
                            require="false"))
        self.assertEqual((a.offset, a.point.kind, a.point.at, a.point.start, a.point.ordinal, a.point.shift),
                         (None, "words", 1, "a.c", 0, -1))
        self.assertTrue(a.needs_lift and not b.needs_lift and c.needs_lift)
        self.assertEqual((b.inside, b.offset, b.signature, b.signature_offset), ("a.b", 4, None, 0))
        self.assertEqual((c.fingerprint.calls, c.fingerprint.strings, c.fingerprint.size, c.require), (("a.b", "_Znwm"),
                                                                                                    ("x y",), (1, 9), False))
        self.assertIn("number 0 of the words d503201f d65f03c0 (word 1) after a.c, -1 instruction", a.point.describe())

    def test_each_rule(self):
        cases = [
            (one(offset="0"), "signature, in or fingerprint"),
            (one(signature=SIG_F, offset="0", **{"in": '"x.y"'}), "in names the function"),
            (one(**{"in": '"test.site"'}, offset="0"), "another site's name"),
            (one(**{"in": '"x.y"'}, offset="0"), "names the site x.y"),
            (one(fingerprint="{ calls = [] }", offset="0"), "calls, strings or words"),
            (one(fingerprint='{ calls = ["a"], size = [3, 1] }', offset="0"), "size"),
            (one(fingerprint='{ calls = ["a"], arity = 2 }', offset="0"), "unknown key", "arity"),
            (one(signature=SIG_F, offset="0", point="{ vcall = 8 }"), "not both"),
            (one(signature=SIG_F), "offset"),
            (one(at="entry", signature=SIG_F, point="{ vcall = 8 }"), "point is for"),
            (one(signature=SIG_F, point="{ vcall = 8, call = \"f\" }"), "one of words"),
            (one(signature=SIG_F, point="{ vcall = 12 }"), "multiple of 8"),
            (one(signature=SIG_F, point='{ words = "d503201f", at = 1 }'), "at:"),
            (one(signature=SIG_F, point='{ call = "f_80001000", at = 0 }'), "at is for words"),
            (one(signature=SIG_F, point='{ call = "a b" }'), "call:"),
            (one(signature=SIG_F, point='{ string = "" }'), "string:"),
            (one(signature=SIG_F, point='{ vcall = 8, from = { vcall = 8, to = "x.y" } }'), "no from or to of its own"),
            (one(signature=SIG_F, point='{ vcall = 8, ordinal = -1 }'), "ordinal"),
            (one(signature=SIG_F, point='{ vcall = 8, of = 2 }'), "of is for an ordinal"),
            (one(signature=SIG_F, point='{ vcall = 8, ordinal = 2, of = 2 }'), "of: how many matches", "more than the ordinal"),
            (one(signature=SIG_F, point='{ vcall = 8, shift = 1.5 }'), "shift"),
            (one(signature=SIG_F, point='{ vcall = 8, from = "x.y" }'), "names the site x.y"),
            (one(**{"in": '"x.y"'}, offset="0", signature_offset="4"), "signature_offset is for a signature"),
            (one(signature=SIG_F, offset="0", require="1"), "require"),
        ]
        for text, *words in cases:
            with self.subTest(words=words):
                self.bad(text, *words)


DEFS = '''format = 2
[[site]]
name = "a.one"
doc = "d"
at = "after"
shape = "event"
thread = "worker"
args = ["x19:ptr:obj", "w9:u32"]

[[site]]
name = "a.two"
doc = "d"
shape = "event"
thread = "worker"
require = false
'''
LOCS = '''format = 2
build = "%s"
[[site]]
name = "a.one"
function = "f_80001000"
offset = 8
signature = "d10043ff"
''' % BUILD


class Split(unittest.TestCase):
    def join(self, defs=DEFS, locs=LOCS):
        return hooks.join(hooks.parse_definitions(defs, "d.toml"), hooks.parse_locations(locs, "l.toml", BUILD), "d.toml",
                          "l.toml")

    def bad(self, what, defs=DEFS, locs=LOCS):
        with self.assertRaises(hooks.TableError) as e:
            self.join(defs, locs)
        self.assertIn(what, str(e.exception))
        return str(e.exception)

    def test_definitions_and_locations_join(self):
        (s,) = self.join()   # (a.two is not required: this build leaves it out)
        self.assertEqual((s.name, s.at, s.offset, s.args), ("a.one", "after", 8, ("x19:ptr:obj", "w9:u32")))
        two = LOCS + '[[site]]\nname = "a.two"\nfunction = "f_80002000"\nsignature = "d503201f"\n'
        self.assertEqual([x.name for x in self.join(locs=two)], ["a.one", "a.two"])   # (the definitions' order)
        moved = LOCS + 'args = ["x20:ptr:obj", "w8:u32"]\n'   # (the same arguments in this build's registers)
        self.assertEqual(self.join(locs=moved)[0].args, ("x20:ptr:obj", "w8:u32"))

    def test_each_rule_of_the_split(self):
        self.assertIn("l.toml", self.bad("not located in this build", locs='format = 2\nbuild = "%s"\n' % BUILD))
        self.bad("does not define it", locs=LOCS + '[[site]]\nname = "a.three"\nfunction = "f_80001000"\nsignature = "d10043ff"\n')
        self.bad("args: the definition's arguments", locs=LOCS + 'args = ["x20:ptr:other", "w8:u32"]\n')
        self.bad("args: the definition's arguments", locs=LOCS + 'args = ["x20:u64:obj", "w8:u32"]\n')
        self.bad("args: the definition's arguments", locs=LOCS + 'args = ["x20:ptr:obj"]\n')
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_definitions(DEFS + 'offset = 4\n', "d.toml")
        self.assertIn("its locations.toml", str(e.exception))
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_locations(LOCS + 'shape = "data"\n', "l.toml", BUILD)
        self.assertIn("host/game/sites.toml", str(e.exception))
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_definitions(DEFS + '[[site]]\nname = "a.one"\n', "d.toml")
        self.assertIn("defined twice", str(e.exception))
        with self.assertRaises(hooks.TableError):
            hooks.parse_definitions(DEFS.replace("format = 2", "format = 1"), "d.toml")
        with self.assertRaises(hooks.TableError):
            hooks.parse_locations(LOCS.replace(BUILD, "e" + BUILD[1:]), "l.toml", BUILD)

    def test_the_repository_keeps_them_apart(self):
        defs = hooks.parse_definitions(Path(hooks.DEFS).read_text(encoding="utf-8"))
        self.assertTrue(defs)
        for b in os.listdir(hooks.GAME):
            locs = hooks.parse_locations(Path(hooks.table_path(b)).read_text(encoding="utf-8"), b, b)
            self.assertEqual(list(locs), [d["name"] for d in defs if d["name"] in locs], "%s: not in the definitions' order" % b)
            self.assertFalse(os.path.exists(os.path.join(hooks.GAME, b, "sites.toml")), "a one-file table left in " + b)


class Anchors(unittest.TestCase):
    def lift(self):
        # f: sub sp; nop; bl g; nop; ldr x8,[x0]; ldr x8,[x8,#0x190]; blr x8; nop; bl g; nop; ret
        f = [0xd10043ff, NOP, bl(F + 8, G), NOP, LDR8_OBJ, LDR8_SLOT, BLR8, NOP, bl(F + 32, G), NOP, RET]
        return Lift({F: f, G: [0xd10083ff, RET], H: [0xd100c3ff, RET]})

    def point(self, anchor, *more, at="before", lift=None, space=None):
        s, _ = locate([one(signature=SIG_F, at=at, point=anchor), *more], lift or self.lift(), space)
        return s["test.site"].offset

    def fails(self, anchor, *words, more=(), lift=None):
        with self.assertRaises(hooks.ResolveError) as e:
            locate([one(signature=SIG_F, point=anchor), *more], lift or self.lift())
        for w in words:
            self.assertIn(w, str(e.exception))
        return str(e.exception)

    def test_words_shift_and_ordinal(self):
        self.assertEqual(self.point('{ words = "f9400008 f940c908 d63f0100", at = 2 }'), 0x18)
        self.assertEqual(self.point('{ words = "f9400008 f940c908", shift = 2 }'), 0x18)
        self.assertEqual(self.point('{ words = "d503201f", ordinal = 2 }'), 0x1c)
        self.fails('{ words = "d503201f" }', "found 4 times", "+0x4, +0xc, +0x1c, +0x24", "an ordinal, a slice or more words")
        self.fails('{ words = "d503201f", ordinal = 4 }', "4 matches", "no number 4")
        # (of: the matches counted, so one more or one fewer moves no point unnoticed)
        self.assertEqual(self.point('{ words = "d503201f", ordinal = 2, of = 4 }'), 0x1c)
        self.fails('{ words = "d503201f", ordinal = 2, of = 3 }', "4 matches in f_80001000", "not the 3 it expects")
        self.fails('{ words = "d503201f", ordinal = 2, of = 5 }', "4 matches in f_80001000", "not the 5 it expects")
        self.fails('{ words = "12345678" }', "not found in f_80001000")
        self.fails('{ words = "d65f03c0", shift = 1 }', "not an instruction")

    def test_calls(self):
        self.assertEqual(self.point('{ call = "f_80002000", ordinal = 1, shift = 1 }'), 0x24)
        g_site = one("test.g", G, at="entry", signature='"d10083ff"')
        self.assertEqual(self.point('{ call = "test.g", ordinal = 0 }', g_site), 0x8)
        self.fails('{ call = "f_80003000" }', "not found")
        self.fails('{ call = "nosuch" }', "no site, function (f_<address>) or exported symbol is named nosuch")
        # (a symbol: the export's address, reached through a PLT stub the lift knows)
        stub = 0x80003800
        lift = Lift({F: [0xd10043ff, bl(F + 4, stub), RET], H: [0xd100c3ff, RET]}, plt={stub: (H, 0)})
        space = hooks.Space(code_of(lift), F, exports={"_ZN2nn2os11SleepThreadE": H})
        self.assertEqual(self.point('{ call = "_ZN2nn2os11SleepThreadE" }', lift=lift, space=space), 0x4)

    def test_a_call_through_a_vtable_slot(self):
        self.assertEqual(self.point("{ vcall = 0x190 }"), 0x18)
        self.fails("{ vcall = 0x198 }", "not found")
        # (the register's nearest load decides: x8 loaded again after the slot's load is not that slot's call)
        lift = Lift({F: [0xd10043ff, LDR8_SLOT, 0xf9400508, BLR8, RET]})   # (ldr x8, [x8, #0x190]; ldr x8, [x8, #8]; blr x8)
        self.fails("{ vcall = 0x190 }", "not found", lift=lift)
        self.assertEqual(self.point("{ vcall = 8 }", lift=lift), 0xc)

    def test_a_string(self):
        image = bytes(0x3000) + b"\0Title_00\0Other\0"
        addr = F + 0x3001
        words = [0xd10043ff, adrp(F + 4, addr), NOP, add_lo(addr), RET]
        lift = Lift({F: words})
        space = hooks.Space(code_of(lift), F, image, F)
        self.assertEqual(self.point('{ string = "Title_00" }', lift=lift, space=space), 0xc)
        with self.assertRaises(hooks.ResolveError):
            locate([one(signature=SIG_F, point='{ string = "Title" }')], lift, space)   # (not a whole string)
        self.assertEqual(hooks.string_addresses(space, "Other"), {F + 0x300a})

    def test_a_slice(self):
        mark = one("test.mark", at="after", **{"in": '"test.site"'}, offset="0xc")
        self.assertEqual(self.point('{ words = "d503201f", from = "test.mark", ordinal = 0 }', mark), 0x1c)
        self.assertEqual(self.point('{ words = "d503201f", to = "test.mark" }', mark), 0x4)
        self.assertEqual(self.point('{ words = "d503201f", from = { vcall = 0x190 }, to = { call = "f_80002000", ordinal = 1 } }'),
                         0x1c)
        other = one("test.other", H, at="entry", signature='"d100c3ff"')
        self.fails('{ words = "d503201f", from = "test.other" }', "test.other's point is in f_80003000", more=(other,))

    def test_waits_cycles_and_failures(self):
        a = one("test.a", at="after", **{"in": '"test.b"'}, point='{ words = "d503201f", ordinal = 0 }')
        b = one("test.b", at="after", **{"in": '"test.a"'}, point='{ words = "d503201f", ordinal = 0 }')
        with self.assertRaises(hooks.ResolveError) as e:
            locate([a, b], self.lift(), found={})
        self.assertIn("a cycle", str(e.exception))
        broken = one("test.broken", at="after", signature=SIG_F, point='{ words = "12345678" }')
        uses = one("test.uses", at="after", **{"in": '"test.broken"'}, offset="4")
        later = one("test.later", signature=SIG_F, point='{ words = "d503201f", from = "test.broken" }')
        with self.assertRaises(hooks.ResolveError) as e:
            locate([broken, uses, later], self.lift())
        self.assertIn("2 site(s)", str(e.exception))   # (test.uses needs test.broken's function alone, which is found)
        self.assertIn("test.later: it names test.broken, which does not resolve", str(e.exception))

    def test_the_shape_of_jump_takeoff_velocity(self):
        """The same set-velocity call four times in one function; another site's point between the second and the third;
        the site is the second after it (the first hands a zero): the old guard's place, found by what it is"""
        call = [LDR8_OBJ, LDR8_SLOT, BLR8]
        f = [0xd10043ff] + call + [NOP] + call + [0xf9407a98] + call + [NOP] + call + [RET]
        lift = Lift({F: f})
        drive = one("test.drive", at="after", shape="data", signature='"f9407a98"', signature_offset="0x20", offset="0x20")
        takeoff = one("test.takeoff", **{"in": '"test.drive"'},
                      point='{ from = "test.drive", vcall = 0x190, ordinal = 1, of = 2 }')
        s, found = locate([drive, takeoff], lift)
        self.assertEqual(s["test.takeoff"].offset, 4 * (len(f) - 2), "not the last copy's blr")
        self.assertEqual(found["test.takeoff"], F)
        self.assertIn("in test.drive's function; point: number 1 of 2 of the call through vtable slot 0x190 after test.drive",
                      s["test.takeoff"].how)
        # (a third copy after the other site: the second is no longer surely the one, so the lift stops naming it)
        more = Lift({F: f[:-1] + call + [RET]})
        with self.assertRaises(hooks.ResolveError) as e:
            locate([drive, takeoff], more)
        self.assertIn("test.takeoff: its point, number 1 of 2 of the call through vtable slot 0x190 after test.drive: "
                      "3 matches in f_80001000", str(e.exception))
        hooks.place(list(s.values()), lift, found, log=lambda *_: None)
        self.assertIn("hos_site_fn_test_takeoff", lift.site_before[F + 4 * (len(f) - 2)])


class Fingerprints(unittest.TestCase):
    def lift(self):
        s1, s2 = F + 0x3001, F + 0x3010
        return Lift({
            F: [0xd10043ff, bl(F + 4, H), adrp(F + 8, s1), add_lo(s1), RET],
            G: [0xd10083ff, bl(G + 4, H), NOP, NOP, NOP, NOP, RET],
            H: [0xd100c3ff, adrp(H + 4, s2), add_lo(s2), RET],
        })

    def space(self, lift):
        return hooks.Space(code_of(lift), F, bytes(0x3000) + b"\0menu\0" + bytes(10) + b"save\0", F)

    def find(self, fp, lift=None):
        lift = lift or self.lift()
        s, found = locate([one(at="entry", fingerprint=fp)], lift, self.space(lift))
        return found["test.site"], s["test.site"]

    def fails(self, fp, *words):
        lift = self.lift()
        with self.assertRaises(hooks.ResolveError) as e:
            locate([one(at="entry", fingerprint=fp)], lift, self.space(lift))
        for w in words:
            self.assertIn(w, str(e.exception))

    def test_found_exactly_once(self):
        self.assertEqual(self.find('{ calls = ["f_80003000"], strings = ["menu"] }')[0], F)
        self.assertEqual(self.find('{ calls = ["f_80003000"], size = [6, 9] }')[0], G)
        self.assertEqual(self.find('{ strings = ["save"] }')[0], H)
        self.assertEqual(self.find('{ words = "d503201f d503201f" }')[0], G)
        e, s = self.find('{ calls = ["f_80003000"], blocks = [1, 1], size = [1, 5] }')
        self.assertEqual((e, s.how), (F, "fingerprint"))

    def test_several_or_none(self):
        self.fails('{ calls = ["f_80003000"] }', "matches 2 functions", "f_80001000, f_80002000")
        self.fails('{ calls = ["f_80003000"], strings = ["save"] }', "no function passes",
                   "f_80003000 fails calls f_80003000")   # (the string's one function, which does not call itself)
        self.fails('{ strings = ["nowhere"] }', "no function makes the string 'nowhere'")
        self.fails('{ calls = ["f_80003000"], size = [100, 200] }', "fails has 100 to 200 instructions")

    def test_beside_a_signature(self):
        lift = self.lift()
        s, _ = locate([one(at="entry", signature=SIG_F, fingerprint='{ strings = ["menu"] }')], lift, self.space(lift))
        self.assertEqual(s["test.site"].how, "signature and fingerprint")
        with self.assertRaises(hooks.ResolveError) as e:
            locate([one(at="entry", signature=SIG_F, fingerprint='{ strings = ["save"] }')], lift, self.space(lift))
        self.assertIn("its signature finds f_80001000, its fingerprint f_80003000", str(e.exception))


class WithoutTheLift(unittest.TestCase):
    def test_nearest_misses(self):
        code = struct.pack("<6I", 0xd10043ff, 0x910043fd, 0xf9400c09, NOP, 0xd10043ff, 0x12345678)
        sig = hooks.parse_signature("d10043ff 910043fd f9400c08")
        self.assertEqual(hooks.near(sig, hooks.words_of(code), F), [(F, 2)])
        s = sites(one(at="after", signature='"d10043ff 910043fd f9400c08"', offset="0"))
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.resolve(s, code, F)
        self.assertIn("not found; nearest, all its words but one: 0x80001000 (word 2 differs)", str(e.exception))

    def test_in_another_sites_function_at_an_offset(self):
        code = struct.pack("<5I", NOP, 0xd10043ff, NOP, 0xb9421279, RET)
        s = sites(one("test.a", at="entry", signature='"d10043ff"'),
                  one("test.b", at="after", **{"in": '"test.a"'}, offset="4", guards='[{ offset = 8, signature = "b9421279" }]'))
        self.assertEqual(hooks.resolve(s, code, F), {"test.a": F + 4, "test.b": F + 4})
        s = sites(one("test.a", at="entry", signature='"d10043ff"'),
                  one("test.b", at="after", **{"in": '"test.a"'}, offset="4", guards='[{ offset = 4, signature = "b9421279" }]'))
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.resolve(s, code, F)
        self.assertIn("test.b: in test.a's function, but its guard at +0x4", str(e.exception))
        # (a patch file that writes test.b's instruction is refused, as one that writes test.a's signature is)
        with tempfile.TemporaryDirectory() as d, \
                mock.patch.object(hooks, "load", lambda b, game=None: sites(
                    one("test.a", at="entry", signature='"d10043ff"'), one("test.b", at="after", **{"in": '"test.a"'},
                                                                           offset="4"))):
            word = lambda off, w: [[off + i, (w >> (8 * i)) & 0xff] for i in range(4)]
            got = hooks.patch_clashes(BUILD, code, 0, [word(0x8, 0x12345678), word(0x10, 0)], game=d)
            self.assertEqual([(i, n) for i, n, _ in got], [(0, "test.b")])
            self.assertIn("f_80001000+0x4", got[0][2])


def image_dir(d, lift, build=BUILD):
    """The files an earlier lift writes into its image folder, for hooks.py check: image.bin from the base, image.json,
    functions.json"""
    code = code_of(lift)
    base = F - 0x1000
    Path(d, "image.bin").write_bytes(bytes(0x1000) + code)
    Path(d, "image.json").write_text(json.dumps({
        "base": base, "hooks": [], "exports": {},
        "modules": [{"name": "main", "base": base, "size": 0x1000 + len(code), "build_id": build,
                     "segments": [{"name": ".text", "addr": F, "size": len(code)}]}]}), encoding="utf-8")
    Path(d, "functions.json").write_text(json.dumps({"%x" % e: [len(b), "main"] for e, (b, _) in lift.funcs.items()}),
                                         encoding="utf-8")


def two_files(d, text):
    """(as tests/test_hooks.py put) a one-file table as the repository's two: d/sites.toml and d/sites/<build>/locations.toml"""
    game = os.path.join(d, "sites")
    os.makedirs(os.path.join(game, BUILD))
    defs, locs = [], []
    for l in text.splitlines():
        key = l.split(" = ")[0] if " = " in l else l.strip()
        if key == "format":
            defs.append("format = 2")
            locs.append("format = 2")
        elif key == "build":
            locs.append(l)
        elif key in ("[[site]]", "name", ""):
            defs.append(l)
            locs.append(l)
        else:
            (defs if key in hooks.DEF_KEYS else locs).append(l)
    Path(d, "sites.toml").write_text("\n".join(defs) + "\n", encoding="utf-8")
    Path(game, BUILD, "locations.toml").write_text("\n".join(locs) + "\n", encoding="utf-8")
    return game


class Reports(unittest.TestCase):
    TABLE = HEAD + one("test.g", G, at="entry", signature='"d10083ff"') + \
        one(signature=SIG_F, point='{ call = "test.g", ordinal = 1 }') + \
        one("test.h", H, at="after", **{"in": '"test.g"'}, offset="4").replace('"f_80003000"', '"f_80002000"')

    def lift(self):
        return Lift({F: [0xd10043ff, bl(F + 4, G), NOP, bl(F + 12, G), RET], G: [0xd10083ff, NOP, RET]})

    def test_apply_says_how_each_was_found(self):
        lift = self.lift()
        code = code_of(lift)
        img = type("Img", (), {})()
        img.code, img.mem = [(F, F + len(code), "main")], bytearray(code)
        import nx_image
        with tempfile.TemporaryDirectory() as d, mock.patch.object(nx_image, "MAIN_BASE", F):
            game = two_files(d, self.TABLE)
            Path(d, "sites.def").write_text('HOS_SITE(test_g, "test.g")\nHOS_SITE(test_site, "test.site")\n'
                                            'HOS_SITE(test_h, "test.h")\n', encoding="utf-8")
            log = []
            self.assertEqual(hooks.apply(lift, img, BUILD, game=game, host_def=str(Path(d, "sites.def")), log=log.append), 3)
        self.assertIn("hooks: test.g at f_80002000's entry [by signature]", log)
        self.assertIn("hooks: test.site before f_80001000+0xc [by signature; point: number 1 of the call to test.g]", log)
        self.assertIn("hooks: test.h after f_80002000+0x4 [by in test.g's function]", log)
        self.assertEqual(log[-1], "hooks: 3 site(s), each found exactly once and placed (1 by signature, 1 by an anchor in "
                                  "the function, 1 by another site's function)")

    def test_check_from_an_earlier_lifts_image(self):
        lift = self.lift()
        with tempfile.TemporaryDirectory() as d:
            game = two_files(d, self.TABLE)
            img = os.path.join(d, "image")
            os.makedirs(img)
            image_dir(img, lift)
            out = []
            self.assertEqual(hooks.check(img, game=game, log=out.append), 0)
            text = "\n".join(out)
            self.assertRegex(text, r"test\.site +f_80001000 before +\+0xc +by signature; point: number 1 of the call to test\.g")
            self.assertIn("3 site(s), each found exactly once", out[-1])
            broken = self.TABLE.replace("ordinal = 1", "ordinal = 2")
            os.remove(os.path.join(d, "sites.toml"))
            import shutil
            shutil.rmtree(game)
            game = two_files(d, broken)
            out = []
            self.assertEqual(hooks.check(img, game=game, log=out.append), 1)
            self.assertIn("2 matches in f_80001000 (+0x4, +0xc), no number 2", "\n".join(out))

    def test_review_marks_each_site(self):
        gen = ('void f_80001000(Ctx *__restrict A64_NOESC c) {\n    x;\n'
               '    { extern ... if (hos_site_on_test_site) hos_site_fn_test_site(c); }   /* (nx2/hooks.py: site test.site) */\n'
               '    y;\n}\n\nvoid f_80002000(Ctx *__restrict A64_NOESC c) {\n    { extern void f_180002000(Ctx *A64_NOESC); '
               'f_180002000(c); }\n    { if (hos_site_on_test_g) hos_site_fn_test_g(c); }   /* (nx2/hooks.py: site test.g) */\n}\n'
               'void f_180002000(Ctx *__restrict A64_NOESC c) {\n    z;\n}\n\nvoid f_80004000(Ctx *__restrict A64_NOESC c) {\n}\n')
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "gen"))
            Path(d, "gen", "code_000.c").write_text(gen, encoding="utf-8")
            Path(d, "gen", "code_001.c").write_text("void f_80005000(Ctx *__restrict A64_NOESC c) {\n}\n", encoding="utf-8")
            out = os.path.join(d, "review")
            n = hooks.review(os.path.join(d, "gen"), out, sites(*[one("test.site", signature=SIG_F, offset="8"),
                                                                    one("test.g", G, at="return", signature=SIG_F),
                                                                    one("test.none", H, at="entry", signature=SIG_F)]),
                             log=lambda *_: None)
            self.assertEqual(n, 3)
            site = Path(out, "test.site.c").read_text(encoding="utf-8")
            self.assertIn("never commit", site)
            self.assertIn("/* >>> site test.site >>> */\n    { extern ... if (hos_site_on_test_site)", site)
            self.assertNotIn("f_80004000", site)
            g = Path(out, "test.g.c").read_text(encoding="utf-8")
            self.assertIn("void f_180002000(", g)   # (a return site's file: the wrapper and the function under it)
            index = Path(out, "index.txt").read_text(encoding="utf-8")
            self.assertIn("test.none: NOT IN THE LIFTED C", index)
            self.assertIn("test.g: f_80002000, f_180002000", index)


if __name__ == "__main__":
    unittest.main()
