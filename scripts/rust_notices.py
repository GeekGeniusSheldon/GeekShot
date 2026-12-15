"""The licence notices of every Rust crate Longshot ships: the crates.io crates compiled into longshot-builder and into
the game's Rust (longshot-rs, the library the game links), for each platform a release is made for. A release makes the
notices file in its tree (`scripts/longshot_builder.py game-rust` runs this with --out assets/licenses/rust-crates.txt);
its builder's pack carries it, and each game folder gets it (data/licenses/rust-crates.txt). It is never committed: a
developer's builder carries none. Our own crates and the path crates of third_party/ (credited by their PROVENANCE.md)
are not in it; nor build scripts' and proc macros' crates, which run while building and are not in what ships.

    python -I scripts/rust_notices.py
        checks, as CI does on every pull request: for every crate, one branch of its licence expression that Longshot
        may ship (ALLOWED, below) is taken, and each licence of that branch has a text of its own: one of the crate's
        licence files holding that licence's full text (by its clauses, SIGNATURES; a file is the text of one licence of
        the branch at most, and a file named for a licence, LICENSE-MIT, is that licence's alone), or, where it has none,
        the licence's standard text, scripts/licences/, with the crate's copyright line (COPYRIGHTS, or its library's own
        header; never a README's). Each crate that fails is named, with why
    python -I scripts/rust_notices.py --out <file>
        checks, then writes the notices to <file> when nothing failed (a failed check writes nothing)

The crates are what each release build compiles: `cargo tree -p <root> --target <platform>`, normal dependencies, no
proc macros, for each root and platform (their union), with Cargo.lock as it is (--locked): the only cargo commands, so
only those roots' graphs are fetched, never the rest of the workspace. Their licence files are read where cargo keeps the
crates' sources: its registry's src/, or the directory source its CARGO_HOME's config names (a release's vendored crates,
offline, CARGO_NET_OFFLINE). Standard library only; no game data is involved.
"""
import argparse
import hashlib
import os
import re
import subprocess
import sys
import tomllib

# (what ships Rust, as the release builds it: scripts/longshot_builder.py, `cargo build -p <root> --target <platform>`)
ROOTS = ["longshot-builder", "longshot-rs"]
# (the platforms releases are made for: tools.lock, docs/dev/reference/releases.md)
TARGETS = ["x86_64-unknown-linux-gnu", "x86_64-pc-windows-gnullvm"]

# The licences Longshot may ship in its programs, which are GPL-3.0 (LICENSE): permissive ones, each asking for its
# notice, which the file carries, and GPL-3.0 itself (Slint's crates are GPL-3.0-only or Slint's own licences: GPL-3.0 is
# the one taken). A crate's expression must have a branch of these alone: `A OR B` either, `A AND B` both. Another
# licence (GPL-2.0-only, which GPL-3.0 can't take, AGPL, a proprietary LicenseRef, or any not listed) fails: adding one is
# the project's decision, not a check's.
ALLOWED = {
    "0BSD", "Apache-2.0", "Apache-2.0 WITH LLVM-exception", "BSD-2-Clause", "BSD-3-Clause", "BSL-1.0", "bzip2-1.0.6",
    "CC0-1.0", "CDLA-Permissive-2.0", "GPL-3.0-only", "GPL-3.0-or-later", "ISC", "MIT", "MIT-0", "Unicode-3.0",
    "Unicode-DFS-2016", "Unlicense", "Zlib",
}

# The standard texts, by SPDX id, for a licence a crate's package has no file of (GPL-3.0's is Longshot's own LICENSE).
STANDARD = {
    "MIT": "scripts/licences/MIT.txt",
    "Apache-2.0": "scripts/licences/Apache-2.0.txt",
    "BSL-1.0": "scripts/licences/BSL-1.0.txt",
    "GPL-3.0-only": "LICENSE",
}

