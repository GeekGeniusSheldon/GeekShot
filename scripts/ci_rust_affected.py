#!/usr/bin/env python3
"""The Rust packages a pull request's changed files can affect (.forgejo/workflows/ci.yml, the rust job of a ready pull
request; docs/dev/reference/ci.md, What a pull request runs): the workspace packages whose tests the rust job runs,
from `cargo metadata` and the changed files.

  - a file in a local package's folder (its manifest's, the deepest one: a workspace member, or a path dependency that
    is not one, renhdrum's or oxc-formatter's) is that package's;
  - a file that is not Rust (not .rs, not a Cargo.toml) is also every package's whose own Rust or manifest names it: its
    file name (with a dot, longer than four characters), its whole path as a string's end (`"host/zs.c"`), or a folder it
    is in, as a string's end (`"docs/modding/examples"`): a package's tests that read another's data, or the
    repository's. Comments are not looked in (a file a doc comment names is not read);
  - a file under a folder some package's tests walk whole (READS: the renderer's and the host's C, which build-compile
    plans, build-driver and game-sites scan; the oracles build-assets compiles) is also those packages';
  - every package that depends on one of those, directly or not, by any kind of dependency (normal, build, dev), is too.

The whole workspace, when the change touches what every crate builds with or what is not mapped: Cargo.lock, the
workspace's Cargo.toml, .cargo/, a rust-toolchain file, mise.toml and mise.lock (the Rust), tools.lock, the CI image's
and the workflow's files (WHOLE), or a file in no package's folder outside the places Rust reads by name alone or by READS
(SOFT: docs/, website/, tests/, scripts/, the other workflows, the top-level documents, and the renderer's and the
host's C/C++ (gpu/, host/: their checks, tests.cmake and cuts.toml among them), which affect only the packages that
name them or walk them). Anything unsure (game/, third_party/, assets/, builder/rt/, ...) runs everything; main always
runs everything.

  python3 -I scripts/ci_rust_affected.py [--metadata FILE | --no-deps] [--root DIR] [--files-from FILE | FILE ...]

--no-deps reads cargo's metadata without the dependencies' (nothing downloaded: the rust job's part 2 learns from it,
before any cache is restored, whether modtool has anything to run); a local package that is no workspace member is then
in no package's folder (the whole workspace), so it selects as much as the full metadata or more.

Prints, and appends to $GITHUB_OUTPUT when it is set:

  whole=true|false       every package (the lines below then name them all)
  packages=a b c         the affected workspace members but modtool (which runs apart: its own invocation)
  modtool=true|false     whether modtool is affected
  cloth=true|false       whether cloth is (its kernels at the older CPU levels)
  filter=...             a cargo-nextest filterset of `packages`: package(=a) | package(=b) ...; empty for none

Standard library only; cargo for its metadata when --metadata is not given. No game data is involved.
"""

from __future__ import annotations

import argparse
import fnmatch
import json
import os
import re
import subprocess
import sys
from pathlib import Path

# (what every crate builds with, the CI's tools and this script: the whole workspace)
WHOLE = (
    "Cargo.lock",
    "Cargo.toml",
    ".cargo/*",
    "rust-toolchain",
    "rust-toolchain.toml",
    "mise.toml",
    "mise.lock",
    "tools.lock",
    "rustfmt.toml",
    "clippy.toml",
    ".config/nextest.toml",
    ".forgejo/workflows/ci.yml",
    "scripts/ci_*",
    "scripts/linux/*",
)
# (where a file affects only the packages that name it: the Rust reads some of these files by name (an include_str! of
# scripts/release_keys.json, a test's fixture under tests/, the build events' document), never the rest)
SOFT = (
    "docs/*",
    "website/*",
    "tests/*",
    "scripts/*",
    ".forgejo/*",
    "*.md",
    "LICENSE",
    ".gitignore",
    ".gitattributes",
    ".pre-commit-config.yaml",
    "gpu/*",
    "host/*",
)
# (the folders some package's tests or build read whole, not by a file's name: (a regular expression a path matches, the
# file name endings it covers or None for every file, the packages). Found by reading every include_str!, include_bytes!,
# build.rs rerun-if-changed and test that opens the checkout's files (docs/dev/reference/ci.md, What a pull request
# runs): a new walker of gpu/ or host/ goes here. A file under gpu/ or host/ that no entry and no package's text names
# selects no package)
C = (".c", ".cc", ".cpp")
VERSION_EXTS = (".c", ".cc", ".cpp", ".h", ".hpp", ".inc", ".inl", ".def", ".py", ".glsl", ".comp", ".vert", ".frag",
                ".spv", ".rs", ".toml")
