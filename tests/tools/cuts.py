"""Cuts: pieces of a source file that a check compiles, declared in a cuts.toml beside the checks (tests/README.md).

    python3 tests/tools/cuts.py cmake OUT.cmake DIR...                 the build rules for every cut and mutant of the
                                                                       DIRs' cuts.toml (CMake's configure runs it)
    python3 tests/tools/cuts.py cut NAME OUT --dir DIR [--mutant I]    one cut (or its I-th mutant), written to OUT

A cut is one or more parts of one source, each `block` (from the marker to the brace that closes the first { after it)
or `between` (from the start marker up to the end marker: an end with a word in it must be the only one after the start
unless the part says `end_first = true`; one of punctuation and spaces alone is the first after it), joined by
newlines, then `strip`ped and `replace`d. A marker that is missing or appears twice is an error naming the cut, its source and the marker. A mutant is the cut with more
replacements; its check must fail on it (`mise run test -- --mutants`: any nonzero status; a mutant that names `output`, a
regex, opts in to a strict catch: a normal exit with a nonzero status, never a crash, and its output must match; a run
that times out counts only with `times_out = true`),
or, with `build_fails = true` (say why in a comment), it must fail to compile with a static_assert's failure, or with the
compiler message `build_error` (a regex) names. Standard library only.
"""
import argparse
import os
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class CutError(SystemExit):
    pass


# ---- the cutter ----

def _find(text, marker, where, unique=True):
    at = text.find(marker)
    if at < 0:
        raise CutError("cuts: %r is not in %s (renamed or reshaped? update the cuts.toml)" % (marker, where))
    again = text.find(marker, at + 1)
    if unique and again >= 0:
        raise CutError("cuts: %r is in %s more than once (lines %d and %d): make the marker longer, or unique = false"
                       % (marker, where, text.count("\n", 0, at) + 1, text.count("\n", 0, again) + 1))
    return at


def _skip_literal(text, i, quote):
    i += 1
    while i < len(text):
        c = text[i]
        if c == "\\":
            i += 2
            continue
        if c == quote or c == "\n":
            return i + 1
        i += 1
    return i


def _raw_string_end(text, i):
    open_paren = text.find("(", i + 2)
    delim = text[i + 2:open_paren]
    close = text.find(")" + delim + '"', open_paren + 1)
    return len(text) if close < 0 else close + len(delim) + 2


def _digit_separator(text, i):
    j = i - 1
    while j >= 0 and (text[j].isalnum() or text[j] in "'_"):
        j -= 1
    token = text[j + 1:i]
    return bool(token) and token[0].isdigit() and i + 1 < len(text) and text[i + 1].isalnum()


def _closing_brace(text, open_at, where, marker):
    """The index after the } closing the { at open_at; braces in literals, comments and preprocessor lines don't count"""
    depth, i, n = 0, open_at, len(text)
    line_start = True
    while i < n:
        c = text[i]
        if line_start and c in " \t":
            i += 1
            continue
        if line_start and c == "#":
            while i < n and text[i] != "\n":
                i += 2 if text[i] == "\\" else 1
            continue
        line_start = c == "\n"
        if text.startswith("//", i):
            nl = text.find("\n", i)
            i = n if nl < 0 else nl
            continue
        if text.startswith("/*", i):
            end = text.find("*/", i + 2)
            i = n if end < 0 else end + 2
            continue
        if c == '"':
            if i and text[i - 1] == "R" and (i < 2 or not (text[i - 2].isalnum() or text[i - 2] == "_") or text[i - 2] in "uUL8"):
                i = _raw_string_end(text, i - 1)
            else:
                i = _skip_literal(text, i, '"')
            continue
        if c == "'" and not _digit_separator(text, i):
            i = _skip_literal(text, i, "'")
            continue
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    raise CutError("cuts: the block at %r in %s does not close" % (marker, where))


def block(text, marker, where, unique=True):
    """(the piece, and where it starts in text)"""
    start = _find(text, marker, where, unique)
    brace = text.find("{", start)
    if brace < 0:
        raise CutError("cuts: no { after %r in %s" % (marker, where))
    return text[start:_closing_brace(text, brace, where, marker)], start


