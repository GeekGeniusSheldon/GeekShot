#!/usr/bin/env python3
"""`scripts/sites_port.py`: the core's hook sites and named locations ported to another game build.

The table work `mod sites port` does for a mod's own rows (game/crates/modtool/src/cmd/sites.rs), done for the core's
`game/sites/sites.toml` and for its `[[location]]` rows, which carry no signature of their own. It reads two lifted
images of the same game (a build the tables name entries for, and the build being ported to) plus each build's code
index (`scripts/re.py index`), and it works out where each row belongs in the other build:

- by signature, as the lift finds a site: the row's masked words, searched once through the other build's code;
- by replay, for what no signature reaches: a row's point is reached in the old build from functions whose place in
  the new build is already known (a call, a branch, an address taken: the index's `calls` and `refs`), so the same
  relative position in the new function names the point there. Known points feed the next round, so a port grows
  outward from the rows that were found by signature;
- each candidate is checked before it is written: a function must be a function the new lift finds, hold its shape
  (instruction count close, and its words largely word for word), and a datum must lie in main's data with its
  neighbourhood intact. A row whose own signature does not hold at its new point gets an entry signature: the
  shortest run of words there that finds that point once in that build.

Nothing leaves this PC in a form the repository may not carry: the words it reads come from the player's own dump,
and what it writes into a table is an address, an offset, and at most a few masked words per site
(docs/dev/reference/hooks.md, "What a table may hold"). Run it, read the report, then check both ways:

    python3 -I scripts/sites_port.py --tables game --from-image <work>/111/image --to-image <work>/113/image
    python3 -I scripts/sites_port.py --tables game --from-image ... --to-image ... --write
    longshot-builder dev sites --image <from>/image --tables game      # the shipped build still places every site
    longshot-builder dev sites --image <to>/image --tables game        # the new build is supported
"""

import argparse
import bisect
import json
import os
import re
import sqlite3
import struct
import sys
import tomllib
from collections import Counter, defaultdict

WORD = 4

# What kind of instruction a site's point has to sit on, by the row's `at`: the same table the builder reads when it
# places a hook (builder/crates/sites/src/place.rs, `needs`). A point of another kind resolves nowhere in the lift and
# stops the build, so a route that moves a point has to keep this true, not just its words.
FORM_KINDS = {
    "after": ({"op"}, "a plain instruction"),
    "replace": ({"op", "bl", "blr"}, "a plain instruction or a call"),
    "branch": ({"b.cond", "cbz", "tbz"}, "a conditional branch"),
    "allow": ({"b.cond", "cbz", "tbz"}, "a conditional branch"),
}


def insn_kind(w):
    """What a word is as the lift calls it: a plain instruction, a call, a branch, a return. Only the kinds a site's
    form picks between are told apart; anything else is a plain instruction, as it is to the placement check. A word
    that decodes to nothing (a64 reads it as a trap) is not told apart here: the gate in the builder is the authority
    for that, and it fails loudly rather than quietly."""
    if w is None:
        return None
    if w & 0xFC000000 == 0x94000000:
        return "bl"
    if w & 0xFC000000 == 0x14000000:
        return "b"
    if w & 0xFF000010 == 0x54000000:
        return "b.cond"
    if w & 0x7E000000 == 0x34000000:
        return "cbz"
    if w & 0x7E000000 == 0x36000000:
        return "tbz"
    if w & 0xFFFFFC1F == 0xD63F0000:
        return "blr"
    if w & 0xFFFFFC1F == 0xD61F0000:
        return "br"
    if w & 0xFFFFFC1F == 0xD65F0000:
        return "ret"
    if w & 0xFFE0001F == 0xD4000001 or w & 0xFFE00010 == 0xD4200000:
        return "trap"      # SVC, BRK: the lift reads both as a trap, and a hook does not go after one
    return "op"


# --------------------------------------------------------------------------------
# an image: the flat memory image a lift wrote, plus what its main module is
# --------------------------------------------------------------------------------


class Image:
    def __init__(self, folder):
        self.folder = folder
        with open(os.path.join(folder, "image.json")) as handle:
            doc = json.load(handle)
        self.base = doc["base"]
        self.end = doc["end"]
        self.modules = doc["modules"]
        main = [m for m in self.modules if m["name"] == "main"]
        if not main:
            sys.exit(f"{folder}: no main module")
        self.main = main[0]
        self.build = self.main["build_id"]
        self.short = self.build[:8]
        self.data = self.words = None
        self.segments = {s["name"]: s for s in self.main["segments"]}
        self.text = self.segments[".text"]
        self.text_end = self.text["addr"] + self.text["size"]
        # main's writable data: .data, and the bss range when the module has one
        self.data_ranges = [
            (self.segments[".data"]["addr"], self.segments[".data"]["addr"] + self.segments[".data"]["size"])
        ]
        if self.main.get("bss"):
            self.data_ranges.append((self.main["bss"][0], self.main["bss"][1]))

    def bytes_at(self, addr, size):
        if self.data is None:
            with open(os.path.join(self.folder, "image.bin"), "rb") as handle:
                self.data = handle.read()
        off = addr - self.base
        if off < 0 or off + size > len(self.data):
            return b""
        return self.data[off : off + size]

    def word(self, addr):
        b = self.bytes_at(addr, WORD)
        return struct.unpack("<I", b)[0] if len(b) == WORD else None

    def in_text(self, addr):
        t = self.text
        return t["addr"] <= addr < t["addr"] + t["size"]

    def section_at(self, addr):
        """The section an address sits in, by name, or None. A datum is looked for where it lives: a string in
        read-only data is not in the writable data the port searches by default."""
        for name, seg in self.segments.items():
            if seg["addr"] <= addr < seg["addr"] + seg["size"]:
                return name
        return None

    def ranges_for(self, addr):
        """The ranges a datum at `addr` should be searched among: its own section, and the writable data."""
        name = self.section_at(addr)
        out = list(self.data_ranges)
        if name and name != ".text":
            seg = self.segments[name]
            out.append((seg["addr"], seg["addr"] + seg["size"]))
        return out

    def in_data(self, addr):
        return any(lo <= addr < hi for lo, hi in self.data_ranges)

    def words_at(self, addr, n):
        b = self.bytes_at(addr, n * WORD)
        return [struct.unpack("<I", b[i : i + WORD])[0] for i in range(0, len(b) - WORD + 1, WORD)]

    def find_bytes_at(self, pat, ranges, limit=None):
        """Addresses in `ranges` where `pat` occurs."""
        hits = []
        for lo, hi in ranges:
            blob = self.bytes_at(lo, hi - lo)
            pos = blob.find(pat)
            while pos >= 0:
                hits.append(lo + pos)
                if limit is not None and len(hits) >= limit:
                    return hits
                pos = blob.find(pat, pos + 1)
        return hits

    def find_sequence(self, words, limit=None, lo=None, hi=None):
        """Addresses where every masked word matches, in order, between `lo` and `hi` (main's .text by default).
        `words` is [(word, mask)]."""
        if not words:
            return []
        if lo is None:
            lo, hi = self.text["addr"], self.text_end
        blob = self.bytes_at(lo, hi - lo)
        # anchor on the word with the most fixed bits, and search for the longest run of whole bytes it fixes
        a = max(range(len(words)), key=lambda i: (bin(words[i][1]).count("1"), -i))
        value, mask = words[a]
        le = struct.pack("<I", value)
        run, s = None, 0
        while s < 4:
            if mask & (0xFF << (8 * s)) == 0xFF << (8 * s):
                e = s
                while e + 1 < 4 and mask & (0xFF << (8 * (e + 1))) == 0xFF << (8 * (e + 1)):
                    e += 1
                if run is None or e - s > run[1] - run[0]:
                    run = (s, e)
                s = e + 1
            else:
                s += 1
        hits = []
        if run is not None:
            s, e = run
            pat = le[s : e + 1]
            pos = blob.find(pat)
            while pos >= 0:
                # `cand` is where the anchor word sits; the sequence starts `a` words before it
                start = pos - s - a * WORD
                if 0 <= start and start % WORD == 0 and self._holds(blob, start, words):
                    hits.append(lo + start)
                    if limit is not None and len(hits) >= limit:
                        return hits
                pos = blob.find(pat, pos + 1)
        else:
            for i in range(0, len(blob) - len(words) * WORD + 1, WORD):
                if self._holds(blob, i, words):
                    hits.append(lo + i)
                    if limit is not None and len(hits) >= limit:
                        return hits
        return hits

    def _holds(self, blob, pos, words):
        for i, (w, m) in enumerate(words):
            off = pos + i * WORD
            if off + WORD > len(blob):
                return False
            if struct.unpack("<I", blob[off : off + WORD])[0] & m != w & m:
                return False
        return True


# --------------------------------------------------------------------------------
# a build's code index (scripts/re.py), read only for what a port needs
# --------------------------------------------------------------------------------


class Index:
    def __init__(self, db):
        self.db = sqlite3.connect(db)
        self._fn = None
        self._calls_to = None
        self._calls_at = None
        self._refs_to = None
        self._refs_at = None
        self._ptr: dict = {"tbl": None, "fn": None, "slot": None}
        self._refs_by_fn = None
        self._strings_at = None
        self._strings_named = None
        self._edges = {"calls": {"to": None, "at": None}, "refs": {"to": None, "at": None}}

    @staticmethod
    def beside(image_folder):
        """Where scripts/re.py keeps a build's index: XDG_CACHE_HOME/longshot-dev/re/<build id 16>/index.sqlite."""
        doc = json.load(open(os.path.join(image_folder, "image.json")))
        main = [m for m in doc["modules"] if m["name"] == "main"][0]
        cache = os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache"))
        return os.path.join(cache, "longshot-dev", "re", main["build_id"][:16], "index.sqlite")

    def functions(self):
        if self._fn is None:
            self._fn = {e: n for e, n in self.db.execute("select entry, insns from functions")}
        return self._fn

    def to_of(self, which, target):
        return self._edge(which, "to").get(target, [])

    def at(self, which, caller, pc):
        return self._edge(which, "at").get((caller, pc))

    def _edge(self, which, kind):
        d = self._edges[which][kind]
        if d is None:
            d = {}
            if kind == "to":
                for caller, pc, target in self._rows(which):
                    d.setdefault(target, []).append((caller, pc))
            else:
                for caller, pc, target in self._rows(which):
                    d[(caller, pc)] = target
            self._edges[which][kind] = d
        return d

    def calls_out(self, fn):
        """What this function calls: (target, pc). The index is kept both ways, so this is a lookup."""
        return [(t, pc) for t, pc in self.db.execute("select target, pc from calls where caller = ? and target is not null", (fn,))]

    def refs_from(self, fn):
        """What this function takes the address of: (pc, target)."""
        if self._refs_by_fn is None:
            d = {}
            for f, pc, target in self.db.execute("select fn, pc, target from refs where target is not null"):
                d.setdefault(f, []).append((pc, target))
            self._refs_by_fn = d
        return self._refs_by_fn.get(fn, [])

    def string_at(self, addr):
        if self._strings_at is None:
            self._strings_at = {a: t for a, t in self.db.execute("select addr, text from strings")}
        return self._strings_at.get(addr)

    def strings_named(self, text):
        if self._strings_named is None:
            d = {}
            for a, t in self.db.execute("select addr, text from strings"):
                d.setdefault(t, []).append(a)
            self._strings_named = d
        return self._strings_named.get(text, [])

    def tbl_slots(self, tbl):
        """A vtable's slots: slot index -> the function its pointer belongs to."""
        return self._pointers("tbl").get(tbl, {})

    def fn_tables(self, fn):
        """The vtables with a slot in this function."""
        return self._pointers("fn").get(fn, set())

    def fn_slots(self, fn):
        """Where a function's address is stored: (table, slot within it) for each table that names it."""
        return self._pointers("slot").get(fn, [])

    def tables_of_slot(self, fn, slot):
        """The tables in this build that name this function at this slot within them."""
        return [tbl for tbl, s in self.fn_slots(fn) if s == slot]

    def stored(self, tbl, slot):
        """The function this build's table names at this slot."""
        return self.tbl_slots(tbl).get(slot)

    def _pointers(self, kind):
        """The stored pointers, once, in whichever shape is being asked about: a table's slots, a function's
        places in tables, or the (table, slot) pairs where a function's address sits."""
        want = self._ptr[kind]
        if want is not None:
            return want
        by_table, by_function, by_slot = {}, {}, {}
        for addr, fn, tbl, slot in self.db.execute("select addr, fn, tbl, slot from pointers"):
            by_table.setdefault(tbl, {})[slot] = fn
            by_function.setdefault(fn, set()).add(tbl)
            by_slot.setdefault(fn, []).append((tbl, slot))
        self._ptr["tbl"], self._ptr["fn"], self._ptr["slot"] = by_table, by_function, by_slot
        return self._ptr[kind]

    def _rows(self, which):
        if which == "calls":
            return self.db.execute("select caller, pc, target from calls where target is not null")
        return self.db.execute("select fn, pc, target from refs")


# --------------------------------------------------------------------------------
# the tables
# --------------------------------------------------------------------------------

ROW_HEAD = re.compile(r"^\[\[(site|location)\]\]\s*(#.*)?$")
BUILD_LINE = re.compile(r"^builds\.([0-9a-f]{8,})\s*=\s*(\{.*\})\s*(#.*)?$")
# A few rows write their entry as its own table instead of one line, usually because the entry holds a nested
# point rule. Same meaning, different shape, and the port has to find the row either way.
BUILD_HEAD = re.compile(r"^\[(?:site|location)\.builds\.([0-9a-f]{8,})\]\s*(#.*)?$")


