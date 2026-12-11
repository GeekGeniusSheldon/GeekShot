#!/usr/bin/env python3
"""A target folder made smaller before CI saves it as a cache (.forgejo/workflows/ci.yml: the quick, rust,
build and rust-release jobs' cargo caches).

What goes is what no later run reads: target/tmp (tests' scratch, CARGO_TARGET_TMPDIR) and each profile's incremental
state (CI builds with CARGO_INCREMENTAL=0, so there is none, unless a step asked for it). The workspace's own crates are
kept: CI dates a restored checkout's unchanged files back (scripts/ci_source_times.py `record` before the save, `apply`
after the restore), so cargo takes them as built and compiles again only the crates whose files changed.

--deps-only removes the workspace's own outputs too, keeping only the registry crates' (the cache before
ci_source_times.py): for a cache that is saved without `record`. Removing too much only costs a rebuild, never a wrong
build.

  python3 -I scripts/ci_cargo_prune.py [--deps-only] [target]      (from the workspace's root; target/ by default)
"""

from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

# (<name>-<16 hex digits>, then an extension or nothing: cargo's metadata hash in an output's name)
HASHED = re.compile(r"^(?P<stem>.+)-[0-9a-f]{16}(?:\..*)?$")


def workspace_names() -> tuple[set[str], set[str]]:
    """The workspace's package names, and every crate name its targets build under (lib, bins, tests, examples...)."""
    out = subprocess.run(
        ["cargo", "metadata", "--no-deps", "--format-version", "1", "--offline"],
        check=True, capture_output=True, text=True,
    ).stdout
    packages, crates = set(), set()
    for p in json.loads(out)["packages"]:
        packages.add(p["name"])
        crates.add(p["name"].replace("-", "_"))
        for t in p["targets"]:
            crates.add(t["name"].replace("-", "_"))
    return packages, crates


def remove(path: Path) -> None:
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    else:
        path.unlink()


def prune_profile(profile: Path, packages: set[str], crates: set[str]) -> int:
    """One profile's folder (target/debug, target/release, target/<triple>/debug...): what the workspace built goes
    (--deps-only)."""
    n = 0
    for sub in ("incremental", "examples"):
        if (profile / sub).exists():
            shutil.rmtree(profile / sub)
            n += 1
    # (the uplifted programs and libraries, longshot-builder, liblongshot_rs.a, and their .d files)
    for f in profile.iterdir():
        if f.is_file():
            remove(f)
            n += 1
    for sub, names in ((".fingerprint", packages), ("build", packages), ("deps", crates)):
        folder = profile / sub
        if not folder.is_dir():
            continue
        for entry in folder.iterdir():
            m = HASHED.match(entry.name)
            if not m:
                continue
            stem = m["stem"]
            if sub == "deps" and stem.startswith("lib") and stem[3:] in names:
                stem = stem[3:]
            if stem in names:
                remove(entry)
                n += 1
    return n


def main(argv: list[str]) -> int:
    deps_only = "--deps-only" in argv
    rest = [a for a in argv if a != "--deps-only"]
    target = Path(rest[0] if rest else "target")
    if not target.is_dir():
        print(f"ci_cargo_prune: no {target}: nothing to prune")
        return 0
    if (target / "tmp").exists():
        shutil.rmtree(target / "tmp")
    # (a profile's folder is any that has cargo's .fingerprint: target/<profile> or target/<triple>/<profile>)
    profiles = [
        f.parent
        for f in sorted(target.glob(".fingerprint")) + sorted(target.glob("*/.fingerprint")) + sorted(target.glob("*/*/.fingerprint"))
    ]
    n = 0
    if deps_only:
        packages, crates = workspace_names()
        for profile in profiles:
            n += prune_profile(profile, packages, crates)
    else:
        for profile in profiles:
            if (profile / "incremental").exists():
                shutil.rmtree(profile / "incremental")
                n += 1
    size = sum(f.stat().st_size for f in target.rglob("*") if f.is_file() and not f.is_symlink())
    kept = "the dependencies'" if deps_only else "the dependencies' and the workspace's"
    print(f"ci_cargo_prune: {n} outputs removed; {target} is {size / 1e6:.0f} MB, {kept}")
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
