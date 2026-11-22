"""(longshot) The hook compiler: the game's site table (host/game/sites/<build id>/sites.toml) read, each site found in the game's code by
its signature, and its hook emitted into the lifted C as part of code generation. docs/dev/reference/hooks.md has the format, how to add
a site, and what a site costs.

A site names a function and a point in it, the shape of its hook (event, filter, data rule), its typed arguments by register,
the thread it is reached on and a signature: a few masked instruction words. At lift time (nx2/lift.py, the standalone lift):

  - read_table(): the table, checked whole before anything is placed. A table that does not follow the format stops the lift
    with the file, the site and what is wrong (a branch, allow, jump, replace or can_return site on a worker thread that
    is not an engine feature's, by host/game/sites.def, among them). No table for the build, or a table with no sites, places
    nothing: the lifted C is then byte for byte what it was without this module (parity gate 1).
  - resolve(): each site's signature looked for in the module's code (main's .text, after the mods' ExeFS patches are
    written into it, as the lift translates it). A site whose signature matches anywhere but exactly once stops the lift,
    naming the site and the places found: a hook is never placed by guess.
  - place(): the site checked against the lift (the function the signature names is one the lift found and is the one the
    table names; the instruction at a point inside the function is of the kind its form needs) and its hook recorded in a
    table the lifter's emit reads. Nothing matches the lifted text.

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
- after: after the plain instruction at offset (the kit's own Lifter.after, as nx2/oot_wide.py uses).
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

patch_clashes() is M2's check of the mods' ExeFS patches (nx2/exefs_patches.py collect): a patch file that writes the
code a site is found by, or makes its signature match a second place, is refused, named with the site.

A second kind of site, "vslot" (a virtual method's slot in a vtable, resolved as data per build: the Modding API plan's S3),
is part of the format and checked by the reader, and stops the lift with a note that it is not implemented yet.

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
GAME = os.path.join(ROOT, "host", "game", "sites")   # (host/game/sites/<build id>/sites.toml: in host/, which every builder carries)
SITES_DEF = os.path.join(ROOT, "host", "game", "sites.def")   # (the host's flag and slot for each site)
TABLE = "sites.toml"
FORMAT = 1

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
# such a site is the engine's own feature's (a HOS_SITE_ENGINE line) or an inline data rule, never a callback a mod's service sets: a
# script reaches one only through a data rule or a serial filter, docs/dev/reference/hooks.md#who-may-change-the-outcome)
OUTCOME_FORMS = ("branch", "allow", "jump", "replace")

CODE_KEYS = {"name", "kind", "doc", "function", "at", "offset", "signature", "signature_offset", "shape", "thread", "args",
             "returns", "module", "can_return", "rule", "value", "to", "guards"}
VSLOT_KEYS = {"name", "kind", "doc", "vtable", "slot", "function", "shape", "thread", "args", "returns", "module"}
TOP_KEYS = {"format", "build", "site"}


class TableError(ValueError):
    """A site table that does not follow the format: the message names the file and the site"""


class ResolveError(SystemExit):
    """A site that does not resolve exactly once, or does not fit the lift: the message names the site"""


class Site:
    """One checked site of a table"""
    __slots__ = ("name", "kind", "doc", "function", "at", "offset", "signature", "signature_offset", "shape", "thread",
                 "args", "returns", "module", "vtable", "slot", "can_return", "rule", "value", "to", "guards")

    def __init__(self, **kw):
        for k in self.__slots__:
            setattr(self, k, kw.get(k))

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
    if at not in AT_OFFSET:
        if "offset" in raw:
            raise ValueError("offset is for at = %s" % " / ".join('"%s"' % f for f in AT_OFFSET))
        offset = 0
    else:
        offset = _int(raw.get("offset"), "offset (from the function's entry to the instruction of the site)", 4)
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
    signature = raw.get("signature")
    try:
        signature = parse_signature(signature)
    except ValueError as e:
        raise ValueError("signature: %s" % e) from None
    sig_at = raw.get("signature_offset", 0)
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
                         "HOS_SITE_ENGINE line in host/game/sites.def) or an inline data rule, never a mod's callback (a "
                         "HOS_SITE line); a mod reaches it through a data rule or a filter on the serial thread "
                         "(docs/dev/reference/hooks.md, who may change the outcome)" % ("can_return" if can_return else 'at = "%s"' % at))
    return Site(name=name, kind=kind, doc=doc, function=function, at=at, offset=offset, signature=signature,
                signature_offset=sig_at, shape=shape, thread=thread, args=args, returns=returns, module=module,
                can_return=can_return, rule=rule, value=value, to=to, guards=tuple(guards))


def parse_table(text, where="sites.toml", build_id=None, engine=None):
    """A table's text checked whole: its sites, in order. TableError naming where and the site for the first fault.
    engine: check_site's (the engine's own sites' names), None to leave that rule out"""
    if tomllib is None:
        raise TableError("%s: reading it needs Python 3.11 or newer (tomllib)" % where)
    try:
        doc = tomllib.loads(text)
    except tomllib.TOMLDecodeError as e:
        raise TableError("%s: not TOML: %s" % (where, e)) from None
    unknown = set(doc) - TOP_KEYS
    if unknown:
        raise TableError("%s: unknown key%s %s" % (where, "s" * (len(unknown) > 1), ", ".join(sorted(unknown))))
    if doc.get("format") != FORMAT:
        raise TableError("%s: format = %d expected, found %r" % (where, FORMAT, doc.get("format")))
    build = doc.get("build")
    if not isinstance(build, str) or not BUILD.match(build):
        raise TableError("%s: build: the game build's id, 40 lower-case hex digits" % where)
    if build_id is not None and build != build_id.lower():
        raise TableError("%s: build %s, the folder's is %s" % (where, build, build_id.lower()))
    raw = doc.get("site", [])
    if not isinstance(raw, list):
        raise TableError("%s: site is an array of tables ([[site]])" % where)
    sites, seen = [], {}
    for i, r in enumerate(raw):
        label = r.get("name") if isinstance(r, dict) and isinstance(r.get("name"), str) else "#%d" % (i + 1)
        try:
            s = check_site(r, engine)
        except ValueError as e:
            raise TableError("%s: site %s: %s" % (where, label, e)) from None
        if s.ident in seen:
            raise TableError("%s: site %s: its name is taken (by %s)" % (where, s.name, seen[s.ident]))
        seen[s.ident] = s.name
        sites.append(s)
    return sites