def read_tables(game_dir):
    """Every row of every shipped table, in file order: (file, kind, name, builds, has_signature)."""
    files = [os.path.join(game_dir, "sites", "sites.toml")]
    mods = os.path.join(game_dir, "mods")
    if os.path.isdir(mods):
        files += sorted(
            os.path.join(mods, m, "sites.toml") for m in os.listdir(mods) if os.path.isfile(os.path.join(mods, m, "sites.toml"))
        )
    rows = []
    for path in files:
        with open(path, "rb") as handle:
            doc = tomllib.load(handle)
        for kind in ("site", "location"):
            for r in doc.get(kind, []):
                rows.append(
                    {
                        "file": path,
                        "kind": kind,
                        "owner": "core" if os.path.dirname(os.path.dirname(path)).endswith("game") else "mod",
                        "name": r["name"],
                        "builds": r.get("builds", {}),
                        "signature": r.get("signature"),
                        "signature_offset": r.get("signature_offset"),
                        "guards": r.get("guards"),
                        # how the row tells its function from the look-alikes beside it: without this key every
                        # fingerprint the tables carry is invisible to everything below
                        "fingerprint": r.get("fingerprint"),
                        "within": r.get("within"),
                    }
                )
    return rows


def reloc_mask(word):
    """The bits of an instruction that a recompiled build keeps. A branch, a page-relative address and a
    condition carry an immediate that moves when the code around it moves, so a word that only differs in those
    bits is the same instruction: the tables already write such words as `90000008/9f00001f`."""
    if word & 0xFC000000 in (0x14000000, 0x94000000):        # B, BL
        return 0xFC000000
    if word & 0x7F000000 == 0x54000000:                       # B.cond (the condition is kept, the target is not)
        return 0x7F00001F
    if word & 0x9F000000 == 0x90000000:                       # ADRP
        return 0x9F00001F
    return 0xFFFFFFFF


def mask_relocatable(words):
    """A signature read the way a patch build reads it: what the row masked stays masked, and a branch or page
    immediate is masked too, since a patch moves what it points at."""
    out = []
    for value, mask in words:
        m = mask & reloc_mask(value)
        out.append((value & m, m))
    return out


def sig_text(words):
    """A signature's words as the tables write them: `value/mask` only where the mask is not everything."""
    return " ".join(f"{v:08x}" if m == 0xFFFFFFFF else f"{v:08x}/{m:08x}" for v, m in words)


def parse_signature(text):
    """A signature's words as (value, mask), as `site-table` reads them: `?` nibbles and `value/mask`."""
    out = []
    for tok in (text or "").split():
        if "/" in tok:
            w, m = tok.split("/", 1)
            out.append((int(w, 16) & 0xFFFFFFFF, int(m, 16) & 0xFFFFFFFF))
        else:
            if len(tok) != 8 or any(c not in "0123456789abcdefABCDEF?" for c in tok):
                raise ValueError(f"not a signature word: {tok!r}")
            value = mask = 0
            for c in tok:
                value <<= 4
                mask <<= 4
                d = "0123456789abcdef".find(c.lower())
                if d >= 0:
                    value |= d
                    mask |= 0xF
            out.append((value, mask))
    return out


def entry_items(inner):
    """A `builds.<id> = { ... }` entry's inner text as (key, value) pairs, in the order written."""
    body = inner.strip()
    if body.startswith("{"):
        body = body[1:]
    if body.endswith("}"):
        body = body[:-1]
    out, depth, cur, quoted = [], 0, "", False
    for ch in body:
        if ch == '"':
            quoted = not quoted
        if not quoted:
            if ch in "{[":
                depth += 1
            elif ch in "}]":
                depth -= 1
            elif ch == "," and depth == 0:
                out.append(cur)
                cur = ""
                continue
        cur += ch
    if cur.strip():
        out.append(cur)
    items = []
    for item in out:
        if "=" not in item:
            continue
        k, v = item.split("=", 1)
        items.append((k.strip(), v.strip()))
    return items


def entry_text(entry):
    """An entry the table reader parsed, written back as one inline table: a few rows carry their entry as its own
    table rather than on a line, and the port carries those the same way as the rows on a line."""
    return "{ " + ", ".join(f"{k} = {as_toml(v)}" for k, v in entry.items()) + " }"


