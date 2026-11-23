"""(longshot) The hook compiler: the game's hook sites read (their definitions, host/game/sites.toml, and where each is in this
build, host/game/sites/<build id>/locations.toml), each site found in the game's code, and its hook emitted into the lifted C as part
of code generation. docs/dev/reference/hooks.md has the format, how to add a site, and what a site costs.

A site's definition names it, the form and shape of its hook (event, filter, data rule), its typed arguments by register and the
thread it is reached on: its callback's contract, the same in every build. Its location names its function and how to find it
(a signature: a few masked instruction words; another site's function, `in`; or a fingerprint of what the function does) and
its point (an offset, or an anchor: what is there, `point`). At lift time (nx2/lift.py, the standalone lift):

  - load(): the definitions joined with the build's locations, checked whole before anything is placed. A table that does
    not follow the format stops the lift with the file, the site and what is wrong (a branch, allow, jump, replace or
    can_return site on a worker thread that is not an engine feature's, by host/game/sites.def, among them). No locations
    for the build, or no sites, places nothing: the lifted C is then byte for byte what it was without this module (parity
    gate 1).
  - resolve(): each site's signature looked for in the module's code (main's .text, after any ExeFS patch mods are
    written into it, as the lift translates it), and a site at an offset in another's function placed with it. A site whose
    signature matches anywhere but exactly once stops the lift, naming the site and the places found, or the nearest
    misses: a hook is never placed by guess.
  - locate(): with the lift's functions, each site found only with them: its function by another site's or by its
    fingerprint, its point by its anchor, each exactly once, or the lift stops naming the candidates or the nearest misses.
  - place(): the site checked against the lift (the function found is one the lift found and is the one the table names;
    the instruction at a point inside the function is of the kind its form needs) and its hook recorded in a table the
    lifter's emit reads, with a line per site saying how it was found and a summary. Nothing matches the lifted text.

What is emitted, for a site named text.letterStep (its C identifier text_letterStep):

    { extern volatile uint8_t hos_site_on_text_letterStep; extern int (*volatile hos_site_fn_text_letterStep)(Ctx *A64_NOESC);
      if (hos_site_on_text_letterStep) hos_site_fn_text_letterStep(c); }   /* (nx2/hooks.py: site text.letterStep) */

The flag byte and the callback slot are the host's (host/game/sites.c, one pair per site listed in host/game/sites.def):
a dormant site costs one byte load and a branch the CPU predicts. The callback takes the guest context and returns an int,
which only the forms that ask it something read; a site's `args` say which of its registers mean what.

The forms (`at`), and where each is emitted:

- entry (the default): the function's first line, before the lift loads any guest register into a C local, so its body
  is lifted and optimised as without it (it keeps its locals). With can_return, a non-zero answer returns from the function
  at once (the callback has set what it returns), as nx2/entry_hooks.py's hooks do. Lifter.site_entry, by install()'s
  wrapper of emit_function.
- return: after the function returns, by any way out (each ret, a tail call, an indirect jump): the lifted function is
  written as f_1<address> and f_<address> becomes a wrapper that calls it and then the hook. Its body keeps its locals.
  Lifter.site_return, by the same wrapper.
- after: after the plain instruction at offset (the kit's own Lifter.after).
- before: before the instruction at offset, of any kind, after its label: on every way into it. Lifter.site_before.
- replace: in place of the plain instruction at offset while the site is on; the instruction itself while it is off.
  A call (bl, blr) may be replaced too: the hook sets x30 to the call's return address, and the callback makes the call
  itself when it wants it (a64_lookup, a64_icall), as a wrapper of the callee. Lifter.site_replace.
- branch: before the conditional branch at offset, a non-zero answer takes the branch (the branch's own test runs
  otherwise). Lifter.site_branch.
- allow: the conditional branch at offset is taken only when its own test holds and then the callback answers non-zero
  (asked only then: the branch's test first, as C's &&); while the site is off, the branch as the game has it.
  Lifter.site_allow.
- jump: before the instruction at offset, of any kind (as before), a non-zero answer jumps to the instruction at `to` in
  the same function, which is made a label. The lift's flow analysis does not know that edge, so the function keeps every
  flag store (Lifter.site_keep_flags). Lifter.site_jump.

after, before, replace, branch, allow and jump read and write the context, so their function keeps its registers there
(no_local, as for every other C spliced into a function); before, replace, branch, allow and jump are emitted by lines of
nx2/fastfp.py's copy of the kit's emit_function tagged "# (hooks)". A point inside a loop is reported in the lift's output: a hook there runs each
time round and needs a measurement (docs/dev/reference/hooks.md).

A data rule (rule = <template>) is inlined at the site instead of a call: the compiler's own C (RULES below) reading a
host value named by `value` (host/game/sites.def's HOS_VALUE lines), one load and a predicted branch when it is off, no
call. The host fills a value with one atomic store and a table by swapping a pointer to a table nobody writes again
(host/game/sites.h): nothing on the game's side takes a lock.

patch_clashes() is the check of the ExeFS patch mods (nx2/exefs_patches.py collect): a patch file that writes the
code a site is found by, or makes its signature match a second place, is refused, named with the site.

A second kind of site, "vslot" (a virtual method's slot in a vtable, resolved as data per build),
is part of the format and checked by the reader, and stops the lift with a note that it is not implemented yet.

python -I nx2/hooks.py check finds every site as the lift does in the image an earlier lift wrote, without a lift; python -I
nx2/hooks.py review writes each hooked function's lifted C, its sites marked, for review on this PC (main()).

This module reads no environment variable: the lift key holds the tables' hash (nx2/make_game.py lift_key, tables_hash()).
"""
import hashlib
import os
import re
import sys

try:
    import tomllib
except ImportError:   # (Python before 3.11: the pinned one is 3.12, mise.toml and scripts/linux/deps.sh)
    tomllib = None

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
GAME = os.path.join(ROOT, "host", "game", "sites")   # (host/game/sites/<build id>/locations.toml: in host/, which every builder carries)
DEFS = os.path.join(ROOT, "host", "game", "sites.toml")   # (each site's definition: the same for every build)
SITES_DEF = os.path.join(ROOT, "host", "game", "sites.def")   # (the host's flag and slot for each site)
TABLE = "locations.toml"   # (a build's: where each site is in that build)
FORMAT = 2   # (the definitions and a build's locations, two files)
ONE_FILE = 1   # (a table with both in one file: parse_table, as the checks write them)

KINDS = ("code", "vslot")
SHAPES = ("event", "filter", "data")
THREADS = ("serial", "worker")
MODULES = ("main",)   # (the game's own module; the SDK's functions are hooked by symbol: nx2/entry_hooks.py)
ARG_TYPES = {   # (a register's letter: the types a value of that width can be)
    "x": ("ptr", "u64", "i64"),
    "w": ("u32", "i32", "u16", "i16", "u8", "i8", "bool"),
    "s": ("f32",),
    "d": ("f64",),
}
RETURNS = ("void",) + tuple(t for ts in ARG_TYPES.values() for t in ts)
NAME = re.compile(r"^[a-z][A-Za-z0-9]*(?:\.[a-z][A-Za-z0-9]*)*$")
FUNCTION = re.compile(r"^f_[0-9a-f]{8}$")
BUILD = re.compile(r"^[0-9a-f]{40}$")
ARG = re.compile(r"^(?P<reg>[xwsd])(?P<n>\d+):(?P<type>[a-z0-9]+)(?::(?P<name>[a-z][A-Za-z0-9]*))?$")
WORD = re.compile(r"^(?:(?P<nibbles>[0-9a-f?]{8})|(?P<value>[0-9a-f]{8})/(?P<mask>[0-9a-f]{8}))$")
MAX_WORDS = 16   # (a signature names as few words as make it unique: docs/dev/reference/hooks.md, what the repository may hold)

FORMS = ("entry", "return", "after", "before", "replace", "branch", "allow", "jump")
AT_OFFSET = ("after", "before", "replace", "branch", "allow", "jump")   # (the forms at an instruction inside the function)
# The data rules' templates: (the host value's C type, {argument name: register letter}, the C, with %(sym)s the value's
# symbol and %(<argument>)s each register's number). Each is the compiler's own C: a table names a template, never C
RULES = {
    # out = in * the value, a float's bits; 0: off (the instruction's own result stays)
    "mul_f32": ("uint32_t", {"out": "s", "in": "s"},
                "    { extern volatile uint32_t %(sym)s; const uint32_t _k = %(sym)s; if (_k) { float _x, _m; uint32_t _w; "
                "memcpy(&_x,&c->vreg[%(in)s][0],4); memcpy(&_m,&_k,4); _x *= _m; memcpy(&_w,&_x,4); c->vreg[%(out)s][0] = _w; "
                "c->vreg[%(out)s][1] = 0; } }   /* (nx2/hooks.py: rule %(name)s) */"),
    # out *= the value, a float's bits; 0 or 1.0: off
    "scale_f32": ("uint32_t", {"out": "s"},
                  "    { extern volatile uint32_t %(sym)s; const uint32_t _k = %(sym)s; if (_k && _k != 0x3f800000u) { float _x, _m; "
                  "uint32_t _w; memcpy(&_x,&c->vreg[%(out)s][0],4); memcpy(&_m,&_k,4); _x *= _m; memcpy(&_w,&_x,4); "
                  "c->vreg[%(out)s][0] = _w; c->vreg[%(out)s][1] = 0; } }   /* (nx2/hooks.py: rule %(name)s) */"),
    # the value = a register (the game tells the host something, as data: a store, no call)
    "note_u64": ("uint64_t", {"what": "x"},
                 "    { extern volatile uint64_t %(sym)s; %(sym)s = c->x[%(what)s]; }   /* (nx2/hooks.py: rule %(name)s) */"),
}
RULE_FORMS = ("entry", "return", "after", "before")
# (the forms that change the game's outcome: where it goes (branch, allow, jump; with can_return, an entry too) or what an
# instruction does (replace: the callback does the instruction's work, or a call's, in its place). On a worker thread
# such a site is the engine's own feature's (a HOS_SITE_ENGINE line) or an inline data rule, never a callback set at run time
# (a HOS_SITE line): docs/dev/reference/hooks.md#who-may-change-the-outcome)
OUTCOME_FORMS = ("branch", "allow", "jump", "replace")

# (a site's definition, host/game/sites.toml: what it is and the callback's contract, the same in every build; and its
# location, host/game/sites/<build id>/locations.toml: where it is in that build. args is the definition's, and a location may
# give the same arguments in other registers: join())
DEF_KEYS = {"name", "kind", "doc", "at", "shape", "thread", "args", "returns", "module", "can_return", "rule", "value",
            "require"}
LOC_KEYS = {"name", "function", "offset", "signature", "signature_offset", "guards", "to", "in", "point", "fingerprint",
            "args"}
VSLOT_LOC_KEYS = {"name", "function", "vtable", "slot", "args"}
CODE_KEYS = DEF_KEYS | LOC_KEYS
VSLOT_KEYS = (DEF_KEYS - {"at", "can_return", "rule", "value"}) | VSLOT_LOC_KEYS
TOP_KEYS = {"format", "build", "site"}
DEFS_TOP_KEYS = {"format", "site"}
# (a point found inside its function by what is there: point = {...}; docs/dev/reference/hooks.md#anchors)
ANCHOR_KINDS = ("words", "call", "vcall", "string")
ANCHOR_KEYS = set(ANCHOR_KINDS) | {"at", "from", "to", "ordinal", "of", "shift"}
# (a function found by what it does: fingerprint = {...})
FINGERPRINT_KEYS = {"calls", "strings", "words", "size", "blocks"}
MOST_PLACES = 256   # (a fingerprint's most specific part, the calls, a string or the words, found in more places: too general)