def table_path(build_id, game=GAME):
    return os.path.join(game, build_id.lower(), TABLE)


def load(build_id, game=GAME, host_def=SITES_DEF):
    """The build's sites, or None when the repository has no table for it (an unsupported build: nothing is placed). The id
    may come padded to 64 digits (an NSO header's: nx2/exefs_patches.py). host_def: the host's list, whose engine sites
    may change the outcome on a worker thread (check_site)"""
    build_id = (build_id or "").lower()[:40]
    path = table_path(build_id, game)
    if not build_id or not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as f:
        return parse_table(f.read(), os.path.relpath(path, os.path.dirname(game)).replace(os.sep, "/"), build_id,
                           engine_sites(host_def))


def tables_hash(game=GAME):
    """(nx2/make_game.py lift_key) every table's path and contents, hashed: a table changed lifts again, the same tables do
    not. Every build's table is in it (a handful of small files), so the key needs no build id"""
    h = hashlib.sha1(b"sites", usedforsecurity=False)
    if os.path.isdir(game):
        for d in sorted(os.listdir(game)):
            path = os.path.join(game, d, TABLE)
            if os.path.isfile(path):
                with open(path, "rb") as f:
                    h.update(("%s/%s" % (d, TABLE)).encode() + bytes(1) + hashlib.sha1(f.read(), usedforsecurity=False).digest())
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


