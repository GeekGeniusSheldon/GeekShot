# NVIDIA DLSS Frame Generation's runtime and its refusals (gpu/vk/vk_dlss.cpp, scripts/fetch.py dlss), game-free: the
# runtime installed and looked for by one name, given up after a few refused sets in a row, each skip's reason said.
import re
import unittest

from tests.py.support import ROOT, load


def function(text, marker):
    start = text.index(marker)
    depth, at = 0, text.index("{", start)
    while True:
        depth += (text[at] == "{") - (text[at] == "}")
        at += 1
        if depth == 0:
            return text[start:at]


class FrameGen(unittest.TestCase):
    src = (ROOT / "gpu" / "vk" / "vk_dlss.cpp").read_text(encoding="utf-8")

    def test_runtime_name(self):
        ngx = load("scripts/fetch.py", "fetch_for_dlssg").DLSS
        names = re.findall(r'constexpr const char\* kFgRuntime = "([^"]+)";', self.src)
        self.assertEqual(len(names), 2)
        self.assertEqual(ngx.runtime_name("windows", "framegen"), names[0])
        self.assertTrue(ngx.runtime_name("linux", "framegen").startswith(names[1]))
        self.assertIn("framegen", ngx.RUNTIMES)

    def test_refusals(self):
        src = self.src
        off = re.search(r"constexpr int kFgRefusalsOff = (\d+);", src)
        self.assertTrue(off and 1 < int(off.group(1)) <= 8)
        fg = src[src.index("struct Fg {"):]
        self.assertRegex(fg[:fg.index("\n};")], r"\n    int refusals = 0;")
        frames = function(src, "int dlss_fg_frames(")
        started = frames.index("if (!fg_start(g) || count < 1) return skip(dlss_why() != DLSS_OK ? FG_SKIP_DEVICE : FG_SKIP_START);")
        given_up = frames.find("if (g.refusals >= kFgRefusalsOff) {")
        self.assertTrue(started < given_up < frames.index("NGX_VK_CREATE_DLSSG("))
        self.assertIn("if (g.feature) fg_release(g);", frames[given_up:frames.index("}", given_up)])
        self.assertIn("return g.refused++, skip(FG_SKIP_REFUSED);", frames[given_up:given_up + 300])
        refused = frames.index("was refused (%#x)")
        off_at = frames.find("if (++g.refusals == kFgRefusalsOff) {", refused)
        self.assertTrue(off_at >= 0 and "g.start_failed = true;" in frames[off_at:off_at + 200])
        self.assertTrue(refused < frames.find("    fg_barrier(cmd);\n    g.refusals = 0;") < frames.index("g.made++;"))
        self.assertRegex(frames, re.compile(r"static bool told = false;.*?made frames asked, but its runtime makes %u at most"
                                            r".*?return g\.too_many\+\+, skip\(FG_SKIP_TOO_MANY\);", re.S))
        for line, why in (("if (!fg_possible()) return ", "FG_SKIP_OFF"),
                          ("if (g.inputs == g.used || !g.rw) return ", "FG_SKIP_INPUTS")):
            at = frames.find(line)
            self.assertTrue(at >= 0 and "skip(%s)" % why in frames[at:frames.index("\n", at)], why)
        self.assertIn("if (!blend) return g.not_blended++, 0;", frames)
        self.assertRegex(frames, re.compile(r"g\.made\+\+;.*?skip\(FG_SKIP_NONE\);\s*return count;", re.S))
        skip_at = function(src, "int dlss_fg_skip(unsigned* most) {")
        self.assertTrue("fg_skip.load(" in skip_at and "fg_skip_most.load(" in skip_at)
        start = function(src, "bool fg_start(Fg& g) {")
        for needle in ("runtime_dirs(game_dir())", "kFgRuntimeName", "dlss_checks::ascii(fs::canonical("):
            self.assertIn(needle, start)
