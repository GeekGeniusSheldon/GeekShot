"""The checks a feature converted from a text patch (nx2/oot_patches.py) to hook sites (host/game/sites.toml,
nx2/hooks.py, docs/dev/reference/hooks.md) makes of its sites, game-free. Standard library and nx2/hooks.py only.

    sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
    from sitecheck import site, callback, gone

site(name, function, at, offset=None, can_return=False): the supported build's site of that name, at that place and of that
form, with its host slot (host/game/sites.def); the Site. callback(marker, source="host/oot_sites.c"): the C of a callback of
that host file, from its marker to its closing brace, after the file's block of the build's address names. gone(*addresses): nx2/oot_patches.py names none of them (the text patch was deleted with its
addresses, so nx2/guest_locals.py no longer keeps those functions in the context for it). slot(x, on=1): C defining the site's
flag (on or off) and its slot, holding the engine's callback host/game/sites.def names for it (a fixture defines or cuts the
callback before it); engine_fn(x): that callback's name.

A failed check stops with SystemExit("FAIL: ...").
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
import hooks  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block, between  # noqa: E402

BUILD = "e0f3ccfaf50065ae4ea01eb5aeb13b1a45da3348"   # (the supported dump's build: the one table)

__all__ = ["BUILD", "ROOT", "hooks", "check", "site", "callback", "gone", "slot", "engine_fn"]


def check(cond, what):
    if not cond:
        raise SystemExit("FAIL: " + what)


def site(name, function, at="entry", offset=None, can_return=False):
    x = {s.name: s for s in hooks.load(BUILD)}.get(name)
    check(x is not None, "the table has no site %s" % name)
    check((x.function, x.at) == (function, at), "%s is not at %s's %s (%s, %s)" % (name, function, at, x.function, x.at))
    check(offset is None or x.offset == offset, "%s is not at %s+%#x" % (name, function, offset or 0))
    check(bool(x.can_return) == bool(can_return), "%s %s return from the function" % (name, "cannot" if can_return else "can"))
    if not x.rule:
        check(hooks.host_sites().get(x.ident) == name, "host/game/sites.def has no HOS_SITE line for %s" % name)
    return x


ADDRESSES = ("/* ---- build e0f3ccfa's addresses", "/* ---- end of the build's addresses")


def callback(marker, source="host/oot_sites.c"):
    """the callback's C, after the build's address names it may use (each cut repeats them: a macro defined the same twice is
    one). source: the host file it is in (host/oot_wide_sites.c for widescreen's)"""
    text = (ROOT / source).read_text(encoding="utf-8")
    return between(text, *ADDRESSES) + block(text, marker)


def gone(*addresses):
    text = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8")
    left = [a for a in addresses if a in text]
    check(not left, "nx2/oot_patches.py still names %s: the text patch is not deleted" % ", ".join(left))


def engine_fn(x):
    import re
    text = (ROOT / "host" / "game" / "sites.def").read_text(encoding="utf-8")
    m = re.search(r'^HOS_SITE_ENGINE\(%s,\s*"[^"]+",\s*(\w+)\)' % x.ident, text, re.M)
    check(m is not None, "host/game/sites.def has no HOS_SITE_ENGINE line for %s" % x.name)
    return m.group(1)


def slot(x, on=1):
    return ("static volatile uint8_t hos_site_on_%s = %d;\nstatic int (*volatile hos_site_fn_%s)(Ctx *) = %s;\n"
            % (x.ident, on, x.ident, engine_fn(x)))


def hooked(x, marker):
    """(the C a fixture puts at file scope before the hooked code: the site's callback, cut from host/oot_sites.c at marker,
    and its flag (on) and slot; the hook's line at the site, as nx2/hooks.py emits it)"""
    return ("#ifndef A64_NOESC\n#define A64_NOESC\n#endif\n" + callback(marker) + "\n" + slot(x), hooks.line(x))
