#!/usr/bin/env python3
"""The game-free checks a ready pull request's Full runs, and in how many parts (.forgejo/workflows/ci.yml, the build
job's pick for the tests job; docs/dev/reference/ci.md, What a pull request runs).

Main runs every check, in PARTS parts. A ready pull request runs:

  - every check tests/run_all.py --changed picks (the ones that read a changed file: they name it, or its RUN_ALL_READS
    or libraries match it; a change to the runner or a shared test file picks them all), and
  - every cheap check, CHEAP seconds or less by main's timings (most of them: a check not in the timings took under 2 s),
    whatever it reads: the checks that scan a whole tree (the docs' links, the game's boundary, the switches) name no
    file, and they cost a tenth of the run together,

in as many parts as its checks' time needs: PARTS times its share of the whole run's time, rounded up, at least one.
When that is every check, it is main's run (no names, PARTS parts).

  python3 -I scripts/ci_test_parts.py --all FILE --changed FILE [--times FILE ...] [--cheap S] [--parts N]

--all is `run_all.py --list --strict --skip-alone`'s output, --changed `run_all.py --list --strict --skip-alone --changed
<base>`'s (lines that are no check, the runner's own, are left out). Prints, and appends to $GITHUB_OUTPUT when set:

  checks=a b c       the checks to run, for run_all.py --exact; empty for every check
  shards=[...]       the tests job's parts, as JSON (["1/1"], ["1/2", "2/2"]...)
  release=true|false whether a check that runs the release longshot-builder (RELEASE) is among them: the build job
                     builds it only then (and on main)
  seconds=N          the checks' time by main's timings (all=N too: the whole run's)

Standard library only. No game data is involved.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import sys
from pathlib import Path

CHEAP = 10.0
PARTS = 3
DEFAULT_SECS = 1.0   # (run_all.py's: a check not in the timings took under 2 s)
OS_NAME = "linux"
# (the checks that run the release builder, LONGSHOT_BUILDER_RELEASE: scripts/ci_build_artifact.sh)
RELEASE = ("tests/test_lifter_semantics.py",)


def good_time(v) -> bool:
    """As run_all.py's: a number of seconds, 0 to a year (compared, never converted: a huge integer raises nothing)"""
    return isinstance(v, (int, float)) and not isinstance(v, bool) and 0 <= v <= 3.2e7


def load_times(paths: list[str]) -> dict[str, float]:
    """{check: seconds} for Linux, the files merged (a later file wins), as run_all.py's load_times"""
    out: dict[str, float] = {}
    for p in paths:
        try:
            data = json.loads(Path(p).read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        mine = data.get(OS_NAME) if isinstance(data, dict) else None
        out.update({k: float(v) for k, v in (mine if isinstance(mine, dict) else {}).items()
                    if good_time(v)})
    return out


def pick(every: list[str], changed: list[str], times: dict[str, float], cheap: float = CHEAP,
         parts: int = PARTS) -> dict[str, str]:
    """The outputs, from every check's name, the changed checks' names, and main's timings"""
    every = list(dict.fromkeys(every))
    known = set(every)
    secs = lambda name: times.get(name, DEFAULT_SECS)  # noqa: E731
    wanted = {c for c in changed if c in known} | {c for c in every if secs(c) <= cheap}
    total = sum(secs(c) for c in every)
    # (every check, or a name run_all.py --exact could not take whole: main's run)
    if wanted == known or not every or any(not c or any(ch.isspace() for ch in c) for c in every):
        chosen, names, count = every, "", parts
    else:
        chosen = [c for c in every if c in wanted]
        names = " ".join(chosen)
        count = min(parts, max(1, math.ceil(parts * sum(secs(c) for c in chosen) / total))) if total else 1
    return {
        "checks": names,
        "shards": json.dumps([f"{k}/{count}" for k in range(1, count + 1)]),
        "release": str(any(c in RELEASE for c in chosen)).lower(),
        "count": str(len(chosen)),
        "seconds": str(round(sum(secs(c) for c in chosen))),
        "all": str(round(total)),
    }


def lines_of(path: str) -> list[str]:
    return [line.strip() for line in Path(path).read_text(encoding="utf-8").splitlines() if line.strip()]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0], allow_abbrev=False)
    ap.add_argument("--all", required=True, help="run_all.py --list's checks, one a line")
    ap.add_argument("--changed", required=True, help="run_all.py --list --changed's checks, one a line")
    ap.add_argument("--times", action="append", default=[], help="main's timings (again: merged, a later file wins)")
    ap.add_argument("--cheap", type=float, default=CHEAP, help="a check of this many seconds or less always runs")
    ap.add_argument("--parts", type=int, default=PARTS, help="the most parts, and main's (default %d)" % PARTS)
    a = ap.parse_args(argv)
    times = load_times(a.times or [str(Path(__file__).resolve().parents[1] / "tests" / "run_all_times.json")])
    out = pick(lines_of(a.all), lines_of(a.changed), times, a.cheap, max(1, a.parts))
    every = "every check" if not out["checks"] else f"{out['count']} checks"
    print(f"ci_test_parts: {every}, {out['seconds']} s of {out['all']} s by main's timings, "
          f"{len(json.loads(out['shards']))} part(s)")
    lines = [f"{k}={v}" for k, v in out.items()]
    for line in lines:
        print(line if not line.startswith("checks=") or len(line) < 400 else line[:400] + " ...")
    path = os.environ.get("GITHUB_OUTPUT")
    if path:
        with open(path, "a", encoding="utf-8") as f:
            f.write("".join(line + "\n" for line in lines))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