class TableError(ValueError):
    """A site table that does not follow the format: the message names the file and the site"""


class ResolveError(SystemExit):
    """A site that does not resolve exactly once, or does not fit the lift: the message names the site"""


class Site:
    """One checked site of a table"""
    __slots__ = ("name", "kind", "doc", "function", "at", "offset", "signature", "signature_offset", "shape", "thread",
                 "args", "returns", "module", "vtable", "slot", "can_return", "rule", "value", "to", "guards", "inside",
                 "point", "fingerprint", "require", "how")

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))

    @property
    def needs_lift(self):
        """Whether the site is found only with the lift's functions (an anchor inside its function, or a fingerprint): a
        signature, or another site's function and an offset, is found in the code alone"""
        return self.point is not None or (self.fingerprint is not None and self.signature is None)

    @property
    def ident(self):
        """The site's C identifier: its name with each dot an underscore (hos_site_on_<ident>, hos_site_fn_<ident>)"""
        return ident(self.name)

    def __repr__(self):
        return "Site(%s)" % self.name


def ident(name):
    return name.replace(".", "_")


def parse_signature(text):
    """A signature's text: instruction words, little-endian as the CPU reads them, written as 8 hex digits each and
    separated by spaces. A word may mask nibbles with ? (f940??68) or bits with /mask (34000009/ff00001f: the bits set in the
    mask must match). Returns ((value, mask), ...); ValueError when the text is not that"""
    if not isinstance(text, str) or not text.strip():
        raise ValueError("a signature is a string of instruction words")
    out = []
    for w in text.lower().split():
        m = WORD.match(w)
        if not m:
            raise ValueError("%r is not a word: 8 hex digits, ? for a masked nibble, or value/mask" % w)
        if m.group("nibbles"):
            n = m.group("nibbles")
            value = int(n.replace("?", "0"), 16)
            mask = int("".join("0" if ch == "?" else "f" for ch in n), 16)
        else:
            value, mask = int(m.group("value"), 16), int(m.group("mask"), 16)
            if value & ~mask:
                raise ValueError("%r sets bits its mask does not keep" % w)
        out.append((value, mask))
    if len(out) > MAX_WORDS:
        raise ValueError("%d words: a signature has at most %d (as few as make it unique)" % (len(out), MAX_WORDS))
    if not any(mask == 0xffffffff for _, mask in out):
        raise ValueError("no word is unmasked: one whole word is what the search starts from")
    return tuple(out)


def format_signature(words):
    """parse_signature's text back (nibble masks where the mask allows it)"""
    out = []
    for value, mask in words:
        nibbles = [(mask >> (28 - 4 * i)) & 15 for i in range(8)]
        if all(n in (0, 15) for n in nibbles):
            out.append("".join("%x" % ((value >> (28 - 4 * i)) & 15) if n else "?" for i, n in enumerate(nibbles)))
        else:
            out.append("%08x/%08x" % (value, mask))
    return " ".join(out)


def _arg(text):
    m = ARG.match(text) if isinstance(text, str) else None
    if not m:
        raise ValueError("%r is not an argument: <register>:<type>[:<name>], as x19:ptr:anim" % (text,))
    reg, n, typ = m.group("reg"), int(m.group("n")), m.group("type")
    if n > (30 if reg in "xw" else 31):
        raise ValueError("%r: no register %s%d" % (text, reg, n))
    if typ not in ARG_TYPES[reg]:
        raise ValueError("%r: a %s register holds %s" % (text, reg, ", ".join(ARG_TYPES[reg])))
    return text


def _int(v, what, multiple=1, least=0):
    if not isinstance(v, int) or isinstance(v, bool) or v < least or v % multiple:
        raise ValueError("%s must be a whole number%s%s, not %r" % (
            what, " from %d" % least if least else "", ", a multiple of %d" % multiple if multiple > 1 else "", v))
    return v


def check_site(raw, engine=None):
    """One [[site]] table checked: a Site, or ValueError saying what is wrong. engine: the names of the sites the engine's
    own features own (engine_sites(), host/game/sites.def's HOS_SITE_ENGINE lines), for the rule on who may change the
    outcome on a worker thread; None leaves that rule out (a table read without the host's list)"""
    if not isinstance(raw, dict):
        raise ValueError("a site is a table")
    kind = raw.get("kind", "code")
    if kind not in KINDS:
        raise ValueError("kind %r: one of %s" % (kind, ", ".join(KINDS)))
    unknown = set(raw) - (CODE_KEYS if kind == "code" else VSLOT_KEYS)
    if unknown:
        raise ValueError("unknown key%s %s" % ("s" * (len(unknown) > 1), ", ".join(sorted(unknown))))
    name = raw.get("name")
    if not isinstance(name, str) or not NAME.match(name):
        raise ValueError("name %r: dot-separated words, each a lower-case letter then letters and digits (text.letterStep)"
                         % (name,))
    doc = raw.get("doc")
    if not isinstance(doc, str) or not doc.strip():
        raise ValueError("doc: one line saying what the site is")
    shape = raw.get("shape")
    if shape not in SHAPES:
        raise ValueError("shape %r: one of %s" % (shape, ", ".join(SHAPES)))
    thread = raw.get("thread")
    if thread not in THREADS:
        raise ValueError("thread %r: one of %s" % (thread, ", ".join(THREADS)))
    if shape == "filter" and thread != "serial":
        raise ValueError("a filter runs only at a site reached on the serial thread (thread = \"serial\")")
    args = raw.get("args", [])
    if not isinstance(args, list):
        raise ValueError("args is a list")
    args = tuple(_arg(a) for a in args)
    names = [a.split(":")[2] for a in args if a.count(":") == 2]
    if len(set(names)) != len(names):
        raise ValueError("two arguments share a name")
    returns = raw.get("returns", "void")
    if returns not in RETURNS:
        raise ValueError("returns %r: void or one of %s" % (returns, ", ".join(RETURNS[1:])))
    module = raw.get("module", "main")
    if module not in MODULES:
        raise ValueError("module %r: one of %s" % (module, ", ".join(MODULES)))
    function = raw.get("function")
    if function is not None and (not isinstance(function, str) or not FUNCTION.match(function)):
        raise ValueError("function %r: the function's name in this build, f_ and 8 hex digits" % (function,))
    if kind == "vslot":
        if shape == "filter":
            raise ValueError("a vslot site is an event or a data rule (it runs on the caller's thread)")
        return Site(name=name, kind=kind, doc=doc, function=function, shape=shape, thread=thread, args=args,
                    returns=returns, module=module, vtable=_int(raw.get("vtable"), "vtable (the vtable's guest address)", 8, 1),
                    slot=_int(raw.get("slot"), "slot (the method's index in the vtable)"))
    if function is None:
        raise ValueError("function: the function's name in this build (f_80b1e140)")
    at = raw.get("at", "entry")
    if at not in FORMS:
        raise ValueError("at %r: one of %s (docs/dev/reference/hooks.md)" % (at, ", ".join(FORMS)))
    point = None
    if at not in AT_OFFSET:
        if "offset" in raw or "point" in raw:
            raise ValueError("%s is for at = %s" % ("offset" if "offset" in raw else "point",
                                                    " / ".join('"%s"' % f for f in AT_OFFSET)))
        offset = 0
    elif "point" in raw:
        if "offset" in raw:
            raise ValueError("offset or point: the instruction of the site by its place, or by what is there, not both")
        try:
            point = _anchor(raw["point"], name)
        except ValueError as e:
            raise ValueError("point: %s" % e) from None
        offset = None   # (resolved in the lift: locate())
    else:
        offset = _int(raw.get("offset"), "offset (from the function's entry to the instruction of the site, or point = "
                      "{...}: docs/dev/reference/hooks.md#anchors)", 4)
    to = raw.get("to")
    if at == "jump":
        to = _int(to, "to (from the function's entry to the instruction the jump goes to)", 4)
    elif to is not None:
        raise ValueError('to is for at = "jump"')
    can_return = raw.get("can_return", False)
    if not isinstance(can_return, bool):
        raise ValueError("can_return is true or false")
    if can_return and at != "entry":
        raise ValueError("can_return is for at = \"entry\" (a branch site takes its branch, a jump site jumps; the others go on)")
    rule, value = raw.get("rule"), raw.get("value")
    if rule is not None:
        if rule not in RULES:
            raise ValueError("rule %r: one of %s" % (rule, ", ".join(sorted(RULES))))
        if shape != "data":
            raise ValueError("a rule is a data rule (shape = \"data\")")
        if at not in RULE_FORMS:
            raise ValueError("a rule is inlined at = %s, not %r" % (" / ".join('"%s"' % f for f in RULE_FORMS), at))
        if can_return:
            raise ValueError("a rule cannot return from the function")
        if not isinstance(value, str) or not NAME.match(value):
            raise ValueError("value: the name of the host value the rule reads (host/game/sites.def's HOS_VALUE lines)")
        regs = {a.split(":")[2]: a.split(":")[0] for a in args if a.count(":") == 2}
        for want, letter in sorted(RULES[rule][1].items()):
            if want not in regs or regs[want][0] != letter:
                raise ValueError("rule %s needs an argument named %s in a %s register (args: \"%s<n>:...:%s\")"
                                 % (rule, want, letter, letter, want))
    elif value is not None:
        raise ValueError("value is for a rule")
    require = raw.get("require", True)
    if not isinstance(require, bool):
        raise ValueError("require is true or false")
    # (how the function is found: its signature, another site's function (in), or a fingerprint, which may also check
    # what a signature found)
    signature, inside, fingerprint = raw.get("signature"), raw.get("in"), raw.get("fingerprint")
    if inside is not None:
        if signature is not None or fingerprint is not None:
            raise ValueError("in names the function: no signature or fingerprint beside it")
        if not isinstance(inside, str) or not NAME.match(inside) or inside == name:
            raise ValueError("in: another site's name, whose function this site is in")
    elif signature is None and fingerprint is None:
        raise ValueError("signature, in or fingerprint: how the site's function is found")
    if signature is not None:
        try:
            signature = parse_signature(signature)
        except ValueError as e:
            raise ValueError("signature: %s" % e) from None
    if fingerprint is not None:
        try:
            fingerprint = _fingerprint(fingerprint)
        except ValueError as e:
            raise ValueError("fingerprint: %s" % e) from None
    sig_at = raw.get("signature_offset", 0)
    if signature is None and "signature_offset" in raw:
        raise ValueError("signature_offset is for a signature")
    if not isinstance(sig_at, int) or isinstance(sig_at, bool) or sig_at % 4:
        raise ValueError("signature_offset (from the function's entry to the signature's first word) must be a multiple "
                         "of 4, not %r" % (sig_at,))
    guards = []
    raw_guards = raw.get("guards", [])
    if not isinstance(raw_guards, list):
        raise ValueError("guards: a list of {offset = <from the entry>, signature = \"<words>\"}")
    for g in raw_guards:
        if not isinstance(g, dict) or set(g) != {"offset", "signature"}:
            raise ValueError("guards: each is {offset = <from the entry>, signature = \"<words>\"}, nothing else")
        off = g["offset"]
        if not isinstance(off, int) or isinstance(off, bool) or off < 0 or off % 4:
            raise ValueError("guards: offset (from the function's entry) must be a multiple of 4, not %r" % (off,))
        try:
            guards.append((off, parse_signature(g["signature"])))
        except ValueError as e:
            raise ValueError("guards: signature: %s" % e) from None
    if (at in OUTCOME_FORMS or can_return) and thread == "worker" and rule is None and engine is not None and \
            name not in engine:
        raise ValueError("%s on a worker thread changes the game's outcome: such a site is an engine feature's (a "
                         "HOS_SITE_ENGINE line in host/game/sites.def) or an inline data rule, never a callback set at run "
                         "time (a HOS_SITE line); on the serial thread any site may (docs/dev/reference/hooks.md, who may "
                         "change the outcome)" % ("can_return" if can_return else 'at = "%s"' % at))
    return Site(name=name, kind=kind, doc=doc, function=function, at=at, offset=offset, signature=signature,
                signature_offset=sig_at, shape=shape, thread=thread, args=args, returns=returns, module=module,
                can_return=can_return, rule=rule, value=value, to=to, guards=tuple(guards), inside=inside, point=point,
                fingerprint=fingerprint, require=require)


