"""The hook compiler (nx2/hooks.py, docs/dev/reference/hooks.md), game-free:

  - the site table's reader: a table that follows the format reads; each rule broken stops with the file, the site and
    the rule (unknown keys, names, shapes, a filter off the serial thread, arguments by register and type, the signature's
    words and masks, offsets, the format and the build); a vslot site reads (the format has it) and stops the lift;
  - the repository's tables: each reads with its folder's build id, and every site has its flag and slot in
    host/game/sites.def;
  - the resolver on a made-up code blob: a signature found exactly once resolves; not found, or found twice, stops with
    the site's name; masked bits and words are ignored, a place off the 4-byte grid is not one, and the numpy search and
    the plain one agree;
  - the placement against a made-up lift: a site after a plain instruction goes to Lifter.after (after what was there),
    one at an entry to Lifter.site_entry; a branch, a function the signature does not name, an address with no function
    stop it; a point inside a loop is reported;
  - the emit: a function with an entry site starts with the hook, before its locals; any other function is written
    byte for byte as without the wrapper;
  - parity gate 1's half that needs no game: a table present with no sites places nothing and changes no table of the
    lift, so every function is written as without it (tests/test_hooks_emit.py does the same with the kit's own emit);
  - the lift key: a table changed lifts again, the same tables do not.

python -I -B tests/test_hooks.py
"""
import importlib.util
import io
import os
import struct
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import kit  # noqa: E402,F401  (a64-kit on the path)
import hooks  # noqa: E402

BUILD = "0123456789abcdef0123456789abcdef01234567"
HEAD = 'format = 1\nbuild = "%s"\n' % BUILD
SITE = '''
[[site]]
name = "test.step"
doc = "A step"
function = "f_80001000"
at = "after"
offset = 0x8
signature = "d10043ff 9100?3fd f9400000/ffc003e0"
shape = "event"
thread = "worker"
args = ["x19:ptr:anim", "s0:f32:time", "w9:u32"]
'''


def table(*sites):
    return HEAD + "".join(sites)


def site(**changes):
    """SITE with keys replaced (None: the key taken out)"""
    lines = [l for l in SITE.strip().splitlines()]
    out = []
    for l in lines:
        key = l.split(" = ")[0] if " = " in l else None
        if key in changes:
            if changes[key] is not None:
                out.append("%s = %s" % (key, changes.pop(key)))
            else:
                changes.pop(key)
        else:
            out.append(l)
    out += ["%s = %s" % kv for kv in changes.items() if kv[1] is not None]
    return "\n" + "\n".join(out) + "\n"


def put(d, text, build=BUILD):
    """A one-file table (format = 1) written as the repository keeps one, in d's sites/: the definitions in d/sites.toml
    (host/game/sites.toml), the locations in d/sites/<build>/locations.toml. Returns the folder load() and apply() take
    (hooks.GAME's place)"""
    game = os.path.join(d, "sites")
    os.makedirs(os.path.join(game, build), exist_ok=True)
    defs, locs = [], []
    for l in text.splitlines():
        key = l.split(" = ")[0] if " = " in l else l.strip()
        if key == "format":
            defs.append("format = 2")
            locs.append("format = 2")
        elif key in ("build",):
            locs.append(l)
        elif key in ("[[site]]", "name", ""):
            defs.append(l)
            locs.append(l)
        elif key in hooks.DEF_KEYS:
            defs.append(l)
        else:
            locs.append(l)
    Path(d, "sites.toml").write_text("\n".join(defs) + "\n", encoding="utf-8")
    Path(game, build, "locations.toml").write_text("\n".join(locs) + "\n", encoding="utf-8")
    return game


class Reader(unittest.TestCase):
    def bad(self, text, *words):
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_table(text, "host/game/sites/x/sites.toml", BUILD)
        for w in words:
            self.assertIn(w, str(e.exception))
        self.assertIn("host/game/sites/x/sites.toml", str(e.exception))
        return str(e.exception)

    def test_a_table_reads(self):
        sites = hooks.parse_table(table(SITE, site(name='"test.other"', at='"entry"', offset=None, shape='"filter"',
                                                   thread='"serial"', returns='"u32"')), "t", BUILD)
        self.assertEqual([s.name for s in sites], ["test.step", "test.other"])
        s, e = sites
        self.assertEqual((s.kind, s.function, s.at, s.offset, s.signature_offset, s.module), ("code", "f_80001000", "after", 8, 0, "main"))
        self.assertEqual(s.signature, ((0xd10043ff, 0xffffffff), (0x910003fd, 0xffff0fff), (0xf9400000, 0xffc003e0)))
        self.assertEqual(s.args, ("x19:ptr:anim", "s0:f32:time", "w9:u32"))
        self.assertEqual(s.ident, "test_step")
        self.assertEqual((e.at, e.offset, e.returns), ("entry", 0, "u32"))
        self.assertEqual(hooks.format_signature(s.signature), "d10043ff 9100?3fd f9400000/ffc003e0")

    def test_an_empty_table_reads(self):
        self.assertEqual(hooks.parse_table(HEAD, "t", BUILD), [])
        self.assertEqual(hooks.parse_table(HEAD, "t", BUILD.upper()), [])   # (the folder's name in capitals is the same build)

    def test_the_table_itself(self):
        self.bad("format = 1\nbuild = ", "not TOML")
        self.bad(HEAD.replace("format = 1", "format = 2"), "format = 1")
        self.bad(HEAD.replace(BUILD, "e0f3ccfa"), "build")
        self.bad(HEAD.replace(BUILD, "e" + BUILD[1:]), "the folder's is")
        self.bad(HEAD + "sites = []\n", "unknown key", "sites")
        self.bad(HEAD + "site = 1\n", "[[site]]")

    def test_each_rule_of_a_site(self):
        cases = [
            (site(nme='"x"'), "unknown key", "nme"),
            (site(name='"Text.step"'), "name"),
            (site(name='"text..step"'), "name"),
            (site(name='"text.step-2"'), "name"),
            (site(doc='""'), "doc"),
            (site(doc=None), "doc"),
            (site(kind='"vtable"'), "kind"),
            (site(shape='"hook"'), "shape"),
            (site(thread='"main"'), "thread"),
            (site(shape='"filter"'), "serial"),
            (site(args='["x31:ptr"]'), "no register x31"),
            (site(args='["x19:f32"]'), "a x register holds"),
            (site(args='["s0:u32"]'), "a s register holds"),
            (site(args='["q0:f32"]'), "not an argument"),
            (site(args='"x0:ptr"'), "args is a list"),
            (site(args='["x0:ptr:a", "x1:ptr:a"]'), "share a name"),
            (site(returns='"string"'), "returns"),
            (site(module='"sdk"'), "module"),
            (site(function=None), "function"),
            (site(function='"f_80b1e14"'), "function"),
            (site(function='"0x80b1e140"'), "function"),
            (site(at='"around"'), "at"),
            (site(at='"entry"'), "offset is for"),
            (site(offset=None), "offset"),
            (site(offset="6"), "multiple of 4"),
            (site(offset="-4"), "offset"),
            (site(signature_offset="2"), "signature_offset"),
            (site(signature=None), "signature"),
            (site(signature='"d10043ff 9100"'), "signature", "not a word"),
            (site(signature='"d10043fg"'), "signature", "not a word"),
            (site(signature='"????????"'), "unmasked"),
            (site(signature='"d10043ff 00000003/00000001"'), "bits its mask"),
            (site(signature='"%s"' % " ".join(["d10043ff"] * 17)), "at most"),
        ]
        for text, *words in cases:
            with self.subTest(text=text):
                message = self.bad(table(text), *words)
                self.assertIn("site ", message)

    def test_names_are_one_each(self):
        self.bad(table(SITE, SITE), "test.step", "taken")
        self.bad(table(SITE, site(name='"test.step"', offset="0xc")), "taken")

    def test_a_vslot_site_reads_and_is_not_placed_yet(self):
        vslot = '\n[[site]]\nname = "actor.update"\nkind = "vslot"\ndoc = "An actor\'s update"\nvtable = 0x84000000\nslot = 5\n' \
                'shape = "event"\nthread = "worker"\nargs = ["x0:ptr:actor"]\n'
        (s,) = hooks.parse_table(table(vslot), "t", BUILD)
        self.assertEqual((s.kind, s.vtable, s.slot, s.signature), ("vslot", 0x84000000, 5, None))
        self.bad(table(vslot.replace('"event"', '"filter"').replace('"worker"', '"serial"')), "vslot")
        self.bad(table(vslot.replace("slot = 5", "slot = -1")), "slot")
        self.bad(table(vslot.replace("vtable = 0x84000000", "vtable = 0x84000004")), "vtable")
        self.bad(table(vslot.replace("slot = 5", "slot = 5\nsignature = \"d10043ff\"")), "unknown key", "signature")
        with tempfile.TemporaryDirectory() as d:
            put(d, table(vslot))
            sites_def = Path(d, "sites.def")
            sites_def.write_text('HOS_SITE(actor_update, "actor.update")\n', encoding="utf-8")
            with self.assertRaises(hooks.ResolveError) as e:
                hooks.apply(FakeLifter({}), None, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                            log=lambda *_: None)
            self.assertIn("actor.update", str(e.exception))
            self.assertIn("not implemented", str(e.exception))


