"""The free camera's hook goes at the head of the view's loop in f_804e48c0: the hook site camera.view (host/game/sites/<build id>/
sites.toml), before the instruction at +0x7a8, with host/oot_sites.c's callback hos_oot_free_view(c, x20).

The text patch it replaced (nx2/oot_patches.py patch_view, deleted) looked for the loop head's label, L_804e5068, with or without
the interrupt poll after it (nx2/poll.py moved the poll before each backward goto). A before site is placed by the instruction's
address, after its label, on every way into it: the loop's entry and each time round, whatever text the lift writes there.
The emit puts it after the label and before the instruction's own C (nx2/fastfp.py's "(hooks)" lines), checked here on that
copy of the emit.

python -I -B tests/test_free_view_anchor.py
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
from sitecheck import ROOT, check, site, callback, gone, hooks  # noqa: E402


def main():
    x = site("camera.view", "f_804e48c0", "before", 0x7a8)
    check("x20:ptr:view" in x.args, "the site does not name the view")
    check("return;" not in hooks.line(x), "the hook leaves the loop")
    check("hos_oot_free_view(c, c->x[20]);\n    return 0;" in callback("int hos_site_camera_view("),
          "the callback does not hand the view to hos_oot_free_view")
    emit = (ROOT / "nx2" / "fastfp.py").read_text(encoding="utf-8")
    label, before = emit.index('out.append("L_%08x:;" % pc)'), emit.index("out.append(site_before[pc])  # (hooks)")
    check(label < before < emit.index('if kind == "op":', before), "a before site's C is not after the label and before the instruction")
    gone("804e48c0", "804e5068", "hos_oot_free_view")
    print("PASS: the free camera's hook is a before site at the head of the view's loop")


if __name__ == "__main__":
    main()