class Anchor:
    """A point found inside its function by what is there (a site's point, or a slice's end): one of words (instruction
    words in a row, as a signature's, the match their word `at`), call (a bl to a site's function, a function f_<address>
    or an exported symbol, past PLT stubs), vcall (a blr through a vtable's slot: ldr xN, [xM, #slot] in the four
    instructions before blr xN) or string (the add of an adrp + add pair that makes the address of that string); only
    matches after `start` and before `end` (another site's point, or an anchor), the ordinal-th of them in address order
    (else the only one; with `of`, of exactly that many), moved by shift instructions"""
    __slots__ = ("kind", "words", "at", "target", "start", "end", "ordinal", "of", "shift")

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))

    def describe(self):
        what = {"words": lambda: "the words %s%s" % (format_signature(self.words), " (word %d)" % self.at if self.at else ""),
                "call": lambda: "the call to %s" % self.target,
                "vcall": lambda: "the call through vtable slot %#x" % self.target,
                "string": lambda: "the reference to the string %r" % self.target}[self.kind]()
        if self.ordinal is not None:
            what = "number %d of %s%s" % (self.ordinal, "%d of " % self.of if self.of is not None else "", what)
        for word, end in (("after", self.start), ("before", self.end)):
            if end is not None:
                what += " %s %s" % (word, end if isinstance(end, str) else end.describe())
        if self.shift:
            what += ", %+d instruction%s" % (self.shift, "s" * (abs(self.shift) > 1))
        return what


def _anchor(raw, name, inner=False):
    if not isinstance(raw, dict):
        raise ValueError("a table: {words = \"...\"} or {call = \"...\"}, {vcall = <slot>}, {string = \"...\"}, with from, to, "
                         "ordinal, of, shift")
    unknown = set(raw) - ANCHOR_KEYS
    if unknown:
        raise ValueError("unknown key%s %s" % ("s" * (len(unknown) > 1), ", ".join(sorted(unknown))))
    kinds = [k for k in ANCHOR_KINDS if k in raw]
    if len(kinds) != 1:
        raise ValueError("one of %s: what the point is" % ", ".join(ANCHOR_KINDS))
    kind, v = kinds[0], raw[kinds[0]]
    a = Anchor(kind=kind, at=0, shift=0)
    if kind == "words":
        a.words = parse_signature(v)
        a.at = raw.get("at", 0)
        if not isinstance(a.at, int) or isinstance(a.at, bool) or not 0 <= a.at < len(a.words):
            raise ValueError("at: which of the words is the point, 0 to %d" % (len(a.words) - 1))
    elif "at" in raw:
        raise ValueError("at is for words")
    if kind == "call":
        if not isinstance(v, str) or not v or any(ch.isspace() for ch in v):
            raise ValueError("call: a site's name, a function's (f_<address>) or an exported symbol's")
        a.target = v
    elif kind == "vcall":
        if not isinstance(v, int) or isinstance(v, bool) or v < 0 or v % 8 or v > 0x7ff8:
            raise ValueError("vcall: the slot's offset in its vtable, a multiple of 8 up to 0x7ff8")
        a.target = v
    elif kind == "string":
        if not isinstance(v, str) or not v:
            raise ValueError("string: the text the code makes the address of")
        a.target = v
    for key, attr in (("from", "start"), ("to", "end")):
        if key in raw:
            if inner:
                raise ValueError("%s: a slice's end is found in the whole function (no from or to of its own)" % key)
            end = raw[key]
            if isinstance(end, str):
                if not NAME.match(end) or end == name:
                    raise ValueError("%s: another site's name (its point), or an anchor" % key)
            else:
                end = _anchor(end, name, inner=True)
            setattr(a, attr, end)
    if "ordinal" in raw:
        a.ordinal = _int(raw["ordinal"], "ordinal (which match, from 0, in address order)")
    if "of" in raw:
        if a.ordinal is None:
            raise ValueError("of is for an ordinal: how many matches it counts from")
        a.of = _int(raw["of"], "of: how many matches the ordinal counts from", least=1)
        if a.of <= a.ordinal:
            raise ValueError("of: how many matches the ordinal counts from, more than the ordinal (%d)" % a.ordinal)
    if "shift" in raw:
        if not isinstance(raw["shift"], int) or isinstance(raw["shift"], bool):
            raise ValueError("shift: whole instructions after (negative: before) the match")
        a.shift = raw["shift"]
    return a


class Fingerprint:
    """A function found by what it does: it calls each of calls (sites' functions, functions f_<address> or exported
    symbols), makes the address of each of strings, holds words (instruction words in a row), and has size instructions
    and blocks blocks (each [low, high])"""
    __slots__ = ("calls", "strings", "words", "size", "blocks")

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))

    def parts(self):
        """[(what, kind, value)], each a test a function must pass"""
        out = [("calls %s" % t, "call", t) for t in self.calls]
        out += [("makes the string %r" % t, "string", t) for t in self.strings]
        if self.words:
            out.append(("holds %s" % format_signature(self.words), "words", self.words))
        for key in ("size", "blocks"):
            v = getattr(self, key)
            if v:
                out.append(("has %d to %d %s" % (v[0], v[1], "instructions" if key == "size" else "blocks"), key, v))
        return out


def _fingerprint(raw):
    if not isinstance(raw, dict):
        raise ValueError("a table: {calls = [...], strings = [...], words = \"...\", size = [low, high], blocks = [low, high]}")
    unknown = set(raw) - FINGERPRINT_KEYS
    if unknown:
        raise ValueError("unknown key%s %s" % ("s" * (len(unknown) > 1), ", ".join(sorted(unknown))))
    f = Fingerprint(calls=(), strings=())
    for key in ("calls", "strings"):
        v = raw.get(key, [])
        if not isinstance(v, list) or not all(isinstance(t, str) and t and (key == "strings" or not any(
                ch.isspace() for ch in t)) for t in v):
            raise ValueError("%s: a list of %s" % (key, "names (sites, f_<address>, symbols)" if key == "calls" else "texts"))
        setattr(f, key, tuple(v))
    if "words" in raw:
        f.words = parse_signature(raw["words"])
    for key in ("size", "blocks"):
        if key in raw:
            v = raw[key]
            if not (isinstance(v, list) and len(v) == 2 and all(isinstance(n, int) and not isinstance(n, bool) and n > 0
                                                                 for n in v) and v[0] <= v[1]):
                raise ValueError("%s: [low, high], whole numbers from 1" % key)
            setattr(f, key, tuple(v))
    if not (f.calls or f.strings or f.words):
        raise ValueError("calls, strings or words: what the function does (size and blocks only narrow it)")
    return f


def _toml(text, where):
    if tomllib is None:
        raise TableError("%s: reading it needs Python 3.11 or newer (tomllib)" % where)
    try:
        return tomllib.loads(text)
    except tomllib.TOMLDecodeError as e:
        raise TableError("%s: not TOML: %s" % (where, e)) from None


def _top(doc, where, keys, fmt, build_id=None):
    unknown = set(doc) - keys
    if unknown:
        raise TableError("%s: unknown key%s %s" % (where, "s" * (len(unknown) > 1), ", ".join(sorted(unknown))))
    if doc.get("format") != fmt:
        raise TableError("%s: format = %d expected, found %r" % (where, fmt, doc.get("format")))
    if "build" in keys:
        build = doc.get("build")
        if not isinstance(build, str) or not BUILD.match(build):
            raise TableError("%s: build: the game build's id, 40 lower-case hex digits" % where)
        if build_id is not None and build != build_id.lower():
            raise TableError("%s: build %s, the folder's is %s" % (where, build, build_id.lower()))
    raw = doc.get("site", [])
    if not isinstance(raw, list):
        raise TableError("%s: site is an array of tables ([[site]])" % where)
    return raw


def _label(r, i):
    return r.get("name") if isinstance(r, dict) and isinstance(r.get("name"), str) else "#%d" % (i + 1)


def _sites(raws, where, engine):
    """Each joined [[site]] checked, in order: TableError naming where and the site for the first fault"""
    sites, seen = [], {}
    for i, (r, at) in enumerate(raws):
        try:
            s = check_site(r, engine)
        except ValueError as e:
            raise TableError("%s: site %s: %s" % (at or where, _label(r, i), e)) from None
        if s.ident in seen:
            raise TableError("%s: site %s: its name is taken (by %s)" % (at or where, s.name, seen[s.ident]))
        seen[s.ident] = s.name
        sites.append(s)
    named = {s.name: s for s in sites}
    for s in sites:   # (another site named as this one's function or as an end of its point's slice: it is in the table)
        refs = [s.inside] if s.inside else []
        if s.point is not None:
            refs += [e for e in (s.point.start, s.point.end) if isinstance(e, str)]
        for r in refs:
            if r not in named or named[r].kind != "code":
                raise TableError("%s: site %s: it names the site %s, which the table has not (or not as code)" % (
                    where, s.name, r))
    return sites


def parse_table(text, where="sites.toml", build_id=None, engine=None):
    """A table with the definitions and the locations in one file (format = 1, as the checks write them) checked whole: its
    sites, in order. TableError naming where and the site for the first fault. engine: check_site's (the engine's own
    sites' names), None to leave that rule out"""
    raw = _top(_toml(text, where), where, TOP_KEYS, ONE_FILE, build_id)
    return _sites([(r, None) for r in raw], where, engine)


def parse_definitions(text, where="host/game/sites.toml"):
    """The sites' definitions (format = 2, no build): [raw site table, ...] in order, each with only a definition's keys,
    a name each, no name twice. TableError naming where and the site"""
    out, seen = [], set()
    for i, r in enumerate(_top(_toml(text, where), where, DEFS_TOP_KEYS, FORMAT)):
        if not isinstance(r, dict) or not isinstance(r.get("name"), str):
            raise TableError("%s: site %s: a site is a table with a name" % (where, _label(r, i)))
        unknown = set(r) - DEF_KEYS
        if unknown:
            loc = unknown & (LOC_KEYS | VSLOT_LOC_KEYS)
            raise TableError("%s: site %s: %s %s" % (where, r["name"], ", ".join(sorted(unknown)), (
                "is where the site is in a build: its locations.toml" if loc == unknown else "unknown")))
        if r["name"] in seen:
            raise TableError("%s: site %s: defined twice" % (where, r["name"]))
        seen.add(r["name"])
        out.append(r)
    return out


def parse_locations(text, where, build_id=None):
    """A build's locations (format = 2, its build): {name: raw location table}, each with only a location's keys. TableError
    naming where and the site"""
    out = {}
    for i, r in enumerate(_top(_toml(text, where), where, TOP_KEYS, FORMAT, build_id)):
        if not isinstance(r, dict) or not isinstance(r.get("name"), str):
            raise TableError("%s: site %s: a location is a table with the site's name" % (where, _label(r, i)))
        unknown = set(r) - LOC_KEYS - VSLOT_LOC_KEYS
        if unknown:
            raise TableError("%s: site %s: %s %s" % (where, r["name"], ", ".join(sorted(unknown)), (
                "is the site's definition: host/game/sites.toml" if unknown <= DEF_KEYS else "unknown")))
        if r["name"] in out:
            raise TableError("%s: site %s: located twice" % (where, r["name"]))
        out[r["name"]] = r
    return out