def between(text, start, end, where, unique=True, end_first=False):
    """From start up to end. An end with a word in it must be the only one after the start (else a new one ahead of it
    would shorten the cut unseen); end_first = true takes the first one after the start, for an end that recurs. An end
    of punctuation and spaces alone ("\\n", ";", "\\n}") is the first one after the start"""
    at = _find(text, start, where, unique)
    stop = text.find(end, at + len(start))
    if stop < 0:
        raise CutError("cuts: %r does not follow %r in %s" % (end, start, where))
    # (an end of punctuation and spaces alone, a line's or a statement's end, means the first one by its nature)
    again = -1 if end_first or not re.search(r"\w", end) else text.find(end, stop + 1)
    if again >= 0:
        raise CutError("cuts: the end %r follows %r in %s more than once (lines %d and %d): make the end marker longer, "
                       "or end_first = true to take the first" % (end, start, where, text.count("\n", 0, stop) + 1,
                                                                   text.count("\n", 0, again) + 1))
    return text[at:stop], at


# ---- strips: named, for what many cuts take out ----

def _glsl_floats(t):
    """GLSL's floating-point literals as C++ floats (C++'s would be doubles; GLSL's are 32-bit)"""
    return re.sub(r"(?<![\w.])(\d+\.\d*(?:[eE][+-]?\d+)?|\.\d+(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)(?![\w.])", r"\1f", t)



def _glsl_cpp(t):
    """A compute shader as the body of a C++ `template <int RADIUS> struct Shader` (gpu/vk/tests/framegen): its
    workgroup size and RADIUS as constants, uniforms and shared arrays as static members, main() as shader_main(), and
    float literals as floats (GLSL's are 32-bit)"""
    t = re.sub(r"(?m)^#version.*$", "", t)
    size = re.search(r"layout\s*\(\s*local_size_x\s*=\s*(\d+)\s*,\s*local_size_y\s*=\s*(\d+)\s*\)\s*in\s*;", t)
    radius = r"layout\s*\(\s*constant_id\s*=\s*0\s*\)\s*const\s+int\s+RADIUS\s*=\s*(\d+)\s*;"
    rad = re.search(radius, t)
    if not size or not rad or "void main()" not in t:
        raise CutError("cuts: glsl_cpp: no local_size, constant_id 0 RADIUS or void main()")
    t = t[:size.start()] + "static constexpr int kLocalX = %s, kLocalY = %s;" % size.groups() + t[size.end():]
    rad = re.search(radius, t)   # (again: the line above moved it)
    t = t[:rad.start()] + "static constexpr int kDefaultRadius = %s;" % rad.group(1) + t[rad.end():]
    t = re.sub(r"layout\([^)]*\)\s*uniform\s+(?:writeonly\s+|readonly\s+)?", "static inline ", t)
    at = t.find("void main()")
    head, body = t[:at], t[at:]
    head = re.sub(r"(?m)^\s*const\s+int\s+", "static constexpr int ", head)
    head = re.sub(r"(?m)^\s*shared\s+", "static inline ", head)
    body = re.sub(r"\bvoid\s+main\s*\(\s*(?:void\s*)?\)", "static void shader_main()", body, count=1)
    t = _glsl_floats(head + body)
    for leftover in ("layout(", "uniform "):
        if leftover in t:
            raise CutError("cuts: glsl_cpp: %r left after the translation" % leftover)
    return t


STRIPS = {
    # the profiler's `#ifdef TRACY_ENABLE ... #endif` blocks
    "tracy": lambda t: re.sub(r"\n[ \t]*#ifdef TRACY_ENABLE\n.*?\n[ \t]*#endif[^\n]*", "", "\n" + t, flags=re.S)[1:],
    "static": lambda t: re.sub(r"^static ", "", t, flags=re.M),
    "glsl_cpp": _glsl_cpp,
    # for a shader a check runs as C++ whose layout lines are the cut's replaces (gpu/vk/tests/framegen fg_scale)
    "glsl_floats": _glsl_floats,
    # for a shader whose colours a check runs as C++ vec3 (gpu/vk/tests/upscale mako)
    "glsl_rgb": lambda t: t.replace(".rgb", ""),
}


# ---- cuts.toml ----

def load(dirs):
    """Every cut of the folders' cuts.toml: {name: its table, with _toml its file}"""
    data = {}
    for t in (Path(d) / "cuts.toml" for d in dirs):
        if not t.exists():
            continue
        with open(t, "rb") as f:
            for name, cut in tomllib.load(f).items():
                if name in data:
                    raise CutError("cuts: %s is in both %s and %s" % (name, data[name]["_toml"], t))
                data[name] = {**cut, "_toml": t}
    for name, cut in data.items():
        if not re.fullmatch(r"[a-z0-9_]+", name):
            raise CutError("cuts: %r: a cut's name is lower_snake_case" % name)
        if "source" not in cut:
            raise CutError("cuts: %s has no source" % name)
    return data


