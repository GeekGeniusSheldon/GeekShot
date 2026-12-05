"""The traced sun shadow goes where the area's lighting reads it (gpu/vk/vk_rt_mask.cpp channels_default).

The light mask's channels (shaders/rt_ao_apply.comp): r the SSAO, g the cascades' shadow, b the characters', a the static
world's shadow map; the sun is g x b x a. With the foliage in the top level the traced shadow went into a and g, b were made
one. Hyrule Field and the castle's drawbridge have no static shadow map: their combine (590952439f58fc96) writes r and g
alone (write mask 0x3; Kokiri's and the Market's write 0xb), and their lighting reads no a. The traced shadow put in a was
lost there, and with g made one the sun lit what the game's cascades shade: castle-gate's floor under the gatehouse. So an
area whose combine writes no a gets the traced shadow in g and keeps a. This runs channels_default's rules, read from the
source, for every case, and checks the combine's write mask is what decides; broken copies must be caught.

    python -I -B tests/test_rt_mask_static_channel.py
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MASK = ROOT / "gpu" / "vk" / "vk_rt_mask.cpp"
KEEP, AO, SHADOW, MIN_SHADOW, ONE = 0, 1, 3, 4, 7


def channels(src, bits, static_channel, foliage):
    """channels_default's body run in Python (its ternaries and its if are plain enough to rewrite)"""
    m = re.search(r"void channels_default\(int bits, int chan\[4\], bool static_channel\) \{(.*?)\n\}", src, re.S)
    if not m:
        return None
    code = m.group(1)
    code = code.replace("foliage_traced()", "foliage").replace("&&", " and ").replace("||", " or ").replace("!(", "not (")
    code = code.replace("kShadow", "2").replace("kAO", "1")
    code = re.sub(r"const bool (\w+) =", r"\1 =", code)
    code = re.sub(r"bits & (\d) \? (\d) : (\d)", r"(\2 if bits & \1 else \3)", code)
    code = re.sub(r"(\w+) \? (\w+) : (\w+)", r"(\2 if \1 else \3)", code)
    code = code.replace("bits & 2 and foliage", "(bits & 2) != 0 and foliage")
    py, depth = [], 0
    for line in code.splitlines():
        t = line.strip().rstrip(";")
        if not t:
            continue
        if t.startswith("if ") and t.endswith("{"):
            py.append("    " * depth + "if " + t[3:-1].strip() + ":")
            depth += 1
        elif t == "} else {":
            py.append("    " * (depth - 1) + "else:")
        elif t == "}":
            depth -= 1
        else:
            py.append("    " * depth + t)
    env = {"bits": bits, "static_channel": static_channel, "foliage": foliage, "chan": [None] * 4}
    try:
        exec("\n".join(py), {}, env)
    except Exception:
        return None
    return env["chan"]


def problems(src):
    bad = []
    for foliage in (True, False):
        c = channels(src, 3, True, foliage)
        if c is None:
            return ["channels_default not found or not readable"]
        if c[0] != AO or c[3] != SHADOW or c[1] != (ONE if foliage else KEEP):
            bad.append("an area with a static map: the traced shadow in a (as before), got %s" % c)
        c = channels(src, 3, False, foliage)
        if c[3] != KEEP or c[1] != (SHADOW if foliage else MIN_SHADOW):
            bad.append("an area with no static map (foliage %s): the traced shadow must be in g and a kept, got %s" % (foliage, c))
        c = channels(src, 1, False, foliage)
        if c != [AO, KEEP, KEEP, KEEP]:
            bad.append("AO alone changes no shadow channel, got %s" % c)
    if "k.combine_static = (s.chmask.mask & 8) != 0;" not in src:
        bad.append("whether the area has a static channel is not the combine's write mask (a)")
    if "channels_default(bits, chan, k.combine_static);" not in src:
        bad.append("the pass does not hand the combine's static channel to channels_default")
    return bad


def main():
    src = MASK.read_text(encoding="utf-8")
    bad = problems(src)
    if bad:
        raise SystemExit("\n".join(bad))
    broken = {
        "a written where there is none": src.replace("        chan[3] = 0;\n    }", "        chan[3] = 3;\n    }"),
        "g made one where there is no a": src.replace("chan[1] = all ? 3 : 4;", "chan[1] = all ? 7 : 4;"),
        "the write mask's g bit read": src.replace("(s.chmask.mask & 8) != 0;", "(s.chmask.mask & 2) != 0;"),
    }
    for what, copy in broken.items():
        if not problems(copy):
            raise SystemExit("a broken copy passed: " + what)
    print("PASS: the traced sun shadow in a where the combine writes a, in g where it does not; broken copies caught")


if __name__ == "__main__":
    main()
