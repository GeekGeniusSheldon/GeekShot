#!/usr/bin/env python3
"""The Main tier's timings job (.forgejo/workflows/ci.yml, times): put the parts' timings over the older ones.

    python3 -I scripts/ci_merge_times.py --older OLD.json --parts DIR --out NEW.json [--github-output FILE]

OLD.json is the newest saved timings (the cache run-all-times-<run>, else tests/run_all_times.json), DIR holds what
each part of the tests job wrote with run_all.py --times-out (`{os: {check: seconds}}`, every check the part ran, a fast
one too). Each part's times replace the older ones of the checks it ran; a check whose part's upload never arrived (a
forge error) keeps its older time, so the next split and Quick's --budget still know it. The merged file keeps the checks
of TIMES_MIN seconds or more, as run_all.py's own (a check that got fast is dropped, counted as 1 s again). A part file that can't be read is left out with a warning, and so is a time
that is no number (the file's other times are kept). When no part
arrived nothing is written and `merged=false` goes to --github-output: the job passes and saves nothing. Standard
library only.
"""
import argparse
import json
import pathlib
import sys

TIMES_MIN = 2.0   # (as tests/run_all.py's TIMES_MIN: the timings keep the checks that took this long or longer)


def read(path):
    """A timings file's {os: {check: seconds}}, or None when it can't be read"""
    try:
        data = json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, ValueError) as e:
        return None, str(e)
    if not isinstance(data, dict) or not all(isinstance(v, dict) for v in data.values()):
        return None, "not {os: {check: seconds}}"
    # (a time that is no number (a string, true, null, Infinity, NaN), below 0 or over a year is left out, with a warning: the
    # file's other times are kept)
    good = {}
    for os_name, times in data.items():
        good[os_name] = {}
        for check, t in times.items():
            # (0 to a year: compared, never converted, so an integer too large for a float raises nothing)
            if isinstance(t, (int, float)) and not isinstance(t, bool) and 0 <= t <= 3.2e7:
                good[os_name][check] = t
            else:
                print("::warning::%s: %s's time %r (%s) is no number: left out" % (path, check, t, os_name))
    return good, None


def merge(older, parts):
    """(the merged timings, how many parts were used): the parts' times over the older ones"""
    merged = {os_name: dict(times) for os_name, times in (older or {}).items()}
    used = 0
    for part in parts:
        used += 1
        for os_name, times in part.items():
            merged.setdefault(os_name, {}).update(times)
    merged = {os_name: {c: t for c, t in times.items() if t >= TIMES_MIN} for os_name, times in merged.items()}
    return merged, used


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--older")
    p.add_argument("--parts", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--github-output")
    a = p.parse_args(argv)
    older = None
    if a.older and pathlib.Path(a.older).is_file():
        older, why = read(a.older)
        if older is None:
            print("::warning::the older timings %s left out: %s" % (a.older, why))
    parts = []
    for path in sorted(pathlib.Path(a.parts).glob("*.json")) if pathlib.Path(a.parts).is_dir() else []:
        data, why = read(path)
        if data is None:
            print("::warning::%s left out: %s" % (path.name, why))
        else:
            parts.append(data)
    merged, used = merge(older, parts)
    ok = used > 0
    if ok:
        out = pathlib.Path(a.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(json.dumps(merged, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        print("timings: %d part(s) over %s; %s" % (used, "the older ones" if older else "none older",
              ", ".join("%d checks (%s)" % (len(t), o) for o, t in sorted(merged.items()))))
    else:
        print("::warning::no part's timings: nothing saved")
    if a.github_output:
        with open(a.github_output, "a", encoding="utf-8") as f:
            f.write("merged=%s\n" % ("true" if ok else "false"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