def as_toml(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return f"{value:#x}" if value > 0xFF else str(value)
    if isinstance(value, str):
        return '"' + value.replace('"', '\\"') + '"'
    if isinstance(value, list):
        return "[" + ", ".join(as_toml(v) for v in value) + "]"
    if isinstance(value, dict):
        return "{ " + ", ".join(f"{k} = {as_toml(v)}" for k, v in value.items()) + " }"
    raise ValueError(f"not something a sites table entry holds: {value!r}")


def point_of(row, build):
    """Where the row sits in a build: (function address, offset in it), from its entry; and any entry signature."""
    e = row["builds"].get(build, {})
    if "fn" in e:
        return int(e["fn"].split("_")[1], 16), e.get("offset", 0), e.get("signature")
    if "data" in e:
        return e["data"], 0, None
    return None, None, None


# --------------------------------------------------------------------------------
# the port
# --------------------------------------------------------------------------------


class Port:
    def __init__(self, args):
        self.args = args
        self.old_image = Image(args.from_image)
        self.new_image = Image(args.to_image)
        self.old, self.new = Index(args.db_from or Index.beside(args.from_image)), Index(args.db_to or Index.beside(args.to_image))
        self.old_build, self.new_build = self.old_image.short, self.new_image.short
        self.rows = read_tables(args.tables)
        self.fn_map = {}  # old function entry -> new function entry
        self.data_map = {}  # old datum -> new datum
        self.why_addr = {}  # old address -> how its place in the other build was found
        self.near_miss = {}  # old address -> the best the tool could do, for a person to read
        self.reasons = {}  # old address -> what each try found, so an unplaced row says why
        self.wrote = {}  # (kind, name) -> what its new entry had to restate for that build
        self.checks_dropped = []  # (kind, name) -> a guard that build's code does not leave
        self.point_faults = []  # (kind, name, why) -> an entry whose point is not the kind its form hooks
        self.instruction_bad = set()  # (kind, name) -> an entry naming an instruction nothing connects to a row
        self.point_hold_faults = []  # (kind, name, why) -> an entry whose point is no longer the old build's
        # instruction there: its checks are left alone, because a check read off the candidate proves nothing
        self.taken_back = []  # (kind, name) -> an entry removed because its checks could not be restated there
        self.fn_set = set(self.new.functions())
        self._sorted = None
        self._twins = None
        self.sig_by_addr = {}  # a row's own signature words, at the function they describe
        for r in self.rows:
            a, _, _ = point_of(r, self.old_build)
            words = parse_signature(r.get("signature") or "")
            if a is not None and words:
                self.sig_by_addr.setdefault(a, words)
        self.off_shift = {}  # how much further into the function a row's point sits in the other build
        self.fp_by_addr = {}  # a row's fingerprint, which is itself a way to find the function again
        for r in self.rows:
            a, _, _ = point_of(r, self.old_build)
            fp = r.get("fingerprint") or r["builds"].get(self.old_build, {}).get("fingerprint")
            if a is not None and fp and fp.get("words"):
                self.fp_by_addr.setdefault(a, fp)

    # -- where a row sits, by signature, as the lift finds it --

    def by_signature(self, words, offset_key=None):
        hits = self.new_image.find_sequence(words, limit=12)
        return hits

    def seed(self):
        """Rows with an entry for the new build already, and rows whose signature finds them once there."""
        entries = 0
        for r in self.rows:
            old_addr, _, _ = point_of(r, self.old_build)
            new_addr, _, _ = point_of(r, self.new_build)
            if old_addr is None or new_addr is None:
                continue
            if self.is_data(r):
                self.data_map.setdefault(old_addr, new_addr)
                self.why_addr.setdefault(old_addr, "entry")
                entries += 1
            elif self.new_image.in_text(new_addr):
                self.fn_map.setdefault(old_addr, new_addr)
                self.why_addr.setdefault(old_addr, "entry")
                entries += 1
        for r in self.rows:
            old_addr, _, _ = point_of(r, self.old_build)
            if old_addr is None or old_addr in self.why_addr or self.is_data(r):
                continue
            words = parse_signature(r["signature"])
            if not words:
                continue
            hits = self.by_signature(words)
            held = [h for h in hits if self.guards_hold(self.holding_function(h), r["guards"])]
            pool = held if len(hits) > 1 else hits
            if len(pool) == 1:
                new_fn = self.holding_function(pool[0])
                if new_fn:
                    self.fn_map.setdefault(old_addr, new_fn)
                    self.why_addr.setdefault(old_addr, f"signature at +{pool[0] - new_fn:#x}")
            elif len(pool) > 1:
                self.near_miss.setdefault(old_addr, f"signature at {len(pool)} places")
        return entries

    def guards_hold(self, fn, guards):
        """Whether a site's guards read as written at `fn` in the new build."""
        if not guards:
            return True
        if fn is None:
            return False
        for g in guards:
            words = parse_signature(g.get("signature", ""))
            base = fn + g.get("offset", 0)
            for i, (w, m) in enumerate(words):
                got = self.new_image.word(base + i * WORD)
                if got is None or got & m != w & m:
                    return False
        return True

    def holding_function(self, addr):
        """The new build's function that starts at or holds addr."""
        if addr in self.fn_set:
            return addr
        if self._sorted is None:
            self._sorted = sorted(self.fn_set)
        fns = self._sorted
        lo, hi = 0, len(fns) - 1
        while lo <= hi:
            mid = (lo + hi) // 2
            if fns[mid] <= addr:
                lo = mid + 1
            else:
                hi = mid - 1
        if hi < 0:
            return None
        f = fns[hi]
        insns = self.new.functions().get(f, 0)
        return f if addr < f + max(insns, 1) * WORD else None

    # -- how each row's point is found in the other build --

    def place(self):
        """Reach what the known points reach, then what each row's own bytes say, then the reach again."""
        grown = 0
        stages = [(True, False), (False, True), (True, False)]
        if self.args.deep:
            stages += [(False, False), (True, False), (False, False), (True, False)]
        else:
            stages += [(False, True), (True, False)]
        for replay, anchor in stages:
            for _ in range(24):
                new = self._once(replay, anchor)
                grown += new
                if new == 0:
                    break
            if not replay and not anchor:
                grown += self.expand_vtables()
                grown += self.expand_callers()
        return grown

    def _once(self, replay, anchor):
        new = 0
        for r in self.rows:
            old_addr, _, _ = point_of(r, self.old_build)
            if old_addr is None:
                continue
            if self.is_data(r):
                if old_addr in self.data_map:
                    continue
                for cand, why, verified in self.data_candidates(old_addr, replay, anchor):
                    if verified or self.check_data(old_addr, cand):
                        self.data_map[old_addr] = cand
                        self.why_addr[old_addr] = why
                        new += 1
                        break
                    self.near_miss[old_addr] = f"{why}, but its content does not read the same"
                if old_addr not in self.data_map:
                    self._unplaced(old_addr)
            else:
                if old_addr in self.fn_map:
                    continue
                _, off, _ = point_of(r, self.old_build)
                for cand, why, verified in self.fn_candidates(old_addr, replay, anchor):
                    ok, detail = self.shape_of(old_addr, cand)
                    how = why
                    if not ok and not verified:
                        ok2, detail2 = self.point_shape(old_addr, off or 0, cand, allow_move=bool(off), row=r)
                        if ok2:
                            ok, detail = True, detail2
                            moved = "its point is at +" in detail2
                            how = why + (" (its point was found by its own words, the body differs: for a person)"
                                         if moved else " (the code at its point matches, the body differs: for a person)")
                            if moved:
                                shift, _ = self.point_move(old_addr, off, cand, off, row=r)
                                self.off_shift[old_addr] = shift
                        else:
                            detail = detail + "; " + detail2
                    if verified or ok:
                        self.fn_map[old_addr] = cand
                        self.why_addr[old_addr] = how
                        if "masked" not in how and "windows" not in how and "its point is at +" not in detail:
                            self.off_shift.pop(old_addr, None)   # only the routes that measured it keep the shift
                        new += 1
                        break
                    self.near_miss[old_addr] = f"{why}, but its shape does not hold ({detail})"
                if old_addr not in self.fn_map:
                    self._unplaced(old_addr)
        return new

    def _unplaced(self, target):
        """What to say about a row nothing placed: the first real reason wins, since a later stage that consulted
        fewer routes would otherwise overwrite it with 'nothing reached it'."""
        was = self.near_miss.get(target, "")
        if was and was != "nothing reached it":
            return
        self.near_miss[target] = "; ".join(self.reasons.get(target, [])) or "nothing reached it"

    def note(self, target, why):
        self.reasons.setdefault(target, []).append(why)

    def expand_callers(self, cap=6):
        """Place the functions that reach an unplaced row, so the row itself can be replayed from them.

        Most of what is left when a port stalls is reached only from code the tables never name. A caller is placed
        the same way a row is: its own opening words, the strings it reads, a call from something already known."""
        grown = 0
        for r in self.rows:
            target, _, _ = point_of(r, self.old_build)
            if target is None:
                continue
            placed = self.data_map if self.is_data(r) else self.fn_map
            if target in placed:
                continue
            src = self.old.to_of("refs", target) if self.is_data(r) else self.old.to_of("calls", target)
            for caller, _pc in src[:cap]:
                if caller in self.fn_map or caller not in self.old.functions():
                    continue
                for cand, why, verified in self.fn_candidates(caller, replay=True, anchor=True):
                    if verified or self.check_fn(caller, cand):
                        self.fn_map[caller] = cand
                        self.why_addr.setdefault(caller, f"a caller of 0x{target:08x}: {why}")
                        grown += 1
                        break
        return grown

    def expand_vtables(self, cap=12):
        """Place the functions a vtable's own slots point to, so the vtable can be matched by its shape."""
        grown = 0
        for r in self.rows:
            if not self.is_data(r):
                continue
            target, _, _ = point_of(r, self.old_build)
            if target is None or target in self.data_map:
                continue
            slots = self.old.tbl_slots(target)
            if len(slots) < 3:
                continue
            for slot, fn in sorted(slots.items())[:cap]:
                if fn in self.fn_map:
                    continue
                for cand, why, verified in self.fn_candidates(fn, replay=True, anchor=True):
                    if verified or self.check_fn(fn, cand):
                        self.fn_map[fn] = cand
                        self.why_addr.setdefault(fn, f"a vtable slot at 0x{target:08x}: {why}")
                        grown += 1
                        break
            cand, votes = self.vtable_match(target)
            if cand is not None and cand not in set(self.data_map.values()):
                self.data_map[target] = cand
                self.why_addr[target] = f"vtable, {votes} slots agree"
                grown += 1
        return grown

    def fn_candidates(self, target, replay=True, anchor=True):
        """Where this function sits in the other build, best first: replayed calls into it, then its own opening words."""
        if replay:
            cand, paths = self._replay(target, self.old.to_of("calls", target), "calls")
            if cand is not None:
                yield cand, f"replay from {paths} call sites", False
            else:
                src = self.old.to_of("calls", target)
                self.note(target, f"{len(src)} calls reach it, none from a function placed yet" if src else "no call reaches it")
        hit = self.fingerprint_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], True
        hit = self.masked_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        hit = self.window_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        hit = self.slot_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        hit = self.name_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        hit = self.call_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        hit = self.family_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        cand, votes, texts = self.string_anchor(target)
        if cand is not None:
            yield cand, f"reads the same {texts} string{'s' if texts != 1 else ''}, {votes} address sites", False
        if not anchor:
            return
        for k in (4, 6, 8, 12, 16):
            raw = self.old_image.words_at(target, k)
            words = [(w, 0xFFFFFFFF) for w in raw]
            if len(words) < k:
                continue
            if len(self.old_image.find_sequence(words, limit=2, lo=self.old_image.text["addr"], hi=self.old_image.text_end)) > 1:
                self.note(target, f"opening {k} words read the same at other places here")
                continue
            hits = self.new_image.find_sequence(words, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
            if len(hits) == 1:
                yield self.holding_function(hits[0]) or hits[0], f"opening {k} words, once there and here", True
                return
            if len(hits) > 1:
                guess = self.shift_guess(target)
                hit = next((h for h in hits if guess is not None and abs(h - guess) <= 0x20), None)
                if hit is not None:
                    yield self.holding_function(hit) or hit, f"opening {k} words at {len(hits)} places, the one at this module's shift", True
                else:
                    self.near_miss[target] = f"opening {k} words at {len(hits)} places"
                    self.note(target, f"opening {k} words at {len(hits)} places there")
                return
            self.note(target, f"opening {k} words are not in that build at all")
        guess = self.shift_guess(target)
        if guess is not None:
            for cand in range(guess - 0x40, guess + 0x41, WORD):
                if cand in self.fn_set and self.same_words(target, cand, min(self.old.functions().get(target, 0), self.new.functions().get(cand, 0))) >= 0.85:
                    yield cand, "this module's shift, words alike", True
                    return
            self.note(target, "nothing at this module's shift reads alike")

    def fingerprint_anchor(self, target):
        """The function the row's own fingerprint describes: its words once in that build, in a function of the
        recorded size. A fingerprint is a description the table already carries, so this asks the new build the
        same question the builder asks of the old one."""
        fp = self.fp_by_addr.get(target)
        if not fp:
            return None
        words = [(int(w, 16), 0xFFFFFFFF) for w in fp["words"].split()]
        hits = self.new_image.find_sequence(words, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
        if len(hits) != 1:
            self.note(target, f"its fingerprint words at {len(hits)} places there")
            return None
        holder = self.holding_function(hits[0])
        if holder is None:
            self.note(target, "its fingerprint words there, outside any function that build lifts")
            return None
        rng = fp.get("size") or []
        insns = self.new.functions().get(holder, 0)
        if len(rng) == 2 and not (rng[0] <= insns <= rng[1]):
            self.note(target, f"its fingerprint words there, in a function of {insns} instructions, outside {rng[0]}..{rng[1]}")
            return None
        return holder, f"fingerprint words once there, {insns} instructions inside {rng[0]}..{rng[1] if len(rng) == 2 else '?'}"

    def masked_anchor(self, target):
        """The row's own signature, with the branch and page immediates masked: a patch build moves what those
        point at, so an unmasked branch word is the usual reason a signature is simply not in the new code."""
        words = self.sig_by_addr.get(target)
        if not words or len(words) > 10:
            return None
        masked = mask_relocatable(words)
        here = self.old_image.find_sequence(masked, limit=2, lo=self.old_image.text["addr"], hi=self.old_image.text_end)
        if len(here) != 1 or here[0] < target:
            self.note(target, f"its signature masked this way lands at {len(here)} places in this build")
            return None
        there = self.new_image.find_sequence(masked, limit=3, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
        if len(there) != 1:
            self.note(target, f"its signature masked this way lands at {len(there)} places there")
            return None
        holder = self.holding_function(there[0])
        if holder is None:
            self.note(target, "its masked signature there sits outside any function that build lifts")
            return None
        moved = (there[0] - holder) - (here[0] - target)
        self.off_shift[target] = moved
        return holder, ("its own signature, the branch and page immediates masked, once in each build"
                        + (f", {moved:+#x} further into the function there" if moved else ""))

    def window_anchor(self, target):
        """The whole body, read at several places at once. A patch edits some windows of a function and leaves the
        rest alone, so windows that each land once in both builds agree on which function is the counterpart, and
        on how far into it the point sits. This is the route for a function whose own signature and prologue were
        edited: the middle of it still says what it is."""
        insns = self.old.functions().get(target, 0)
        if insns < 12:
            return None
        spans = [(0, 4), (0.15, 5), (0.35, 5), (0.5, 6), (0.7, 5), (0.88, 4)]
        votes, deltas = Counter(), Counter()
        used = 0
        for at, n in spans:
            i = min(int(insns * at), max(insns - n, 0))
            raw = self.old_image.words_at(target + i * WORD, n)
            if len(raw) < n:
                continue
            for words in ([(w, 0xFFFFFFFF) for w in raw], mask_relocatable([(w, 0xFFFFFFFF) for w in raw])):
                if len(self.old_image.find_sequence(words, limit=2, lo=self.old_image.text["addr"], hi=self.old_image.text_end)) != 1:
                    continue
                hits = self.new_image.find_sequence(words, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
                if len(hits) != 1:
                    continue
                break
            else:
                continue
            holder = self.holding_function(hits[0])
            if holder is None:
                continue
            used += 1
            votes[holder] += 1
            deltas[(holder, (hits[0] - holder) - i)] += 1
        if used < 3:
            self.note(target, f"only {used} of its windows read the same at one place in each build")
            return None
        best, agree = (votes.most_common(1) or [(None, 0)])[0]
        if agree < 3:
            self.note(target, f"its {used} windows point at {len(votes)} different functions there")
            return None
        wanted = [(d, c) for (h, d), c in deltas.items() if h == best]
        shift, _ = max(wanted, key=lambda kv: kv[1]) if wanted else (0, 0)
        self.off_shift[target] = shift
        return best, (f"{agree} of its {used} windows, read across the body, land in that one function there"
                      + (f", {shift:+#x} further into it" if shift else ""))

    def twins(self, f):
        """The other build's functions that start like this one and are about as long, where a word counts as the
        same instruction when only its immediate moved. Weaker than a signature (a family of look-alike helpers
        answers it), but the question here is which table is which, and a table answers that through all of its
        slots at once."""
        if self._twins is None:
            table = {}
            for fn, insns in self.new.functions().items():
                k = min(4, insns)
                if k < 2:
                    continue
                raw = self.new_image.words_at(fn, k)
                if len(raw) < k:
                    continue
                table.setdefault((tuple(self.shape(w) for w in raw), insns // 8), []).append(fn)
            self._twins = table
        insns = self.old.functions().get(f, 0)
        k = min(4, insns)
        if k < 2:
            return []
        raw = self.old_image.words_at(f, k)
        if len(raw) < k:
            return []
        head = tuple(self.shape(w) for w in raw)
        got = []
        for band in (insns // 8 - 1, insns // 8, insns // 8 + 1):
            got += self._twins.get((head, band), [])
        if len(got) > 8:  # a start that this many functions share says nothing about which one
            self.note(f, f"its opening reads like {len(got)} functions there")
            return []
        return got

    def slot_anchor(self, target):
        """The function a table slot names: a vtable, a callback list, a state machine's table. The table is
        aligned in the other build by the slots whose functions are already placed, at the same slot; the slot
        that named this function then names its counterpart. Where none of a table's other slots are placed, its
        slots can still be recognised one for one by how their functions start."""
        for tbl, mine in self.old.fn_slots(target):
            slots = self.old.tbl_slots(tbl)
            agree = Counter()
            loose = 0
            for s, f in slots.items():
                if s == mine:
                    continue
                n = self.fn_map.get(f)
                if n is None:
                    continue
                for ntbl in self.new.tables_of_slot(n, s):
                    agree[ntbl] += 1
            if not agree:
                loose = 1
                for s, f in slots.items():
                    if s == mine:
                        continue
                    for n in self.twins(f):
                        for ntbl in self.new.tables_of_slot(n, s):
                            agree[ntbl] += 1
            best, votes = (agree.most_common(1) or [(None, 0)])[0]
            if len(agree) > 1 and votes == agree[agree.most_common(2)[1][0]]:
                self.note(target, f"its table aligns there on {votes} slots at two tables alike")
                continue
            if votes < 3:
                self.note(target, f"its table has {votes} of its other {len(slots)} slots placed there")
                continue
            got = self.new.stored(best, mine)
            if got is None or got not in self.fn_set:
                self.note(target, f"its table aligns there on {votes} slots, but the slot that named it holds something that build does not lift as a function")
                continue
            how = f"a table slot: {votes} of its table's other {len(slots)} slots name"
            how += " functions placed at the same place in theirs" if not loose else " the same functions there, by how they start"
            return got, how
        return None

    def name_anchor(self, target):
        """A table the game built for one of its own classes.  Its slots hold the class's methods, and some of them
        are short accessors that only answer a name: the class's own, what it derives from, and what its parameters
        are called.  None of those methods has a row, so `slot_anchor` has no placed slot to align the table on; the
        names do.  A name is text, and a recompile keeps text: ask what this table's slots answer, find the same
        texts there, find the functions that answer them there and the tables that hold those functions at the same
        slots, then read this function's slot in the one that wins.  Only a short accessor votes, and it votes once
        per name: a longer method that merely mentions a string, or one that points at the same text twice, lends no
        extra weight, and what is counted is the slots that answered.  Names every class answers ("execute every
        frame" and its like) agree at hundreds of tables, so the winner has to be ahead of all of them, and ahead on
        a name that one class answers in each build; the function it names then has to read like the one here, which
        `_once` goes on to check."""
        for tbl, mine in self.old.fn_slots(target):
            slots = self.old.tbl_slots(tbl)
            named = {}                              # slot -> the names the function in that slot answers
            for s, f in slots.items():
                if self.old.functions().get(f, 99) > 8:
                    continue                        # an accessor answers a name; a method that uses one is not it
                for _pc, t in self.old.refs_from(f):
                    text = self.old.string_at(t)
                    if text and len(text) <= 40 and "\n" not in text and "%" not in text:
                        named.setdefault(s, set()).add(text)
            if len(named) < 2:
                self.note(target, f"its table's {len(slots)} slots answer {len(named)} names, too few to be known by")
                continue
            agreed = {}                             # new table -> the old slots it answers at those same slots
            singled = {}                            # new table -> (slot, name) only this class answers
            for s, texts in named.items():
                for text in texts:
                    here = self.old.strings_named(text)
                    there = self.new.strings_named(text)
                    if not here or len(there) > 4:
                        continue                    # a whole sentence of game text is not a name
                    single = len(here) == 1 and len(there) == 1
                    for a2 in there:
                        # one function votes once for a name, however many times it points at that text
                        for holder in {h for h, _pc in self.new.to_of("refs", a2)}:
                            if self.new.functions().get(holder, 99) > 8:
                                continue            # a name is answered by an accessor, not by code that uses it
                            for ntbl, nslot in self.new.fn_slots(holder):
                                if nslot == s:
                                    agreed.setdefault(ntbl, set()).add(s)
                                    if single:
                                        singled.setdefault(ntbl, set()).add((s, text))
            votes = Counter({ntbl: len(held) for ntbl, held in agreed.items()})
            once = Counter({ntbl: len(pairs) for ntbl, pairs in singled.items()})
            best, votes_n = (votes.most_common(1) or [(None, 0)])[0]
            if best is None:
                self.note(target, "none of the names its table answers is answered at a table's same slot there")
                continue
            if len(votes) > 1 and votes_n == votes[votes.most_common(2)[1][0]]:
                self.note(target, f"{len(votes)} tables answer the same names at the same slots there")
                continue
            if votes_n < 2:
                self.note(target, f"its table is answered there on {votes_n} of its {len(named)} name slots, fewer than 2")
                continue
            if not once[best]:
                self.note(target, f"its table wins on {votes_n} name slots, but every name it answers there is a name "
                                  "other classes answer too")
                continue
            got = self.new.stored(best, mine)
            if got is None or got not in self.fn_set:
                self.note(target, "its table lines up there, but the slot that named it holds no function there")
                continue
            return got, (f"the names its table answers: {votes_n} of its {len(named)} slots are answered at the same "
                         f"slots there, {once[best]} of them by a name only this class answers here and there, which "
                         f"names that table ahead of {len(votes) - 1} others, and its slot {mine} names a function")
        return None

    def call_anchor(self, target):
        """The family test. Several look-alike functions, each doing nearly the same thing for a different owner:
        their starts, and even their signatures, answer for all of them. What tells them apart is who they call, so
        recognise the callees at their starts and count how many of them the candidate calls too."""
        callees = [c for c, _pc in self.old.calls_out(target)]
        if len(callees) < 3:
            self.note(target, f"it calls {len(callees)} functions, fewer than 3 to recognise")
            return None
        votes = Counter()
        for c in callees:
            for t in self.twins(c):
                for caller, _pc in self.new.to_of("calls", t):
                    votes[caller] += 1
        if not votes:
            self.note(target, "none of the functions it calls was recognised there")
            return None
        best, n = votes.most_common(1)[0]
        if len(votes) > 1 and n == votes[votes.most_common(2)[1][0]]:
            self.note(target, f"the functions it calls point at two candidates alike ({n} each)")
            return None
        if n < 3:
            self.note(target, f"its callees point at {best and hex(best)} on {n} of them, fewer than 3")
            return None
        return best, f"the functions it calls: {n} of its {len(callees)} callees are called from that one there"

    def _family(self, index, image, words):
        """Where a run of masked-identical signatures sits: each hit's function, the place the words sit in it, and
        the function's length. None when a hit is not inside a function that build lifts."""
        limit = 12
        hits = image.find_sequence(words, limit=limit)
        if len(hits) >= limit:
            return None
        fns = sorted(index.functions())
        out = []
        for a in hits:
            i = bisect.bisect_right(fns, a) - 1
            if i < 0:
                return None
            f = fns[i]
            insns = index.functions()[f]
            if not a < f + max(insns, 1) * WORD:
                return None
            out.append((f, a - f, insns))
        return out

    def family_anchor(self, target):
        """A run of look-alike functions: a family in which each member does the same thing for a different owner.
        Their signatures are the same words once the branch immediates are masked, so a build answers for all of them
        at once and the masked search cannot say which one. What carries the identity is the run: the same number of
        members, the same place in it, the same length of member, and the same spacing between them. All of that has
        to agree, member by member, before the family is allowed to name a counterpart."""
        words = self.sig_by_addr.get(target)
        if not words:
            return None
        masked = mask_relocatable(words)
        here = self._family(self.old, self.old_image, masked)
        there = self._family(self.new, self.new_image, masked)
        if here is None or there is None:
            self.note(target, "its masked signature lands outside a lifted function, or at too many places")
            return None
        if len(here) < 2 or len(here) != len(there):
            self.note(target, f"its masked signature runs with {len(here) if here else 0} here and"
                              f" {len(there) if there else 0} there")
            return None
        rank = next((i for i, (f, _o, _n) in enumerate(here) if f == target), None)
        if rank is None:
            return None
        for (f1, o1, n1), (f2, o2, n2) in zip(here, there):
            if o1 != o2 or abs(n1 - n2) > 1:
                self.note(target, f"its family reads differently there (a member at +{o1:#x} of {n1} instructions,"
                                  f" there +{o2:#x} of {n2})")
                return None
        gaps = [there[i + 1][0] - there[i][0] for i in range(len(there) - 1)]
        for i in range(len(here) - 1):
            a, b = here[i + 1][0] - here[i][0], there[i + 1][0] - there[i][0]
            if abs(a - b) > max(0.25 * min(a, b), 0x40):
                self.note(target, f"its family is spaced differently there ({a:#x} here, {b:#x} there)")
                return None
        fn, off, insns = there[rank]
        # The run says which member; the row still has to carry a check that reads there. If it cannot, the only
        # thing that told the members apart was the branch addresses themselves, which a table does not carry, and
        # the row needs a guard that does not depend on them: that is a person's call, not a guess here.
        if self.sig_by_addr.get(target) and not self.entry_signature(fn, off, self.sig_by_addr[target]):
            self.note(target, f"the run names the member at +{off:#x}, but no words there name it on its own:"
                              " the row needs a check that does not rely on branch addresses")
            return None
        return fn, (f"a run of {len(here)} look-alike functions: the same member at +{off:#x} of {insns} instructions,"
                    f" at the same place in the run (spaced {', '.join(f'{g:#x}' for g in gaps)} there)")

    def string_anchor(self, target):
        """The other build's function that reads the same strings: a name in read-only data is an anchor that
        survives a recompile, and the index already knows which function takes the address of which string."""
        votes = Counter()
        texts = 0
        for _, tgt in self.old.refs_from(target):
            text = self.old.string_at(tgt)
            if not text or len(text) < 8:
                continue
            named = self.new.strings_named(text)
            if len(named) != 1:
                continue
            texts += 1
            for fn2, _pc in self.new.to_of("refs", named[0]):
                holder = self.holding_function(fn2)
                if holder is not None:
                    votes[holder] += 1
        if not votes:
            return None, 0, 0
        top, n = votes.most_common(1)[0]
        if n < 1:
            return None, 0, texts
        return top, n, texts

    def data_neighbour_anchor(self, target):
        """A datum by what sits around it. A data table whose contents were rebuilt keeps its shape: the pointers
        in it go to the same strings (a string survives a build as itself) and to the same functions already
        placed, at the same distances. Three of those agreeing on one address is a table, not a coincidence."""
        span = 0x80
        blob = self.old_image.bytes_at(target - span, 2 * span)
        if len(blob) < 2 * span:
            return None
        votes, seen = Counter(), 0
        for i in range(0, len(blob) - 7, 8):
            v = struct.unpack("<Q", blob[i:i + 8])[0]
            new_v = None
            text = self.old.string_at(v)
            if text:
                got = self.new.strings_named(text)
                if len(got) == 1:
                    new_v = got[0]
            if new_v is None:
                new_v = self.fn_map.get(v)
            if new_v is None:
                continue
            seen += 1
            for pos in self.new_image.find_bytes_at(struct.pack("<Q", new_v), self.new_image.data_ranges, limit=8):
                votes[pos - i + span] += 1   # (where the datum itself would sit, if the neighbourhood held)
        if seen < 3:
            self.note(target, f"only {seen} pointers around it name a string or a placed function there")
            return None
        best, agree = (votes.most_common(1) or [(None, 0)])[0]
        if agree < 3:
            self.note(target, f"its {seen} pointers there agree on at most {agree} places, which names no table")
            return None
        return best, f"{agree} of the {seen} pointers around it sit at the same distance there"

    def data_candidates(self, target, replay=True, anchor=True):
        """Where this datum sits: replayed addresses, then vtable shape, then its own bytes, then its neighbours' shift."""
        if replay:
            cand, paths = self.replay_data(target)
            if cand is not None:
                yield cand, f"replay from {paths} address sites", False
        if not anchor:
            return
        cand, votes = self.vtable_match(target)
        if cand is not None:
            yield cand, f"vtable, {votes} slots agree", True
        hit = self.data_string_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], True
        hit = self.data_cluster_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], True
        hit = self.data_neighbour_anchor(target)
        if hit is not None:
            yield hit[0], hit[1], False
        if self.trivial(target):
            self.note(target, "its bytes are one value repeated, so they name nothing")
        else:
            for n in (16, 24, 32, 48, 64):
                want = self.old_image.bytes_at(target, n)
                if len(want) < n:
                    continue
                if len(self.old_image.find_bytes_at(want, self.old_image.data_ranges, limit=2)) != 1:
                    self.note(target, f"{n} bytes of its content read the same at other places here")
                    continue
                hits = self.new_image.find_bytes_at(want, self.new_image.data_ranges, limit=8)
                if len(hits) == 1:
                    yield hits[0], f"{n} bytes of content, once there and here", True
                    return
                if not hits:
                    self.note(target, f"{n} bytes of its content are not in that build's data at all")
                    break
                guess = self.shift_guess(target)
                hit = next((h for h in hits if guess is not None and abs(h - guess) <= 0x20), None)
                if hit is not None:
                    yield hit, f"{n} bytes at {len(hits)} places, the one at this module's shift", True
                else:
                    self.near_miss[target] = f"{n} bytes at {len(hits)} places"
                    self.note(target, f"{n} bytes at {len(hits)} places there")
                return
        guess = self.shift_guess(target)
        if guess is not None and not self.trivial(target):
            for cand in range(guess - 0x40, guess + 0x41):
                if cand % WORD == 0 and self.new_image.in_data(cand) and self.data_score(target, cand) >= 0.92:
                    yield cand, "this module's shift, bytes alike", True
                    return
            self.note(target, "nothing at this module's shift reads alike")

    def vtable_match(self, old_tbl):
        """The other build's vtable whose slots belong to the same functions, through the mapping grown so far."""
        slots = self.old.tbl_slots(old_tbl)
        if len(slots) < 3:
            self.note(old_tbl, f"vtable: {len(slots)} slots recorded, fewer than 3 to match on")
            return None, 0
        votes = Counter()
        for slot, fn in slots.items():
            known = self.fn_map.get(fn)
            if known is None:
                continue
            for tbl in self.new.fn_tables(known):
                votes[tbl] += 1
        if not votes:
            # none of its functions are placed, but the same functions can be recognised by how they start: a
            # table whose slots name them at the same slots is this table
            for slot, fn in slots.items():
                for n in self.twins(fn):
                    for tbl, s in self.new.fn_slots(n):
                        if s == slot:
                            votes[tbl] += 1
            if votes:
                tbl, n = votes.most_common(1)[0]
                if n >= 3 and (len(votes) == 1 or n > votes[votes.most_common(2)[1][0]]):
                    return tbl, n
            self.note(old_tbl, f"vtable: {len(slots)} slots, none of their functions placed yet")
            return None, 0
        tbl, n = votes.most_common(1)[0]
        if n < 3 or (len(votes) > 1 and votes[tbl] == votes[votes.most_common(2)[1][0]]):
            return None, n
        return tbl, n

    def shift_guess(self, addr):
        """Where this module's data and code moved: the shift its nearest known points took."""
        near = []
        for src in (self.fn_map, self.data_map):
            for o, n in src.items():
                if abs(o - addr) <= 0x4000:
                    near.append(n - o)
        if not near:
            return None
        near.sort()
        return addr + near[len(near) // 2]

    def replay_data(self, target):
        votes = Counter()
        paths = 0
        for src, table in ((self.old.to_of("refs", target), "refs"), (self.old.to_of("calls", target), "calls")):
            for caller, pc in src:
                known = self.fn_map.get(caller)
                if known is None:
                    continue
                got = self.new.at(table, known, known + (pc - caller))
                if got is None:
                    got = self.near(table, known, known + (pc - caller))
                if got is not None:
                    votes[got] += 1
                    paths += 1
        return self._pick(votes), paths

    def _replay(self, target, src, table):
        votes = Counter()
        paths = 0
        for caller, pc in src:
            known = self.fn_map.get(caller)
            if known is None:
                continue
            got = self.new.at(table, known, known + (pc - caller))
            if got is None:
                got = self.near(table, known, known + (pc - caller))
            if got is not None:
                votes[self.holding_function(got) or got] += 1
                paths += 1
        return self._pick(votes), paths

    def near(self, table, caller, want, window=0x60):
        """The same call in a function whose body shifted: the nearest matching pc within a window."""
        best, bestd = None, None
        for off in range(-window, window + WORD, WORD):
            got = self.new.at(table, caller, want + off)
            if got is not None:
                d = abs(off)
                if bestd is None or d < bestd:
                    best, bestd = got, d
        return best

    def _pick(self, votes):
        if not votes:
            return None
        top, n = votes.most_common(1)[0]
        return top if n >= 1 and len(votes) == 1 or n >= 2 else None

    # -- is the candidate the same thing? --

    def check_fn(self, old_fn, new_fn):
        return self.shape_of(old_fn, new_fn)[0]

    def shape_of(self, old_fn, new_fn):
        """The whole body: length band and word share. A recompiled patch moves bodies around, so this is the
        strict question, and a "no" here is not yet a "not the same function"."""
        if new_fn is None or new_fn not in self.fn_set:
            return False, "not a function that build lifts"
        a = self.old.functions().get(old_fn, 0)
        b = self.new.functions().get(new_fn, 0)
        if not a or not b:
            return False, "no length for it in one of the builds"
        n = min(a, b)
        if abs(a - b) > max(0.3 * n, 8):
            return False, f"{a} instructions here against {b} there, {self.same_words(old_fn, new_fn, n):.2f} of its words alike"
        same = self.same_words(old_fn, new_fn, n)
        if same < 0.45:
            return False, f"{a} against {b} instructions, only {same:.2f} of its words alike"
        return True, f"{a} against {b} instructions, {same:.2f} of its words alike"

    def point_shape(self, old_fn, off, new_fn, allow_move=False, row=None):
        """The code where the hook goes, not the whole body: a hook only ever cares about the words around its
        point, and a patch that added a branch somewhere else leaves those alone."""
        n = 12
        a, b = old_fn + off, new_fn + off
        ea = self.old.functions().get(old_fn, 0) * WORD     # the lift counts instructions; an offset is in bytes
        eb = self.new.functions().get(new_fn, 0) * WORD
        if not ea or not eb or off >= min(ea, eb):
            return False, "its point is outside one of the two"
        room = min((ea - off) // WORD, (eb - off) // WORD, n)
        if room < 4:
            return False, f"only {room} words of it sit inside the function in both builds"
        same = self.same_words(a, b, room)
        if same >= 0.6 and (row is None or self.at_fits(row, self.new_image, b)[0]):
            return True, f"at +{off:#x}, {same:.2f} of {room} words alike"
        if same >= 0.6:
            return False, f"at +{off:#x}, {self.at_fits(row, self.new_image, b)[1]}"
        if not allow_move:
            return False, f"at +{off:#x}, only {same:.2f} of {room} words alike"
        # A long function that gained instructions earlier has the same code at another offset, and the row's old
        # offset would then hook a different instruction. `point_move` accepts only a window that is unique, or an
        # aligned window with no rival close behind it.
        shift, why = self.point_move(old_fn, off, new_fn, off, row=row)
        if shift:
            return True, f"its point is at +{off + shift:#x} there, not +{off:#x} ({why})"
        return False, f"at +{off:#x}, only {same:.2f} of {room} words alike" + (f"; {why}" if why else "")

    def same_words(self, a, b, n):
        """The share of words that read alike, where a word counts as alike when only its immediates differ."""
        oa = self.old_image.bytes_at(a, n * WORD)
        ob = self.new_image.bytes_at(b, n * WORD)
        m = min(len(oa), len(ob)) // WORD
        if m == 0:
            return 0.0
        wa = struct.unpack(f"<{m}I", oa[: m * WORD])
        wb = struct.unpack(f"<{m}I", ob[: m * WORD])
        alike = sum(1 for x, y in zip(wa, wb) if x == y or self.shape(x) == self.shape(y))
        return alike / m

    @staticmethod
    def shape(w):
        """A word read as an instruction rather than as a place: the fields a recompile moves are cleared, the
        opcode and the registers are kept. Which fields move was read off the words the two builds write at the
        same place in rows already verified the same: branch and page distances, and the offset of a load, a store
        or a pair access, since a stack frame that grew keeps the instruction. This is only how alike two builds'
        words look; what a table carries is masked by the narrower `reloc_mask`, which masks an immediate only
        when it names a place in the image."""
        if w & 0xFC000000 in (0x14000000, 0x94000000):            # B, BL: the distance moves with the code
            return w & 0xFC00001F
        if w & 0x7F000000 == 0x54000000:                          # B.cond: the condition is the instruction
            return w & 0x7F00001F
        if w & 0x7E000000 == 0x34000000:                          # CBZ, CBNZ
            return w & 0x7E00001F
        if w & 0x9F000000 == 0x90000000:                          # ADR, ADRP: the page moved
            return w & 0x9F00001F
        if w & 0x3B000000 == 0x18000000:                          # LDR/STR from a literal: the place moved
            return w & 0x3B00001F
        if w & 0x38000000 == 0x38000000:                          # loads and stores: the offset field moved
            return w & 0xFFC003FF
        if ((w >> 24) & 0x3F) in range(0x28, 0x30):               # load/store pairs: their imm7 moved
            return w & 0xFFC003FF
        if ((w >> 24) & 0x7F) in (0x11, 0x31, 0x51, 0x71):        # add/sub/compare immediates: imm12 and shift moved
            return w & 0xFFE003FF
        if (w >> 26) in (0x12, 0x52, 0x72, 0x32, 0x0A, 0x2A, 0x6A, 0x29):   # logical immediates
            return w & 0xFFC0FC1F
        return w

    def data_string_anchor(self, target):
        """A datum that is a piece of text. A string survives a build as itself, and it is the shortest thing that
        says what the datum is: read the datum's own text, and look for that text where it lives. What the table
        gains is an address, not the text (What a table may hold). Where the text reads more than once, the shift the
        rest of that section's known datums took picks one out, and only when it is clear by a page."""
        raw = self.old_image.bytes_at(target, 96)
        end = raw.find(b"\0")
        text = raw[:end] if end >= 0 else b""
        if len(text) < 5 or not all(32 <= b < 127 for b in text):
            return None
        section = self.old_image.section_at(target)
        new_seg = self.new_image.segments.get(section) if section else None
        if new_seg is None:
            self.note(target, f"its text lives in {section}, which that build's layout does not name")
            return None
        here = self.old_image.find_bytes_at(text + b"\0", self.old_image.ranges_for(target))
        there = self.new_image.find_bytes_at(text + b"\0", [(new_seg["addr"], new_seg["addr"] + new_seg["size"])])
        if not there or len(there) != len(here):
            self.note(target, f"its text reads {len(there)} times there against {len(here)} here")
            return None
        if len(there) == 1:
            return there[0], f"the text it holds, read once in that build's {section}"
        if len(here) != len(there) or target not in here:
            self.note(target, f"its text reads {len(there)} times there against {len(here)} here")
            return None
        here, there = sorted(here), sorted(there)
        rank = here.index(target)
        # Nothing in that section is placed yet, which is usual for a read-only one. Then the text's own neighbours
        # say how the section moved: the same text occurring the same number of times in both builds, in the same
        # order, with all of them moving by about the same amount, is one section that kept its members in place.
        moved = [n - o for o, n in zip(here, there)]
        spread = max(moved) - min(moved)
        mid = sorted(moved)[len(moved) // 2]
        if len(moved) > 1 and spread > 0x4000:
            self.note(target, f"its text occurs {len(here)} times in each build, but those occurrences moved by"
                              f" {spread:#x} between them: which one the row is, a person should say")
            return None
        best = there[rank]
        guess = self.shift_guess(target)
        if guess is not None and abs((best - target) - (guess - target)) > 0x4000:
            self.note(target, f"the datums near it moved it elsewhere than its text's order does: they put it at"
                              f" {guess:#x}, its order puts it at {best:#x}")
            return None
        return best, (f"the text it holds, {rank + 1} of {len(here)} in that build's {section} in the same order as"
                      f" here, all of them moving by {mid:+#x} (within {spread:#x})")

    def data_cluster_anchor(self, target, n=8):
        """A datum that is a run of pointers. Its pointers point at things that moved on their own, so its bytes do
        not travel; what travels is how the run is built. Entries that point within one region of the image keep
        their distances from each other: a run whose entries point at the same places, at the same distances, is
        the same run of pointers wherever it sits. This reads that shape, and answers only when exactly one place
        in that build's data has it."""
        old = self.u64_at(self.old_image, target, n)
        if len(old) < n:
            return None
        near = [(i, j) for i in range(n) for j in range(i + 1, n)
                if old[i] and old[j] and abs(old[i] - old[j]) < 0x10000]
        if len(near) < 3:
            self.note(target, "its pointers do not point near enough to each other to have a shape of their own")
            return None
        want = {(i, j): old[j] - old[i] for i, j in near}
        hits = []
        for lo, hi in self.new_image.data_ranges:
            blob = self.new_image.bytes_at(lo, hi - lo)
            for pos in range(0, len(blob) - n * 8 + 1, 8):
                got = struct.unpack(f"<{n}Q", blob[pos : pos + n * 8])
                if any((a == 0) != (b == 0) for a, b in zip(old, got)):
                    continue
                if all(got[j] - got[i] == d for (i, j), d in want.items()):
                    hits.append(lo + pos)
        guess = self.shift_guess(target)
        if guess is not None:
            hits = [h for h in hits if abs(h - guess) <= 0x40000]
        if not hits:
            self.note(target, f"no place in that build's data holds its pointers at those distances"
                              f" ({len(near)} of them near each other)")
            return None
        if len(hits) > 1:
            self.note(target, f"its pointers' distances read the same at {len(hits)} places there")
            return None
        return hits[0], (f"its {n} pointers keep the {len(near)} distances they have between the places they point"
                         " at, once there")

    def u64_at(self, image, addr, n):
        b = image.bytes_at(addr, n * 8)
        return list(struct.unpack(f"<{len(b) // 8}Q", b)) if len(b) >= 8 else []

    def check_data(self, old_addr, new_addr, floor=0.5):
        if not self.new_image.in_data(new_addr):
            return False
        if new_addr % WORD:
            return False
        return self.data_score(old_addr, new_addr) >= floor

    def data_score(self, old_addr, new_addr, span=128):
        """The share of the bytes around the two points that read alike."""
        a = self.old_image.bytes_at(old_addr, span)
        b = self.new_image.bytes_at(new_addr, span)
        n = min(len(a), len(b))
        if n == 0:
            return 0.0
        return sum(1 for x, y in zip(a[:n], b[:n]) if x == y) / n

    def trivial(self, addr, span=64):
        """A run of one byte repeated: wherever it appears says nothing."""
        b = self.old_image.bytes_at(addr, span)
        return len(b) == 0 or len(set(b)) <= 2

    # -- an entry signature for a point whose row signature no longer holds --

    def entry_signature(self, new_fn, off, old_words=None):
        """What to write so that build finds this point once: first the row's own signature, read the way a patch
        build reads it, and if that is not enough, the shortest run of that build's words at the point. The words
        stay masked where a branch or page immediate would move, so the entry says as little of the game as the
        row already did."""
        pc = new_fn + off
        if old_words and len(old_words) <= 10:
            masked = mask_relocatable(old_words)
            if self.holds_at(new_fn, off, masked):
                hits = self.new_image.find_sequence(masked, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
                if hits == [pc]:
                    return sig_text(masked)
            # A row whose words carry no masks says the branch targets as plainly as it says anything else, and some
            # rows have to: where the masked run cannot tell this place from the look-alikes around it, that build's
            # own words at the point, unmasked, can. It is the same kind of content the row already holds, no more of
            # the game in it than the row had, and it finds the place once.
            if all(m == 0xFFFFFFFF for _v, m in old_words):
                here = [(w, 0xFFFFFFFF) for w in self.new_image.words_at(pc, len(old_words))]
                if len(here) == len(old_words) and self.new_image.find_sequence(
                        here, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end) == [pc]:
                    return sig_text(here)
        for n in (1, 2, 3, 4, 6, 8):
            words, ok = [], True
            for i in range(n):
                w = self.new_image.word(pc + i * WORD)
                if w is None:
                    ok = False
                    break
                m = reloc_mask(w)
                words.append((w & m, m))
            if not ok:
                break
            hits = self.new_image.find_sequence(words, limit=2, lo=self.new_image.text["addr"], hi=self.new_image.text_end)
            if hits == [pc]:
                return sig_text(words)
        return None

    # -- the writing --

    def write(self):
        """Append each row's entry for the new build beside the old one, carrying only what differs there.

        The table's reader takes a row as the build has it, the entry's keys over the row's own
        (docs/dev/reference/hooks.md), so an entry names the function and then only what changed: an `offset`, other
        arguments, and, where the build's code at the signature's place is no longer what the row says, that build's
        own words there. The same for the guards a callback leans on elsewhere in the function: each is checked where
        the function is found, so a build whose code there differs carries its own."""
        by_file = defaultdict(list)
        for r in self.rows:
            old_addr, off, _ = point_of(r, self.old_build)
            if old_addr is None or self.new_build in r["builds"]:
                continue
            new = self.data_map.get(old_addr) if self.is_data(r) else self.fn_map.get(old_addr)
            if new is None:
                continue
            by_file[r["file"]].append((r, old_addr, off, new))
        written = 0
        for path, items in by_file.items():
            with open(path) as handle:
                lines = handle.read().splitlines(keepends=True)
            out, i = [], 0
            # (a site and a location can share a name, so a row is its kind and its name together)
            want = {(r["kind"], r["name"]): (r, old_addr, off, new) for r, old_addr, off, new in items}
            current = None
            for line in lines:
                m = ROW_HEAD.match(line)
                if m:
                    current = (m.group(1), self._name_after(lines, i))
                h = BUILD_HEAD.match(line.rstrip("\n"))
                if h and h.group(1) == self.old_build and current in want:
                    # An entry written as its own table: the new build's goes as a line of its own just before it,
                    # which the reader takes the same way.
                    r, old_addr, off, new = want.pop(current)
                    keys, notes = self.entry_for(r, old_addr, new, entry_text(r["builds"][self.old_build]))
                    if keys is None:
                        self.taken_back.append((r["kind"], r["name"]))
                        self.note(old_addr, notes[0])
                        continue
                    if keys and not self.keys_sane(new, keys):
                        self.near_miss.setdefault(old_addr, "what this tool would write puts one of its offsets outside"
                                                        " the function the entry names")
                    else:
                        out.append(f"builds.{self.new_build} = {{ {', '.join(keys)} }}\n")
                        self.wrote[(r["kind"], r["name"])] = notes
                        written += 1
                out.append(line)
                b = BUILD_LINE.match(line.rstrip("\n"))
                if b and b.group(1) == self.old_build and current in want:
                    r, old_addr, off, new = want.pop(current)
                    keys, notes = self.entry_for(r, old_addr, new, b.group(2))
                    if keys is None:
                        self.taken_back.append((r["kind"], r["name"]))
                        self.note(old_addr, notes[0])
                        continue
                    if keys and not self.keys_sane(new, keys):
                        self.near_miss.setdefault(old_addr, "what this tool would write puts one of its offsets outside"
                                                        " the function the entry names")
                        continue
                    out.append(f"builds.{self.new_build} = {{ {', '.join(keys)} }}\n")
                    self.wrote[(r["kind"], r["name"])] = notes
                    written += 1
                i += 1
            text = "".join(out)
            self._write(path, text)
        return written

    def entry_for(self, r, old_addr, new, inner):
        """The new build's entry: the old entry's own keys, its places moved and its checks re-read there."""
        eold = r["builds"].get(self.old_build, {})
        keys, notes = [], []
        for k, v in entry_items(inner):
            if k == "fn":
                keys.append(f'fn = "f_{new:08x}"')
            elif k == "data":
                keys.append(f"data = 0x{new:08x}")
            elif k in ("to", "from"):
                keys.append(f"{k} = 0x{self.shift(old_addr, int(v, 16)):x}")
            elif k == "offset":
                d = self.off_shift.get(old_addr, 0)
                if d and not 0 <= int(v, 0) + d < self.new.functions().get(new, 0) * WORD:
                    self.note(old_addr, f"the shift it measured there ({d:+#x}) would put its point outside that function")
                    d = 0
                keys.append(f"offset = {int(v, 0) + d:#x}" if d else f"offset = {v}")
            elif k == "point":
                fixed = self.point_restated(v, new, old_addr)
                if fixed is None:
                    notes.append("its point is the call to a function that build does not have: the row waits for a"
                                 " person")
                    return None, notes
                keys.append(f"point = {fixed}")
                if fixed != v:
                    notes.append("its point names that build's name of the callee the hook sits after")
            elif k in ("signature", "signature_offset", "guards"):
                pass  # (rewritten below, from what that build's code actually reads)
            elif k == "fingerprint":
                fixed = self.fingerprint_restated(old_addr, new, v)
                if fixed:
                    keys.append(f"fingerprint = {fixed}")
                    if fixed != v:
                        notes.append("its fingerprint's words restated from that build's code at the same part")
                else:
                    # The row is found by this fingerprint and by nothing else, so an entry without one would leave
                    # the core with no way to find the function (table.rs: "signature, within or fingerprint").
                    notes.append("its fingerprint words no longer describe that build and no words there name it"
                                 " once: the row waits for a person")
                    return None, notes
            else:
                keys.append(f"{k} = {v}")
        if not self.is_data(r) and r.get("fingerprint") and not any(k == "fingerprint" for k, _ in entry_items(inner)):
            carried, why = self.fingerprint_carried(r, new, old_addr)
            if carried:
                keys.append(f"fingerprint = {carried}")
                if why:
                    notes.append(why)
            elif why:
                notes.append(why + ": the row waits for a person")
                return None, notes
        if not self.is_data(r):
            d = self.off_shift.get(old_addr, 0)
            sig_off = eold.get("signature_offset", r.get("signature_offset") or 0
                               ) + (d if "masked" in self.why_addr.get(old_addr, "") else 0)
            words = parse_signature(eold.get("signature") or r.get("signature") or "")
            pinned = bool(words) and self.holds_at(new, sig_off, words)
            if words and not pinned:
                sig = self.entry_signature(new, sig_off, words)
                if sig:
                    keys.append(f'signature = "{sig}"')
                    if sig_off:
                        keys.append(f"signature_offset = {sig_off:#x}")
                    pinned = True
                    notes.append(f"its signature there: {sig.split()[0]}.. at +{sig_off:#x}")
                else:
                    notes.append("its signature does not hold there and no short run of words there names it once")
            guards = eold.get("guards") or r.get("guards") or []
            kept, lost, restated = [], [], False
            for g in guards:
                gw = parse_signature(g.get("signature", ""))
                at = new + g.get("offset", 0)
                if self.holds_at(new, g.get("offset", 0), gw):
                    kept.append('{ offset = %s, signature = "%s" }' % (f"{g.get('offset', 0):#x}", sig_text(gw)))
                    continue
                moved = self.mask_words(self.new_image.words_at(at, len(gw)), gw)
                if moved and all("/" in w for w in moved.split()):
                    # Every word of the restated guard has an immediate that names a place, so nothing is left that
                    # the reader could start a search from (signature.rs: one whole word is what the search starts
                    # from). What sat there changed kind. A place the words still pin keeps its other guards and
                    # says which one went; a place nothing pins waits for a person.
                    lost.append(f"+{g.get('offset', 0):#x}")
                    continue
                if moved:
                    kept.append('{ offset = %s, signature = "%s" }' % (f"{g.get('offset', 0):#x}", moved))
                    restated = True
                    notes.append(f"guard at +{g.get('offset', 0):#x} reads differently there")
            if lost:
                if not pinned or not kept:
                    notes.append(f"its guard{'s' if len(lost) > 1 else ''} at {', '.join(lost)} read as other kinds of"
                                 " instruction there and cannot be restated: the row waits for a person")
                    return None, notes
                self.checks_dropped.append((r["kind"], r["name"], f"guard at {', '.join(lost)}"))
                notes.append(f"the entry carries {len(kept)} of the row's {len(guards)} guards: the one at"
                             f" {', '.join(lost)} checks nothing there, and a person should choose that point again")
            if kept and (lost or restated):
                keys.append("guards = [" + ", ".join(kept) + "]")
        return keys, notes

    FN_NAME = re.compile(r"f_([0-9a-f]{6,})")

    def call_replay(self, old_fn, old_target):
        """What a call reaches in the other build: the call at the same instruction of the function that call's
        owner was placed at. A table can name a function that has no row of its own - a fingerprint asks who calls
        one (`f_80addea0`), a point sits after a call to another (`f_80733620`) - and such a name only means
        anything in the build that wrote it. The function doing the calling has a row and is placed, so its call
        sites say which function the callee became: the same instruction index, a function that build lifts, of a
        like size, and the same answer from every site that reached it."""
        moved = self.fn_map.get(old_fn)
        if moved is None:
            return None
        sites = [pc for t, pc in self.old.calls_out(old_fn) if t == old_target]
        if not sites:
            return None
        hits = {self.new.at("calls", moved, moved + (pc - old_fn)) for pc in sites}
        hits.discard(None)
        if len(hits) != 1:
            return None
        there = hits.pop()
        insns_old = self.old.functions().get(old_target) or 0
        insns_new = self.new.functions().get(there) or 0
        if not insns_new or not insns_old or not 0.6 * insns_old <= insns_new <= 1.6 * insns_old:
            return None
        return there

    def unrowed_name(self, name):
        """A name of the lift's own (`f_80addea0`) that this build does not have: the table carried it for a
        function with no row of its own, so nothing places it and its name means nothing in another build."""
        if not isinstance(name, str):
            return None
        m = self.FN_NAME.fullmatch(name)
        if not m or self.new.functions().get(int(m.group(1), 16)):
            return None
        return name

    def point_restated(self, inner, new_fn, old_fn):
        """A point named by the call the hook sits after. The callee's name belongs to the build the row was written
        against, so the entry has to name this build's function: the reader looks for that call inside the function
        the entry names (table.rs: a point may be the call to a function, with a shift from it)."""
        m = self.FN_NAME.search(inner)
        if not m:
            return inner
        addr = int(m.group(1), 16)
        if self.new.functions().get(addr):
            return inner  # already a name this build lifts
        moved = self.point_callee(addr, new_fn, old_fn)
        if moved is None:
            return None
        return inner[:m.start(1)] + f"{moved:x}" + inner[m.end(1):]

    def callee_counterpart(self, old_callee, new_caller):
        """What an unnamed callee became in the other build. The table can lean on a function that has no row of
        its own, and nothing places such a function directly. Three things have to agree: its own opening words,
        read as instructions rather than as places, are that build's code at exactly one function of a like size;
        no other function there comes close to matching them; and the caller that does have a row, and is placed,
        calls the answer."""
        insns = self.old.functions().get(old_callee)
        if not insns:
            return None
        scored = sorted(((self.same_words(old_callee, entry, 12), entry)
                         for entry, there in self.new.functions().items()
                         if 0.75 * insns <= there <= 1.35 * insns), reverse=True)
        if not scored:
            return None
        best, where = scored[0]
        if best < 0.95 or (len(scored) > 1 and best - scored[1][0] < 0.10):
            return None
        if not any(t == where for t, _ in self.new.calls_out(new_caller)):
            return None
        return where

    def point_callee(self, addr, new_fn, old_fn):
        """The new build's function a point's call went to: placed as a row if it has one, and otherwise reached
        from the function the point sits in, which is placed."""
        moved = self.fn_map.get(addr)
        if moved is not None and any(t == moved for t, _ in self.new.calls_out(new_fn)):
            return moved
        return self.call_replay(old_fn, addr) or self.callee_counterpart(addr, new_fn)

    def fingerprint_carried(self, r, new_fn, old_addr):
        """A row's fingerprint as this build has to state it. Its `calls` may name functions by the per-build names
        the lift gives them (`f_80addea0`), which do not exist in another build: the fingerprint then finds nothing
        in the module and the site does not resolve, entry or no entry. Every such name is carried across through the
        same placing the row itself rests on, and only if that build's function really calls the same callee."""
        fp = r.get("fingerprint")
        if not isinstance(fp, dict):
            return None, None
        parts, notes = [], []
        calls = []
        for name in fp.get("calls", []):
            m = self.FN_NAME.fullmatch(name)
            if not m or self.new.functions().get(int(m.group(1), 16)):
                calls.append(f'"{name}"')
                continue
            moved = self.fn_map.get(int(m.group(1), 16))
            if moved is None:
                moved = self.call_replay(old_addr, int(m.group(1), 16)) or self.callee_counterpart(
                    int(m.group(1), 16), new_fn)
            if moved is None:
                return None, f"its fingerprint asks who calls {name}, and nothing placed that function there"
            if not any(t == moved for t, _ in self.new.calls_out(new_fn)):
                return None, (f"its fingerprint asks who calls {name}, which is f_{moved:x} there, but the function"
                              f" the entry names does not call it")
            calls.append(f'"f_{moved:x}"')
            notes.append(f"its fingerprint's callee, named as that build's f_{moved:x}")
        if calls:
            parts.append("calls = [" + ", ".join(calls) + "]")
        if "strings" in fp:
            parts.append("strings = [" + ", ".join(f'"{x}"' for x in fp["strings"]) + "]")
        if "words" in fp and not self.fingerprint_at(new_fn, f'words = "{fp["words"]}"'):
            return None, "its fingerprint's words no longer read in the function the entry names"
        for other in ("words", "blocks"):
            if other in fp:
                parts.append(f"{other} = {as_toml(fp[other])}")
        if "size" in fp:
            lo, hi = fp["size"]
            insns = self.new.functions().get(new_fn, 0)
            if lo <= insns <= hi:
                parts.append(f"size = [{lo}, {hi}]")
            else:
                pad = max(hi - lo, 8) // 2
                parts.append(f"size = [{max(1, insns - pad)}, {insns + pad}]")
                notes.append(f"its size band from that build's function of {insns} instructions")
        return "{ " + ", ".join(parts) + " }", ("; ".join(notes) or None)

    def fingerprint_restated(self, old_addr, new_fn, inner):
        """A fingerprint's words as that build has them. A fingerprint is the row's way of telling this function from
        the look-alikes beside it, so an entry that carries one has to carry a working one: the same part of the
        function, that build's words there, still rare enough to name it once (table.rs: a fingerprint's most
        specific part may be found in only a few places). Its `calls` name sites, which each build resolves for
        itself, so they carry across unchanged."""
        m = re.search(r"words\s*=\s*\"([^\"]+)\"", inner)
        if not m:
            return None
        words = parse_signature(m.group(1))
        if not words:
            return None
        old_insns = self.old.functions().get(old_addr, 0) or 1
        span = len(words) * WORD
        # The look-alikes this row was written against are part of the row: a fingerprint's words often read at the
        # twin's place as well, and its `calls` are what tell the two apart. So the words do not have to be one place
        # in that build's whole code, only no more places than this build's row already lives with.
        here = len(self.old_image.find_sequence(words, limit=257, lo=self.old_image.text["addr"],
                                                hi=self.old_image.text_end))
        for off in range(0, old_insns * WORD - span + 1, WORD):
            if not all((self.old_image.word(old_addr + off + i * WORD) or 0) & mm == w & mm
                       for i, (w, mm) in enumerate(words)):
                continue
            if self.holds_at(new_fn, off, words):
                there = len(self.new_image.find_sequence(words, limit=here + 1, lo=self.new_image.text["addr"],
                                                         hi=self.new_image.text_end))
                if here and there <= here:
                    return inner  # that part of that function, with no more look-alikes than the row has today
            sig = self.entry_signature(new_fn, off, words)
            if sig:
                return inner[:m.start(1)] + sig + inner[m.end(1):]
        return None

    def fingerprint_at(self, fn, inner):
        """Whether a fingerprint's words, as written, are still in that function in the other build."""
        m = re.search(r"words\s*=\s*\"([^\"]+)\"", inner)
        if not m:
            return False
        words = parse_signature(m.group(1))
        if not words:
            return False
        for off in range(0, (self.new.functions().get(fn, 0) or 1) * WORD - len(words) * WORD + 1, WORD):
            if self.holds_at(fn, off, words):
                return True
        return False

    def holds_at(self, fn, off, words):
        """Whether these masked words read the same at that place in the other build."""
        for i, (w, m) in enumerate(words):
            got = self.new_image.word(fn + off + i * WORD)
            if got is None or got & m != w & m:
                return False
        return True

    def _window_once(self, start, n, old_lo=None, old_hi=None, new_lo=None, new_hi=None):
        """A window of `n` words at `start`, masked where an immediate names a place, that occurs once in this
        build's code and exactly once in the other's. Its address there then says where that code went. The bounds
        let the same question be asked inside one function, which is what a point whose block repeats elsewhere
        needs; a window that is not unique inside the function says nothing anywhere."""
        raw = self.old_image.words_at(start, n)
        if len(raw) < n:
            return None
        words = mask_relocatable([(w, 0xFFFFFFFF) for w in raw])
        if self.old_image.find_sequence(words, limit=2, lo=old_lo, hi=old_hi) != [start]:
            return None
        hits = self.new_image.find_sequence(words, limit=2, lo=new_lo, hi=new_hi)
        return hits[0] if len(hits) == 1 else None

    def at_fits(self, row, img, pc):
        """Whether the instruction at `pc` is the kind the row's form hooks: the same check the builder makes when it
        places a hook (place.rs `needs`). A point of another kind resolves nowhere in the lift and stops the build, so
        no route here may write one, and an entry already holding one needs its point moved."""
        want = FORM_KINDS.get(row.get("at") or "")
        if not want:
            return True, ""
        got = insn_kind(img.word(pc))
        if got in want[0]:
            return True, ""
        return False, (f'what sits where its entry puts the point is a {got}, and at = "{row["at"]}" goes at '
                       f"{want[1]}")

    def point_from_signature(self, row, new_fn):
        """Where an entry's point has to sit, measured from the row's own signature. The signature is the check the
        core reads there, and the old build says how far the point sat from where that signature matches; when the
        signature matches once inside the function this build names, the same distance says where the point went. This
        is what settles a point that sits on the wrong kind of instruction, where the entry as it stands resolves
        nowhere in the lift."""
        e_old = row["builds"].get(self.old_build, {})
        e_new = row["builds"].get(self.new_build, {})
        old_off = e_old.get("offset", 0)
        if not old_off:
            return None, "its point is that function's first instruction"
        sig = parse_signature(e_new.get("signature") or e_old.get("signature") or row.get("signature") or "")
        if not sig:
            return None, "the row carries no signature to measure from"
        sig_off = e_new.get("signature_offset", e_old.get("signature_offset", row.get("signature_offset", 0)))
        room = self.new.functions().get(new_fn, 0)
        if not room:
            return None, "that build does not lift a function there"
        hits = self.new_image.find_sequence(sig, limit=2, lo=new_fn, hi=new_fn + room * WORD)
        if len(hits) != 1:
            return None, "its signature matches twice or more in that function, so it says nothing about a point"
        want = hits[0] + (old_off - sig_off) - new_fn
        if not 0 <= want < room * WORD:
            return None, "the point that distance past its signature falls outside that function"
        return want, (f"its signature matches once at +{hits[0] - new_fn:#x} there, and its point sat "
                      f"{old_off - sig_off:+#x} past it")

    def point_move(self, old_fn, old_off, new_fn, off_there, row=None):
        """Where a point's own code sits in the function the entry names there. First the strong test (a window of
        masked words that occurs once in the whole module); where no masked sequence can match, because the update
        also changed offsets inside instructions, the aligned test. A point that neither settles keeps the entry it
        has and waits for a person."""
        shift, words = self.point_shift(old_fn, old_off, new_fn)
        if shift and (row is None or self.at_fits(row, self.new_image, new_fn + old_off + shift)[0]):
            return shift, f"{words} of its words name it once"
        if not old_off:
            return 0, ""       # (the point is the function's first instruction: there is no offset to move)
        here = self.same_words(old_fn + old_off, new_fn + off_there, 20)
        fits = row is None or self.at_fits(row, self.new_image, new_fn + off_there)[0]
        if here >= 0.6 and fits:
            return 0, ""       # (the point already reads the same there, and is the kind the form hooks)
        pc, why = self.point_align(old_fn, old_off, new_fn, new_fn + off_there, here, row=row)
        if pc is None:
            return 0, why
        return pc - (new_fn + off_there), why

    def point_shift(self, old_fn, old_off, new_fn):
        """How far the code at a point sits from where the entry puts it. A patch that inserted instructions
        earlier in a long function leaves the point's own code alone but moves it, and an entry that copies the
        old offset would hook the wrong instruction there: measure it from the point's own words. The whole module
        first, where a window that is unique anywhere is the strongest answer; then inside the pair of functions
        the entry already names, where a repeated block elsewhere in the module cannot mislead it."""
        if not old_fn or not new_fn:
            return 0, 0
        pc = old_fn + old_off
        old_end = old_fn + self.old.functions().get(old_fn, 0) * WORD
        new_end = new_fn + self.new.functions().get(new_fn, 0) * WORD
        for lohi in ((None, None, None, None), (old_fn, old_end, new_fn, new_end)):
            olo, ohi, nlo, nhi = lohi
            for n in (12, 10, 8, 6, 4):
                for back in (0, n, 2 * n, 3 * n):
                    if pc - back < old_fn:
                        continue
                    got = self._window_once(pc - back, n, olo, ohi, nlo, nhi)
                    if got is None:
                        continue
                    d = (got + back) - (new_fn + old_off)
                    room = new_end - new_fn
                    if abs(d) > 0x2000 or not 0 <= old_off + d < room:
                        continue
                    return d, n
        return 0, 0

    def point_holds(self, old_fn, old_off, new_fn, new_off):
        """Whether the instruction a build has where a point sits is still the instruction the other build has there.

        A signature or a guard is read off whatever sits at the place it names, so restating one at a candidate and
        then treating it as proof is circular: the candidate holds there by construction. The point's own instruction
        is the one thing a port may not change quietly: the row's form hooks a call, a branch or a plain instruction,
        and the callbacks read the registers around it. So a restatement is only trusted where that instruction still
        reads as itself: the same word, the same once the fields a recompile moves are cleared, or the same call or
        branch once its distance is masked. Anywhere else the row waits for a person, who says what the point became.
        """
        if not old_fn or not new_fn:
            return True, ""
        a = self.old_image.words_at(old_fn + old_off, 1)
        b = self.new_image.words_at(new_fn + new_off, 1)
        if not a or not b:
            return True, ""      # (a place outside a lifted image is not this question; other routes answer it)
        if a[0] == b[0] or self.shape(a[0]) == self.shape(b[0]):
            return True, ""
        if insn_kind(a[0]) == insn_kind(b[0]) and (a[0] & reloc_mask(a[0])) == (b[0] & reloc_mask(b[0])):
            return True, ""
        return False, (f"its point reads {b[0]:#010x} where the other build reads {a[0]:#010x}: an "
                       f"{insn_kind(b[0])} against an {insn_kind(a[0])}")

    def point_align(self, old_fn, old_off, new_fn, current, here, row=None):
        """Whether to move an entry's point along inside the other build's function, and to where.

        A patch that inserted instructions in the middle of a long function moved the point's code along inside it,
        so an entry that copied the last build's offset now names another instruction. Slide the point's
        neighbourhood along that function and take the place where the words agree most, where they agree clearly:
        an agreement that several places reach says nothing, and a place far away is other code rather than this one
        having moved. Where the words already read somewhat alike at the place the entry gives, the code changed
        there rather than shifted, and only a person can say what the new point is."""
        span = 10
        n = 2 * span + 1
        want = self.old_image.words_at(old_fn + old_off - span * WORD, n)
        if len(want) < n or old_off < span * WORD:
            # a window that would start before the function's first instruction reads another function's code
            return None, "too near the start of its function to take a window of its point"
        if here >= 0.6:
            return None, f"its point reads {here:.2f} alike where the entry puts it: the code there changed, it did not move"
        insns = self.new.functions().get(new_fn, 0)
        if insns < n:
            return None, "no room in that function for a window of its point"
        want_sh = [self.shape(w) for w in want]
        got = self.new_image.words_at(new_fn, insns)
        got_sh = [self.shape(w) for w in got]
        scores = [sum(1 for k in range(n) if want[k] == got[i + k] or want_sh[k] == got_sh[i + k]) / n
                  for i in range(insns - n + 1)]
        if row is not None:
            # a place that reads alike is still not an answer if the instruction there is not the kind the row's form
            # hooks: the builder would refuse it, and the build would stop
            fitting = {i for i in range(len(scores))
                       if self.at_fits(row, self.new_image, new_fn + (i + span) * WORD)[0]}
            if not fitting:
                return None, ("no place in that function that reads like its point sits on the kind of instruction "
                              f'its form hooks (at = "{row["at"]}")')
            scores = [s if i in fitting else 0.0 for i, s in enumerate(scores)]
        best = max(range(len(scores)), key=lambda i: scores[i])
        top = scores[best]
        runner_up = max([s for i, s in enumerate(scores) if abs(i - best) > span] or [0.0])
        if top < 0.75:
            return None, f"no place in that function reads like its point (best {top:.2f} of {n} words)"
        if top - runner_up < 0.15:
            return None, f"its point's words read {top:.2f} at more than one place in that function"
        pc = new_fn + (best + span) * WORD
        if abs(pc - current) > 0x800:
            return None, f"its point's words read alike only {(pc - current) // WORD:+d} instructions from where the entry puts it"
        return pc, f"{top:.2f} of its point's words read alike at the place it now sits"

    def repair_points(self):
        """Move the points an entry puts on code that does not read alike. A patch that inserted instructions in
        the middle of a long function moved the point inside it, and an entry that copied the old offset now
        hooks something else: slide the point along that build's function, and write the place its own words say,
        where the words say it clearly. Where they do not, the row stays for a person and is named."""
        need = {}
        for r in self.rows:
            e = r["builds"].get(self.new_build)
            if not e or "data" in e:
                continue
            old_addr, old_off, _ = point_of(r, self.old_build)
            new_fn, new_off, _ = point_of(r, self.new_build)
            old_off, new_off = old_off or 0, new_off or 0
            if not old_addr or not new_fn:
                continue
            if old_off == 0 or r.get("at") == "entry" or "point" in r["builds"].get(self.old_build, {}):
                # the point is the function's first instruction or an anchor the builder reads itself: there is no
                # offset to move, and a row whose entry reads differently is a question about the function, not its offset
                continue
            window = 20
            here = self.same_words(old_addr + old_off, new_fn + new_off, window)
            # and the same window taken a few words before each point, so that both sides are measured over the same
            # distance from their point: clamping each side on its own compares two places that are not the same
            # distance apart, which reads high and hides a point that sits where it should not
            back = min(window, old_off // WORD, new_off // WORD)
            if back:
                here = max(here, self.same_words(old_addr + old_off - back * WORD,
                                                 new_fn + new_off - back * WORD, back + window))
            fits, kind_why = self.at_fits(r, self.new_image, new_fn + new_off)
            if here >= 0.9 and fits:
                continue
            if not fits:
                # the point sits on an instruction this form cannot hook, so the build stops on the entry as it
                # stands: the row's own signature says where that code is now, and a person can check the distance
                want, why2 = self.point_from_signature(r, new_fn)
                if want is not None and self.at_fits(r, self.new_image, new_fn + want)[0]:
                    need[(r["kind"], r["name"])] = (r, want, here, kind_why + "; " + why2)
                    continue
            pc, why = self.point_align(old_addr, old_off, new_fn, new_fn + new_off, here, row=r)
            if pc is None:
                self.near_miss[old_addr] = (f"where the entry puts its point, {here:.2f} of its words read alike"
                                            + ("" if fits else f"; {kind_why}") + f"; {why}")
                continue
            if abs(pc - (new_fn + new_off)) < WORD:
                continue
            need[(r["kind"], r["name"])] = (r, pc - new_fn, here, why)
        moved = 0
        for path in sorted({n[0]["file"] for n in need.values()}):
            with open(path) as handle:
                lines = handle.read().splitlines(keepends=True)
            out, i, current = [], 0, None
            for line in lines:
                m = ROW_HEAD.match(line)
                if m:
                    current = (m.group(1), self._name_after(lines, i))
                b = BUILD_LINE.match(line.rstrip("\n"))
                if b and b.group(1) == self.new_build and current in need:
                    r, off, here, why = need.pop(current)   # (repair_points)
                    keys, kept = [], 0
                    for k, v in entry_items(b.group(2)):
                        if k == "offset":
                            keys.append(f"offset = {off:#x}")
                            kept += 1
                        else:
                            keys.append(f"{k} = {v}")
                    if not kept:
                        keys.append(f"offset = {off:#x}")
                    out.append(f"builds.{self.new_build} = {{ {', '.join(keys)} }}\n")
                    self.wrote[(r["kind"], r["name"])] = [f"its point moved along inside that function: {here:.2f} of its"
                                                          f" words read alike where the entry had it; {why}"]
                    moved += 1
                else:
                    out.append(line)
                i += 1
            text = "".join(out)
            self._write(path, text)
        return moved

    def keys_sane(self, fn, keys):
        """Every offset an entry carries, its own or a guard's, has to sit inside the function the entry names. A
        measured place outside it means the measurement is wrong, and a wrong number in a table is worse than a
        row left as it was."""
        found = [int(m.group(1), 16) for m in re.finditer(r"\boffset = (-?0x[0-9a-f]+)", ", ".join(keys))]
        if not found:
            return True  # (a data entry names no place inside a function)
        room = self.new.functions().get(fn, 0) * WORD
        return all(0 <= v < room for v in found)

    @staticmethod
    def _write(path, text):
        """Put a table back the way it was found, in one move: only text the reader can read, and never a half
        written file for the next run to trip over."""
        try:
            tomllib.loads(text)
        except tomllib.TOMLDecodeError as bad:
            where = str(bad).rpartition("at line ")[2].split(",")[0]
            shown = "?"
            if where.isdigit():
                shown = text.splitlines()[int(where) - 1]
            sys.exit(f"{path}: this tool wrote a table the reader cannot read: {bad}\n  {shown}")
        tmp = path + ".port"
        with open(tmp, "w") as handle:
            handle.write(text)
        os.replace(tmp, path)

    def repair(self):
        """Restate, inside the entry, the checks that build's own code fails.

        An entry names a place; the row's signature and guards are then read there, and a build whose code at those
        places differs stops the build the same way a signature that is not found does. So for a row that already
        names this build, each check that fails there is replaced by what that build reads there, with the old
        signature's masks kept so only the bits the row cares about are carried."""
        need = {}
        for r in self.rows:
            e = r["builds"].get(self.new_build)
            if not e or "data" in e:
                continue
            fn = int(e["fn"].split("_")[1], 16)
            sig = parse_signature(e.get("signature") or r.get("signature") or "")
            off = e.get("signature_offset", r.get("signature_offset") or 0)
            bad_sig = bool(sig) and not self.holds_at(fn, off, sig)
            need_words = sig
            guards = e.get("guards") or r.get("guards") or []
            bad_guards = [g for g in guards if not self.holds_at(fn, g.get("offset", 0), parse_signature(g.get("signature", "")))]
            old_fn, old_off, _ = point_of(r, self.old_build)
            shift, words = self.point_shift(old_fn, old_off, fn)
            # The measured place is what the point's own words say, so it wins over whatever number the entry happens
            # to carry: a measurement that says "the old offset, here" is an answer, not a reason to leave the line
            # alone, and an entry whose offset was set by another route can sit on the wrong instruction entirely.
            off_there = e.get("offset", 0)
            room = self.new.functions().get(fn, 0) * WORD
            want_off, measured, off_note = (old_off or 0) + shift, bool(words) and bool(old_off), ""
            if "point" in e:
                measured = False      # (the point names a call to sit after; there is no offset to measure)
            if not (0 <= want_off < room):
                measured = False
            fits, kind_why = self.at_fits(r, self.new_image, fn + off_there)
            if not fits:
                # the entry puts its point on an instruction this form cannot hook: the build would stop on it. The
                # row's own signature, matched once in that function, says where the code around the point went.
                sig_off, sig_why = self.point_from_signature(r, fn)
                if sig_off is not None and self.at_fits(r, self.new_image, fn + sig_off)[0]:
                    want_off, measured, off_note = sig_off, True, f"{kind_why}; {sig_why}"
            bad_off = measured and want_off != off_there
            if not fits and not bad_off and "point" not in e:
                self.point_faults.append((r["kind"], r["name"], kind_why))
            # A restated check is read off the code sitting at the place it names, so it is only worth writing where
            # the point's own instruction is still the instruction the other build has there. Where that changed, the
            # row keeps the checks it had and is named below: the build will then say the check does not hold there,
            # which is the truth, rather than pass on a place the tool made up from the candidate's own bytes.
            holds, hold_why = self.point_holds(old_fn, old_off, fn, want_off if measured else off_there)
            if not holds and (bad_sig or bad_guards):
                bad_sig, bad_guards = False, []
                self.point_hold_faults.append((r["kind"], r["name"], hold_why))
            # A point can be named by the call it sits after, and a fingerprint by who calls a function. Both name
            # that function by the lift's per-build name, which another build does not have: the row then resolves
            # nowhere, entry or no entry, until the entry carries this build's name for the same function.
            bad_point = self.unrowed_name((e.get("point") or {}).get("call") if isinstance(e.get("point"), dict) else None)
            bad_fp = [n for n in (r.get("fingerprint") or {}).get("calls", []) if self.unrowed_name(n)]
            if bad_sig or bad_guards or shift or bad_off or bad_point or bad_fp:
                need[(r["kind"], r["name"])] = (r, fn, off, bad_sig, bad_guards, need_words, shift, words, old_off,
                                                bad_point, bad_fp, old_fn, bad_off, want_off, off_there, off_note)
        done = 0
        for path in sorted({n[0]["file"] for n in need.values()}):
            with open(path) as handle:
                lines = handle.read().splitlines(keepends=True)
            out, i, current = [], 0, None
            for line in lines:
                m = ROW_HEAD.match(line)
                if m:
                    current = (m.group(1), self._name_after(lines, i))
                b = BUILD_LINE.match(line.rstrip("\n"))
                if b and b.group(1) == self.new_build and current in need:
                    (r, fn, off, bad_sig, bad_guards, need_words, shift, words, old_off, bad_point, bad_fp,
                     old_fn, bad_off, want_off, off_there, off_note) = need.pop(current)
                    keys, notes = [], []
                    for k, v in entry_items(b.group(2)):
                        if k == "offset" and (shift or bad_off):
                            # the shift was measured from what the old build's row says, so it belongs on that
                            # number, not on an offset another route may already have moved
                            want = want_off
                            if not 0 <= want < self.new.functions().get(fn, 0) * WORD:
                                notes.append(f"the point it measured ({shift:+#x}) would sit outside that function: left as it was")
                            else:
                                keys.append(f"offset = {want:#x}")
                                notes.append(off_note or (f"its point sits at +{want:#x} there, where {words} of its"
                                                          " words name it once"
                                                          + (f", not +{off_there:#x} where the entry put it"
                                                             if off_there != want else "")))
                        elif bad_sig and k in ("signature", "signature_offset"):
                            continue   # (restated below, from what that build reads there)
                        elif bad_guards and k == "guards":
                            continue
                        elif k == "point" and bad_point:
                            fixed = self.point_restated(v, fn, old_fn)
                            if fixed is None:
                                keys.append(f"{k} = {v}")
                                notes.append(f"its point is the call to {bad_point}, which that build does not have"
                                             " under any name this tool can reach: the row waits for a person")
                            else:
                                keys.append(f"point = {fixed}")
                                notes.append("its point names that build's name of the callee the hook sits after")
                        else:
                            keys.append(f"{k} = {v}")
                    if bad_sig:
                        sig = self.entry_signature(fn, off, need_words)
                        if sig:
                            keys.append(f'signature = "{sig}"')
                            if off:
                                keys.append(f"signature_offset = {off:#x}")
                            notes.append(f"that build's own words at +{off:#x}")
                        else:
                            # An entry left in place is read against the row's own signature, which fails there, so
                            # the build stops on a line this tool wrote. Take the placement back instead: the row
                            # waits for a check that does not rely on branch addresses.
                            old_fn, _, _ = point_of(r, self.old_build)
                            self.near_miss.setdefault(
                                old_fn, "no words there name its place on their own: the entry was taken back, and the"
                                        " row needs a check that does not rely on branch addresses")
                            self.fn_map.pop(old_fn, None)
                            self.taken_back.append((r["kind"], r["name"]))
                            i += 1
                            continue
                    moved, lost = [], []
                    for g in bad_guards:
                        gw = parse_signature(g.get("signature", ""))
                        text = self.mask_words(self.new_image.words_at(fn + g.get("offset", 0), len(gw)), gw)
                        if text and all("/" in w for w in text.split()):
                            # Nothing whole is left in the restated check, and the reader searches from a whole word
                            # (signature.rs), so that guard says nothing here: it comes out and a person re-picks it.
                            lost.append(f"+{g.get('offset', 0):#x}")
                            continue
                        if text:
                            moved.append('{ offset = %s, signature = "%s" }' % (f"{g.get('offset', 0):#x}", text))
                            notes.append(f"guard at +{g.get('offset', 0):#x} restated from that build")
                    if lost:
                        pinned = any(k == "signature" for k in keys) or not bad_sig
                        if not pinned or not moved:
                            old_fn, _, _ = point_of(r, self.old_build)
                            self.near_miss.setdefault(
                                old_fn, f"its guard at {', '.join(lost)} reads as another kind of instruction there and"
                                        " cannot be restated with a whole word in it: the row is left as it is")
                            out.append(line)
                            i += 1
                            continue
                        self.checks_dropped.append((r["kind"], r["name"], f"guard at {', '.join(lost)}"))
                        notes.append(f"the entry carries {len(moved)} of its guards; the one at {', '.join(lost)}"
                                     " checks nothing there")
                    if moved or lost:
                        # The entry's guard list replaces the row's, so it has to carry all of them: the ones that
                        # still read as written, the ones restated, and none of the ones this build's code emptied.
                        by_off = {}
                        for g in (r["builds"][self.new_build].get("guards") or r.get("guards") or []):
                            by_off[g.get("offset", 0)] = '{ offset = %s, signature = "%s" }' % (
                                f"{g.get('offset', 0):#x}", sig_text(parse_signature(g.get("signature", ""))))
                        for off_g in (int(t.split("offset = ")[1].split(",")[0], 0) for t in moved):
                            by_off[off_g] = next(t for t in moved if f"offset = {off_g:#x}" in t)
                        for g in bad_guards:
                            if f"+{g.get('offset', 0):#x}" in lost:
                                by_off.pop(g.get("offset", 0), None)
                        keys.append("guards = [" + ", ".join(by_off[o] for o in sorted(by_off)) + "]")
                    if bad_fp and not any(k == "fingerprint" for k, _ in entry_items(b.group(2))):
                        carried, why = self.fingerprint_carried(r, fn, old_fn)
                        if carried:
                            keys.append(f"fingerprint = {carried}")
                            notes.append(why or "its fingerprint, with that build's names for the functions it names")
                        else:
                            notes.append((why or "its fingerprint cannot be carried")
                                         + ": the entry is left as it is, and the row waits for a person")
                    if keys and not self.keys_sane(fn, keys):
                        old_fn, _, _ = point_of(r, self.old_build)
                        self.near_miss.setdefault(old_fn, "what this tool would write puts one of its offsets outside the"
                                                         " function the entry names: the row is left as it is")
                        out.append(line)
                    else:
                        out.append(f"builds.{self.new_build} = {{ {', '.join(keys)} }}\n")
                        self.wrote[(r["kind"], r["name"])] = notes
                        done += 1
                else:
                    out.append(line)
                i += 1
            text = "".join(out)
            self._write(path, text)
        return done

    @staticmethod
    def mask_words(words, template):
        """The new words with the old signature's masks: only the bits the old row cared about are kept."""
        out = []
        for w, (value, mask) in zip(words, template):
            if w is None:
                return ""
            mask = mask & reloc_mask(w)   # (a branch or page immediate stays masked in the new build too)
            kept = w & mask
            if mask == 0xFFFFFFFF:
                out.append(f"{kept:08x}")
            else:
                out.append(f"{kept:08x}/{mask:08x}")
        return " ".join(out)

    @staticmethod
    def _name_after(lines, i):
        for line in lines[i + 1 : i + 8]:
            m = re.match(r"^name = \"([^\"]+)\"", line)
            if m:
                return m.group(1)
        return None

    def is_data(self, r):
        return "data" in r["builds"].get(self.old_build, {})

    def shift(self, old_addr, value):
        """Where a branch's other end is in the other build: its own row's place, or the same place in the moved body."""
        for table in (self.fn_map, self.data_map):
            if value in table:
                return table[value]
        new = self.fn_map.get(old_addr)
        if new and self.old_image.in_text(value):
            return new + (value - old_addr)
        return value

    def entry_pc(self, r, new_fn):
        e = r["builds"].get(self.old_build, {})
        off = e.get("signature_offset", r.get("signature_offset") or 0)
        return new_fn + off

    # -- the report --

    def check_instruction_rows(self):
        """An entry that names one instruction inside a function says nothing by itself about why that instruction. Two
        things can justify it: the instruction is another row's place in the same function, so it is a hook and the place
        it returns to; or it follows a call into a function another row names, or into one that itself calls a named
        function, so it is where the game's own code points while it is asking for something the table knows about.
        Anything else is an instruction number nobody can check, which is how the out-of-memory retry went deaf on a second
        build once."""
        named, places, calls = {}, {}, {}
        for r in self.rows:
            for build, e in r["builds"].items():
                fn = self.entry_fn(e)
                if fn is None:
                    continue
                named.setdefault(build, set()).add(fn)
                places.setdefault(build, {}).setdefault((fn, e.get("offset", 0)), set()).add(r["name"])
        out = {}
        for build, ix in ((self.old_build, self.old), (self.new_build, self.new)):
            edges = [(c, pc, t) for c, pc, t in ix._rows("calls")]
            calls[build] = {pc: t for _, pc, t in edges}
            out[build] = {}
            for c, _, t in edges:
                out[build].setdefault(c, set()).add(t)
        for r in self.rows:
            if r["kind"] != "location":
                continue        # a site's own offset is its hook place; only a location points at a bare instruction
            for build, e in sorted(r["builds"].items()):
                fn, off = self.entry_fn(e), (e or {}).get("offset", 0)
                if fn is None or not off:
                    continue
                others = places.get(build, {}).get((fn, off), set()) | places.get(build, {}).get((fn, off - 4), set())
                if others - {r["name"]}:
                    continue                                  # another row sits here, or one after it
                tgt = calls.get(build, {}).get(fn + off - 4)
                if tgt is not None and (tgt in named.get(build, ())
                                        or out.get(build, {}).get(tgt, set()) & named.get(build, set())):
                    continue   # the place a call into a named routine returns to, or into one that reaches a named one
                self.instruction_bad.add((r["kind"], r["name"]))
                self.point_faults.append(
                    (r["kind"], r["name"],
                     f"{build}: +{off:#x} in f_{fn:x} is no other row's place and no call into a row's function returns here"))

    @staticmethod
    def entry_fn(entry):
        """The function an entry sits in, or None for an entry that names no function."""
        if isinstance(entry, dict) and isinstance(entry.get("fn"), str):
            m = Port.FN_NAME.fullmatch(entry["fn"])
            if m:
                return int(m.group(1), 16)
        return None

    def report(self, path):
        lines = [
            f"from {self.old_build} to {self.new_build}",
            f"rows: {len(self.rows)}  sites and locations across {len({r['file'] for r in self.rows})} tables",
            "",
        ]
        self.check_instruction_rows()
        tally = Counter()
        for r in self.rows:
            old_addr, old_off, _ = point_of(r, self.old_build)
            new_addr, new_off, _ = point_of(r, self.new_build)
            got = self.data_map.get(old_addr) if self.is_data(r) else self.fn_map.get(old_addr)
            fault = (r["kind"], r["name"]) in self.instruction_bad
            if old_addr is None:
                state = "no entry for the old build"
            elif got is not None:
                state = self.why_addr.get(old_addr, "placed")
            elif fault:
                state = "its instruction is not justified"
            else:
                state = "unplaced"
            tally[state.split(",")[0].split(" at ")[0].split(" from ")[0]] += 1
            note = self.near_miss.get(old_addr, "") if got is None else ""
            pair = ""
            if old_addr and got:
                # An entry may name an instruction inside its function rather than its first one, and two rows in the
                # same function then print alike. Where the entry says how far in, the report says it too.
                pair = "%08x -> %08x" % (old_addr, got)
                if old_off or (new_off and new_addr):
                    pair += f"  (+{old_off:#x} -> +{new_off:#x})"
            lines.append(
                f"{state:44s} {r['kind']:8s} {r['name']:44s} {pair} {note}"
            )
        lines += ["", "tally:"]
        for k, n in tally.most_common():
            lines.append(f"  {k:30s} {n}")
        if self.taken_back:
            lines += ["", "entries taken back: their checks cannot be read there, so the row waits for a person"]
            for kind, name in sorted(self.taken_back):
                lines.append(f"  {kind:8s} {name}")
        if self.point_hold_faults:
            lines += ["", "points that are no longer the instruction the other build has there: their checks were left"
                          " as they are, because a check read off the candidate holds there by construction and names"
                          " no place"]
            for kind, name, why in sorted(self.point_hold_faults):
                lines.append(f"  {kind:8s} {name:44s} {why}")
        stale = []
        for r in self.rows:
            fp = r.get("fingerprint")
            named = fp.get("calls", []) if isinstance(fp, dict) else re.findall(r'"(f_[0-9a-f]{6,})"', fp or "")
            gone = [n for n in named if n.startswith("f_") and int(n[2:], 16) not in self.new.functions()]
            if gone:
                stale.append((r["kind"], r["name"], gone))
        if stale:
            lines += ["", "fingerprints naming one build's functions: an entry carries the place today, but a build"
                          " with no entry would have these rewritten by hand"]
            for kind, name, gone in sorted(stale):
                lines.append(f"  {kind:8s} {name:42s} {', '.join(gone)}")
        if self.point_faults:
            lines += ["", "an entry whose point sits on an instruction its form cannot hook: the build stops there,"
                          " and nothing measured says where the point went"]
            for kind, name, why in sorted(self.point_faults):
                lines.append(f"  {kind:8s} {name:42s} {why}")
        if self.wrote:
            lines += ["", "what a written entry had to restate for that build"]
            for (kind, name), notes in sorted(self.wrote.items()):
                for n in notes:
                    lines.append(f"  {kind:8s} {name:42s} {n}")
        lines += ["", "for a person: what the tool could not settle"]
        for r in self.rows:
            a, _, _ = point_of(r, self.old_build)
            if a is None or a in self.fn_map or a in self.data_map:
                continue
            lines.append(f"  {r['kind']:8s} {r['name']:42s} 0x{a:08x}  {self.near_miss.get(a, '')}")
        text = "\n".join(lines) + "\n"
        open(path, "w").write(text)
        return text


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--tables", default="game")
    ap.add_argument("--from-image", required=True)
    ap.add_argument("--to-image", required=True)
    ap.add_argument("--db-from")
    ap.add_argument("--db-to")
    ap.add_argument("--report", default=None)
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--repair", action="store_true", help="restate, in each entry, the signature and guards that build's code fails")
    ap.add_argument("--deep", action="store_true", help="also place the functions a vtable points to, to match vtables by shape")
    ap.add_argument("--only", action="append", default=[], help="a row name: read and place only that row (what it says about it is what a whole run says)")
    a = ap.parse_args()
    p = Port(a)
    seeded = p.seed()
    if a.only:
        # Only the named rows are placed and reported, but every row still seeds what it already names: a row's
        # neighbours are often other rows' places, and dropping them would change what the routes answer.
        p.rows = [r for r in p.rows if r["name"] in set(a.only)]
    grown = p.place()
    print(f"rows read {len(p.rows)}: {seeded} already name {p.new_build}, {grown} more placed from this build's code")
    if a.write:
        written = p.write()
        print(f"wrote {written} entries for build {p.new_build}")
    if a.repair:
        fixed = p.repair()
        moved = p.repair_points()
        print(f"restated the checks of {fixed} entries and moved the point of {moved} for build {p.new_build}")
    report = p.report(a.report or os.path.join(os.environ.get("TMPDIR", "/tmp"), f"sites-port-{p.new_build}.txt"))
    print(report)


if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    main()