def _same_args(defined, located):
    """A location's args: the definition's arguments, each the same type and name, perhaps in other registers"""
    if not isinstance(located, list) or len(located) != len(defined) or not isinstance(defined, list):
        return False
    for d, l in zip(defined, located):
        md, ml = ARG.match(d) if isinstance(d, str) else None, ARG.match(l) if isinstance(l, str) else None
        if not md or not ml or (md.group("type"), md.group("name")) != (ml.group("type"), ml.group("name")):
            return False
    return True


def join(defs, locs, defs_where, locs_where, engine=None):
    """The build's sites: each definition with its location (defs: parse_definitions(), locs: parse_locations()), checked
    whole, in the definitions' order (which is the order of several hooks at one instruction). A required site (the
    default) the build does not locate, or a location of no defined site, stops with both files' names"""
    raws = []
    unknown = sorted(set(locs) - {d["name"] for d in defs})
    if unknown:
        raise TableError("%s: site %s: located, but %s does not define it" % (locs_where, unknown[0], defs_where))
    for d in defs:
        loc = locs.get(d["name"])
        if loc is None:
            if d.get("require", True) is not False:
                raise TableError("%s: site %s: not located in this build, and %s requires it (require = false lets a "
                                 "build leave it out)" % (locs_where, d["name"], defs_where))
            continue
        merged = dict(d)
        for k, v in loc.items():
            if k == "args" and "args" in d and not _same_args(d["args"], v):
                raise TableError("%s: site %s: args: the definition's arguments (%s), each the same type and name, in "
                                 "this build's registers" % (locs_where, d["name"], ", ".join(d["args"])))
            merged[k] = v
        raws.append((merged, locs_where))
    return _sites(raws, "%s with %s" % (defs_where, locs_where), engine)


def table_path(build_id, game=GAME):
    return os.path.join(game, build_id.lower(), TABLE)


def defs_path(game=GAME):
    """The definitions beside the builds' folder: host/game/sites.toml for host/game/sites/"""
    return os.path.join(os.path.dirname(game), "sites.toml")


def _rel(path, game):
    """(a table's path in a message: host/game/sites/<build id>/locations.toml)"""
    return os.path.relpath(path, os.path.dirname(os.path.dirname(os.path.dirname(game)))).replace(os.sep, "/")


def load(build_id, game=GAME, host_def=SITES_DEF):
    """The build's sites, or None when the repository has no locations for it (an unsupported build: nothing is placed).
    The id may come padded to 64 digits (an NSO header's: nx2/exefs_patches.py). host_def: the host's list, whose engine
    sites may change the outcome on a worker thread (check_site)"""
    build_id = (build_id or "").lower()[:40]
    path = table_path(build_id, game)
    if not build_id or not os.path.isfile(path):
        return None
    dpath = defs_path(game)
    if not os.path.isfile(dpath):
        raise TableError("%s: the sites' definitions are missing (a build's locations.toml says only where each is)"
                         % _rel(dpath, game))
    with open(dpath, encoding="utf-8") as f:
        defs = parse_definitions(f.read(), _rel(dpath, game))
    with open(path, encoding="utf-8") as f:
        locs = parse_locations(f.read(), _rel(path, game), build_id)
    return join(defs, locs, _rel(dpath, game), _rel(path, game), engine_sites(host_def))


def tables_hash(game=GAME):
    """(nx2/make_game.py lift_key) the definitions', the host's list's (host/game/sites.def: the lift writes its HOS_VALUE
    symbols and checks its lines) and every build's locations' paths and contents, hashed: a table changed lifts again,
    the same tables do not. Every build's is in it (a handful of small files), so the key needs no build id"""
    h = hashlib.sha1(b"sites", usedforsecurity=False)
    paths = [("sites.toml", defs_path(game)), ("sites.def", os.path.join(os.path.dirname(game), "sites.def"))]
    if os.path.isdir(game):
        paths += [("%s/%s" % (d, TABLE), os.path.join(game, d, TABLE)) for d in sorted(os.listdir(game))]
    for name, path in paths:
        if os.path.isfile(path):
            with open(path, "rb") as f:
                h.update(name.encode() + bytes(1) + hashlib.sha1(f.read(), usedforsecurity=False).digest())
    return h.hexdigest()