def _replace(text, pairs, what):
    for old, new in pairs:
        n = text.count(old)
        if n != 1:
            raise CutError("cuts: %s: %r is in the cut %d times (once is needed)" % (what, old, n))
        text = text.replace(old, new)
    return text


def make(name, cut, mutant=None, build=None):
    where = "%s (cut %s)" % (cut["source"], name)
    path = ROOT / cut["source"]
    try:
        src = path.read_text(encoding="utf-8")
    except OSError as e:
        raise CutError("cuts: %s: %s" % (name, e)) from None
    pieces = []
    for part in cut.get("parts", [cut]):
        unique = part.get("unique", True)
        if "block" in part:
            piece, at = block(src, part["block"], where, unique)
        elif "between" in part:
            piece, at = between(src, part["between"][0], part["between"][1], where, unique, part.get("end_first", False))
        elif part.get("whole"):
            piece, at = src, 0
        else:
            raise CutError("cuts: %s: a part needs block, between or whole" % name)
        # (compiler messages name the source's own lines, by its path from the build folder the compiler runs in:
        # ccache (4.9, CI's) reads each #line's file from there (a path from the checkout made every compile uncached),
        # and an absolute path would tie the cached result to the checkout's location, CI's runners differing)
        try:
            line_path = Path(os.path.relpath(path, build)).as_posix() if build else path.as_posix()
        except ValueError:   # (Windows: the build on another drive than the source, so no relative path: the absolute one)
            line_path = path.as_posix()
        pieces.append('#line %d "%s"\n%s' % (src.count("\n", 0, at) + 1, line_path, piece))
    text = "\n".join(pieces)
    for s in cut.get("strip", []):
        text = STRIPS[s](text)
    text = _replace(text, cut.get("replace", []), name)
    if mutant is not None:
        m = cut["mutant"][mutant]
        mutated = _replace(text, m["replace"], "%s mutant %r" % (name, m["name"]))
        if mutated == text:
            raise CutError("cuts: %s mutant %r changes nothing" % (name, m["name"]))
        text = mutated
    return "// cut %s from %s (cuts.toml)%s\n%s\n" % (
        name, cut["source"], "" if mutant is None else ", mutant: " + cut["mutant"][mutant]["name"], text)


def write_if_changed(out, text):
    out = Path(out)
    if out.exists() and out.read_text(encoding="utf-8") == text:
        return
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text, encoding="utf-8")


def _cmake_regex(name, m):
    """A build_fails mutant's build_error (the compiler message it must fail with, a regex), quoted for a CMake list;
    "-" when it has none (it must build)"""
    rx = m.get("build_error")
    if rx is None:
        if m.get("build_fails"):   # (any static_assert would do else: name the one this mutant trips)
            raise CutError("cuts: %s mutant %r: build_fails = true needs build_error, the message it must fail with"
                           % (name, m["name"]))
        return "-"
    if not m.get("build_fails"):
        raise CutError("cuts: %s mutant %r: build_error without build_fails = true" % (name, m["name"]))
    if re.search(r"[;\t\n]|\$<", rx):
        raise CutError("cuts: %s mutant %r: build_error may not hold ;, a tab, a newline or $<" % (name, m["name"]))
    re.compile(rx)
    return rx.replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$")


def _cmake_output(name, m):
    """A mutant's output (a regex its run's stdout and stderr must match for a catch, which then also refuses a crash),
    as the hex of its UTF-8 so no character of it can split or end a CMake list or a mutants.tsv row (tests/test.py
    judge decodes it); "-" when it has none"""
    rx = m.get("output")
    if rx is None:
        return "-"
    if m.get("build_fails"):
        raise CutError("cuts: %s mutant %r: output on a build_fails mutant, which never runs" % (name, m["name"]))
    try:
        empty = re.compile(rx).search("")
    except re.error as e:
        raise CutError("cuts: %s mutant %r: output is not a regex: %s" % (name, m["name"], e)) from None
    if empty:   # (it would match any run's output: it proves nothing)
        raise CutError("cuts: %s mutant %r: output %r matches the empty string, so any run; name the text that proves "
                       "the catch" % (name, m["name"], rx))
    return rx.encode("utf-8").hex()