# The copyright line of a crate that takes a standard text and whose package says none, by "name version", read from its
# upstream repository at that version (the address beside it: its tag, or the commit its package was published from).
# A crate needing one and having neither fails the check; a version changed needs its line read again.
COPYRIGHTS = {
    "base64-simd 0.8.0": ("Copyright (c) 2021 Nugine",
        "https://github.com/Nugine/simd/blob/v0.8.0/LICENSE"),
    "vsimd 0.8.0": ("Copyright (c) 2021 Nugine",
        "https://github.com/Nugine/simd/blob/v0.8.0/LICENSE"),
    "clipboard-win 5.4.3": ("No copyright line upstream (its LICENSE is the bare Boost text); its author: Douman <douman@gmx.se>",
        "https://github.com/DoumanAsh/clipboard-win/blob/ed27008ae5d1f10cfbb266de039f0fb35fd05a56/LICENSE"),
    "crc-catalog 2.5.0": ("Copyright (c) 2019 Akhil Velagapudi",
        "https://github.com/akhilles/crc-catalog/blob/2.5.0/LICENSES/MIT.txt"),
    "fast-glob 1.1.2": ("Copyright (c) 2025-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/fast-glob/blob/v1.1.2/LICENSE"),
    "lyon_algorithms 1.0.22": ("Copyright (c) 2013 Nicolas Silva",
        "https://github.com/nical/lyon/blob/db98d26a1a90076a7a894262dcb51117eef643c8/LICENSE-MIT"),
    "lyon_extra 1.1.0": ("Copyright (c) 2013 Nicolas Silva",
        "https://github.com/nical/lyon/blob/56219c95c658d4f39de7b190d98e57d5773ba241/LICENSE-MIT"),
    "lyon_geom 1.0.20": ("Copyright (c) 2013 Nicolas Silva",
        "https://github.com/nical/lyon/blob/db98d26a1a90076a7a894262dcb51117eef643c8/LICENSE-MIT"),
    "lyon_path 1.0.19": ("Copyright (c) 2013 Nicolas Silva",
        "https://github.com/nical/lyon/blob/56219c95c658d4f39de7b190d98e57d5773ba241/LICENSE-MIT"),
    "lyon_tessellation 1.0.20": ("Copyright (c) 2013 Nicolas Silva",
        "https://github.com/nical/lyon/blob/7fa75ea8eea36255cae2abcf709900b0c7a5c309/LICENSE-MIT"),
    "nodejs-built-in-modules 1.0.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/nodejs-built-in-modules/blob/nodejs-built-in-modules-v1.0.0/LICENSE"),
    "oxc-browserslist 5.0.1": ("Copyright (c) 2021-present Pig Fang",
        "https://github.com/oxc-project/oxc-browserslist/blob/oxc-browserslist-v5.0.1/LICENSE"),
    "oxc_allocator 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_ast 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_ast_visit 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_codegen 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_compat 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_data_structures 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_diagnostics 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_ecmascript 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_estree 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_isolated_declarations 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_jsdoc 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_parser 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_regular_expression 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_semantic 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_span 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_str 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_syntax 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_transformer 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_traverse 0.157.0": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc/blob/crates_v0.157.0/LICENSE"),
    "oxc_resolver 11.24.3": ("Copyright (c) 2024-present VoidZero Inc. & Contributors",
        "https://github.com/oxc-project/oxc-resolver/blob/v11.24.3/LICENSE"),
    "taffy 0.15.1": ("Copyright (c) 2018 Visly Inc.",
        "https://github.com/DioxusLabs/taffy/blob/v0.15.1/LICENSE"),
    "taffy 0.16.0": ("Copyright (c) 2018 Visly Inc.",
        "https://github.com/DioxusLabs/taffy/blob/v0.16.0/LICENSE"),
}

