#!/usr/bin/env python3
"""Fold every builder's in-game edits into one shipped event config.

Each builder's Christmas mod keeps its props edits in its mod store file:
  <Longshot user folder>/modstore/global/system~christmas.json
which wraps {"format":1, ..., "data": {"props_placed": [ ... ], "props_removed": [ shipped ids ... ]}} (its "placed"
and "removed" are the light strings'). A store of the props mod from before the two were one,
system~christmas-props.json, holds them as "placed" and "removed", and is read too. A bare
{"placed": [...], "removed": [...]} is accepted too. Game logs work as well: the mod writes one JSON line per change
("props: placed {...}", "props: removed (shipped) {..id..}", "props: retuned {...}"), and this tool can read them
with --log.

Apply the edits in the order the inputs are given on the command line, to the shipped placement file (default
data/props.json): removals drop shipped ids; placements add, skipping ones already present (same map, prop and
position, height included); a retune updates that placement's pose in place. Write the merged config to --out
(default: in place, keeping a .bak beside it). The merged file is what the mod ships on event day.

  usage: merge-event-config.py [--props PATH] [--store PATH ...] [--log PATH ...] [--out PATH]
"""
import argparse
import json
import re
import shutil
import sys
from pathlib import Path
from typing import Any


def key_of(p: dict) -> tuple:
    at = p["position"] if "actorTypes" in p else p

    def rnd(v):
        return round(v, 3) if isinstance(v, (int, float)) else None

    return (p.get("map"), p.get("prop"), rnd(at.get("x")), rnd(at.get("y")), rnd(at.get("z")))


class InOrder(argparse.Action):
    """Collect --store and --log paths in one list, in the order they were typed, keeping which is which."""

    def __call__(self, parser, ns, value, option_string=None):
        lst = getattr(ns, "inputs", None)
        if lst is None or not isinstance(lst, list):
            lst = []
            setattr(ns, "inputs", lst)
        lst.append((self.dest, value))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--props", default=str(Path(__file__).resolve().parent.parent / "data/props.json"))
    ap.add_argument("--store", dest="store", action=InOrder, default=None, metavar="PATH",
                    help="a mod store json file (system~christmas.json)")
    ap.add_argument("--log", dest="log", action=InOrder, default=None, metavar="PATH",
                    help="a game log file with the mod's props: lines")
    ap.add_argument("--out", default=None, help="where to write (default: --props in place, with a .bak)")
    args = ap.parse_args()
    inputs = getattr(args, "inputs", None) or []

    base = json.loads(Path(args.props).read_text())
    by_id = {p.get("id"): p for p in base if p.get("id")}
    seen = {key_of(p) for p in base}

    added, dropped, dupe, retuned = 0, 0, 0, 0
    edits: list[tuple[str, Any]] = []  # ("drop", id) | ("add", place) | ("retune", place-or-pose)

    line = re.compile(r"props: (placed|removed \(shipped\)|removed|retuned) (\{.*\})")

    for kind_in, path in inputs:
        if kind_in == "store":
            data = json.loads(Path(path).read_text())
            # A mod's store file wraps its keys: {"format":1,"data":{"placed":[...],"removed":[...]}}. A bare
            # {"placed": ...} is accepted too (a hand-written file, or a plain copy of the data object).
            d: Any = data["data"] if isinstance(data, dict) and isinstance(data.get("data"), dict) else data
            if not isinstance(d, dict):
                d = {}
            if "props_placed" in d or "props_removed" in d:
                d = {"placed": d.get("props_placed"), "removed": d.get("props_removed")}
            else:  # (the props mod's own store; light strings, which have no prop, are left out)
                d = {**d, "placed": [p for p in d.get("placed") or [] if "prop" in p]}
            for r in d.get("removed", []) or []:
                edits.append(("drop", r))
            for pl in d.get("placed", []) or []:
                edits.append(("add", pl))
        else:
            for text in Path(path).read_text(errors="replace").splitlines():
                m = line.search(text)
                if not m:
                    continue
                kind, blob = m.groups()
                try:
                    payload = json.loads(blob)
                except json.JSONDecodeError:
                    continue
                if kind == "placed":
                    edits.append(("add", payload))
                elif kind == "retuned":
                    edits.append(("retune", payload))
                else:
                    edits.append(("drop", payload.get("id")))

    def fresh_id() -> str:
        n = added + 1
        while f"u-merged-{n}" in by_id or f"u-merged-{n}" in base:
            n += 1
        return f"u-merged-{n}"

    def add_place(p: dict) -> None:
        nonlocal added, dupe
        if p.get("id") in by_id:
            dupe += 1
            return
        k = key_of(p)
        if k in seen:
            dupe += 1
            return
        if not p.get("id"):
            p["id"] = fresh_id()
        base.append(p)
        by_id[p["id"]] = p
        seen.add(k)
        added += 1

    for kind, payload in edits:
        if kind == "drop":
            pid = payload if isinstance(payload, str) else payload.get("id")
            old = by_id.pop(pid, None)
            if old is not None:
                base.remove(old)
                seen.discard(key_of(old))
                dropped += 1
        elif kind == "retune":
            p = payload
            target = by_id.get(p.get("id"))
            if target is not None:
                moved = 0
                for k in ("yaw", "pitch", "scale"):
                    if k in p and target.get(k) != p[k]:
                        target[k] = p[k]
                        moved = 1
                retuned += moved
            elif "map" in p and "prop" in p:
                add_place(p)  # a built placement retuned in a log that has no earlier placed line for it
        else:
            add_place(payload)

    out = Path(args.out or args.props)
    if out == Path(args.props):
        shutil.copyfile(out, str(out) + ".bak")
    out.write_text(json.dumps(base, indent=2) + "\n")
    print(f"{args.props}: {len(base)} placements ({dropped} dropped, {added} added, {retuned} retuned, "
          f"{dupe} already there) -> {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