class RepositoryTables(unittest.TestCase):
    def test_every_table_reads_and_has_its_host_slots(self):
        slots = hooks.host_sites()
        values = hooks.host_values()
        self.assertTrue(os.path.isdir(hooks.GAME), "no host/game/sites/ folder")
        builds = sorted(os.listdir(hooks.GAME))
        self.assertIn("e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348", builds)
        for b in builds:
            with self.subTest(build=b):
                self.assertRegex(b, hooks.BUILD.pattern)
                sites = hooks.load(b)
                self.assertIsNotNone(sites, "%s has no locations.toml" % b)
                for s in sites:
                    if s.rule:   # (an inline rule has no flag or slot, no HOS_SITE line: the value it reads has its line)
                        self.assertIn(s.value, values, "%s: no HOS_VALUE line for %s in host/game/sites.def" % (s.name, s.value))
                    else:
                        self.assertEqual(slots.get(s.ident), s.name, "%s: no HOS_SITE line in host/game/sites.def" % s.name)
                    if s.kind == "code" and s.signature:   # (as few words as find it: docs/dev/reference/hooks.md, what the
                        self.assertLessEqual(len(s.signature), 8, s.name)   # repository may hold)
        # (and the other way: every engine callback's site is a row of a table, or nothing places its hook and the feature
        # is silently gone; a HOS_SITE line without the engine's callback is set at run time and may wait for its table)
        import re
        text = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
        engine = re.findall(r'^HOS_SITE_ENGINE\(\w+,\s*"([^"]+)"', text, re.M)
        self.assertTrue(engine, "host/game/sites.def has no HOS_SITE_ENGINE line: this check reads it wrong")
        named = {s.name for b in builds for s in (hooks.load(b) or [])}
        self.assertEqual(sorted(n for n in engine if n not in named), [],
                         "HOS_SITE_ENGINE lines whose site no table has (its hook never placed)")
        # (the definitions: each has its host line, and every build locates each required one: load() would stop)
        defs = hooks.parse_definitions(Path(hooks.DEFS).read_text(encoding="utf-8"))
        self.assertEqual(len(defs), len({d["name"] for d in defs}))
        for d in defs:
            self.assertTrue(d["name"] in {n for n in slots.values()} or "rule" in d, d["name"])
        for b in builds:
            self.assertEqual(sorted(s.name for s in hooks.load(b)), sorted(d["name"] for d in defs if d.get("require", True)
                                                                           or d["name"] in {s.name for s in hooks.load(b)}))

    def test_the_worker_outcome_sites_are_listed(self):
        """host/game/sites.def's HOS_SITE_OUTCOME lines are exactly the sites that change the game's outcome on a worker
        thread (branch, allow, jump, replace, can_return), so the host refuses them a run-time handler (hos_site_add); the
        lift stops on a line missing or one too many"""
        import re
        text = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
        listed = dict(re.findall(r'^HOS_SITE_OUTCOME\((\w+),\s*"([^"]+)"\)', text, re.M))
        for b in sorted(os.listdir(hooks.GAME)):
            want = {s.ident: s.name for s in hooks.load(b) if s.rule is None and s.thread == "worker"
                    and (s.at in hooks.OUTCOME_FORMS or s.can_return)}
            self.assertTrue(want, "no worker-thread outcome site in %s: this check reads the table wrong" % b)
            self.assertEqual(listed, want, "host/game/sites.def's HOS_SITE_OUTCOME lines are not %s's outcome sites" % b)
        with tempfile.TemporaryDirectory() as d:
            put(d, table(site(at='"branch"')))
            sites_def = Path(d, "sites.def")
            for lines, stops in (('HOS_SITE_ENGINE(test_step, "test.step", fn)\n', True),
                                 ('HOS_SITE_ENGINE(test_step, "test.step", fn)\nHOS_SITE_OUTCOME(test_step, "test.step")\n', False),
                                 ('HOS_SITE_ENGINE(test_step, "test.step", fn)\nHOS_SITE_OUTCOME(test_step, "test.step")\n'
                                  'HOS_SITE_OUTCOME(test_other, "test.other")\n', True)):
                sites_def.write_text(lines, encoding="utf-8")
                try:
                    hooks.apply(FakeLifter({0x80001000: straight(0x80001000, 6)}), None, BUILD, game=os.path.join(d, "sites"),
                                host_def=str(sites_def), log=lambda *_: None)
                    said = ""
                except (hooks.ResolveError, Exception) as e:   # (past this check, the made-up lift has no image: what
                    # stops it then is not it; ResolveError is a SystemExit)
                    said = str(e)
                self.assertEqual("HOS_SITE_OUTCOME" in said, stops, (lines, said))

    def test_the_host_list_names_each_site_once(self):
        text = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
        import re
        lines = re.findall(r'^HOS_SITE(?:_ENGINE)?\((\w+),\s*"([^"]+)"', text, re.M)
        self.assertEqual(len(lines), len({i for i, _ in lines}))
        for ident, name in lines:
            self.assertRegex(name, hooks.NAME.pattern)
            self.assertEqual(hooks.ident(name), ident)


def blob(words):
    return struct.pack("<%dI" % len(words), *words)


CODE_BASE = 0x80001000
SIG = hooks.parse_signature("d10043ff 9100?3fd f9400000/ffc003e0")