def resolve(sites, code, base):
    """{site name: the address of its signature's first word}, each found exactly once in code (from address base).
    ResolveError naming every site that is not, with the places found"""
    out, bad = {}, []
    code = words_of(code)
    for s in sites:
        if s.kind != "code":
            continue
        hits = find(s.signature, code, base)
        if len(hits) == 1:
            entry = hits[0] - s.signature_offset
            off = next((off for off, words in (s.guards or ()) if not matches(words, code, base, entry + off)), None)
            if off is not None:   # (code elsewhere in the function the callback relies on: a register, a stack slot)
                bad.append("  %s: found at %#x, but its guard at +%#x of the function differs" % (s.name, hits[0], off))
                continue
            out[s.name] = hits[0]
        else:
            bad.append("  %s: %s" % (s.name, "not found" if not hits else "found %s%d times (%s)" % (
                "at least " if len(hits) >= 8 else "", len(hits), ", ".join("%#x" % a for a in hits[:4]))))
    if bad:
        raise ResolveError("hooks: %d site(s) of the table do not resolve exactly once, so the build stops (a hook is never "
                           "placed by guess):\n%s\nThe signature is the code the hook expects; this game's code differs there. "
                           "The mods' ExeFS patches are written into the code first: one that stops a site on its own is refused "
                           "before the lift (nx2/exefs_patches.py, its kind \"refused\"), so here it is several together, or "
                           "none: turn the code mods off and build again to tell. Otherwise the table needs the site found "
                           "again (docs/dev/reference/hooks.md)" % (len(bad), "\n".join(bad)))
    return out


def code_of(img, module="main"):
    """(bytes of the module's code, its first address) of an nx2/image.py EdenImage, as the lift reads it: after the mods'
    ExeFS patches"""
    import nx_image
    lo, hi = next((lo, hi) for lo, hi, name in img.code if name == module)
    start = lo - nx_image.MAIN_BASE
    return bytes(img.mem[start:start + (hi - lo)]), lo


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
            bad.append("  %s: its signature finds %s, the table names %s" % (s.name, name, s.function))
            continue
        body = lifter.funcs[entry][0]
        text = line(s, values)
        if s.at in ("entry", "return"):
            _add(_table(lifter, "site_entry" if s.at == "entry" else "site_return"), entry, text)
            lines.append("hooks: %s at %s's %s%s" % (s.name, name, s.at, " (inline rule %s)" % s.rule if s.rule else ""))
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
        lines.append("hooks: %s %s %s+%#x%s%s%s%s" % (
            s.name, s.at, name, s.offset, " (inline rule %s)" % s.rule if s.rule else "",
            " (in a loop: it runs each time round, measure it)" if loop else "",
            " (WARNING: after a call, but a label: other paths reach it too, not only the call's return)" if labelled else "",
            " (code %d other function(s) share: hooked there too)" % (len(holders) - 1) if len(holders) > 1 else ""))
    if bad:
        raise ResolveError("hooks: %d site(s) do not fit the lift:\n%s" % (len(bad), "\n".join(bad)))
    for x in lines:
        log(x)
    return len(lines)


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
        sites = load(build_id, game)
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
    later = [s.name for s in sites if s.kind == "vslot"]
    if later:
        raise ResolveError("hooks: %s: vslot sites are part of the format but not implemented yet (the Modding API plan's "
                           "S3, M3's trampolines): take them out of the table for now" % ", ".join(later))
    by_module = {}
    for s in sites:
        by_module.setdefault(s.module, []).append(s)
    found = {}
    for module, group in sorted(by_module.items()):
        code, base = code_of(img, module)
        found.update(resolve(group, code, base))
    return place(sites, lifter, found, log, values)


