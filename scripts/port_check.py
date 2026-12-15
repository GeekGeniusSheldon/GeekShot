#!/usr/bin/env python3
"""`scripts/port_check.py`: read a port back and ask whether each pair really is the same thing.

`sites_port.py` writes where a row's point is in another game build. This reads the tables it wrote and, for every
pair, measures the pair with a check the port itself did not use to decide: for a function, the share of its
instruction words that read alike once the fields that move between builds (immediates, branch distances) are
cleared, and how close its instruction count is; for a datum, the share of the bytes around it that read alike. What
is ranked worst goes to a person, with the two builds' words beside each other, so a wrong address is found here and
not in the game.

    python3 -I scripts/port_check.py --tables game --from-image <work>/111/image --to-image <work>/113/image
"""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sites_port import Port, parse_signature, point_of  # noqa: E402


class Check(Port):
    def __init__(self, args):
        super().__init__(args)
        self.pairs = []

    def collect(self):
        for r in self.rows:
            old_addr, off, _ = point_of(r, self.old_build)
            new_addr, new_off, _ = point_of(r, self.new_build)
            if old_addr is None or new_addr is None:
                continue
            self.pairs.append((r, old_addr, off, new_addr, new_off))
        return self.pairs

    def checks(self):
        """Ask the new build what it asks of a row that names it: the entry's place, then the signature there,
        then the guards the callback leans on elsewhere in the function. This is the table reader's own rule
        (docs/dev/reference/hooks.md), read straight off the image."""
        bad, ok = [], 0
        for r in self.rows:
            e = r["builds"].get(self.new_build)
            if not e or "data" in e:
                continue
            fn = int(e["fn"].split("_")[1], 16) if "fn" in e else None
            if fn is None:
                continue
            why = []
            sig = parse_signature(e.get("signature") or r.get("signature") or "")
            sig_off = e.get("signature_offset", r.get("signature_offset") or 0)
            if sig and not self.holds(fn, sig_off, sig):
                why.append(f"signature at +{sig_off:#x} does not read there")
            for g in (e.get("guards") or r.get("guards") or []):
                if not self.holds(fn, g.get("offset", 0), parse_signature(g.get("signature", ""))):
                    why.append(f"guard at +{g.get('offset', 0):#x} differs there")
            if why:
                bad.append((r, fn, why))
            else:
                ok += 1
        return ok, bad

    def holds(self, fn, off, words):
        for i, (w, m) in enumerate(words):
            got = self.new_image.word(fn + off + i * 4)
            if got is None or got & m != w & m:
                return False
        return True

    def measure(self):
        out = []
        for r, old_addr, off, new_addr, new_off in self.pairs:
            if self.is_data(r):
                score = self.data_score(old_addr, new_addr)
                shape = ""
            else:
                # what matters is the code at the site, not the whole function: a 7,000 instruction function
                # recompiled is not a reason to doubt the twenty words around the point
                eo = self.old.functions().get(old_addr, 0)
                en = self.new.functions().get(new_addr, 0)
                window = 20
                # each build's own entry names its own offset into the function: compare point to point
                a = old_addr + off
                b = new_addr + new_off
                sa = self.same_words(a, b, min(window, max(eo - off, 1)))
                sb = self.same_words(max(old_addr, a - window), max(new_addr, b - window), window)
                score = max(sa, sb)
                shape = "at +%#x -> +%#x, insns %d -> %d" % (off, new_off, eo, en)
            out.append((score, r, old_addr, off, new_addr, shape))
        out.sort(key=lambda t: t[0])
        return out

    def data_score(self, old_addr, new_addr):
        a = self.old_image.bytes_at(old_addr, 128)
        b = self.new_image.bytes_at(new_addr, 128)
        n = min(len(a), len(b))
        if not n:
            return 0.0
        return sum(1 for x, y in zip(a[:n], b[:n]) if x == y) / n

    def audit(self, worst=25):
        rows = self.measure()
        code = [t for t in rows if not self.is_data(t[1])]
        data = [t for t in rows if self.is_data(t[1])]
        lines = [f"pairs read back: {len(rows)}  (functions {len(code)}, data {len(data)})", ""]

        def bucket(seq, label):
            bands = [(0.0, 0.5), (0.5, 0.8), (0.8, 0.99), (0.99, 1.01)]
            line = [label]
            for lo, hi in bands:
                line.append(f"{lo:.2f}-{hi:.2f}: {sum(1 for t in seq if lo <= t[0] < hi)}")
            lines.append("  ".join(line))

        bucket(code, "functions, words alike:")
        bucket(data, "data, bytes alike:      ")
        ok, bad = self.checks()
        lines += ["", f"signature and guard checks over the new build: {ok} hold, {len(bad)} do not"]
        for r, fn, why in bad:
            lines.append(f"  {r['kind']:8s} {r['name']:42s} f_{fn:08x}  {'; '.join(why)}")
        lines += ["", "code at the function's entry, for comparison:"]
        entry = [self.same_words(o, n, min(self.old.functions().get(o, 0), self.new.functions().get(n, 0)))
                 for row, o, off, n, noff in self.pairs if not self.is_data(row)]
        lines.append(f"  functions, words alike from the entry: 0.00-0.50: {sum(1 for s in entry if s < 0.5)}"
                     f"  0.50-0.80: {sum(1 for s in entry if 0.5 <= s < 0.8)}"
                     f"  0.80-0.99: {sum(1 for s in entry if 0.8 <= s < 0.99)}"
                     f"  0.99+: {sum(1 for s in entry if s >= 0.99)}")
        lines += ["", f"the {worst} weakest pairs, for a person to read:"]
        for score, r, old_addr, off, new_addr, shape in rows[:worst]:
            lines.append(
                f"  {score:5.2f} {r['kind']:8s} {r['name']:42s} 0x{old_addr:08x} -> 0x{new_addr:08x} +{off:x}  {shape}"
            )
        return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--tables", default="game")
    ap.add_argument("--from-image", required=True)
    ap.add_argument("--to-image", required=True)
    ap.add_argument("--db-from")
    ap.add_argument("--db-to")
    ap.add_argument("--worst", type=int, default=25)
    a = ap.parse_args()
    c = Check(a)
    c.collect()
    print(c.audit(a.worst))


if __name__ == "__main__":
    main()
