"""A confined game's controller reads go to the builder's pads; ordinary SDL reads stay local.

Cuts host/hos_sdl.c's real axis wrapper and its PAD_REMOTE macro, with a native backend that sees no input and the
builder's client (game/game.h game_builder_pad_axis, builder_link/pads.rs; its own logic is that module's Rust unit
tests) stubbed to see a held stick. Run: python -I tests/test_builder_pads_route.py --cc clang
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from srccut import block

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cc', default=os.environ.get('CC') or shutil.which('clang') or 'cc')
    args = parser.parse_args()
    text = (ROOT / 'host/hos_sdl.c').read_text(encoding='utf-8')
    source = block(text, 'int16_t hos_sdl_pad_axis(')
    macro = next(line for line in text.splitlines() if line.startswith('#define PAD_REMOTE(value)'))
    fixture = r'''
#include <stdint.h>
#include <stdio.h>
static int remote, native_calls;
int game_builder_pads_remote(void) { return remote; }
int16_t game_builder_pad_axis(void *pad, int axis) { (void)pad; return axis == 0 ? 24000 : 0; }
static int16_t native_axis(void *pad, int axis) { (void)pad; (void)axis; native_calls++; return 0; }
#define CALL(type, fn) native_axis
MACRO
SOURCE
int main(void) {
    if (hos_sdl_pad_axis((void *)1, 0) != 0 || native_calls != 1) return 1;
    remote = 1;
    if (hos_sdl_pad_axis((void *)1, 0) != 24000 || native_calls != 1) {
        fputs("FAIL: a confined pad did not read the builder's stick\n", stderr); return 1;
    }
    puts("ok: the builder's input when remote, SDL's otherwise");
    return 0;
}
'''.replace('MACRO', macro).replace('SOURCE', source)
    with tempfile.TemporaryDirectory(prefix='builder-pads-route-') as tmp:
        c, exe = Path(tmp) / 'check.c', Path(tmp) / 'check.exe'
        c.write_text(fixture, encoding='utf-8')
        subprocess.run([args.cc, '-std=c11', '-Wall', '-Wextra', str(c), '-o', str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    main()