class Resolver(unittest.TestCase):
    def both(self, sig, code, base=CODE_BASE):
        plain = hooks.find(sig, code, base)
        fast = hooks.find(sig, hooks.words_of(code), base)
        self.assertEqual(plain, fast)
        return plain

    def test_exactly_once(self):
        code = blob([0xd503201f, 0xd10043ff, 0x910043fd, 0xf9400c08, 0xd65f03c0])
        self.assertEqual(self.both(SIG, code), [CODE_BASE + 4])
        s = hooks.parse_table(table(SITE), "t", BUILD)
        self.assertEqual(hooks.resolve(s, code, CODE_BASE), {"test.step": CODE_BASE + 4})

    def test_masked_bits_and_words(self):
        code = blob([0xd10043ff, 0x9100f3fd, 0xf9400000 | 5 | (0x3f << 10), 0])   # (Rt and the offset masked, Rn kept)
        self.assertEqual(self.both(SIG, code), [CODE_BASE])
        code = blob([0xd10043ff, 0x9100f3fc, 0xf9400c08])   # (a bit the mask keeps differs)
        self.assertEqual(self.both(SIG, code), [])
        any_word = hooks.parse_signature("d10043ff ???????? d65f03c0")
        self.assertEqual(self.both(any_word, blob([0xd10043ff, 0x12345678, 0xd65f03c0])), [CODE_BASE])

    def test_not_found_or_twice_stops_naming_the_site(self):
        s = hooks.parse_table(table(SITE), "t", BUILD)
        for code, what in ((blob([0xd10043ff, 0x910043fd]), "not found"),   # (the blob ends before the last word)
                           (blob([0, 0xd65f03c0]), "not found"),
                           (blob([0xd10043ff, 0x910043fd, 0xf9400c08] * 2), "found 2 times")):
            with self.subTest(what=what):
                with self.assertRaises(hooks.ResolveError) as e:
                    hooks.resolve(s, code, CODE_BASE)
                self.assertIn("test.step: " + what, str(e.exception))
                self.assertIsInstance(e.exception, SystemExit)

    def test_only_the_4_byte_grid(self):
        sig = hooks.parse_signature("11223344 55667788")
        code = b"\0\0" + blob([0x11223344, 0x55667788]) + b"\0\0"   # (the words two bytes off the grid)
        self.assertEqual(self.both(sig, code), [])
        self.assertEqual(self.both(sig, b"\0\0\0\0" + blob([0x11223344, 0x55667788])), [CODE_BASE + 4])

    def test_guards_are_checked_where_the_signature_puts_the_function(self):
        code = blob([0xd503201f, 0xd10043ff, 0x910043fd, 0xf9400c08, 0xd65f03c0, 0xb9421279])
        # (the signature at CODE_BASE + 4 with signature_offset 0: the function's entry there, its +0x10 the last word)
        guarded = site(guards='[{ offset = 0x10, signature = "b9421279" }]')
        (s,) = hooks.parse_table(table(guarded), "t", BUILD)
        self.assertEqual(s.guards, ((0x10, ((0xb9421279, 0xffffffff),)),))
        self.assertEqual(hooks.resolve([s], code, CODE_BASE), {"test.step": CODE_BASE + 4})
        (s,) = hooks.parse_table(table(site(guards='[{ offset = 0xc, signature = "b9421279" }]')), "t", BUILD)
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.resolve([s], code, CODE_BASE)
        self.assertIn("its guard at +0xc of the function differs", str(e.exception))
        (s,) = hooks.parse_table(table(site(guards='[{ offset = 0x14, signature = "b9421279" }]')), "t", BUILD)
        with self.assertRaises(hooks.ResolveError):   # (past the code's end: not there)
            hooks.resolve([s], code, CODE_BASE)
        for bad, what in (('"x"', "a list"), ('[{ offset = 0x14 }]', "nothing else"), ('[{ offset = 6, signature = "00000000" }]',
                                                                                        "multiple of 4")):
            with self.subTest(what=what), self.assertRaises(hooks.TableError) as e:
                hooks.parse_table(table(site(guards=bad)), "t", BUILD)
            self.assertIn(what, str(e.exception))

    def test_many_places_are_cut_short(self):
        sig = hooks.parse_signature("11223344")
        self.assertEqual(len(self.both(sig, blob([0x11223344] * 20))), 8)
        s = hooks.parse_table(table(site(signature='"11223344"')), "t", BUILD)
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.resolve(s, blob([0x11223344] * 20), CODE_BASE)
        self.assertIn("at least 8 times", str(e.exception))


OP, RET = ("op",), ("ret", 30)


class FakeLifter:
    """What place() reads of a64_lift.Lifter: the functions' bodies ({pc: (kind, word)}), jump tables, Lifter.after"""

    def __init__(self, funcs, entries=(), plt=None, setjmp_owner=None):
        self.funcs = {e: (body, set()) for e, body in funcs.items()}
        self.after = {}
        self.jt = {}
        self.no_local = set()
        self.entries = set(funcs) | set(entries)   # (the functions a call may reach: a replaced bl's callee among them)
        self.plt = plt or {}
        self.setjmp_owner = setjmp_owner or {}

    def callee(self, t):   # (a64_lift.Lifter.callee: a PLT stub followed to what it calls)
        seen = 0
        while t in self.plt and seen < 4:
            t, seen = self.plt[t][0], seen + 1
        return t


def straight(entry, n, last=RET):
    body = {entry + 4 * i: (OP, 0) for i in range(n - 1)}
    body[entry + 4 * (n - 1)] = (last, 0)
    return body


