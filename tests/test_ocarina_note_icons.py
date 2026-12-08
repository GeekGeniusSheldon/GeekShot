"""Game-free: the ocarina's note icons follow the Controls tab's Ocarina controls row (kingo's #1303). host/prompts.c's
texture_runs, compiled as it is, reads a face's textures.bin written as build-assets' textures.rs writes it (each entry's u16
its flags: 1 a note as the Switch 2 plays it, 2 a note as the row's N64 / GameCube plays it, 0 anything else) and chooses:
with Switch 2 the notes of each button's bound pad input and nothing of the N64's; with N64 / GameCube the A button's
input for the low D and the four arrows, and none of the Switch 2's notes; the other entries as before either way. Also
that the start's file and the live writes follow the row (its key, and the live loop's compare), and that the builder
writes the flags texture_runs reads.

python -I -B tests/test_ocarina_note_icons.py [--cc CC]   ($CC, else gcc, else clang)
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
SW_A, SW_L, SW_R = 0, 6, 7
SOUTH, EAST, LSHOULDER, RSHOULDER = 0, 1, 9, 10
ALWAYS = 0xFF
# (Switch button, pad input, flags, the run's offset): what textures.rs writes for a face, in its order
ENTRIES = [
    (SW_L, LSHOULDER, 1, 100),    # the L note on the left shoulder, as the Switch 2 plays it
    (SW_L, RSHOULDER, 1, 101),    # ... on the right shoulder
    (SW_R, RSHOULDER, 1, 102),    # the R note on the right shoulder
    (SW_A, SOUTH, 2, 200),        # the low D (the L note's texture) on the A button's input, south
    (SW_A, EAST, 2, 201),         # ... east
    (ALWAYS, 0, 2, 202),          # the arrows, always with N64 / GameCube
    (SW_A, SOUTH, 0, 300),        # a letter (KeyTexFont) on the A button's input: no flags
    (ALWAYS, 0, 0, 301),          # the controller picture: always
]


def block(text, marker):
    start = text.index(marker)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def textures_bin():
    out = b"HPTX" + struct.pack("<I", len(ENTRIES))
    for sw, pad, flags, off in ENTRIES:
        out += struct.pack("<BBHI", sw, pad, flags, 1) + struct.pack("<II", off, 1) + b"x"
    return out


MAIN = r"""
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %%d: %%s\n", __LINE__, #c); fails++; } } while (0)
static int chosen(const uint8_t *t, long tn, const int *bind, int n64, uint32_t off) {
    size_t n;
    Run *runs = texture_runs(t, tn, bind, n64, &n);
    int found = 0;
    for (size_t i = 0; i < n; i++) found |= runs[i].off == off;
    free(runs);
    return found;
}
int main(void) {
    int bind[HOS_SW_N];
    for (int i = 0; i < HOS_SW_N; i++) bind[i] = -1;
    bind[HOS_SW_A] = %(south)d, bind[HOS_SW_L] = %(lshoulder)d, bind[HOS_SW_R] = %(rshoulder)d;
    /* Switch 2: each note its button's bound input, none of the N64's; the rest as before */
    CHECK(chosen(bin, sizeof bin, bind, 0, 100) && !chosen(bin, sizeof bin, bind, 0, 101) && chosen(bin, sizeof bin, bind, 0, 102));
    CHECK(!chosen(bin, sizeof bin, bind, 0, 200) && !chosen(bin, sizeof bin, bind, 0, 201) && !chosen(bin, sizeof bin, bind, 0, 202));
    CHECK(chosen(bin, sizeof bin, bind, 0, 300) && chosen(bin, sizeof bin, bind, 0, 301));
    /* N64 / GameCube: the A button's input for the low D, the arrows; none of the Switch 2's notes; the rest as before */
    CHECK(!chosen(bin, sizeof bin, bind, 1, 100) && !chosen(bin, sizeof bin, bind, 1, 102));
    CHECK(chosen(bin, sizeof bin, bind, 1, 200) && !chosen(bin, sizeof bin, bind, 1, 201) && chosen(bin, sizeof bin, bind, 1, 202));
    CHECK(chosen(bin, sizeof bin, bind, 1, 300) && chosen(bin, sizeof bin, bind, 1, 301));
    /* A on the east input (a Nintendo layout): its icon for the low D */
    bind[HOS_SW_A] = %(east)d;
    CHECK(!chosen(bin, sizeof bin, bind, 1, 200) && chosen(bin, sizeof bin, bind, 1, 201));
    if (!fails) puts("PASS: the note icons follow the Ocarina controls row: Switch 2's, or the N64's A and arrows");
    return fails != 0;
}
"""


def main():
    p = argparse.ArgumentParser(description=__doc__)
    # (run alone: $CC when set, else gcc, else clang; run_all.py passes its own with --cc)
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang") or "gcc")
    a = p.parse_args()
    src = (ROOT / "host" / "prompts.c").read_text(encoding="utf-8")
    api = (ROOT / "gpu" / "vk" / "vk_api.h").read_text(encoding="utf-8")
    rs = (ROOT / "builder" / "crates" / "build-assets" / "src" / "prompts" / "textures.rs").read_text(encoding="utf-8")
    # (the builder writes what texture_runs reads: the flags' values, as the u16 after the button and the input)
    for name, value in (("TEX_SWITCH_NOTE", 1), ("TEX_N64_NOTE", 2)):
        if not re.search(r"pub const %s: u16 = %d;" % (name, value), rs):
            raise SystemExit("FAIL: textures.rs has no %s = %d (texture_runs reads it so)" % (name, value))
    if "out.extend_from_slice(&flags.to_le_bytes());" not in block(rs, "pub fn textures_bin("):
        raise SystemExit("FAIL: textures_bin writes no flags")
    # (the start's file and the live writes follow the row)
    build = block(src, "static int build_textures_for(")
    live = block(src, "void hos_prompts_live(void) {")
    if "const int n64 = ocarina_n64();" not in build or "&n64, sizeof n64" not in build:
        raise SystemExit("FAIL: the start's textures do not follow the Ocarina controls row (their runs and their file's key)")
    if "tex_n64_part != n64" not in live or "live_textures(dir, face, bind, n64)" not in live:
        raise SystemExit("FAIL: a change of the Ocarina controls row does not reach the textures while the game runs")
    if "HOS_SETTING(ocarina_controls, 0) == 1" not in block(src, "static int ocarina_n64("):
        raise SystemExit("FAIL: ocarina_n64 does not read the row from the game's snapshot")
    blob = textures_bin()
    code = "\n".join((
        "#include <stdint.h>\n#include <stdio.h>\n#include <stdlib.h>\n#include <string.h>",
        block(api, "enum { HOS_SW_A") + ";",
        "typedef struct { uint32_t off, len, idx; const uint8_t *data; } Run;",
        "static void hos_log(const char *f, ...) { (void)f; }",
        "static inline uint32_t rd32le(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }",
        block(src, "static void add_run("),
        block(src, "static Run *texture_runs("),
        "static const uint8_t bin[] = {%s};" % ", ".join(str(b) for b in blob),
        MAIN % {"south": SOUTH, "east": EAST, "lshoulder": LSHOULDER, "rshoulder": RSHOULDER}))
    with tempfile.TemporaryDirectory(prefix="longshot-oc-icons-") as tmp:
        c = Path(tmp) / "t.c"
        c.write_text(code, encoding="utf-8")
        exe = Path(tmp) / ("t.exe" if sys.platform == "win32" else "t")
        subprocess.run([a.cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-o", str(exe), str(c)],
                       check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        if r.returncode:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