# The licences whose full texts a file holds, by their words: each signature is a licence's own clauses, its title and
# the clauses that set it apart (GPL-3.0's for -only and -or-later, the one text). A file can hold several (chrono's
# LICENSE.txt holds MIT's and Apache-2.0's), but it is the text of one licence of a choice only: see choose.
SIGNATURES = [
    ("Apache-2.0", [r"Apache License", r"Version 2\.0", r"TERMS AND CONDITIONS FOR USE"]),
    ("Apache-2.0 WITH LLVM-exception", [r"Apache License", r"Version 2\.0", r"TERMS AND CONDITIONS FOR USE",
                                        r"LLVM Exceptions to the Apache 2\.0 License"]),
    ("MIT", [r"Permission is hereby granted, free of charge", r"above copyright notice and this permission notice shall"]),
    ("MIT-0", [r"Permission is hereby granted, free of charge", r"without restriction"]),
    ("BSD-3-Clause", [r"Redistribution and use in source and binary forms", r"used to endorse or promote products"]),
    ("BSD-2-Clause", [r"Redistribution and use in source and binary forms"]),
    ("ISC", [r"Permission to use, copy, modify, and/or distribute this software for any",
             r"copyright notice and this permission notice appear in all copies"]),
    ("0BSD", [r"Permission to use, copy, modify, and/or distribute this software for any"]),
    ("Zlib", [r"This software is provided ['\"]as-is['\"]", r"must not be misrepresented"]),
    ("BSL-1.0", [r"Boost Software License"]),
    ("Unicode-3.0", [r"UNICODE LICENSE V3"]),
    ("Unicode-DFS-2016", [r"UNICODE, INC\. LICENSE AGREEMENT"]),
    ("Unlicense", [r"This is free and unencumbered software released into the public domain"]),
    ("CC0-1.0", [r"Creative Commons Legal Code|CC0 1\.0 Universal"]),
    ("CDLA-Permissive-2.0", [r"Community Data License Agreement"]),
    ("GPL-3.0", [r"GNU GENERAL PUBLIC LICENSE\s+Version 3"]),
    ("bzip2-1.0.6", [r"bzip2", r"Redistribution and use in source and binary forms"]),
]
# (the licences a name says a file is: LICENSE-MIT is MIT's text, whatever else it mentions)
NAMED = [("apache", "Apache-2.0"), ("mit", "MIT"), ("zlib", "Zlib"), ("boost", "BSL-1.0"), ("bsl", "BSL-1.0"),
         ("isc", "ISC"), ("unlicense", "Unlicense"), ("unicode", "Unicode"), ("bsd", "BSD"), ("cc0", "CC0-1.0")]

NAMES = re.compile(r"^(licen[cs]e|copying|notice|unlicense|copyright)([-._].*)?$", re.I)
COPYRIGHT = re.compile(r"^\W*((?:Copyright|COPYRIGHT)\s*(?:(?:\([cC]\)|\u00a9)\s*(?:\d{4}|[A-Z])|\d{4}).*?)\s*$", re.M)


def cargo(root, *args):
    out = subprocess.run(["cargo", *args], cwd=root, capture_output=True, text=True, encoding="utf-8")
    if out.returncode != 0:
        sys.exit("cargo %s failed:\n%s" % (args[0], out.stderr))
    return out.stdout


def tree(root, package, target):
    """The lines `name vX.Y.Z<TAB>licence<TAB>repository` of what `cargo build -p package --target target` links: its
    normal dependencies, no proc macro (a path crate's `{p}` shows its folder too)"""
    out = cargo(root, "tree", "--locked", "-p", package, "--target", target, "-e", "normal,no-proc-macro",
                "--prefix", "none", "--format", "{p}\t{l}\t{r}")
    return [line for line in out.splitlines() if line.strip()]


def branches(expr):
    """The expression as its branches, each a list of licences that must all hold (`A OR (B AND C)`: [[A], [B, C]]);
    None when it does not parse"""
    tokens = re.findall(r"\(|\)|[^\s()]+", expr.replace("/", " OR "))
    pos = 0

    def atom():
        nonlocal pos
        if tokens[pos] == "(":
            pos += 1
            v = disj()
            if tokens[pos] != ")":
                raise IndexError
            pos += 1
            return v
        if tokens[pos] in ("AND", "OR", "WITH", ")"):
            raise IndexError
        name = tokens[pos]
        pos += 1
        if pos < len(tokens) and tokens[pos] == "WITH":
            name += " WITH " + tokens[pos + 1]
            pos += 2
        return [[name]]

    def conj():
        nonlocal pos
        v = atom()
        while pos < len(tokens) and tokens[pos] == "AND":
            pos += 1
            right = atom()
            v = [a + b for a in v for b in right]
        return v

    def disj():
        nonlocal pos
        v = conj()
        while pos < len(tokens) and tokens[pos] == "OR":
            pos += 1
            v = v + conj()
        return v

    try:
        v = disj()
        return v if pos == len(tokens) else None
    except IndexError:
        return None


def satisfied(expr):
    """Whether the expression has a branch of ALLOWED licences alone"""
    return any(all(lic in ALLOWED for lic in b) for b in branches(expr) or [])