class Placement(unittest.TestCase):
    def sites(self, *texts):
        return hooks.parse_table(table(*texts), "t", BUILD)

    def test_after_an_instruction_and_at_an_entry(self):
        f = 0x80001000
        L = FakeLifter({f: straight(f, 6)})
        L.after[f + 8] = "/* widescreen */"
        sites = self.sites(SITE, site(name='"test.enter"', at='"entry"', offset=None))
        log = []
        n = hooks.place(sites, L, {"test.step": f, "test.enter": f}, log=log.append)
        self.assertEqual(n, 2)
        self.assertEqual(L.after[f + 8], "/* widescreen */\n" + hooks.line(sites[0]))   # (what was there first, the hook after)
        self.assertEqual(L.site_entry, {f: hooks.line(sites[1])})
        self.assertEqual(log, ["hooks: test.step after f_80001000+0x8 [by signature]",
                               "hooks: test.enter at f_80001000's entry [by signature]",
                               "hooks: 2 site(s), each found exactly once and placed (2 by signature)"])
        self.assertIn("if (hos_site_on_test_step) hos_site_fn_test_step(c);", hooks.line(sites[0]))
        self.assertIn("extern volatile uint8_t hos_site_on_test_step; extern int (*volatile hos_site_fn_test_step)(Ctx *A64_NOESC);",
                      hooks.line(sites[0]))

    def test_the_signature_may_start_inside_the_function(self):
        f = 0x80001000
        L = FakeLifter({f: straight(f, 6)})
        (s,) = self.sites(site(signature_offset="0x8", offset="0x10"))
        hooks.place([s], L, {"test.step": f + 8}, log=lambda *_: None)
        self.assertIn(f + 0x10, L.after)

    def test_what_does_not_fit_stops(self):
        f = 0x80001000
        body = straight(f, 6)
        body[f + 8] = (("cbz", f + 0x14, 9, 0, 0), 0)
        for funcs, found, what in (
                ({f: body}, f, "is a cbz, not a plain instruction"),
                ({f: straight(f, 2)}, f, "is not an instruction of the function"),
                ({f + 4: straight(f + 4, 6)}, f + 4, "finds f_80001004, the table names f_80001000"),
                ({f: straight(f, 6)}, f + 0x40, "where the lift found none")):
            with self.subTest(what=what):
                with self.assertRaises(hooks.ResolveError) as e:
                    hooks.place(self.sites(SITE), FakeLifter(funcs), {"test.step": found}, log=lambda *_: None)
                self.assertIn("test.step: ", str(e.exception))
                self.assertIn(what, str(e.exception))

    def test_a_point_in_a_loop_is_reported(self):
        f = 0x80001000
        body = straight(f, 6)
        body[f + 0xc] = (("bcond", f + 4, 1), 0)   # (b.ne back over the point at +8)
        log = []
        hooks.place(self.sites(SITE), FakeLifter({f: body}), {"test.step": f}, log=log.append)
        self.assertIn("in a loop", log[0])
        body[f + 0xc] = (("bcond", f, 1), 0)   # (back to the entry, which goes on into +8 again)
        self.assertTrue(hooks.in_loop(body, {}, f + 8))
        body[f + 0xc] = (("cbz", f + 0x10, 9, 0, 0), 0)   # (forward only)
        self.assertFalse(hooks.in_loop(body, {}, f + 8))
        body[f + 0xc] = (("br", 16), 0)   # (a jump table back to it)
        self.assertTrue(hooks.in_loop(body, {f + 0xc: [f + 4, f + 0x10]}, f + 8))
        body[f + 4] = (("b", f + 0x10), 0)   # (a jump over the point: the table's way back never reaches it)
        self.assertFalse(hooks.in_loop(body, {f + 0xc: [f + 4, f + 0x10]}, f + 8))

    def test_code_shared_with_another_function_is_said(self):
        f, g = 0x80001000, 0x80002000
        tail = straight(g, 2, last=("b", f + 4))   # (g jumps into f's code: the lift writes that code in g too)
        tail.update({f + 4 * i: (OP, 0) for i in range(1, 5)})
        L = FakeLifter({f: straight(f, 6), g: tail})
        log = []
        hooks.place(self.sites(SITE), L, {"test.step": f}, log=log.append)
        self.assertIn("1 other function(s) share", log[0])


LIFTED = ('void f_80001000(Ctx *__restrict A64_NOESC c) {\n'
          '    uint64_t x19_ = c->x[19];\n'
          '    x19_ = x19_ + 1;\n'
          'return;\n'
          '}\n')


class Emit(unittest.TestCase):
    def wrapped(self):
        """hooks.install()'s emit_function over a stand-in for the kit's (which gives LIFTED for 0x80001000)"""
        import a64_lift

        def base(self, e, texts):
            return LIFTED.replace("80001000", "%08x" % e), {"refs": e}
        with mock.patch.object(a64_lift.Lifter, "emit_function", base), mock.patch.object(hooks, "_installed", False):
            hooks.install()
            return a64_lift.Lifter.emit_function

    def test_an_entry_hook_comes_first_and_the_rest_is_as_lifted(self):
        emit = self.wrapped()
        L = FakeLifter({})
        L.site_entry = {0x80001000: "    HOOK;"}
        text, refs = emit(L, 0x80001000, None)
        self.assertEqual(text, LIFTED.replace("{\n", "{\n    HOOK;\n", 1))   # (before the locals are loaded)
        self.assertEqual(refs, {"refs": 0x80001000})
        self.assertEqual(emit(L, 0x80002000, None)[0], LIFTED.replace("80001000", "80002000"))
        self.assertEqual(hooks.splice_entry(LIFTED, 0x80001000, "    HOOK;"), LIFTED.replace("{\n", "{\n    HOOK;\n", 1))

    def test_no_table_and_an_empty_table_change_nothing(self):
        """Parity gate 1, the part with no game: no table, or a table with no sites, places nothing, adds no table to the
        lift, and every function is written as without the wrapper"""
        emit = self.wrapped()
        with tempfile.TemporaryDirectory() as d:
            for present in (False, True):
                if present:
                    put(d, HEAD)
                f = 0x80001000
                L = FakeLifter({f: straight(f, 4)})
                L.after[f] = "/* fov */"
                before = (dict(L.after), {e: (dict(b), set(l)) for e, (b, l) in L.funcs.items()})
                log = []
                self.assertEqual(hooks.apply(L, None, BUILD, game=os.path.join(d, "sites"), log=log.append), 0)
                self.assertEqual((L.after, L.funcs), before)
                self.assertFalse(hasattr(L, "site_entry"), "an empty table made the emit's table")
                self.assertEqual(log, ["hooks: the site table has no sites" if present else "hooks: no site table for build " + BUILD])
                for e in (f, 0x80004000):
                    self.assertEqual(emit(L, e, None)[0], LIFTED.replace("80001000", "%08x" % e))

    def test_apply_resolves_and_places(self):
        f = 0x80001000
        code = blob([0xd503201f] * 2 + [0xd10043ff, 0x910043fd, 0xf9400c08, 0xd65f03c0])
        img = type("Img", (), {})()
        img.code = [(f, f + len(code), "main"), (0x80100000, 0x80100010, "sdk")]
        img.mem = bytearray(code)
        L = FakeLifter({f: straight(f, 6)})
        import nx_image
        with tempfile.TemporaryDirectory() as d, mock.patch.object(nx_image, "MAIN_BASE", f):
            put(d, table(site(signature_offset="0x8")))
            sites_def = Path(d, "sites.def")
            sites_def.write_text('/* x */\nHOS_SITE_ENGINE(test_step, "test.step", fn)\n', encoding="utf-8")
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(hooks.apply(L, img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def)), 1)
            self.assertIn("hooks: test.step after f_80001000+0x8", out.getvalue())
            self.assertIn("hos_site_fn_test_step(c);", L.after[f + 8])
            sites_def.write_text("", encoding="utf-8")   # (the host has no slot for it: the game would not link)
            with self.assertRaises(hooks.ResolveError) as e:
                hooks.apply(FakeLifter({f: straight(f, 6)}), img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                            log=lambda *_: None)
            self.assertIn("host/game/sites.def has no HOS_SITE line for test.step", str(e.exception))
            # (who may change a worker thread's outcome: the engine sites of the list apply() is given, not the repository's)
            put(d, table(site(at='"branch"')))
            sites_def.write_text('HOS_SITE(test_step, "test.step")\n', encoding="utf-8")
            with self.assertRaises(hooks.ResolveError) as e:
                hooks.apply(FakeLifter({f: straight(f, 6)}), img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                            log=lambda *_: None)
            self.assertIn("changes the game's outcome", str(e.exception))
            sites_def.write_text('HOS_SITE_ENGINE(test_step, "test.step", fn)\n', encoding="utf-8")
            try:   # (an engine site may: whatever stops it after, it is not that rule)
                hooks.apply(FakeLifter({f: straight(f, 6)}), img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                            log=lambda *_: None)
            except hooks.ResolveError as e:
                self.assertNotIn("changes the game's outcome", str(e))
            put(d, table(site(shape='"filter"')))
            with self.assertRaises(hooks.ResolveError) as e:   # (a table that does not read stops the lift as well)
                hooks.apply(FakeLifter({}), img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                            log=lambda *_: None)
            self.assertIn("serial", str(e.exception))


