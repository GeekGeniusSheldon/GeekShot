#!/usr/bin/env python3
"""The Rust packages a pull request's changed files can affect (.forgejo/workflows/ci.yml, the rust job of a ready pull
request; docs/dev/reference/ci.md, What a pull request runs): the workspace packages whose tests the rust job runs,
from `cargo metadata` and the changed files.

  - a file in a local package's folder (its manifest's, the deepest one: a workspace member, or a path dependency that
    is not one, renhdrum's or oxc-formatter's) is that package's;
  - a file that is not Rust (not .rs, not a Cargo.toml) is also every package's whose own Rust or manifest names it: its
    file name (with a dot, longer than four characters), or a folder it is in, as a string's end (`"docs/modding/examples"`):
    a package's tests that read another's data, or the repository's;
  - every package that depends on one of those, directly or not, by any kind of dependency (normal, build, dev), is too.

The whole workspace, when the change touches what every crate builds with or what is not mapped: Cargo.lock, the
workspace's Cargo.toml, .cargo/, a rust-toolchain file, mise.toml and mise.lock (the Rust), tools.lock, the CI image's
and the workflow's files (WHOLE), or a file in no package's folder outside the places Rust reads by name alone (SOFT:
docs/, website/, tests/, scripts/, the other workflows, the top-level documents, which affect only the packages that name
them). Anything unsure runs everything; main always runs everything.

  python3 -I scripts/ci_rust_affected.py [--metadata FILE] [--root DIR] [--files-from FILE | FILE ...]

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
)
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
        for node in (metadata.get("resolve") or {}).get("nodes") or ():
            if node["id"] not in local:
                continue
            for dep in node.get("deps") or ():
                if dep["pkg"] in local:
                    self.users[self.name[dep["pkg"]]].add(self.name[node["id"]])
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
                                chunks.append((Path(dirpath) / f).read_text(encoding="utf-8", errors="replace"))
                            except OSError:
                                pass
                self._texts[name] = "\n".join(chunks)
        return self._texts

    def naming(self, path: str) -> set[str]:
        """The packages whose own Rust or manifest names path: its file name (distinctive: a dot, longer than four
        characters), or one of its folders (two levels or more) where a string ends"""
        base = path.rsplit("/", 1)[-1]
        alts = []
        if len(base) > 4 and "." in base:
            alts.append(r"(?<![\w.-])" + re.escape(base) + r"(?![\w-])")
        parts = path.split("/")[:-1]
        for i in range(2, len(parts) + 1):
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
        metadata = json.loads(subprocess.run(["cargo", "metadata", "--format-version", "1", "--locked"], cwd=a.root,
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