def clean(text):
    """A text as the file holds it: LF line ends, no space at a line's end, one newline at its end"""
    return "\n".join(line.rstrip() for line in text.replace("\r\n", "\n").strip().split("\n")) + "\n"


def texts(pkg):
    """[(file name, text)] of the crate's licence files: its `license-file`, and the files at its root named as licences are"""
    top = os.path.dirname(pkg["manifest_path"])
    names = sorted(n for n in os.listdir(top) if NAMES.match(n) and os.path.isfile(os.path.join(top, n)))
    if pkg.get("license_file"):
        own = os.path.relpath(os.path.join(top, pkg["license_file"]), top).replace(os.sep, "/")
        if own not in names:
            names.insert(0, own)
    out = []
    for n in names:
        with open(os.path.join(top, n), "rb") as f:
            out.append((n, clean(f.read().decode("utf-8", "replace"))))
    return out


def kinds(name, text):
    """The licences whose full texts the crate's file `name` holds (`GPL-3.0` for either GPL-3.0): those whose every
    clause its words hold, less one whose clauses another's hold too (MIT's MIT-0's, BSD-3's BSD-2's), and, when its
    name says which licence it is (LICENSE-MIT), that one only. A NOTICE is no licence's text"""
    found = set()
    for lic, words in SIGNATURES:
        # (a text's lines wrap anywhere: a space of the words is any run of white space)
        if all(re.search(w.replace(" ", r"\s+"), text, re.I) for w in words):
            found.add(lic)
    for wider, narrower in WIDER:
        if wider in found:
            found.discard(narrower)
    said = [named for word, named in NAMED if re.search(r"(^|[-._])%s($|[-._])" % word, name, re.I)]
    if said:
        found = {lic for lic in found if any(lic.startswith(n) for n in said)}
    if name.upper().startswith("NOTICE"):
        found = set()
    return found


# (a licence whose clauses another's hold: BSD-3's hold BSD-2's, ISC's 0BSD's, MIT's MIT-0's, Unicode's MIT's)
WIDER = [("Apache-2.0 WITH LLVM-exception", "Apache-2.0"), ("BSD-3-Clause", "BSD-2-Clause"), ("bzip2-1.0.6", "BSD-2-Clause"), ("ISC", "0BSD"), ("MIT", "MIT-0"),
         ("Unicode-3.0", "MIT"), ("Unicode-3.0", "MIT-0"), ("Unicode-DFS-2016", "MIT"), ("Unicode-DFS-2016", "MIT-0")]


def covers(lic, have):
    """Whether a file holding the text of `have` (kinds') is the text of the licence `lic`: the same, either GPL-3.0, or
    Apache-2.0 from a file holding it with the LLVM exception"""
    return (have == lic or (have == "GPL-3.0" and lic in ("GPL-3.0-only", "GPL-3.0-or-later"))
            or (lic == "Apache-2.0" and have == "Apache-2.0 WITH LLVM-exception"))


def copyright_of(pkg):
    """The crate's copyright line: COPYRIGHTS', else its library's own (a copyright line in the first lines of its
    library's source, the crate's own header), or None. Never a README's: one may name another's work"""
    known = COPYRIGHTS.get("%s %s" % (pkg["name"], pkg["version"]))
    if known:
        return "%s (%s)" % known
    path = pkg.get("lib")
    if path and os.path.isfile(path):
        with open(path, "rb") as f:
            head = "\n".join(f.read(1 << 16).decode("utf-8", "replace").split("\n")[:40])
        m = COPYRIGHT.search(head)
        if m:
            return m.group(1)
    return None


def standard(root, lic):
    with open(os.path.join(root, STANDARD[lic]), encoding="utf-8") as f:
        return clean(f.read())