READS = (
    # (build-compile's generated/version.rs fingerprints every such file below host/ and gpu/ (a hash no test compares
    # with a fixed value, so the checks' folders are left out); its plan tests list the real tree's renderer and host
    # sources (plan.rs vk_sources, host_sources) and stamp gpu/vk's translator)
    (r"(gpu|host)/(?!(.*/)?tests/)", VERSION_EXTS, ("build-compile",)),
    # (build-driver's dev_runtime test reads every .c/.cpp/.h below gpu/vk but tests/ for the renderer's cache files;
    # its tools stamp gpu/vk's translator (shader_stamp: eden/, sirit/, compat/ and three files))
    (r"gpu/vk/(?!tests/)", None, ("build-driver",)),
    # (game-sites' wrappers_defined test reads every .c/.cpp below host/ and gpu/vk/ but a tests/ folder for a wrap
    # site's wrapper)
    (r"(gpu/vk|host)/(?!(.*/)?tests/)", C, ("game-sites",)),
    # (sysmod-widescreen's sides test reads gpu/vk's own .cpp and .h, not its subfolders')
    (r"gpu/vk/[^/]+$", (".cpp", ".h"), ("sysmod-widescreen",)),
    # (game-files' romfs and nx tests compile host's romfs C (named) with -I host/posix: the headers they include)
    (r"host/(?!(.*/)?tests/)", (".h",), ("game-files",)),
    # (and the host's C they compile, by path (romfs.rs, nx_tests.rs), zs.c also #included by testdata/zs_test.c)
    (r"host/(zs|romfs|romfs_index)\.c$", None, ("game-files",)),
    # (build-assets' prompts test compiles tests/support/oracles/prompts_base*.c, with their header)
    (r"tests/support/oracles/", None, ("build-assets",)),
)
# (repo-checks' rules also walk gpu/ and host/ (switch_table, game_boundary, doc_anchors), and the whole checkout: the
# tests jobs run it on every pull request, whatever it changed, so it is not listed here)
# (folders READS lists every walker of: a path's folder string naming one of these is not taken as a walk of the path)
WALKED = ("gpu", "gpu/vk", "host", "host/posix")
MODTOOL = "modtool"
CLOTH = "cloth"
SOURCE_SUFFIXES = (".rs",)
SOURCE_NAMES = ("Cargo.toml",)


def matches(path: str, patterns: tuple[str, ...]) -> bool:
    return any(fnmatch.fnmatchcase(path, p) for p in patterns)