class LiftKey(unittest.TestCase):
    def test_a_table_changed_lifts_again(self):
        spec = importlib.util.spec_from_file_location("make_game_hooks", ROOT / "nx2" / "make_game.py")
        make_game = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(make_game)
        with tempfile.TemporaryDirectory() as d:
            root, exefs, work = Path(d), Path(d) / "exefs", Path(d) / "work"
            exefs.mkdir()
            (exefs / "main").write_bytes(b"NSO0")
            work.mkdir()
            tables = root / "host" / "game" / "sites" / BUILD
            tables.mkdir(parents=True)
            clean = {k: v for k, v in os.environ.items() if not k.startswith(("A64_", "OOT_", "RX_", "SUYU_"))}
            with mock.patch.dict(os.environ, clean, clear=True), mock.patch.object(make_game, "ROOT", str(root)), \
                    mock.patch.object(make_game, "lift_sources", return_value=[]):
                none = make_game.lift_key(str(exefs), str(work), {})
                put(str(root / "host" / "game"), HEAD)
                empty = make_game.lift_key(str(exefs), str(work), {})
                self.assertNotEqual(none, empty)
                self.assertEqual(empty, make_game.lift_key(str(exefs), str(work), {}), "the same table, another key")
                put(str(root / "host" / "game"), table(SITE))
                one = make_game.lift_key(str(exefs), str(work), {})
                self.assertNotEqual(one, empty, "a site added, the same key")
                put(str(root / "host" / "game"), table(site(offset="0xc")))
                self.assertNotEqual(make_game.lift_key(str(exefs), str(work), {}), one, "a site changed, the same key")
                put(str(root / "host" / "game"), table(SITE))
                self.assertEqual(make_game.lift_key(str(exefs), str(work), {}), one)
                # (host/game/sites.def: the lift writes its HOS_VALUE symbols into the C and checks its lines and its engine
                #  sites, so a change there lifts again too)
                sites_def = root / "host" / "game" / "sites.def"
                sites_def.write_text('HOS_SITE(test_step, "test.step")\n', encoding="utf-8")
                listed = make_game.lift_key(str(exefs), str(work), {})
                self.assertNotEqual(listed, one, "host/game/sites.def added, the same key")
                sites_def.write_text('HOS_SITE_ENGINE(test_step, "test.step", hos_site_test_step)\n', encoding="utf-8")
                self.assertNotEqual(make_game.lift_key(str(exefs), str(work), {}), listed, "host/game/sites.def changed, the same key")
        source = (ROOT / "nx2" / "hooks.py").read_text(encoding="utf-8")
        self.assertTrue("os.environ" not in source and "getenv" not in source,
                        "nx2/hooks.py reads the environment: the lift key would have to hold it")


class Wiring(unittest.TestCase):
    def test_the_lift_places_them_and_the_packages_carry_the_tables(self):
        import ast
        import chunks
        lift = (ROOT / "nx2" / "lift.py").read_text(encoding="utf-8")
        top = [ast.unparse(n) for n in ast.parse(lift).body if isinstance(n, ast.Expr)]
        self.assertIn("hooks.install()", top)   # (at module level: the emit's new processes run it too)
        main = lift[lift.index("def main("):]
        self.assertIn("hooks.apply(L, img, ", main)
        self.assertLess(main.index("discover.discover(L"), main.index("hooks.apply(L, img, "), "placed once the functions are known")
        self.assertLess(main.index("hooks.apply(L, img, "), main.index("local_regs.keep_spliced(L)"),
                        "placed before the locals are decided: a hook after an instruction keeps its function in the context")
        # (every table place() and install() keep on the lifter: the emit's new processes, where there is no fork, get only
        #  EMIT_TABLES, and a table left out there drops its hooks with no error)
        import re
        source = (ROOT / "nx2" / "hooks.py").read_text(encoding="utf-8")
        tables = set(re.findall(r'"(site_[a-z_]+)"', source)) | set(re.findall(r"\blifter\.(site_[a-z_]+)", source))
        self.assertGreaterEqual(tables, {"site_entry", "site_return", "site_before", "site_replace", "site_branch",
                                         "site_allow", "site_jump", "site_keep_flags"})
        self.assertEqual(sorted(tables - set(chunks.EMIT_TABLES)), [], "tables the emit's new processes are not sent")
        self.assertIn("hooks.tables_hash(", (ROOT / "nx2" / "make_game.py").read_text(encoding="utf-8"))
        # (the tables are in host/, which the AppImage and the Windows builder carry whole, and so does every nightly: a pull
        #  request built over a nightly's tools gets its own)
        self.assertEqual(Path(hooks.GAME).relative_to(ROOT).as_posix(), "host/game/sites")
        self.assertIn('tracked("gpu", "host", ', (ROOT / "scripts" / "builder_package.py").read_text(encoding="utf-8"))
        self.assertRegex((ROOT / "scripts" / "linux" / "appimage.sh").read_text(encoding="utf-8"), r"\ncp -a nx2 host ")
        self.assertIn('os.path.join(HOST, "game")', (ROOT / "nx2" / "build.py").read_text(encoding="utf-8"))