def choose(root, pkg, found):
    """The branch of the crate's licence taken, and for each licence of it the text that covers it: (licence, file name,
    text), a file of its own or the standard text; or why none can be taken"""
    lic = pkg.get("license") or ""
    alts = branches(lic) if lic else None
    if not alts:
        return None, "no licence in its Cargo.toml, or one that does not parse: %r" % lic
    allowed = [b for b in alts if all(x in ALLOWED for x in b)]
    if not allowed:
        return None, ("%s is no licence Longshot ships (scripts/rust_notices.py ALLOWED): that is the project's decision, "
                      "ask before adding it" % lic)
    own = [(n, t, kinds(n, t)) for n, t in found]
    why = []
    # (a branch its own files cover whole first; then one whose missing licences have standard texts. Each licence of
    # the branch is one text: a file of its own holding its full text, no file the text of two of the branch's (an
    # AND's MIT and Apache-2.0 are two files, never one LICENSE holding both); else its standard text)
    for want_own in (True, False):
        for b in allowed:
            cover = assign(b, own)
            missing = [x for x, c in zip(b, cover) if c is None and (want_own or x not in STANDARD)]
            if not missing:
                return (b, [(x, c[0], c[1]) if c else (x, None, standard(root, x)) for x, c in zip(b, cover)]), None
            why.append("%s (no text for %s)" % (" AND ".join(b), ", ".join(missing)))
    return None, "no branch of %s has a licence text: %s" % (lic, "; ".join(dict.fromkeys(why)))


def assign(branch, own):
    """For each licence of the branch a file of `own` holding its text, or None, each file for one licence at most. Of
    every such assignment (a branch is a few licences, a crate a few files: all are tried), the one that leaves fewest
    licences with no standard text uncovered, then covers the most; the first such in the files' order. (A LICENSE
    holding MIT's and ISC's texts, for MIT AND ISC: ISC's, MIT from its standard text, not the other way round)"""
    best, score = [None] * len(branch), None
    def walk(i, used, got):
        nonlocal best, score
        if i == len(branch):
            covered = [g is not None for g in got]
            key = (sum(c for x, c in zip(branch, covered) if x not in STANDARD), sum(covered))
            if score is None or key > score:
                best, score = list(got), key
            return
        for n, t, k in own:
            if n not in used and any(covers(branch[i], h) for h in k):
                walk(i + 1, used | {n}, got + [(n, t)])
        walk(i + 1, used, got + [None])
    walk(0, frozenset(), [])
    return best


def sources(root):
    """The folders cargo keeps crates' sources in: its registries' (CARGO_HOME's registry/src/*), and a directory source
    its config names (a release's vendored crates)"""
    home = os.environ.get("CARGO_HOME") or os.path.join(os.path.expanduser("~"), ".cargo")
    out = sorted(os.path.join(home, "registry", "src", d) for d in os.listdir(os.path.join(home, "registry", "src"))) \
        if os.path.isdir(os.path.join(home, "registry", "src")) else []
    for config in (os.path.join(home, "config.toml"), os.path.join(home, "config")):
        if os.path.isfile(config):
            with open(config, "rb") as f:
                out += [s["directory"] for s in tomllib.load(f).get("source", {}).values() if "directory" in s]
    return out


def package(name, version, licence, repository, places):
    """The crate's package as the notices read it: its folder's Cargo.toml (its license-file, its library's source)"""
    top = next((os.path.join(d, "%s-%s" % (name, version)) for d in places
                if os.path.isfile(os.path.join(d, "%s-%s" % (name, version), "Cargo.toml"))), None)
    if top is None:
        sys.exit("rust_notices: %s %s: cargo has no sources of it (%s)" % (name, version, ", ".join(places) or "none"))
    with open(os.path.join(top, "Cargo.toml"), "rb") as f:
        manifest = tomllib.load(f)
    lib = manifest.get("lib", {}).get("path") or "src/lib.rs"
    # (lib: /-separated, as a manifest writes it; joined in this system's separators, every part kept: no normpath, whose
    # .. after a symlink would name another file than the one Cargo reads)
    return {"name": name, "version": version, "license": licence or None, "repository": repository or None,
            "license_file": manifest.get("package", {}).get("license-file"),
            "manifest_path": os.path.join(top, "Cargo.toml"), "lib": os.path.join(top, lib.replace("/", os.sep))}