def cmake(out, dirs):
    """add_custom_command per cut and mutant; LS_CUT_MUTANTS_<name> = their count, LS_CUT_MUTANT_*_<name> their fields"""
    me = Path(__file__).resolve().as_posix()
    lines = []
    cuts = load(dirs)
    # (the cuts of one cuts.toml from one source are written by one command: a Python start per cut, some 700 of
    # them, cost a cold build ~50 CPU-s. Each output is written only when it changes, so its checks rebuild only then)
    groups = {}
    for name, cut in cuts.items():
        groups.setdefault((cut["_toml"], cut["source"]), []).append(name)
    for (toml, source), names in groups.items():
        outs = " ".join('"${LS_GEN}/cut/%s.inc"' % n for n in names)
        lines.append('add_custom_command(OUTPUT %s COMMAND "${Python3_EXECUTABLE}" -I "%s" cuts "${LS_GEN}/cut" %s '
                     '--dir "%s" --build "${CMAKE_BINARY_DIR}" DEPENDS "%s" "%s" "%s" VERBATIM)'
                     % (outs, me, " ".join(names), Path(toml).parent.as_posix(), (ROOT / source).as_posix(),
                        toml.as_posix(), me))
    for name, cut in cuts.items():
        dep = (ROOT / cut["source"]).as_posix()
        # (a cut's command reads its own folder's cuts.toml alone: names are checked unique across them all here, as
        # CMake configures, and some 3000 cut and mutant commands each read every cuts.toml took minutes of CPU)
        dirs = ' --dir "%s"' % Path(cut["_toml"]).parent.as_posix()
        for i in range(len(cut.get("mutant", []))):
            o = "${LS_GEN}/mutants/%s_%d/cut/%s.inc" % (name, i, name)
            lines.append('add_custom_command(OUTPUT "%s" COMMAND "${Python3_EXECUTABLE}" -I "%s" cut %s "%s" --mutant %d%s '
                         '--build "${CMAKE_BINARY_DIR}" DEPENDS "%s" "%s" "%s" VERBATIM)' % (o, me, name, o, i, dirs, dep, cut["_toml"].as_posix(), me))
        mutants = cut.get("mutant", [])
        lines.append("set(LS_CUT_MUTANTS_%s %d)" % (name, len(mutants)))
        fields = {"NAMES": lambda m: m["name"].replace(";", ",").replace('"', "'"),
                  "BUILD_FAILS": lambda m: "1" if m.get("build_fails") else "0",
                  "BUILD_ERRORS": lambda m: _cmake_regex(name, m),
                  "TIMES_OUT": lambda m: "1" if m.get("times_out") else "0",
                  "OUTPUTS": lambda m: _cmake_output(name, m)}
        for field, value in fields.items():
            lines.append('set(LS_CUT_MUTANT_%s_%s "%s")' % (field, name, ";".join(map(value, mutants))))
    write_if_changed(out, "\n".join(lines) + "\n")


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("cmake")
    m.add_argument("out")
    m.add_argument("dirs", nargs="*")
    c = sub.add_parser("cut")
    c.add_argument("name")
    c.add_argument("out")
    c.add_argument("--mutant", type=int)
    c.add_argument("--dir", action="append", default=[])
    c.add_argument("--build")   # (the build folder, where the compiler runs: #line paths are relative to it)
    g = sub.add_parser("cuts")   # (several cuts, each to <gen>/<name>.inc)
    g.add_argument("gen")
    g.add_argument("names", nargs="+")
    g.add_argument("--dir", action="append", default=[])
    g.add_argument("--build")
    a = p.parse_args()
    if a.cmd == "cmake":
        return cmake(a.out, a.dirs)
    if a.cmd == "cuts":
        cuts = load(a.dir)
        for name in a.names:
            if name not in cuts:
                raise CutError("cuts: no cut %r in a cuts.toml" % name)
            write_if_changed(Path(a.gen) / ("%s.inc" % name), make(name, cuts[name], build=a.build))
        return 0
    cuts = load(a.dir)
    if a.name not in cuts:
        raise CutError("cuts: no cut %r in a cuts.toml" % a.name)
    write_if_changed(a.out, make(a.name, cuts[a.name], a.mutant, a.build))


if __name__ == "__main__":
    sys.exit(main())