class Workspace:
    """The local packages (source null in cargo's metadata): their folders, the members among them, and who depends on
    whom (resolve's nodes, every dependency kind)"""

    def __init__(self, metadata: dict, root: Path):
        self.root = root.resolve()
        local = {p["id"]: p for p in metadata["packages"] if p.get("source") is None}
        self.name = {pid: p["name"] for pid, p in local.items()}
        self.members = {self.name[pid] for pid in metadata.get("workspace_members", ()) if pid in local}
        self.dirs: dict[str, str] = {}   # (a package's folder, relative to root, with /: its name)
        for pid, p in local.items():
            folder = Path(p["manifest_path"]).resolve().parent
            try:
                rel = folder.relative_to(self.root).as_posix()
            except ValueError:
                continue   # (a local package outside the checkout: no changed file is in it)
            self.dirs["" if rel == "." else rel] = p["name"]
        self.users: dict[str, set[str]] = {n: set() for n in self.name.values()}
        nodes = (metadata.get("resolve") or {}).get("nodes")
        for node in nodes or ():
            if node["id"] not in local:
                continue
            for dep in node.get("deps") or ():
                if dep["pkg"] in local:
                    self.users[self.name[dep["pkg"]]].add(self.name[node["id"]])
        if nodes is None:
            # (cargo metadata --no-deps: no resolve, the members alone; a member's path dependencies on another, from
            # its manifest's, every kind. A local package that is no member is then in no package's folder)
            by_dir = {Path(p["manifest_path"]).resolve().parent: p["name"] for p in local.values()}
            for p in local.values():
                for dep in p.get("dependencies") or ():
                    if dep.get("path") and (used := by_dir.get(Path(dep["path"]).resolve())):
                        self.users[used].add(p["name"])
        self._texts: dict[str, str] | None = None

    def owner(self, path: str) -> str | None:
        """The package whose folder holds path (the deepest), or None"""
        best = None
        for folder, name in self.dirs.items():
            if folder and (path == folder or path.startswith(folder + "/")):
                if best is None or len(folder) > len(best[0]):
                    best = (folder, name)
        return best[1] if best else None

    def texts(self) -> dict[str, str]:
        """Each local package's own Rust and manifests, as one text (its folder's, not a nested package's)"""
        if self._texts is None:
            self._texts = {}
            for folder, name in self.dirs.items():
                if not folder:
                    continue
                chunks = []
                for dirpath, dirnames, filenames in os.walk(self.root / folder):
                    rel = Path(dirpath).relative_to(self.root).as_posix()
                    dirnames[:] = [d for d in dirnames if d not in ("target", ".git", "node_modules")
                                   and f"{rel}/{d}" not in self.dirs]
                    for f in filenames:
                        if f.endswith(SOURCE_SUFFIXES) or f in SOURCE_NAMES:
                            try:
                                text = (Path(dirpath) / f).read_text(encoding="utf-8", errors="replace")
                            except OSError:
                                continue
                            chunks.append(without_comments(text) if f.endswith(".rs") else text)
                self._texts[name] = "\n".join(chunks)
        return self._texts

    def naming(self, path: str) -> set[str]:
        """The packages whose own Rust or manifest names path: its file name (distinctive: a dot, longer than four
        characters), or one of its folders (two levels or more, not one of WALKED) where a string ends"""
        base = path.rsplit("/", 1)[-1]
        alts = []
        if len(base) > 4 and "." in base:
            alts.append(r"(?<![\w.-])" + re.escape(base) + r"(?![\w-])")
        if "/" in path:
            # (the whole path, where a string ends, whatever its file name's length: "host/zs.c" in game-files' tests)
            alts.append(r"(?<![\w.-])" + re.escape(path) + '"')
        parts = path.split("/")[:-1]
        for i in range(2, len(parts) + 1):
            if "/".join(parts[:i]) in WALKED:
                continue
            alts.append(re.escape("/".join(parts[:i])) + r'/?"')
        if not alts:
            return set()
        rx = re.compile("|".join(alts))
        return {name for name, text in self.texts().items() if rx.search(text)}

    def including(self, path: str) -> set[str]:
        """The packages whose own Rust compiles path, a Rust file of another's, as their own: a `#[path = "..."]` or an
        `include!(...)` that names its file name"""
        base = path.rsplit("/", 1)[-1]
        rx = re.compile(r'(?:#\[path\s*=\s*"|include!\s*\()[^\n]*?(?<![\w.-])' + re.escape(base) + '"')
        return {name for name, text in self.texts().items() if rx.search(text)}

    def with_users(self, names: set[str]) -> set[str]:
        """names and every local package that depends on one of them, directly or not"""
        out, todo = set(names), list(names)
        while todo:
            for user in self.users.get(todo.pop(), ()):
                if user not in out:
                    out.add(user)
                    todo.append(user)
        return out


def without_comments(text: str) -> str:
    """Rust text without its comments (// to the line's end, nested /* */, so the doc comments /// //! /** /*! too): a
    file named only in a comment is not read. Strings (plain, byte, raw r#"..."#, br and cr) and char literals are kept as they are,
    a // or /* in them included; a ' that starts no char literal is a lifetime's"""
    out: list[str] = []
    i, n = 0, len(text)
    raw = re.compile(r'[bc]?r(#*)"')
    char = re.compile(r"'(?:\\(?:x[0-9a-fA-F]{2}|u\{[0-9a-fA-F_]{1,8}\}|.)|[^\\'\n])'")
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
        elif text.startswith("/*", i):
            depth, i = 1, i + 2
            while i < n and depth:
                if text.startswith("/*", i):
                    depth, i = depth + 1, i + 2
                elif text.startswith("*/", i):
                    depth, i = depth - 1, i + 2
                else:
                    i += 1
            out.append(" ")
        elif c in "rbc" and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")) and raw.match(text, i):
            m = raw.match(text, i)
            end = text.find('"' + m.group(1), m.end())
            end = n if end < 0 else end + 1 + len(m.group(1))
            out.append(text[i:end])
            i = end
        elif c == '"':
            j = i + 1
            while j < n and text[j] != '"':
                j += 2 if text[j] == "\\" else 1
            out.append(text[i:j + 1])
            i = j + 1
        elif c == "'" and (m := char.match(text, i)):
            out.append(m.group(0))
            i = m.end()
        else:
            j = i + 1
            while j < n and text[j] not in "/\"'rbc":
                j += 1
            out.append(text[i:j])
            i = j
    return "".join(out)


