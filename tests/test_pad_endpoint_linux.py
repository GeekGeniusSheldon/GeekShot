#!/usr/bin/env python3
"""Off Windows a DualSense's sound card is found by its name (host/hos_sdl.c pad_endpoint_by_name, #3003): the card the
pad's vibration already holds, else the one four-channel DualSense card there is, and none with several or none. The
function as the source has it, built with a made-up list of outputs; no game, no SDL, no pad."""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
HARNESS = r"""
#include <stdio.h>
#include <string.h>
#define HOS_OUTPUT_ID_CAP 64
#define HOS_OUTPUT_NAME_CAP 128
typedef struct { const char *name; int channels; } Out;
static Out outs[4];
static int count, held = -1, endpoint_guessed;
int rh_usb_token_of(const void *pad) { (void)pad; return held; }
static int hos_sdl_output_count(void) { return count; }
static int hos_sdl_output_info(int i, char *id, int idn, char *name, int namen) {
    snprintf(id, (size_t)idn, "%d", i), snprintf(name, (size_t)namen, "%s", outs[i].name);
    return 1;
}
static int hos_sdl_output_channels(int i) { return outs[i].channels; }
static int hos_sdl_output_resolve(const char *id) { return 100 + id[0] - '0'; }
@FUNCTION@
#define CHECK(c) do { if (!(c)) { printf("FAIL: line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    int pad = 0;
    outs[0] = (Out){"Speakers", 2};
    count = 1;
    CHECK(pad_endpoint_by_name(&pad) == -1);
    outs[1] = (Out){"Wireless Controller", 2};   /* (a DualShock 4's: two channels) */
    count = 2;
    CHECK(pad_endpoint_by_name(&pad) == -1);
    outs[2] = (Out){"DualSense wireless controller (PS5) Analog Surround 4.0", 4};
    count = 3;
    CHECK(pad_endpoint_by_name(&pad) == 102 && !endpoint_guessed);
    CHECK(pad_endpoint_by_name(NULL) == -1);
    outs[3] = (Out){"Wireless Controller", 4};   /* (a second: a name cannot say which is the pad's) */
    count = 4;
    CHECK(pad_endpoint_by_name(&pad) == -1);
    held = 103;   /* (the vibration plays this pad on it) */
    CHECK(pad_endpoint_by_name(&pad) == 103 && endpoint_guessed);
    puts("PASS: a DualSense's sound card found by name off Windows");
    return 0;
}
"""


def main():
    source = (ROOT / "host" / "hos_sdl.c").read_text(encoding="utf-8")
    found = re.search(r"^static int pad_endpoint_by_name\(void \*pad\) \{\n.*?^\}\n", source, re.M | re.S)
    if not found:
        print("FAIL: host/hos_sdl.c has no pad_endpoint_by_name")
        return 1
    if "return pad_endpoint_by_name(pad);" not in source:
        print("FAIL: pad_endpoint does not use pad_endpoint_by_name off Windows")
        return 1
    cc = os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
    if not cc:
        print("FAIL: no C compiler (set CC)")
        return 1
    with tempfile.TemporaryDirectory() as folder:
        c = pathlib.Path(folder) / "endpoint.c"
        exe = pathlib.Path(folder) / "endpoint.exe"
        c.write_text(HARNESS.replace("@FUNCTION@", found[0]), encoding="utf-8")
        subprocess.run([cc, "-std=gnu11", "-Wall", "-Werror", str(c), "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    sys.exit(main())