class Forms(unittest.TestCase):
    """The forms beyond entry and after, can_return, and the inline data rules: read, placed, emitted"""
    VALUES = {"frame.seconds": ("frame_seconds", "uint32_t", "hos_frame_seconds_bits"),
              "frame.probe": ("frame_probe", "uint64_t", "hos_step_probe")}

    def sites(self, *texts):
        return hooks.parse_table(table(*texts), "t", BUILD)

    def bad(self, text, *words):
        with self.assertRaises(hooks.TableError) as e:
            hooks.parse_table(table(text), "t", BUILD)
        for w in words:
            self.assertIn(w, str(e.exception))

    def test_the_reader(self):
        for at in ("before", "replace", "branch"):
            (s,) = self.sites(site(at='"%s"' % at))
            self.assertEqual((s.at, s.offset), (at, 8))
        (s,) = self.sites(site(at='"return"', offset=None))
        self.assertEqual((s.at, s.offset), ("return", 0))
        (s,) = self.sites(site(at='"entry"', offset=None, can_return="true"))
        self.assertTrue(s.can_return)
        self.bad(site(at='"return"'), "offset is for")
        self.bad(site(at='"exit"'), "at")
        self.bad(site(can_return="true"), "can_return is for")
        self.bad(site(at='"entry"', offset=None, can_return='"yes"'), "true or false")
        rule = dict(rule='"mul_f32"', value='"frame.seconds"', shape='"data"', args='["s8:f32:out", "s1:f32:in"]')
        (s,) = self.sites(site(**rule))
        self.assertEqual((s.rule, s.value), ("mul_f32", "frame.seconds"))
        self.bad(site(**dict(rule, rule='"add_f32"')), "rule")
        self.bad(site(**dict(rule, shape='"event"')), "data rule")
        self.bad(site(**dict(rule, at='"replace"')), "inlined at")
        self.bad(site(**dict(rule, value=None)), "value")
        self.bad(site(**dict(rule, args='["s8:f32:out"]')), "argument named in")
        self.bad(site(**dict(rule, args='["s8:f32:out", "x1:u64:in"]')), "argument named in")
        self.bad(site(value='"frame.seconds"'), "value is for a rule")

    def test_each_form_goes_to_its_table(self):
        f = 0x80001000
        body = straight(f, 8)
        body[f + 0xc] = (("cbz", f + 0x18, 9, 0, 0), 0)
        sites = self.sites(site(name='"t.before"', at='"before"', offset="0xc"),
                           site(name='"t.replace"', at='"replace"', offset="0x10"),
                           site(name='"t.branch"', at='"branch"', offset="0xc"),
                           site(name='"t.ret"', at='"return"', offset=None),
                           site(name='"t.enter"', at='"entry"', offset=None, can_return="true"),
                           site(name='"t.rule"', at='"after"', offset="0x14", rule='"mul_f32"', value='"frame.seconds"',
                                shape='"data"', args='["s8:f32:out", "s1:f32:in"]'),
                           site(name='"t.note"', at='"return"', offset=None, rule='"note_u64"', value='"frame.probe"',
                                shape='"data"', args='["x19:ptr:what"]'))
        L = FakeLifter({f: body})
        found = {s.name: f for s in sites}
        self.assertEqual(hooks.place(sites, L, found, log=lambda *_: None, values=self.VALUES), 7)
        by = {s.name: s for s in sites}
        self.assertEqual(L.site_before, {f + 0xc: hooks.line(by["t.before"])})
        self.assertEqual(L.site_replace, {f + 0x10: hooks.line(by["t.replace"])})
        self.assertEqual(L.site_branch, {f + 0xc: hooks.line(by["t.branch"])})
        self.assertEqual(L.site_entry, {f: hooks.line(by["t.enter"])})
        self.assertEqual(L.site_return, {f: hooks.line(by["t.ret"]) + "\n" + hooks.line(by["t.note"], self.VALUES)})
        self.assertEqual(L.after, {f + 0x14: hooks.line(by["t.rule"], self.VALUES)})
        self.assertEqual(L.no_local, {f}, "a site inside the function keeps its registers in the context")
        L2 = FakeLifter({f: straight(f, 8)})
        hooks.place([by["t.ret"], by["t.enter"]], L2, found, log=lambda *_: None)
        self.assertEqual(L2.no_local, set(), "entry and return sites leave the function its locals")

    def test_the_c_of_each_form(self):
        by = {s.name: s for s in self.sites(
            site(name='"t.enter"', at='"entry"', offset=None, can_return="true"), site(name='"t.branch"', at='"branch"'),
            site(name='"t.replace"', at='"replace"'), site(name='"t.plain"', at='"before"'),
            site(name='"t.rule"', rule='"mul_f32"', value='"frame.seconds"', shape='"data"', args='["s8:f32:out", "s1:f32:in"]'),
            site(name='"t.note"', at='"return"', offset=None, rule='"note_u64"', value='"frame.probe"', shape='"data"',
                 args='["x19:ptr:what"]'))}
        decl = "extern int (*volatile hos_site_fn_t_%s)(Ctx *A64_NOESC);"
        self.assertIn("if (hos_site_on_t_enter && hos_site_fn_t_enter(c)) return; }", hooks.line(by["t.enter"]))
        self.assertIn("if (hos_site_on_t_branch && hos_site_fn_t_branch(c)) { %s } }" % hooks.GOTO, hooks.line(by["t.branch"]))
        self.assertIn("if (hos_site_on_t_replace) hos_site_fn_t_replace(c); else {", hooks.line(by["t.replace"]))
        self.assertIn("if (hos_site_on_t_plain) hos_site_fn_t_plain(c); }", hooks.line(by["t.plain"]))
        for n in ("enter", "branch", "replace", "plain"):
            self.assertIn(decl % n, hooks.line(by["t." + n]))
        rule = hooks.line(by["t.rule"], self.VALUES)
        self.assertNotIn("hos_site_", rule, "an inline rule calls nothing")
        self.assertIn("const uint32_t _k = hos_frame_seconds_bits; if (_k) {", rule)
        self.assertIn("memcpy(&_x,&c->vreg[1][0],4)", rule)
        self.assertIn("c->vreg[8][0] = _w; c->vreg[8][1] = 0;", rule)
        self.assertIn("hos_step_probe = c->x[19];", hooks.line(by["t.note"], self.VALUES))

    def test_what_does_not_fit_a_form(self):
        f = 0x80001000
        body = straight(f, 8)
        for text, what in ((site(at='"branch"'), "is a op, not a conditional branch"),
                           (site(at='"replace"', offset="0x1c"), "is a ret, not a plain instruction or a call")):
            with self.subTest(what=what), self.assertRaises(hooks.ResolveError) as e:
                hooks.place(self.sites(text), FakeLifter({f: dict(body)}), {"test.step": f}, log=lambda *_: None)
            self.assertIn(what, str(e.exception))
        L = FakeLifter({f: dict(body)})
        L.after[f + 8] = "/* fov */"
        with self.assertRaises(hooks.ResolveError) as e:   # (C after an instruction and the instruction replaced: one or the other)
            hooks.place(self.sites(site(at='"replace"')), L, {"test.step": f}, log=lambda *_: None)
        self.assertIn("one or the other", str(e.exception))
        (s,) = self.sites(site(at='"before"', offset="0x1c"))   # (before takes any instruction, a ret too)
        L = FakeLifter({f: dict(body)})
        hooks.place([s], L, {"test.step": f}, log=lambda *_: None)
        self.assertIn(f + 0x1c, L.site_before)

    def test_allow_jump_and_a_replaced_call(self):
        """allow narrows a branch, jump goes elsewhere in the function, replace takes a call: read, placed, their C"""
        (s,) = self.sites(site(at='"jump"', to="0x14"))
        self.assertEqual((s.at, s.offset, s.to), ("jump", 8, 0x14))
        (s,) = self.sites(site(at='"allow"'))
        self.assertEqual((s.at, s.offset, s.to), ("allow", 8, None))
        self.bad(site(at='"jump"'), "to (from the function's entry")
        self.bad(site(at='"jump"', to="0x13"), "a multiple of 4")
        self.bad(site(to="0x14"), 'to is for at = "jump"')
        self.bad(site(at='"jump"', to="0x14", can_return="true"), "can_return is for")
        f = 0x80001000
        body = straight(f, 8)
        body[f + 0xc] = (("cbz", f + 0x18, 9, 0, 0), 0)
        body[f + 0x10] = (("bl", 0x80002000), 0)
        sites = self.sites(site(name='"t.allow"', at='"allow"', offset="0xc"),
                           site(name='"t.jump"', at='"jump"', offset="0x8", to="0x14"),
                           site(name='"t.call"', at='"replace"', offset="0x10"))
        by = {s.name: s for s in sites}
        L = FakeLifter({f: body, 0x80001100: {f + 0x8: (OP, 0), f + 0x14: (OP, 0), f + 0x18: (RET, 0)}}, entries=(0x80003000,),
                       plt={0x80002000: (0x80003000,)})   # (the bl's target a PLT stub: the lift calls what it calls)
        self.assertEqual(hooks.place(sites, L, {s.name: f for s in sites}, log=lambda *_: None), 3)
        self.assertEqual(L.site_allow, {f + 0xc: hooks.line(by["t.allow"])})
        self.assertEqual(L.site_jump, {f + 0x8: (f + 0x14, hooks.line(by["t.jump"]))})
        self.assertIn(f + 0x14, L.funcs[f][1], "the jump's target is not a label of the function")
        self.assertIn(f + 0x14, L.funcs[0x80001100][1], "nor of the other function the code is lifted in")
        self.assertEqual(L.site_keep_flags, {f, 0x80001100}, "a function with a jump keeps its flag stores")
        call = L.site_replace[f + 0x10]
        self.assertIn("if (hos_site_on_t_call) { c->x[30] = 0x80001014ULL; hos_site_callee = 0x80003000ULL; "
                      "hos_site_fn_t_call(c); } else {", call)
        self.assertIn("extern _Thread_local uint64_t hos_site_callee;", call, "the callee's slot is not declared in the hook")
        self.assertEqual(L.no_local, {f, 0x80001100})
        allow, jump = hooks.line(by["t.allow"]), hooks.line(by["t.jump"])
        # (off: the branch as the game has it, as a replace site off is the instruction itself)
        self.assertIn("if (%s && (!hos_site_on_t_allow || hos_site_fn_t_allow(c))) %s }" % (hooks.COND, hooks.THEN), allow)
        self.assertIn("if (hos_site_on_t_jump && hos_site_fn_t_jump(c)) { %s } }" % hooks.GOTO, jump)
        for text, what in ((site(at='"allow"', offset="0x8"), "is a op, not a conditional branch"),
                           (site(at='"jump"', offset="0x8", to="0x40"), "where it jumps, is not an instruction"),
                           (site(at='"replace"', offset="0x1c"), "is a ret, not a plain instruction or a call")):
            with self.subTest(what=what), self.assertRaises(hooks.ResolveError) as e:
                hooks.place(self.sites(text), FakeLifter({f: dict(body)}), {"test.step": f}, log=lambda *_: None)
            self.assertIn(what, str(e.exception))
        L = FakeLifter({f: dict(body)})
        both = self.sites(site(name='"t.a"', at='"jump"', to="0x14"), site(name='"t.b"', at='"before"'))
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.place(both, L, {"t.a": f, "t.b": f}, log=lambda *_: None)
        self.assertIn("one site before an instruction", str(e.exception))

    def test_what_a_replaced_call_allow_and_jump_refuse(self):
        """a bl to no function, or to a setjmp owner; a branch site where an allow is, and an after site where a replace is
        (either order); a jump whose code is lifted in a function without its target"""
        f = 0x80001000
        body = straight(f, 8)
        body[f + 0xc] = (("cbz", f + 0x18, 9, 0, 0), 0)
        body[f + 0x10] = (("bl", 0x80002000), 0)
        call = site(name='"t.call"', at='"replace"', offset="0x10")
        for lifter, what in ((FakeLifter({f: dict(body)}), "not a function the lift calls plainly"),
                             (FakeLifter({f: dict(body)}, entries=(0x80002000,), setjmp_owner={0x80002000: ()}),
                              "a setjmp owner")):
            with self.subTest(what=what), self.assertRaises(hooks.ResolveError) as e:
                hooks.place(self.sites(call), lifter, {"t.call": f}, log=lambda *_: None)
            self.assertIn(what, str(e.exception))
        for first, second in (("allow", "branch"), ("branch", "allow")):
            pair = self.sites(site(name='"t.a"', at='"%s"' % first, offset="0xc"),
                              site(name='"t.b"', at='"%s"' % second, offset="0xc"))
            with self.subTest(order=first), self.assertRaises(hooks.ResolveError) as e:
                hooks.place(pair, FakeLifter({f: dict(body)}), {"t.a": f, "t.b": f}, log=lambda *_: None)
            self.assertIn("one per branch", str(e.exception))
        for first, second in (("after", "replace"), ("replace", "after")):   # (C after an instruction the other replaces)
            pair = self.sites(site(name='"t.a"', at='"%s"' % first, offset="0x8"),
                              site(name='"t.b"', at='"%s"' % second, offset="0x8"))
            with self.subTest(order=first), self.assertRaises(hooks.ResolveError) as e:
                hooks.place(pair, FakeLifter({f: dict(body)}), {"t.a": f, "t.b": f}, log=lambda *_: None)
            self.assertIn("one or the other", str(e.exception))
        other = FakeLifter({f: dict(body), 0x80001100: {f + 0x8: (OP, 0), f + 0x18: (RET, 0)}})   # (no f+0x14 there)
        with self.assertRaises(hooks.ResolveError) as e:
            hooks.place(self.sites(site(at='"jump"', to="0x14")), other, {"test.step": f}, log=lambda *_: None)
        self.assertIn("which does not have", str(e.exception))

    def test_a_jump_back_is_a_loop_and_a_label_after_a_call_warns(self):
        f = 0x80001000
        body = straight(f, 8)
        body[f + 0xc] = (("bl", 0x80002000), 0)
        said = []
        L = FakeLifter({f: dict(body)})
        hooks.place(self.sites(site(at='"jump"', offset="0x14", to="0x4")), L, {"test.step": f}, log=said.append)
        self.assertIn("in a loop", said[0])
        L = FakeLifter({f: dict(body)})
        L.funcs[f][1].add(f + 0x10)   # (the instruction after the call is a label: other paths reach it)
        said = []
        hooks.place(self.sites(site(at='"before"', offset="0x10")), L, {"test.step": f}, log=said.append)
        self.assertIn("WARNING: after a call, but a label", said[0])
        said = []
        hooks.place(self.sites(site(at='"before"', offset="0x10")), FakeLifter({f: dict(body)}), {"test.step": f},
                    log=said.append)
        self.assertNotIn("WARNING", said[0])

    def test_who_may_change_the_outcome_on_a_worker_thread(self):
        """branch, allow, jump, replace and can_return on a worker thread: an engine feature's site (HOS_SITE_ENGINE) only, never a
        callback set at run time (HOS_SITE); on the serial thread, and the other forms, either; without the host's list, not checked"""
        engine = {"test.engine"}
        outcome = [dict(at='"%s"' % at) for at in ("branch", "allow", "replace")] + [dict(at='"jump"', to="0x14"),
                                                                          dict(at='"entry"', offset=None, can_return="true")]
        for form in outcome:
            (s,) = hooks.parse_table(table(site(name='"test.engine"', **form)), "t", BUILD, engine)
            self.assertEqual(s.name, "test.engine")
            with self.assertRaises(hooks.TableError) as e:
                hooks.parse_table(table(site(**form)), "t", BUILD, engine)
            for w in ("worker thread", "HOS_SITE_ENGINE", "data rule", "serial"):
                self.assertIn(w, str(e.exception))
            self.sites(site(**form))   # (no list: the rule left out)
            hooks.parse_table(table(site(thread='"serial"', **form)), "t", BUILD, engine)
        for at in ("after", "before"):
            hooks.parse_table(table(site(at='"%s"' % at)), "t", BUILD, engine)
        hooks.parse_table(table(site(at='"return"', offset=None)), "t", BUILD, engine)
        hooks.parse_table(table(site(at='"entry"', offset=None)), "t", BUILD, engine)
        with tempfile.TemporaryDirectory() as d:   # (the list is host/game/sites.def's engine lines)
            sites_def = Path(d, "sites.def")
            sites_def.write_text('HOS_SITE(test_step, "test.step")\nHOS_SITE_ENGINE(test_engine, "test.engine", fn)\n',
                                 encoding="utf-8")
            self.assertEqual(hooks.engine_sites(str(sites_def)), {"test.engine"})
            self.assertIsNone(hooks.engine_sites(str(Path(d, "none.def"))))
            put(d, table(site(at='"branch"')))
            with self.assertRaises(hooks.TableError):
                hooks.load(BUILD, os.path.join(d, "sites"), str(sites_def))
        # (the supported build's table keeps the rule: every such worker site is the engine's)
        for b in os.listdir(hooks.GAME):
            for s in hooks.load(b) or []:
                if s.thread == "worker" and (s.at in hooks.OUTCOME_FORMS or s.can_return):
                    self.assertIn(s.name, hooks.engine_sites(), s.name)

    def test_a_rule_needs_its_value_on_the_host(self):
        f = 0x80001000
        code = blob([0xd10043ff, 0x910043fd, 0xf9400c08, 0xd503201f])
        img = type("Img", (), {})()
        img.code, img.mem = [(f, f + len(code), "main")], bytearray(code)
        import nx_image
        rule = site(rule='"mul_f32"', value='"frame.seconds"', shape='"data"', args='["s8:f32:out", "s1:f32:in"]')
        with tempfile.TemporaryDirectory() as d, mock.patch.object(nx_image, "MAIN_BASE", f):
            put(d, table(rule))
            sites_def = Path(d, "sites.def")
            for text, ok in (("", False), ('HOS_VALUE(frame_seconds, "frame.seconds", uint64_t, sym)\n', False),
                             ('HOS_VALUE(frame_seconds, "frame.seconds", uint32_t, hos_frame_seconds_bits)\n', True)):
                sites_def.write_text(text, encoding="utf-8")
                L = FakeLifter({f: straight(f, 4)})
                if ok:   # (no HOS_SITE line needed: an inline rule has no flag or slot)
                    self.assertEqual(hooks.apply(L, img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                                                 log=lambda *_: None), 1)
                    self.assertIn("hos_frame_seconds_bits", L.after[f + 8])
                else:
                    with self.assertRaises(hooks.ResolveError) as e:
                        hooks.apply(L, img, BUILD, game=os.path.join(d, "sites"), host_def=str(sites_def),
                                    log=lambda *_: None)
                    self.assertIn("HOS_VALUE", str(e.exception))

    def test_return_wraps_the_function(self):
        text = "/* named */\n" + LIFTED
        out = hooks.wrap_return(text, 0x80001000, "    HOOK;")
        self.assertTrue(out.startswith("/* named */\nvoid f_80001000(Ctx *__restrict A64_NOESC c) {\n"
                                       "    { extern void f_180001000(Ctx *A64_NOESC); f_180001000(c); }\n    HOOK;\n}\n"))
        self.assertTrue(out.endswith(LIFTED.replace("f_80001000(", "f_180001000(")), "the body is the lifted function, renamed")
        self.assertEqual(out.count("void f_80001000("), 1)
        import re
        heads = re.findall(r"^void (f_[0-9a-f]+)\(Ctx \*__restrict A64_NOESC c\) \{$", out, re.M)
        self.assertEqual(heads, ["f_80001000", "f_180001000"], "the tools that cut the C by function heads see both")
        import a64_lift

        def base(self, e, texts):
            return LIFTED, set()
        with mock.patch.object(a64_lift.Lifter, "emit_function", base), mock.patch.object(hooks, "_installed", False):
            hooks.install()
            L = FakeLifter({})
            L.site_entry, L.site_return = {0x80001000: "    ENTER;"}, {0x80001000: "    LEAVE;"}
            text, _ = a64_lift.Lifter.emit_function(L, 0x80001000, None)
        self.assertEqual(text, hooks.wrap_return(hooks.splice_entry(LIFTED, 0x80001000, "    ENTER;"), 0x80001000, "    LEAVE;"))
        self.assertIn("f_180001000(Ctx *__restrict A64_NOESC c) {\n    ENTER;\n", text, "the entry hook is the body's first line")