# ---- the resolver -----------------------------------------------------------------------------------------------------
def words_of(code):
    """code (bytes of instructions) as the find() below reads it: numpy's array of its 32-bit words when numpy is there (a
    build requirement: requirements.txt), else the bytes"""
    code = bytes(code) if not isinstance(code, bytes) else code
    try:
        import numpy
    except ImportError:
        return code
    return numpy.frombuffer(code, dtype="<u4", count=len(code) // 4)


def find(signature, code, base, limit=8):
    """The addresses where the signature's words are, in code (words_of(): instructions from address base, 4-aligned):
    at most limit of them (more say only "too many"). With numpy: every place of one unmasked word, then the places kept
    where each other word matches, a pass over the code per site (about 25 ms over main's 63 MB). Without: from the
    unmasked word rarest in code, each place checked word by word"""
    if not isinstance(code, (bytes, bytearray, memoryview)):
        import numpy
        k = next(i for i, (_, m) in enumerate(signature) if m == 0xffffffff)
        at = numpy.flatnonzero(code == signature[k][0]) - k
        at = at[(at >= 0) & (at + len(signature) <= len(code))]
        for j, (value, mask) in enumerate(signature):
            if j != k and len(at):
                at = at[(code[at + j] & mask) == value]
        return [base + 4 * int(i) for i in at[:limit]]
    code = bytes(code) if not isinstance(code, bytes) else code
    full = [(i, v) for i, (v, m) in enumerate(signature) if m == 0xffffffff]
    counted = [(code.count(v.to_bytes(4, "little")), i, v) for i, v in full]
    _, k, v = min(counted)
    needle = v.to_bytes(4, "little")
    words = memoryview(code)[:len(code) & ~3].cast("I") if sys.byteorder == "little" else None
    n = len(code) // 4
    out = []
    at = code.find(needle)
    while at >= 0:
        if not (base + at) & 3:
            start = at // 4 - k
            if 0 <= start and start + len(signature) <= n:
                if words is not None:
                    hit = all(words[start + j] & mask == value for j, (value, mask) in enumerate(signature))
                else:
                    hit = all(int.from_bytes(code[4 * (start + j):4 * (start + j) + 4], "little") & mask == value
                              for j, (value, mask) in enumerate(signature))
                if hit:
                    out.append(base + 4 * start)
                    if len(out) >= limit:
                        break
        at = code.find(needle, at + 1)
    return out


def matches(signature, code, base, addr):
    """whether the signature's words are at addr in code (words_of(): instructions from address base)"""
    i = (addr - base) // 4
    if addr % 4 or i < 0:
        return False
    if not isinstance(code, (bytes, bytearray, memoryview)):
        if i + len(signature) > len(code):
            return False
        return all(int(code[i + j]) & mask == value for j, (value, mask) in enumerate(signature))
    if 4 * (i + len(signature)) > len(code):
        return False
    return all(int.from_bytes(code[4 * (i + j):4 * (i + j) + 4], "little") & mask == value
               for j, (value, mask) in enumerate(signature))


def near(signature, code, base, limit=4):
    """(for a signature found nowhere) the places where all its words but one match: [(address, the index of the word
    that differs)], at most limit, which say what moved. With numpy only (the lift's): [] without"""
    if isinstance(code, (bytes, bytearray, memoryview)) or len(signature) < 2:
        return []
    import numpy
    n = len(code) - len(signature) + 1
    if n <= 0:
        return []
    hit = numpy.zeros(n, dtype=numpy.uint8)
    for j, (value, mask) in enumerate(signature):
        hit += (code[j:j + n] & mask) == value
    at = numpy.flatnonzero(hit == len(signature) - 1)[:limit]
    out = []
    for i in at:
        wrong = next(j for j, (value, mask) in enumerate(signature) if int(code[int(i) + j]) & mask != value)
        out.append((base + 4 * int(i), wrong))
    return out


def _places(hits):
    return "found %s%d times (%s)" % ("at least " if len(hits) >= 8 else "", len(hits), ", ".join("%#x" % a for a in hits[:4]))


def resolve(sites, code, base):
    """{site name: the address of its signature's first word}, each found exactly once in code (from address base); a site
    in another's function (in) at an offset: that function's entry (its signature_offset is 0). ResolveError naming every
    site that is not, with the places found, or the nearest misses. The sites found only with the lift (an anchor, a
    fingerprint alone: Site.needs_lift) are locate()'s"""
    out, bad = {}, []
    code = words_of(code)
    for s in sites:
        if s.kind != "code" or s.signature is None:
            continue
        hits = find(s.signature, code, base)
        if len(hits) == 1:
            entry = hits[0] - s.signature_offset
            off = next((off for off, words in (s.guards or ()) if not matches(words, code, base, entry + off)), None)
            if off is not None:   # (code elsewhere in the function the callback relies on: a register, a stack slot)
                bad.append("  %s: found at %#x, but its guard at +%#x of the function differs" % (s.name, hits[0], off))
                continue
            out[s.name] = hits[0]
        elif hits:
            bad.append("  %s: %s" % (s.name, _places(hits)))
        else:
            close = near(s.signature, code, base)
            bad.append("  %s: not found%s" % (s.name, "; nearest, all its words but one: %s" % ", ".join(
                "%#x (word %d differs)" % m for m in close) if close else ""))
    by_name = {s.name: s for s in sites if s.kind == "code"}
    for s in sites:   # (at an offset in another site's function: that function's entry, found above)
        if s.kind != "code" or s.inside is None or s.needs_lift:
            continue
        other = by_name.get(s.inside)
        if other is None or other.inside is not None or other.signature is None:
            continue   # (found with the lift, or through a third site: locate()'s)
        if other.name not in out:
            bad.append("  %s: in %s's function, which does not resolve" % (s.name, other.name))
            continue
        entry = out[other.name] - other.signature_offset
        off = next((off for off, words in (s.guards or ()) if not matches(words, code, base, entry + off)), None)
        if off is not None:
            bad.append("  %s: in %s's function, but its guard at +%#x of the function differs" % (s.name, other.name, off))
            continue
        out[s.name] = entry
    if bad:
        raise ResolveError("hooks: %d site(s) of the table do not resolve exactly once, so the build stops (a hook is never "
                           "placed by guess):\n%s\nThe signature is the code the hook expects; this game's code differs there. "
                           "The ExeFS patch mods are written into the code first: one that stops a site on its own is refused "
                           "before the lift (nx2/exefs_patches.py, its kind \"refused\"), so here it is several together, or "
                           "none: turn the code mods off and build again to tell. Otherwise the table needs the site found "
                           "again (docs/dev/reference/hooks.md)" % (len(bad), "\n".join(bad)))
    return out


def code_of(img, module="main"):
    """(bytes of the module's code, its first address) of an nx2/image.py EdenImage, as the lift reads it: after the ExeFS
    patch mods"""
    import nx_image
    lo, hi = next((lo, hi) for lo, hi, name in img.code if name == module)
    start = lo - nx_image.MAIN_BASE
    return bytes(img.mem[start:start + (hi - lo)]), lo


class Space:
    """What locate() reads of a module besides the lift's functions: its code (words_of(), from address base, for the
    searches over the whole module), its image (bytes from image_base: where a string is) and the exported symbols'
    addresses ({name: address}, a call's target by name)"""

    def __init__(self, code, base, image=None, image_base=None, exports=None):
        self.code, self.base = words_of(code), base
        self.image = image if image is not None else (bytes(code) if isinstance(code, (bytes, bytearray)) else b"")
        self.image_base = base if image_base is None else image_base
        self.exports = exports or {}

    def word(self, a):
        i = (a - self.base) // 4
        return int(self.code[i]) if 0 <= i < len(self.code) and not a & 3 else None


def space_of(img, module="main"):
    """(apply()) a Space of an nx2/image.py EdenImage's module, as the lift reads it"""
    code, base = code_of(img, module)
    m = next((m for m in getattr(img, "modules", ()) if getattr(m, "name", None) == module), None)
    image, image_base = (img.read(m.base, len(m.image)), m.base) if m is not None and hasattr(m, "image") else (None, None)
    exports = {}
    for name, v in (getattr(img, "exports", None) or {}).items():
        if isinstance(v, int):
            exports[name] = v
        else:   # (nx_image.NxImage: (module, symbol))
            mod, sym = v
            if sym.get("type", "func") == "func":
                exports[name] = mod.base + sym["value"]
    return Space(code, base, image, image_base, exports)


class _Wait(Exception):
    """(locate(): this site needs another's function or point first)"""


class _Bad(Exception):
    """(locate(): this site does not resolve, and why)"""


def _sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def _adrp_page(w, pc):
    """An adrp's page (w an adrp: (w & 0x9f000000) == 0x90000000)"""
    return (pc & ~0xfff) + (_sx(((w >> 3) & 0x1ffffc) | ((w >> 29) & 3), 21) << 12)


def string_addresses(space, text):
    """The addresses of each NUL-terminated copy of text in the module's image, at the start of a string"""
    needle, out, at = text.encode("utf-8") + b"\0", set(), 0
    while True:
        at = space.image.find(needle, at)
        if at < 0:
            return out
        if at == 0 or space.image[at - 1] == 0:
            out.add(space.image_base + at)
        at += 1


def _string_adds(pcs_words, addresses):
    """The adds (pc) of adrp + add pairs, the add within the four instructions after the adrp, its source the adrp's
    register and the two making one of addresses. pcs_words: [(pc, word)] in address order, one function's or the code's"""
    if not addresses:
        return []
    pages = {a & ~0xfff for a in addresses}
    word = dict(pcs_words)
    out = []
    for pc, w in pcs_words:
        if (w & 0x9f000000) != 0x90000000 or _adrp_page(w, pc) not in pages:
            continue
        rd = w & 31
        for j in range(1, 5):
            w2 = word.get(pc + 4 * j)
            if w2 is None:
                break
            if (w2 & 0xffc00000) == 0x91000000 and (w2 >> 5) & 31 == rd and \
                    _adrp_page(w, pc) + ((w2 >> 10) & 0xfff) in addresses:
                out.append(pc + 4 * j)
                break
            if (w2 & 31) == rd:   # (the register written again before an add: not this adrp's address)
                break
    return out


def _code_pcs(space):
    """[(pc, word)] of the whole module's code (for the plain search; the numpy one is _string_refs')"""
    return [(space.base + 4 * i, int(w)) for i, w in enumerate(space.code)]


def _string_refs(space, text):
    """The adds in the whole module that make the address of text (a string of its image)"""
    addresses = string_addresses(space, text)
    if not addresses:
        return []
    if isinstance(space.code, (bytes, bytearray)):
        return _string_adds(_code_pcs(space), addresses)
    import numpy
    code = space.code
    pcs = numpy.arange(len(code), dtype=numpy.int64) * 4 + space.base
    adrp = numpy.flatnonzero((code & 0x9f000000) == 0x90000000)
    w = code[adrp].astype(numpy.int64)
    imm = ((w >> 3) & 0x1ffffc) | ((w >> 29) & 3)
    imm = numpy.where(imm & (1 << 20), imm - (1 << 21), imm)
    page = (pcs[adrp] & ~0xfff) + (imm << 12)
    keep = adrp[numpy.isin(page, numpy.array(sorted({a & ~0xfff for a in addresses}), dtype=numpy.int64))]
    pairs = []
    for i in keep:
        i = int(i)
        pairs += [(space.base + 4 * k, int(code[k])) for k in range(i, min(i + 5, len(code)))]
    return sorted(set(_string_adds(sorted(set(pairs)), addresses)))


def _callers(space, lifter, targets):
    """The bl instructions (pc) in the whole module whose callee, past PLT stubs (lifter.callee), is one of targets"""
    targets = set(targets)
    reach = set(targets) | {t for t in getattr(lifter, "plt", {}) if lifter.callee(t) in targets}
    if isinstance(space.code, (bytes, bytearray)):
        out = []
        for pc, w in _code_pcs(space):
            if (w & 0xfc000000) == 0x94000000 and pc + 4 * _sx(w & 0x3ffffff, 26) in reach:
                out.append(pc)
        return out
    import numpy
    code = space.code
    bl = numpy.flatnonzero((code & 0xfc000000) == 0x94000000)
    imm = (code[bl] & 0x3ffffff).astype(numpy.int64)
    imm = numpy.where(imm & (1 << 25), imm - (1 << 26), imm)
    to = space.base + 4 * bl.astype(numpy.int64) + 4 * imm
    hit = bl[numpy.isin(to, numpy.array(sorted(reach), dtype=numpy.int64))]
    return [space.base + 4 * int(i) for i in hit]


def holders(lifter, pc):
    """The functions the lift has the instruction at pc in (a function of its own, and any whose body runs into it)"""
    own = getattr(lifter, "holders_of", None)
    if own is not None:   # (a lifter that walks functions on demand: hooks.py check)
        return own(pc)
    return sorted(e for e, (b, _) in lifter.funcs.items() if pc in b)


def _body_words(body):
    return [(pc, body[pc][1]) for pc in sorted(body)]


def _words_at(words, body, pc):
    return all((pc + 4 * j) in body and body[pc + 4 * j][1] & mask == value for j, (value, mask) in enumerate(words))


def _calls_in(body, lifter, targets):
    return [pc for pc in sorted(body) if body[pc][0][0] == "bl" and lifter.callee(body[pc][0][1]) in targets]


def _vcalls_in(body, slot):
    """blr xN with ldr xN, [xM, #slot] in the four instructions before it (each in the function)"""
    out = []
    for pc in sorted(body):
        k = body[pc][0]
        if k[0] != "blr":
            continue
        want = 0xf9400000 | ((slot // 8) << 10) | k[1]
        for j in range(1, 5):
            prev = body.get(pc - 4 * j)
            if prev is None:
                break
            if prev[1] & 0xffc0001f == 0xf9400000 | k[1]:   # (the nearest load of xN: this slot or not)
                if prev[1] & 0xfffffc1f == want:
                    out.append(pc)
                break
    return out


def _matches(a, body, lifter, space, target_of):
    """Each instruction (pc) of the function's body the anchor's kind matches, in address order, before its slice and
    ordinal"""
    if a.kind == "words":
        return [pc + 4 * a.at for pc in sorted(body) if _words_at(a.words, body, pc)]
    if a.kind == "call":
        return _calls_in(body, lifter, target_of(a.target))
    if a.kind == "vcall":
        return _vcalls_in(body, a.target)
    return _string_adds(_body_words(body), string_addresses(space, a.target) if space is not None else set())


def _point(a, s, e, body, lifter, space, target_of, point_of, inner=False):
    """The instruction (pc) of the anchor a in f_<e> (body): its matches, kept after start and before end, the
    ordinal-th or the only one, moved by shift. _Bad naming what was found; _Wait for another site's point"""
    hits = _matches(a, body, lifter, space, target_of)
    lo = hi = None
    for end, which in ((a.start, "lo"), (a.end, "hi")):
        if end is None:
            continue
        if isinstance(end, str):
            at = point_of(end, e)
        else:
            at = _point(end, s, e, body, lifter, space, target_of, point_of, inner=True)
        if which == "lo":
            lo = at
        else:
            hi = at
    kept = [pc for pc in hits if (lo is None or pc > lo) and (hi is None or pc < hi)]
    where = lambda pcs: ", ".join("+%#x" % (pc - e) for pc in pcs[:4]) + (" ..." if len(pcs) > 4 else "")
    what = "%s%s" % ("an end of its slice, " if inner else "its point, ", a.describe())
    if a.of is not None and len(kept) != a.of:
        raise _Bad("%s: %d match%s in f_%08x%s, not the %d it expects" % (what, len(kept), "es" * (len(kept) != 1), e,
                                                                       " (%s)" % where(kept) if kept else "", a.of))
    if a.ordinal is not None:
        if a.ordinal >= len(kept):
            raise _Bad("%s: %d match%s in f_%08x%s, no number %d" % (what, len(kept), "es" * (len(kept) != 1), e,
                                                                    " (%s)" % where(kept) if kept else "", a.ordinal))
        pc = kept[a.ordinal]
    elif len(kept) != 1:
        raise _Bad("%s: %s in f_%08x%s" % (what, "found %d times" % len(kept) if kept else "not found", e,
                                           " (%s): an ordinal, a slice or more words pick one" % where(kept) if kept else
                                           " (%d place%s in the whole function: %s)" % (len(hits), "s" * (len(hits) != 1),
                                                                                        where(hits)) if hits else ""))
    else:
        pc = kept[0]
    pc += 4 * a.shift
    if pc not in body:
        raise _Bad("%s: shifted %+d to +%#x, not an instruction of f_%08x" % (what, a.shift, pc - e, e))
    return pc


def _passes(kind, value, e, body, labels, lifter, space, target_of):
    if kind == "call":
        return bool(_calls_in(body, lifter, target_of(value)))
    if kind == "string":
        return bool(_string_adds(_body_words(body), string_addresses(space, value) if space is not None else set()))
    if kind == "words":
        return any(_words_at(value, body, pc) for pc in body)
    n = len(body) if kind == "size" else len(set(labels) | {e})
    return value[0] <= n <= value[1]


def match_fingerprint(fp, lifter, space, target_of):
    """The one function of the lift that passes every test of the fingerprint. _Bad naming the candidates when several
    pass, or the nearest misses (the functions that fail one test, and which) when none does"""
    parts = fp.parts()
    places = []   # (the tests that find places in the whole module: calls, strings, words; the fewest first)
    for what, kind, value in parts:
        if kind == "call":
            pcs = _callers(space, lifter, target_of(value))
        elif kind == "string":
            pcs = _string_refs(space, value)
        elif kind == "words":
            pcs = find(value, space.code, space.base, limit=MOST_PLACES + 1)
        else:
            continue
        places.append((len(pcs), what, pcs))
    count, what, pcs = min(places, key=lambda p: p[0])
    if not pcs:
        raise _Bad("no function %s (the fingerprint's part found nowhere in the module)" % what)
    if count > MOST_PLACES:
        raise _Bad("its most specific part (%s) is in more than %d places: add a call, a string or words" % (
            what, MOST_PLACES))
    candidates = sorted({e for pc in pcs for e in holders(lifter, pc)})
    ok, missed = [], []
    for e in candidates:
        body, labels = lifter.funcs[e]
        failed = [w for w, kind, value in parts if not _passes(kind, value, e, body, labels, lifter, space, target_of)]
        (missed if failed else ok).append((e, failed))
    if len(ok) == 1:
        return ok[0][0]
    if ok:
        raise _Bad("the fingerprint matches %d functions (%s): add a test that tells them apart" % (
            len(ok), ", ".join("f_%08x" % e for e, _ in ok[:4])))
    missed.sort(key=lambda m: len(m[1]))
    raise _Bad("no function passes the fingerprint; nearest: %s" % "; ".join(
        "f_%08x fails %s" % (e, " and ".join(f)) for e, f in missed[:4]))


def locate(sites, lifter, found, space=None, log=None):
    """(after resolve(), with the lift's functions) Each site found only with the lift: its function by another site's
    (in) or by its fingerprint (alone, or checking what its signature found), its point by its anchor (Site.offset
    set from it). found: resolve()'s, to which each site's place is added as resolve() gives it (the entry, for a site
    with no signature). Each site's Site.how says how it was found. ResolveError naming every site that does not resolve
    exactly once, and why; a site that names one of those is reported with it"""
    code_sites = [s for s in sites if s.kind == "code"]
    by_name = {s.name: s for s in code_sites}
    entry, point, failed = {}, {}, {}
    for s in code_sites:
        if s.name in found:
            entry[s.name] = found[s.name] - s.signature_offset

    def target_of(name):
        if name in by_name:   # (a site's function)
            if name in failed:
                raise _Bad("it names %s, which does not resolve" % name)
            if name not in entry:
                raise _Wait(name)
            return {entry[name]}
        if FUNCTION.match(name):
            return {int(name[2:], 16)}
        a = (space.exports if space is not None else {}).get(name)
        if a is None:
            raise _Bad("no site, function (f_<address>) or exported symbol is named %s" % name)
        return {a}

    def point_of(name, e):
        if name in failed:
            raise _Bad("it names %s, which does not resolve" % name)
        if name not in point:
            raise _Wait(name)
        if entry[name] != e:
            raise _Bad("%s's point is in f_%08x, not this site's f_%08x" % (name, entry[name], e))
        return point[name]

    todo = list(code_sites)
    while todo:
        later = []
        for s in todo:
            try:
                e = entry.get(s.name)
                if s.signature is None and e is None:
                    if s.inside is not None:
                        if s.inside in failed:
                            raise _Bad("in %s's function, which does not resolve" % s.inside)
                        if s.inside not in entry:
                            raise _Wait(s.inside)
                        e = entry[s.inside]
                        s.how = "in %s's function" % s.inside
                    else:
                        e = match_fingerprint(s.fingerprint, lifter, space, target_of)
                        s.how = "fingerprint"
                    entry[s.name] = e
                elif e is None:
                    raise _Bad("its signature does not resolve")
                else:
                    if s.how is None:
                        s.how = "signature" if s.inside is None else "in %s's function" % s.inside
                    if s.fingerprint is not None and s.signature is not None and "fingerprint" not in s.how:
                        got = match_fingerprint(s.fingerprint, lifter, space, target_of)
                        if got != e:
                            raise _Bad("its signature finds f_%08x, its fingerprint f_%08x" % (e, got))
                        s.how += " and fingerprint"
                if e not in lifter.funcs:
                    raise _Bad("its function would be at %#x, where the lift found none" % e)
                body, _ = lifter.funcs[e]
                if s.signature is None:   # (a guard of a site found by signature is resolve()'s)
                    for off, words in s.guards or ():
                        if not _words_at(words, body, e + off):
                            raise _Bad("its guard at +%#x of f_%08x differs" % (off, e))
                if s.point is not None:
                    pc = _point(s.point, s, e, body, lifter, space, target_of, point_of)
                    s.offset = pc - e
                    s.how += "; point: %s" % s.point.describe()
                point[s.name] = e + (s.offset if s.at in AT_OFFSET else 0)
                if s.name not in found:
                    found[s.name] = e + s.signature_offset
            except _Wait:
                later.append(s)
            except _Bad as why:
                failed[s.name] = str(why)
        if len(later) == len(todo):   # (no progress: each waits on another of them)
            for s in later:
                failed[s.name] = "it waits on a site that waits on it (in, call, from or to in a cycle)"
            break
        todo = later
    if failed:
        raise ResolveError("hooks: %d site(s) of the table do not resolve exactly once in the lift, so the build stops (a "
                           "hook is never placed by guess):\n%s\nThe table needs the site found again "
                           "(docs/dev/reference/hooks.md)" % (len(failed), "\n".join(
                               "  %s: %s" % (s.name, failed[s.name]) for s in code_sites if s.name in failed)))
    return found


# ---- placement and emission -------------------------------------------------------------------------------------------
CALLBACK = ("extern volatile uint8_t hos_site_on_%(i)s; extern int (*volatile hos_site_fn_%(i)s)(Ctx *A64_NOESC);")
GOTO = "{goto}"   # (site_branch's and site_jump's texts: where the emit puts the transfer to the target)
COND = "{cond}"   # (site_allow's texts: where the emit puts the branch's own test)
THEN = "{then}"   # (site_allow's texts: the branch's own block, its transfer to its target)


def line(s, values=None):
    """The C of a site's hook at its point. A callback site: its flag byte tested, its callback called with the context, as its
    form asks (can_return: return when it says so; branch: take the branch, GOTO; replace: the opening of the if whose else
    is the instruction, closed by the emit). A rule: its template, with its value's symbol (values: host_values())"""
    if s.rule:
        ctype, regs, text = RULES[s.rule]
        sym = (values or {}).get(s.value, (None, None, "hos_value_" + ident(s.value)))[2]
        named = {a.split(":")[2]: a.split(":")[0][1:] for a in s.args if a.count(":") == 2}
        return text % dict(named, sym=sym, name=s.name)
    d = CALLBACK % {"i": s.ident}
    i, note = s.ident, "   /* (nx2/hooks.py: site %s) */" % s.name
    if s.at in ("branch", "jump"):
        return "    { %s if (hos_site_on_%s && hos_site_fn_%s(c)) { %s } }%s" % (d, i, i, GOTO, note)
    if s.at == "allow":
        return "{ %s if (%s && (!hos_site_on_%s || hos_site_fn_%s(c))) %s }%s" % (d, COND, i, i, THEN, note)
    if s.at == "replace":
        return "    { %s if (hos_site_on_%s) hos_site_fn_%s(c); else {%s" % (d, i, i, note)
    if s.can_return:
        return "    { %s if (hos_site_on_%s && hos_site_fn_%s(c)) return; }%s" % (d, i, i, note)
    return "    { %s if (hos_site_on_%s) hos_site_fn_%s(c); }%s" % (d, i, i, note)


REPLACE_END = "    } }"   # (closes a replace site's else, after the instruction's own C)


def successors(body, jt, pc):
    """Where control goes from the instruction at pc, inside the function (body: a64_lift's {pc: (kind, word)})"""
    k = body[pc][0]
    kind = k[0]
    if kind == "b":
        nxt = [k[1]]
    elif kind in ("bcond", "cbz", "tbz"):
        nxt = [pc + 4, k[1]]
    elif kind == "br":
        nxt = list(jt.get(pc, ()))
    elif kind in ("ret", "trap"):
        nxt = []
    else:   # (op, bl, blr, svc and the rest come back to the next instruction)
        nxt = [pc + 4]
    return [t for t in nxt if t in body]


def in_loop(body, jt, pc):
    """Whether pc can be reached again from itself inside the function: a hook there runs once per time round"""
    seen, todo = set(), successors(body, jt, pc)
    while todo:
        t = todo.pop()
        if t == pc:
            return True
        if t not in seen:
            seen.add(t)
            todo.extend(successors(body, jt, t))
    return False


def _table(lifter, name):
    t = getattr(lifter, name, None)
    if t is None:
        t = {}
        setattr(lifter, name, t)
    return t


def _add(table, key, text):
    table[key] = (table[key] + "\n" if key in table else "") + text


NEEDS = {"after": (("op",), "a plain instruction"), "replace": (("op", "bl", "blr"), "a plain instruction or a call"),
         "branch": (("bcond", "cbz", "tbz"), "a conditional branch"), "allow": (("bcond", "cbz", "tbz"), "a conditional branch"),
         "before": ((), "any instruction"), "jump": ((), "any instruction")}


CALLEE = "hos_site_callee"   # (host/game/sites.c: the function a replaced bl calls, for its callback; per thread)


def call_replaced(text, pc, callee=None):
    """a replace site's C for a call at pc: x30 set to the return address before the callback, as the call would set it; for
    a bl, callee (the function the lift calls there, past any PLT stub) in hos_site_callee, so the callback calls the
    game's function by what this build's code calls, never by an address written into the host"""
    tell = "" if callee is None else "%s = 0x%xULL; " % (CALLEE, callee)
    if callee is not None:
        text = text.replace("{ extern ", "{ extern _Thread_local uint64_t %s; extern " % CALLEE, 1)
    return text.replace(") hos_site_fn_", ") { c->x[30] = 0x%xULL; %shos_site_fn_" % (pc + 4, tell), 1).replace(
        "(c); else {", "(c); } else {", 1)


def place(sites, lifter, found, log=print, values=None):
    """Each resolved site checked against the lift and its hook recorded for the emit: Lifter.site_entry, site_return,
    after, site_before, site_replace, site_branch. found: resolve()'s; values: host_values(), for the rules.
    ResolveError naming each site that does not fit"""
    bad, lines = [], []
    for s in sites:
        if s.kind != "code":
            continue
        entry = found[s.name] - s.signature_offset
        name = "f_%08x" % entry
        if entry not in lifter.funcs:
            bad.append("  %s: its signature puts the function at %#x, where the lift found none" % (s.name, entry))
            continue
        if name != s.function:
            bad.append("  %s: its %s finds %s, the table names %s" % (s.name, (s.how or "signature").split(";")[0], name,
                                                                         s.function))
            continue
        body = lifter.funcs[entry][0]
        text = line(s, values)
        how = " [by %s]" % (s.how or "signature")
        if s.at in ("entry", "return"):
            _add(_table(lifter, "site_entry" if s.at == "entry" else "site_return"), entry, text)
            lines.append("hooks: %s at %s's %s%s%s" % (s.name, name, s.at, " (inline rule %s)" % s.rule if s.rule else "",
                                                      how))
            continue
        pc = entry + s.offset
        if pc not in body:
            bad.append("  %s: %s+%#x is not an instruction of the function" % (s.name, name, s.offset))
            continue
        kind = body[pc][0][0]
        kinds, what = NEEDS[s.at]
        if kinds and kind not in kinds:
            bad.append("  %s: %s+%#x is a %s, not %s: at = \"%s\" goes at one (docs/dev/reference/hooks.md)" % (
                s.name, name, s.offset, kind, what, s.at))
            continue
        holders = [e for e, (b, _) in lifter.funcs.items() if pc in b]   # (code the lift writes in each function it is in)
        if s.at == "jump":
            target = entry + s.to
            if target not in body:
                bad.append("  %s: %s+%#x, where it jumps, is not an instruction of the function" % (s.name, name, s.to))
                continue
            jumps = _table(lifter, "site_jump")
            if pc in jumps or pc in getattr(lifter, "site_before", {}):
                bad.append("  %s: %s+%#x has a jump or a before site already: one site before an instruction"
                           % (s.name, name, s.offset))
                continue
            lost = [e for e in holders if target not in lifter.funcs[e][0]]
            if lost:   # (the code is lifted in another function too, which does not have the target: no place to go)
                bad.append("  %s: %s+%#x is lifted in f_%08x too, which does not have %s+%#x, where it jumps" % (
                    s.name, name, s.offset, lost[0], name, s.to))
                continue
            jumps[pc] = (target, text)
            for e in holders:
                lifter.funcs[e][1].add(target)   # (the target a label of each function the code is lifted in)
            keep = getattr(lifter, "site_keep_flags", None)
            if keep is None:
                keep = lifter.site_keep_flags = set()
            keep.update(holders)
        elif s.at == "after":
            if pc in getattr(lifter, "site_replace", {}):
                bad.append("  %s: %s+%#x is replaced by another site, or has C after it (Lifter.after): one or the other"
                           % (s.name, name, s.offset))
                continue
            _add(lifter.after, pc, text)
        elif s.at == "before":
            if pc in getattr(lifter, "site_jump", {}):
                bad.append("  %s: %s+%#x has a jump site already: one site before an instruction" % (s.name, name, s.offset))
                continue
            _add(_table(lifter, "site_before"), pc, text)
        elif s.at == "branch":
            branches = _table(lifter, "site_branch")
            if pc in branches or pc in getattr(lifter, "site_allow", {}):
                bad.append("  %s: %s+%#x has a branch or an allow site already: one per branch" % (s.name, name, s.offset))
                continue
            branches[pc] = text
        elif s.at == "allow":
            allows = _table(lifter, "site_allow")
            if pc in allows or pc in getattr(lifter, "site_branch", {}):
                bad.append("  %s: %s+%#x has an allow or a branch site already: one per branch" % (s.name, name, s.offset))
                continue
            allows[pc] = text
        else:
            replaced = _table(lifter, "site_replace")
            if pc in replaced or pc in lifter.after:
                bad.append("  %s: %s+%#x is replaced by another site, or has C after it (Lifter.after): one or the other"
                           % (s.name, name, s.offset))
                continue
            callee = None
            if kind == "bl":
                callee = lifter.callee(body[pc][0][1])
                if callee not in lifter.entries or callee in (getattr(lifter, "setjmp_owner", None) or {}):
                    bad.append("  %s: %s+%#x calls %#x, which is not a function the lift calls plainly (no entry, or a setjmp "
                               "owner whose call takes a host setjmp): a replace site is not for it" % (s.name, name, s.offset,
                                                                                                    callee))
                    continue
            replaced[pc] = call_replaced(text, pc, callee) if kind in ("bl", "blr") else text
        lifter.no_local.update(holders)
        loop = in_loop(body, getattr(lifter, "jt", {}), pc) or (s.at == "jump" and s.to <= s.offset)   # (a jump back: a loop)
        # (a before site on the instruction after a call stands for C after the call only when nothing else reaches it)
        labelled = s.at == "before" and (pc - 4) in body and body[pc - 4][0][0] in ("bl", "blr") and any(
            pc in lifter.funcs[e][1] for e in holders)
        lines.append("hooks: %s %s %s+%#x%s%s%s%s%s" % (
            s.name, s.at, name, s.offset, " (inline rule %s)" % s.rule if s.rule else "",
            " (in a loop: it runs each time round, measure it)" if loop else "",
            " (WARNING: after a call, but a label: other paths reach it too, not only the call's return)" if labelled else "",
            " (code %d other function(s) share: hooked there too)" % (len(holders) - 1) if len(holders) > 1 else "", how))
    if bad:
        raise ResolveError("hooks: %d site(s) do not fit the lift:\n%s" % (len(bad), "\n".join(bad)))
    for x in lines:
        log(x)
    log(summary(sites))
    return len(lines)


def summary(sites):
    """The line after the placed sites: how many, each found exactly once, and how they were found"""
    ways = {}
    for s in sites:
        if s.kind == "code":
            how = s.how or "signature"
            key = "an anchor in the function" if "point:" in how else "a fingerprint" if "fingerprint" in how else \
                "another site's function" if how.startswith("in ") else "signature"
            ways[key] = ways.get(key, 0) + 1
    return "hooks: %d site(s), each found exactly once and placed (%s)" % (
        sum(ways.values()), ", ".join("%d by %s" % (n, k) for k, n in sorted(ways.items(), key=lambda kv: -kv[1])))


def host_sites(path=SITES_DEF):
    """{ident: name} of the sites the host gives a flag and a slot (host/game/sites.def's HOS_SITE lines)"""
    if not os.path.isfile(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return {i: n for i, n in re.findall(r'^HOS_SITE(?:_ENGINE)?\((\w+),\s*"([^"]+)"', f.read(), re.M)}


def engine_sites(path=SITES_DEF):
    """The names of the sites the engine's own features own (host/game/sites.def's HOS_SITE_ENGINE lines: on from the start,
    calling the feature's C), None when there is no list to read"""
    if not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as f:
        return set(re.findall(r'^HOS_SITE_ENGINE\(\w+,\s*"([^"]+)"', f.read(), re.M))


def outcome_sites(path=SITES_DEF):
    """{ident: name} of host/game/sites.def's HOS_SITE_OUTCOME lines: the sites that change the game's outcome on a worker
    thread, which the host refuses a callback set at run time (hos_site_add, hos_site_set)"""
    if not os.path.isfile(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return dict(re.findall(r'^HOS_SITE_OUTCOME\((\w+),\s*"([^"]+)"\)', f.read(), re.M))


def host_values(path=SITES_DEF):
    """{name: (ident, C type, symbol)} of the values the host gives the rules (host/game/sites.def's HOS_VALUE lines)"""
    if not os.path.isfile(path):
        return {}
    with open(path, encoding="utf-8") as f:
        return {n: (i, t, sym) for i, n, t, sym in
                re.findall(r'^HOS_VALUE\((\w+),\s*"([^"]+)",\s*(\w+),\s*(\w+)\)', f.read(), re.M)}


def apply(lifter, img, build_id, game=GAME, host_def=SITES_DEF, log=print):
    """(nx2/lift.py, the standalone lift, after discovery) The build's table read, resolved and placed. Returns how many
    hooks were placed; 0, and nothing changed, with no table or no sites"""
    try:
        sites = load(build_id, game, host_def)
    except TableError as e:
        raise ResolveError("hooks: %s" % e) from None
    if not sites:
        log("hooks: %s" % ("no site table for build %s" % build_id if sites is None else "the site table has no sites"))
        return 0
    slots, values = host_sites(host_def), host_values(host_def)
    missing = [s.name for s in sites if not s.rule and slots.get(s.ident) != s.name]
    if missing:
        raise ResolveError("hooks: host/game/sites.def has no HOS_SITE line for %s: the game would not link"
                           % ", ".join(missing))
    wrong = ["%s (%s)" % (s.name, s.value) for s in sites if s.rule and
             (s.value not in values or values[s.value][1] != RULES[s.rule][0])]
    if wrong:
        raise ResolveError("hooks: host/game/sites.def has no HOS_VALUE line of the rule's type for %s: the game would not "
                           "link" % ", ".join(wrong))
    listed = outcome_sites(host_def)
    decides = {s.ident: s.name for s in sites if s.rule is None and s.thread == "worker"
               and (s.at in OUTCOME_FORMS or s.can_return)}
    if listed != decides:   # (the host refuses run-time callbacks on these: one missing would take one)
        raise ResolveError("hooks: host/game/sites.def's HOS_SITE_OUTCOME lines are not the table's sites that change the "
                           "game's outcome on a worker thread: missing %s; not such a site %s" % (
                               ", ".join(sorted(n for i, n in decides.items() if listed.get(i) != n)) or "none",
                               ", ".join(sorted(n for i, n in listed.items() if decides.get(i) != n)) or "none"))
    later = [s.name for s in sites if s.kind == "vslot"]
    if later:
        raise ResolveError("hooks: %s: vslot sites are part of the format but not implemented yet: take them out of the "
                           "table for now" % ", ".join(later))
    by_module = {}
    for s in sites:
        by_module.setdefault(s.module, []).append(s)
    found = {}
    for module, group in sorted(by_module.items()):
        code, base = code_of(img, module)
        found.update(resolve(group, code, base))
        # (the anchors and fingerprints, over the lift's functions; the module's image and symbols read only for them)
        locate(group, lifter, found, space_of(img, module) if any(s.needs_lift or s.fingerprint for s in group) else None)
    return place(sites, lifter, found, log, values)


# ---- the ExeFS patch mods -------------------------------------------------------------------------------------------------
def guarded(s, at, entry=None):
    """The word indexes a site needs as they are, its signature found at word index at (None: a site with no signature,
    its function's entry at word index entry): the signature's words, its guards' and the instruction its hook goes at (the
    function's first for entry and return; not known for a point by an anchor, which the lift finds)"""
    if entry is None:
        entry = at - s.signature_offset // 4
    out = set(range(at, at + len(s.signature))) if at is not None else set()
    if s.offset is not None:
        out.add(entry + (s.offset // 4 if s.at in AT_OFFSET else 0))
    for off, words in s.guards or ():
        out |= set(range(entry + off // 4, entry + off // 4 + len(words)))
    if s.at == "jump":
        out.add(entry + s.to // 4)   # (where it jumps to)
    return out


def patch_clashes(build_id, code, base, files, game=GAME):
    """The ExeFS patch mods' files that would stop a site of the build's table resolving, or change the code its hook goes at:
    [(the file's index in files, the site's name, why)]. code: main's code as the game ships it (bytes from offset base, in
    the offsets the writes use: nx2/exefs_patches.py's, main's image); files: each file's writes, [[offset, byte], ...].
    Each file is checked on its own against the shipped code: a write into a word the site needs, or one that makes its
    signature match a second place. A site the shipped code does not resolve is the lift's to report, not a mod's, and so
    are what only the lift finds (a point by an anchor, a function by its fingerprint alone): the words of those the lift
    checks itself. (nx2/exefs_patches.py collect refuses such a file, naming the site; files that only clash together stop
    the lift)"""
    sites = [s for s in (load(build_id, game) or []) if s.kind == "code"]
    if not sites or not any(files):
        return []
    words = words_of(code)
    n = len(code) // 4
    placed, entries = [], {}
    for s in sites:
        if s.signature is None:
            continue
        hits = find(s.signature, words, 0)
        if len(hits) == 1:
            at = hits[0] // 4
            entries[s.name] = at - s.signature_offset // 4
            placed.append((s, at, entries[s.name], guarded(s, at)))
    for s in sites:   # (in another site's function: that function's entry, the other's signature's)
        if s.inside is not None and s.inside in entries:
            e = entries[s.inside]
            placed.append((s, None, e, guarded(s, None, e)))
    out = []
    for i, writes in enumerate(files):
        new = {}
        for off, byte in writes or ():
            k = off - base
            if 0 <= k < 4 * n:
                w = new.get(k // 4, int(words[k // 4]))
                shift = 8 * (k % 4)
                new[k // 4] = (w & ~(0xff << shift)) | ((byte & 0xff) << shift)
        new = {k: w for k, w in new.items() if w != int(words[k])}   # (bytes written as they were change nothing)
        if not new:
            continue
        for s, at, e, need in placed:
            hit = sorted(need & set(new))
            if hit:
                out.append((i, s.name, "it changes %s+%#x, the code the site is found by or hooked at" % (
                    s.function, 4 * (hit[0] - e))))
                continue
            if at is None:
                continue
            starts = {k - j for k in new for j in range(len(s.signature))}
            if any(0 <= t and t + len(s.signature) <= n and all(
                    new.get(t + j, int(words[t + j])) & mask == value for j, (value, mask) in enumerate(s.signature))
                   for t in starts if t != at):
                out.append((i, s.name, "it makes the site's signature match a second place, so the site cannot be found"))
    return out


_installed = False


def install():
    """Wrap the lifter's emit: a function with an entry site starts with its hook, after the head and before anything of the
    function's own (its locals, a goto to its entry); a function with a return site is written as f_1<address>, under a
    wrapper f_<address> that calls it and then the hook. Once, at nx2/lift.py's module level, so the emit's new processes
    wrap it the same way (nx2/chunks.py _identities); the tables are among those sent to them (chunks.EMIT_TABLES). A
    function with neither is written as before, byte for byte"""
    global _installed
    if _installed:
        return
    _installed = True
    import a64_lift
    base_emit_function = a64_lift.Lifter.emit_function

    def emit_function(self, e, texts):
        text, refs = base_emit_function(self, e, texts)
        hook = (getattr(self, "site_entry", None) or {}).get(e)
        if hook is not None:
            text = splice_entry(text, e, hook)
        hook = (getattr(self, "site_return", None) or {}).get(e)
        if hook is not None:
            text = wrap_return(text, e, hook)
        return text, refs

    a64_lift.Lifter.emit_function = emit_function


def head_of(e):
    return "void f_%08x(Ctx *__restrict A64_NOESC c) {\n" % e


def splice_entry(text, e, hook):
    """text (one lifted function, as the emit returns it) with hook as the first lines of f_<e>'s body"""
    head = head_of(e)
    at = text.index(head) + len(head)
    return text[:at] + hook + "\n" + text[at:]


def inner_name(e):
    """The name a function with a return site is lifted under: f_1<address>, 9 hex digits (no guest function has that
    name, and the other tools take it for a function of its own: nx2/split_giants.py, a64_lift.mark_groups)"""
    return "f_1%08x" % e


def wrap_return(text, e, hook):
    """text with f_<e> lifted as inner_name(e), after a wrapper f_<e> that calls it and then runs hook: every way out of
    the function (a ret, a tail call, an indirect jump) comes back to the wrapper. The wrapper first, so what was before
    the head (a name's comment) stays before it"""
    head = head_of(e)
    at = text.index(head)
    inner = inner_name(e)
    wrapper = (head + "    { extern void %s(Ctx *A64_NOESC); %s(c); }\n" % (inner, inner) + hook + "\n}\n")
    return text[:at] + wrapper + head.replace("f_%08x(" % e, inner + "(", 1) + text[at + len(head):]


class FileImage:
    """(hooks.py check) What a64_lift.Lifter's walk reads of the image, from the files an earlier lift wrote (image.bin,
    image.json, functions.json in its image folder): the game's code on this PC, read here and sent nowhere"""

    def __init__(self, image_dir):
        import json
        with open(os.path.join(image_dir, "image.json"), encoding="utf-8") as f:
            self.meta = json.load(f)
        with open(os.path.join(image_dir, "image.bin"), "rb") as f:
            self.mem = f.read()
        self.base = self.meta["base"]
        self.text = [(s["addr"], s["addr"] + s["size"], m["name"]) for m in self.meta["modules"] for s in m["segments"]
                     if s["name"] == ".text"]
        path = os.path.join(image_dir, "functions.json")
        self.entries = set()
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                self.entries = {int(k, 16) for k in json.load(f)}
        self.hooks = {h["addr"]: h["c"] for h in self.meta.get("hooks", ())}
        self.entries |= set(self.hooks)
        self.names, self.eh_starts = {}, None
        self.exports = dict(self.meta.get("exports", {}))

    def in_code(self, a):
        return not a & 3 and any(lo <= a < hi for lo, hi, _ in self.text)

    def word(self, a):
        return int.from_bytes(self.mem[a - self.base:a - self.base + 4], "little")

    def read(self, a, n):
        if not (self.base <= a and a + n <= self.base + len(self.mem)):
            raise ValueError("read outside the image: %#x" % a)
        return self.mem[a - self.base:a - self.base + n]

    def module(self, name):
        return next(m for m in self.meta["modules"] if m["name"] == name)

    def space(self, name="main"):
        m = self.module(name)
        lo, hi, _ = next(t for t in self.text if t[2] == name)
        return Space(self.read(lo, hi - lo), lo, self.read(m["base"], m["size"]), m["base"], self.exports)


class WalkingLifter:
    """(hooks.py check) The lift's functions, each walked by a64_lift.Lifter.walk when it is first asked for (the lift
    walks every function; a check needs only a few). Its bodies are the lift's but for jump tables the lift finds only
    through another function's: the lift itself is what decides"""

    def __init__(self, img):
        if HERE not in sys.path:   # (python -I leaves the script's own folder off the path)
            sys.path.insert(0, HERE)
        import kit  # noqa: F401  (a64-kit on the path)
        import a64_lift
        self.img, self.L = img, a64_lift.Lifter(img)
        self.entries, self.plt = self.L.entries, {}
        self.sorted = sorted(img.entries)

        class Funcs(dict):
            def __missing__(d, e):
                if e not in self.entries:
                    raise KeyError(e)
                d[e] = self.L.walk(e)
                return d[e]

            def __contains__(d, e):
                return e in self.entries

        self.funcs = Funcs()

    def callee(self, t):
        hit = self.L.plt_target(t)
        return hit[0] if hit else t

    def holders_of(self, pc):
        import bisect
        i = bisect.bisect_right(self.sorted, pc)
        return sorted(e for e in self.sorted[max(0, i - 8):i] if pc in self.funcs[e][0])


def check(image_dir, build_id=None, game=GAME, log=print):
    """Each site of the image's build found as the lift finds it, in the image an earlier lift wrote, and a line per site:
    its function, form, point and how it was found. 0 when every site resolves exactly once"""
    img = FileImage(image_dir)
    main_mod = img.module("main")
    build_id = build_id or main_mod["build_id"]
    try:
        sites = load(build_id, game)
    except TableError as e:
        log("hooks: %s" % e)
        return 1
    if sites is None:
        log("hooks: no site table for build %s" % build_id)
        return 1
    code = [s for s in sites if s.kind == "code"]
    space = img.space("main")
    try:
        found = resolve(code, space.code, space.base)
        lifter = WalkingLifter(img)
        locate(code, lifter, found, space)
    except ResolveError as e:
        log(str(e))
        return 1
    width = max(len(s.name) for s in code)
    for s in code:
        e = found[s.name] - s.signature_offset
        ok = "f_%08x" % e == s.function
        log("%-*s  f_%08x %-8s%-9s  by %s%s" % (width, s.name, e, s.at, " +%#x" % s.offset if s.at in AT_OFFSET else "",
                                                 s.how, "" if ok else "  (the table names %s)" % s.function))
    log(summary(code))
    return 0 if all("f_%08x" % (found[s.name] - s.signature_offset) == s.function for s in code) else 1


REVIEW_NOTE = ("/* Lifted C of the game's code, for review on this PC only: never commit, attach or post it (CONTRIBUTING.md, "
               "the rule with no exceptions). */\n")
MARK = re.compile(r"\(nx2/hooks\.py: (?:site|rule) ([A-Za-z0-9.]+)\)")
HEAD = re.compile(r"^(?:static )?void (\w+)\(Ctx \*__restrict A64_NOESC c\) \{$", re.M)   # (f_<address>, f_1<address>,
# or a name a text patch gave the function: nx2/oot_patches.py's gameplay HUD wrapper)


def review(gen, out, sites=None, log=print):
    """Each hooked function's lifted C from a lift's gen/ folder, written to out/<site>.c with each of the site's lines
    marked (>>> above it), and out/index.txt: what a reviewer reads to see a hook in place. A return site's file has its
    wrapper and the function under it. Local: out is under work/ (not committed). Returns how many sites were written"""
    funcs = {}   # (name: (its text, the sites marked in it))
    for f in sorted(os.listdir(gen)):
        if not f.endswith(".c"):
            continue
        with open(os.path.join(gen, f), encoding="utf-8", errors="replace") as src:
            text = src.read()
        if "nx2/hooks.py: " not in text:
            continue
        for m in HEAD.finditer(text):
            end = text.find("\n}\n", m.end())
            body = text[m.start():end + 3 if end >= 0 else len(text)]
            names = set(MARK.findall(body))
            if names or re.match(r"f_1[0-9a-f]{8}$", m.group(1)):
                funcs[m.group(1)] = (body, names)
    by_site = {}
    for fn, (body, names) in funcs.items():
        for n in names:
            by_site.setdefault(n, []).append(fn)
    want = {s.name: s for s in sites} if sites else {}
    os.makedirs(out, exist_ok=True)
    index = [REVIEW_NOTE.strip(), ""]
    for name in sorted(set(by_site) | set(want)):
        fns = sorted(by_site.get(name, ()))
        s = want.get(name)
        if not fns:
            index.append("%s: NOT IN THE LIFTED C" % name)
            continue
        extra = ["f_1" + fn[2:] for fn in fns if "f_1" + fn[2:] in funcs and not fn.startswith("f_1")]
        parts = [REVIEW_NOTE, "/* site %s%s: %s */\n" % (name, " (%s, %s)" % (s.at, s.how or "") if s else "",
                                                       ", ".join(fns + extra))]
        for fn in fns + extra:
            lines = []
            for l in funcs[fn][0].splitlines():
                if "(nx2/hooks.py: site %s)" % name in l or "(nx2/hooks.py: rule %s)" % name in l:
                    lines.append("/* >>> site %s >>> */" % name)
                lines.append(l)
            parts.append("\n".join(lines) + "\n\n")
        with open(os.path.join(out, name + ".c"), "w", encoding="utf-8") as f:
            f.write("".join(parts))
        index.append("%s: %s" % (name, ", ".join(fns + extra)))
    with open(os.path.join(out, "index.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(index) + "\n")
    log("hooks: %d site(s)' functions written to %s (index.txt; lifted C, local only)" % (len(index) - 2, out))
    return len(index) - 2


def main(argv=None):
    """python -I nx2/hooks.py [check] [--image <work>/sa/image] [--signature "<words>"]: each site of the image's build's
    table found as the lift finds it, in the image an earlier lift wrote (image.bin, image.json and functions.json, the
    game's code on this PC: nothing is sent anywhere), a line per site; or one signature's places. python -I nx2/hooks.py
    review [--gen <work>/sa/gen] [--out <work>/sa/sites-review]: each hooked function's lifted C, its sites marked, for
    review on this PC. What adding a site needs (docs/dev/reference/hooks.md)"""
    import argparse
    argv = list(sys.argv[1:] if argv is None else argv)
    what = argv.pop(0) if argv and argv[0] in ("check", "review") else "check"
    p = argparse.ArgumentParser(prog="hooks.py " + what, description=main.__doc__)
    p.add_argument("--image", default=os.path.join(ROOT, "work", "sa", "image"))
    if what == "review":
        p.add_argument("--gen", default=os.path.join(ROOT, "work", "sa", "gen"))
        p.add_argument("--out", default=os.path.join(ROOT, "work", "sa", "sites-review"))
        a = p.parse_args(argv)
        build = None
        meta = os.path.join(a.image, "image.json")
        if os.path.isfile(meta):
            import json
            with open(meta, encoding="utf-8") as f:
                build = next((m["build_id"] for m in json.load(f)["modules"] if m["name"] == "main"), None)
        sites = load(build) if build else None
        review(a.gen, a.out, sites)
        return 0
    p.add_argument("--signature", help="look for these words (8 hex digits each, ? or /mask) instead of the table's sites")
    a = p.parse_args(argv)
    if a.signature:
        img = FileImage(a.image)
        space = img.space("main")
        hits = find(parse_signature(a.signature), space.code, space.base, limit=32)
        print("%d place(s)%s: %s" % (len(hits), " (or more)" if len(hits) >= 32 else "",
                                     " ".join("%#x" % h for h in hits) or "none"))
        return 0 if len(hits) == 1 else 1
    return check(a.image)


if __name__ == "__main__":
    sys.exit(main())