def collect(root):
    """The crates.io crates the release builds link: each root's tree for each platform, their union. The first and only
    cargo commands: each fetches its own graph's sources, nothing of the rest of the workspace"""
    linked = {}
    for r in ROOTS:
        for t in TARGETS:
            for line in tree(root, r, t):
                p, lic, repo = (line.split("\t") + ["", ""])[:3]
                words = p.split()
                # (a path crate, ours or third_party/'s, shows its folder: none from crates.io does)
                if len(words) != 2:
                    continue
                linked[(words[0], words[1].lstrip("v"))] = (lic.strip(), repo.replace("(*)", "").strip())
    places = sources(root)
    return [package(n, v, *linked[(n, v)], places) for n, v in sorted(linked)]


def render(root, crates):
    """The notices file, and the problems found (licences not ALLOWED, texts or copyright lines missing)"""
    problems = []
    rows, bodies, users = [], {}, {}

    def text_id(text, user):
        h = hashlib.sha256(text.encode("utf-8")).hexdigest()[:12]
        bodies.setdefault(h, text)
        users.setdefault(h, []).append(user)
        return h

    for p in crates:
        who = "%s %s" % (p["name"], p["version"])
        lic = p.get("license") or ""
        found = texts(p)
        taken, why = choose(root, p, found)
        if taken is None:
            problems.append("%s: %s" % (who, why))
            refs = []
        else:
            branch, cover = taken
            refs = []
            fallback = [x for x, n, _ in cover if n is None]
            line = copyright_of(p) if fallback else None
            if fallback and not line:
                problems.append("%s: takes %s's standard text, and neither COPYRIGHTS nor its sources give its copyright "
                                "line: add it to COPYRIGHTS from its repository at %s" % (who, ", ".join(fallback), p["version"]))
            for x, n, t in cover:
                if n is None:
                    refs.append("%s (%s's standard text: its package has none; %s)" % (
                        text_id(t, "%s (%s, standard text)" % (who, x)), x, line or "no copyright line"))
                else:
                    refs.append("%s (%s)" % (text_id(t, "%s (%s)" % (who, n)), n))
            # (its other licence files, NOTICE among them: kept with it)
            named = {n for _, n, _ in cover}
            for n, t in found:
                if n not in named:
                    refs.append("%s (%s)" % (text_id(t, "%s (%s)" % (who, n)), n))
            lic = "%s (taken: %s)" % (lic, " AND ".join(branch)) if " AND ".join(branch) != lic else lic
        src = p.get("repository") or "https://crates.io/crates/" + p["name"]
        rows.append("%s %s\n  licence: %s\n  source: %s\n  texts: %s\n" % (p["name"], p["version"], lic or "(none)", src,
                                                                         ", ".join(refs) or "(none)"))
    head = ("Rust crates in Longshot\n"
            "=======================\n\n"
            "The crates.io crates compiled into longshot-builder and the game's Rust, for the platforms a release is made\n"
            "for, with their licences (the one taken, where a crate offers a choice) and their licence texts (each text\n"
            "once, named by the start of its SHA-256; a text lists the crates that ship it). Longshot's own crates and the\n"
            "parts of third_party/ (their notices in their own folders, data/licenses/<part>/) are not here. Made by\n"
            "scripts/rust_notices.py from Cargo.lock: do not edit.\n\n"
            "%d crates\n\n" % len(crates))
    parts = [head, "Crates\n------\n\n", "\n".join(rows), "\nTexts\n-----\n"]
    for h in sorted(bodies):
        parts.append("\n==== %s: %s\n\n%s" % (h, ", ".join(users[h]), bodies[h]))
    return "".join(parts), problems


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", help="write the notices to this file when the check passes")
    ap.add_argument("--root", default=os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    a = ap.parse_args(argv)
    crates = collect(a.root)
    text, problems = render(a.root, crates)
    for p in problems:
        print("rust_notices: " + p, file=sys.stderr)
    if problems:
        print("rust_notices: %d of %d crates fail: nothing written" % (len({p.split(":")[0] for p in problems}), len(crates)),
              file=sys.stderr)
        return 1
    # (a failed check never gets here: a file a build would copy is whole and checked, or not there)
    if a.out:
        os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
        tmp = a.out + ".new"
        with open(tmp, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        os.replace(tmp, a.out)
        print("rust_notices: %s: the notices of %d crates (%d bytes)" % (a.out, len(crates), len(text.encode("utf-8"))))
    else:
        print("rust_notices: the %d crates Longshot ships all have a licence it may ship and their texts" % len(crates))
    return 0


if __name__ == "__main__":
    sys.exit(main())
