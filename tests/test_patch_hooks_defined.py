"""Every host function the game's patches call (nx2/oot_patches.py's extern declarations, put into the lifted game) is defined in
host/ or gpu/vk/. #2617 took hos_disable_camera_centering out of host/mouse_native.c while the patch still called it: every
build of main then failed at the link (undefined symbol), which no source check saw.
python -I -B tests/test_patch_hooks_defined.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    # (the declarations are C in Python strings: their "\\n"s made line ends, so each starts a line)
    patches = (ROOT / "nx2" / "oot_patches.py").read_text(encoding="utf-8").replace("\\n", "\n")
    # (an extern declaration, or one without the word as the output size's: a type, the name, its parameter list)
    names = sorted(set(re.findall(r"(?:extern\s+[\w\s\*]+?|\b(?:u?int(?:8|16|32|64)_t|int|void)\s+\*?)\b(hos_\w+)\s*\(", patches)))
    if not names:
        raise SystemExit("FAIL: no hos_ declarations found in nx2/oot_patches.py")
    sources = []
    for d in ("host", "gpu/vk"):
        for p in (ROOT / d).rglob("*"):
            if p.suffix in (".c", ".cpp") and p.is_file():
                sources.append(p.read_text(encoding="utf-8", errors="replace"))
    text = "\n".join(sources)
    missing = []
    for n in names:
        # (a definition: the name, its parameter list, then a body's brace, at the start of a line)
        if not re.search(r"^[\w \*]*\b" + n + r"\s*\([^;{]*\)\s*\{", text, re.M):
            missing.append(n)
    if missing:
        raise SystemExit("FAIL: called by the game's patches but defined nowhere in host/ or gpu/vk/: " + ", ".join(missing))
    print("PASS: the %d host functions the game's patches call are all defined" % len(names))


if __name__ == "__main__":
    main()