# ---- the mods' ExeFS patches (M2 piece 5) -----------------------------------------------------------------------------
def guarded(s, at):
    """The word indexes a site needs as they are, its signature found at word index at: the signature's words, its guards'
    and the instruction its hook goes at (the function's first for entry and return)"""
    entry = at - s.signature_offset // 4
    point = entry + (s.offset // 4 if s.at in AT_OFFSET else 0)
    out = set(range(at, at + len(s.signature))) | {point}
    for off, words in s.guards or ():
        out |= set(range(entry + off // 4, entry + off // 4 + len(words)))
    if s.at == "jump":
        out.add(at - s.signature_offset // 4 + s.to // 4)   # (where it jumps to)
    return out


def patch_clashes(build_id, code, base, files, game=GAME):
    """The mods' patch files that would stop a site of the build's table resolving, or change the code its hook goes at:
    [(the file's index in files, the site's name, why)]. code: main's code as the game ships it (bytes from offset base, in
    the offsets the writes use: nx2/exefs_patches.py's, main's image); files: each file's writes, [[offset, byte], ...].
    Each file is checked on its own against the shipped code: a write into a word the site needs, or one that makes its
    signature match a second place. A site the shipped code does not resolve is the lift's to report, not a mod's.
    (nx2/exefs_patches.py collect refuses such a file, naming the site; files that only clash together stop the lift)"""
    sites = [s for s in (load(build_id, game) or []) if s.kind == "code"]
    if not sites or not any(files):
        return []
    words = words_of(code)
    n = len(code) // 4
    placed = []
    for s in sites:
        hits = find(s.signature, words, 0)
        if len(hits) == 1:
            at = hits[0] // 4
            placed.append((s, at, guarded(s, at)))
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
        for s, at, need in placed:
            hit = sorted(need & set(new))
            if hit:
                out.append((i, s.name, "it changes %s+%#x, the code the site is found by or hooked at" % (
                    s.function, 4 * (hit[0] - (at - s.signature_offset // 4)))))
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


def main(argv=None):
    """python -I nx2/hooks.py [--image <work>/sa/image] [--signature "<words>"]: each site of the image's build's table found
    in the image an earlier lift wrote (image.bin and image.json, the game's code on this PC: nothing is sent anywhere),
    or one signature's places, without a lift. What adding a site needs (docs/dev/reference/hooks.md)"""
    import argparse
    import json
    p = argparse.ArgumentParser(description=main.__doc__)
    p.add_argument("--image", default=os.path.join(ROOT, "work", "sa", "image"))
    p.add_argument("--signature", help="look for these words (8 hex digits each, ? or /mask) instead of the table's sites")
    a = p.parse_args(argv)
    with open(os.path.join(a.image, "image.json"), encoding="utf-8") as f:
        meta = json.load(f)
    main_mod = next(m for m in meta["modules"] if m["name"] == "main")
    text = next(s for s in main_mod["segments"] if s["name"] == ".text")
    with open(os.path.join(a.image, "image.bin"), "rb") as f:
        f.seek(text["addr"] - meta["base"])
        code = words_of(f.read(text["size"]))
    if a.signature:
        hits = find(parse_signature(a.signature), code, text["addr"], limit=32)
        print("%d place(s)%s: %s" % (len(hits), " (or more)" if len(hits) >= 32 else "",
                                     " ".join("%#x" % h for h in hits) or "none"))
        return 0 if len(hits) == 1 else 1
    sites = load(main_mod["build_id"])
    if sites is None:
        print("hooks: no site table for build %s" % main_mod["build_id"])
        return 1
    found = resolve([s for s in sites if s.kind == "code"], code, text["addr"])
    for s in sites:
        if s.kind == "code":
            entry = found[s.name] - s.signature_offset
            ok = "f_%08x" % entry == s.function
            print("%s: %s %s%s" % (s.name, "f_%08x" % entry, s.at + (" +%#x" % s.offset if s.at in AT_OFFSET else ""),
                                   "" if ok else " (the table names %s)" % s.function))
    return 0


if __name__ == "__main__":
    sys.exit(main())
