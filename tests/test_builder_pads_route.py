"""A game's controller reads go to the builder's pads whenever the builder serves them (every start it makes, confined
or not); ordinary SDL reads stay local.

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
    # (the pads are the builder's whenever it gives the game the slot, confined or not: every start it makes; the game's
    # own SDL then opens no controller, so none is read twice)
    pads_rs = (ROOT / 'game/crates/longshot-game/src/builder_link/pads.rs').read_text(encoding='utf-8')
    remote = block(pads_rs, 'pub extern "C" fn game_builder_pads_remote() -> c_int {')
    if 'confined()' in remote or 's = if serves { 2 } else { 1 };' not in remote:
        raise SystemExit('FAIL: game_builder_pads_remote hinges on confinement, not on the builder serving the slot')
    pad_sdl = (ROOT / 'host/pad_sdl.c').read_text(encoding='utf-8')
    start = block(pad_sdl, 'static int pads_start(void) {')
    if start.index('if (game_builder_pads_remote())') > start.index('hos_sdl_hint('):
        raise SystemExit('FAIL: pad_sdl.c sets its SDL controller up before it asks whether the builder reads the pads')
    # (the Switch 2 Pro Controller's reader is the builder's: a scan is unavailable only without the builder's pads)
    nfp = (ROOT / 'host/nn_nfp.c').read_text(encoding='utf-8')
    scan = block(nfp, 'int hos_nfc_scan(int start) {\n    if (!game_builder_pads_remote())')
    if 'if (!game_builder_pads_remote()) return 7;' not in scan:
        raise SystemExit('FAIL: nn_nfp.c hos_nfc_scan is not unavailable (7) exactly when the builder serves no pads')
    sys_rs = (ROOT / 'builder/crates/build-core/src/sys.rs').read_text(encoding='utf-8')
    if 'crate::sandbox_linux::pads_slot(cmd)' not in sys_rs or 'crate::sandbox_windows::pipes_unconfined(cmd)' not in sys_rs:
        raise SystemExit('FAIL: the builder does not give every start it makes the pads slot (Linux and Windows)')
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