class ExefsPatches(unittest.TestCase):
    """An ExeFS patch mod's file that stops a site resolving is refused, named with the site; the others apply"""
    TABLE = table(site(signature_offset="0x4"))   # (the signature at +0x4: d10043ff, 9100?3fd, f9400000/ffc003e0)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        put(self.tmp.name, self.TABLE)
        # (main's image: the function at 0x100, the signature at 0x104 (its words 65-67), the hook after 0x108, free words after)
        self.code = blob([0] * 64 + [0xd503201f, 0xd10043ff, 0x910043fd, 0xf9400c08, 0xd65f03c0] + [0] * 8)

    def tearDown(self):
        self.tmp.cleanup()

    def clashes(self, *files):
        return hooks.patch_clashes(BUILD, self.code, 0, list(files), game=os.path.join(self.tmp.name, "sites"))

    def test_each_file_on_its_own(self):
        word = lambda off, w: [[off + i, (w >> (8 * i)) & 0xff] for i in range(4)]
        self.assertEqual(self.clashes(word(0x100, 0x12345678), word(0x110, 0x14000000), []), [],
                         "the function's first word (not hooked by an after site) and the code after the signature are free")
        (c,) = self.clashes(word(0x104, 0xd10083ff))
        self.assertEqual(c[:2], (0, "test.step"))
        self.assertIn("f_80001000+0x4", c[2])
        (c,) = self.clashes([], word(0x10c, 0xf9400c09))   # (the signature's last word, a bit its mask keeps)
        self.assertEqual(c[:2], (1, "test.step"))
        self.assertEqual(self.clashes(word(0x104, 0xd10043ff)), [], "bytes written as they were change nothing")
        second = word(0x118, 0xd10043ff) + word(0x11c, 0x910013fd) + word(0x120, 0xf9400000)
        (c,) = self.clashes(second)
        self.assertIn("second place", c[2])
        self.assertEqual(self.clashes(word(0x118, 0xd10043ff)), [], "half a signature elsewhere is no second place")
        self.assertEqual(hooks.patch_clashes(BUILD, self.code, 0, [word(0x104, 0)], game=os.path.join(self.tmp.name, "none")), [],
                         "no table: nothing to clash with")

    def test_collect_refuses_the_file_and_names_the_site(self):
        import exefs_patches
        main = type("Main", (), {})()
        main.image, main.build_id, main.text_end = bytearray(self.code), BUILD + "0" * 24, len(self.code)
        files = [{"mod": "a", "file": "x.ips", "kind": "code", "note": "", "writes": [[0x104, 0]]},
                 {"mod": "b", "file": "y.ips", "kind": "code", "note": "", "writes": [[0x118, 1]]},
                 {"mod": "c", "file": "z.ips", "kind": "other", "note": "", "writes": [[0x104, 0]]}]
        with mock.patch.object(hooks, "GAME", self.tmp.name), \
                mock.patch.object(hooks, "load", lambda b, game=None: hooks.parse_table(self.TABLE, "t", BUILD)):
            self.assertEqual(exefs_patches.refuse_site_clashes(main, files), [0])
        self.assertEqual([f["kind"] for f in files], ["refused", "code", "other"])
        self.assertIn("test.step", files[0]["note"])
        self.assertIn("refuse_site_clashes(main, out)", (ROOT / "nx2" / "exefs_patches.py").read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
