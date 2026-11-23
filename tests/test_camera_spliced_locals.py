"""C spliced after an instruction (Lifter.after: the hook sites' after form, nx2/hooks.py) keeps its function's registers in
the context, game-free: guest_locals.keep_spliced puts every such function in no_local, and a function with none keeps its
integer and NZCV locals."""
import os
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "nx2"))
sys.path.insert(0, str(ROOT / "third_party" / "a64-kit" / "lift"))


class SplicedLocals(unittest.TestCase):
    def test_emission(self):
        import a64_lift
        import guest_locals
        entry, other = 0x1000, 0x2000
        image = SimpleNamespace(entries={entry, other}, hooks={})
        lifter = a64_lift.Lifter(image)
        for e in (entry, other):
            lifter.funcs[e] = ({e: (("op",), 1), e + 4: (("ret",), 0)}, set())
        texts = {1: ("c->x[19] = c->x[19] + 1; c->z = c->x[19] == 0;", 0)}
        with patch.dict(os.environ, {"A64_LOCAL_REGS": "6", "A64_LOCAL_FLAGS": "1", "A64_KEEP_FLAGS": "1"}, clear=False):
            with patch.object(a64_lift, "local_regs", lambda: 6), patch.object(a64_lift, "local_flags", lambda: True):
                self.assertEqual(guest_locals.keep_spliced(lifter), 0, "no C spliced: nothing kept")
                emitted, _ = lifter.emit_function(other, texts)
                self.assertIn("x19_ = c->x[19]", emitted)
                self.assertIn("fz_ = c->z", emitted)
                lifter.after[entry] = "{ hos_after(c); }"
                self.assertEqual(guest_locals.keep_spliced(lifter), 1)
                self.assertIn(entry, lifter.no_local)
                self.assertNotIn(other, lifter.no_local)


if __name__ == "__main__":
    unittest.main()