def affected(ws: Workspace, files: list[str]) -> tuple[bool, set[str], list[str]]:
    """(whole, the affected workspace members, why: a line per reason)"""
    why: list[str] = []
    if not files:
        return True, set(ws.members), ["no changed files known: the whole workspace"]
    picked: set[str] = set()
    for f in sorted(set(files)):
        if matches(f, WHOLE):
            return True, set(ws.members), [f"{f}: the whole workspace"]
        owner = ws.owner(f)
        rust = f.endswith(SOURCE_SUFFIXES) or f.rsplit("/", 1)[-1] in SOURCE_NAMES
        named = ws.including(f) - {owner} if rust else ws.naming(f)
        if not owner:
            named |= readers(f) & set(ws.name.values())
        if owner:
            picked.add(owner)
            why.append(f"{f}: {owner}" + (f", named by {', '.join(sorted(named))}" if named else ""))
        elif matches(f, SOFT):
            if named:
                why.append(f"{f}: named by {', '.join(sorted(named))}")
        else:
            return True, set(ws.members), [f"{f}: in no package's folder: the whole workspace"]
        picked |= named
    return False, ws.with_users(picked) & ws.members, why


def readers(path: str) -> set[str]:
    """The packages READS says walk path's folder"""
    out: set[str] = set()
    for pattern, exts, names in READS:
        if re.match(pattern, path) and (exts is None or path.endswith(exts)):
            out.update(names)
    return out


def outputs(whole: bool, members: set[str]) -> dict[str, str]:
    rest = sorted(members - {MODTOOL})
    return {
        "whole": str(whole).lower(),
        "packages": " ".join(rest),
        "modtool": str(MODTOOL in members).lower(),
        "cloth": str(CLOTH in members).lower(),
        "filter": " | ".join(f"package(={p})" for p in rest),
    }


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], allow_abbrev=False)
    ap.add_argument("--metadata", help="cargo metadata's JSON (default: run cargo metadata --format-version 1 --locked)")
    ap.add_argument("--no-deps", action="store_true",
                    help="cargo metadata --no-deps (no download needed: the members and their path dependencies alone)")
    ap.add_argument("--root", default=".", help="the workspace's root, where the paths are relative to (default .)")
    ap.add_argument("--files-from", help="the changed files, NUL-separated or one a line (- for standard input)")
    ap.add_argument("files", nargs="*")
    a = ap.parse_args(argv)
    files = list(a.files)
    if a.files_from:
        raw = sys.stdin.buffer.read() if a.files_from == "-" else Path(a.files_from).read_bytes()
        # (NUL-separated, as git diff -z gives them, split on NUL alone: a path holding a newline stays whole; else one
        # a line)
        if b"\0" in raw:
            files += [os.fsdecode(f) for f in raw.split(b"\0") if f]
        else:
            files += [line.strip() for line in raw.decode("utf-8", "surrogateescape").splitlines() if line.strip()]
    if a.metadata:
        metadata = json.loads(Path(a.metadata).read_text(encoding="utf-8"))
    else:
        metadata = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked"]
                                             + (["--no-deps"] if a.no_deps else []), cwd=a.root,
                                             check=True, capture_output=True, text=True).stdout)
    ws = Workspace(metadata, Path(a.root))
    whole, members, why = affected(ws, files)
    for line in why:
        print(f"ci_rust_affected: {line}")
    out = outputs(whole, members)
    print(f"ci_rust_affected: {len(files)} changed files, "
          + ("the whole workspace" if whole else f"{len(members)} of {len(ws.members)} workspace packages"))
    lines = [f"{k}={v}" for k, v in out.items()]
    print("\n".join(lines))
    path = os.environ.get("GITHUB_OUTPUT")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write("".join(line + "\n" for line in lines))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
