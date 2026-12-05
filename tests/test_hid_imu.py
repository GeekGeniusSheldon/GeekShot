"""A controller's own sensors under Steam Input: host/pad_sdl.c asks the builder for them (game_builder_hid_imu,
build_core::hid_imu) beside SDL's pads, and lets them go when Motion controls is off.

- asked while Motion controls is on, for the families whose switch is on (HOS_DECK_IMU, HOS_STEAM_CONTROLLER_IMU,
  HOS_DUALSENSE_IMU), a Steam Controller's sensors turned on unless HOS_STEAM_CONTROLLER_IMU_ON=0, the Steam Input
  stand-in pad used last as the hint;
- read over SDL's pad only by hid_imu_over_pad (its controller's own input the newer, and no pad SDL reads the sensors
  of: the builder names the pad SDL opened on the reader's node, never by kind), its input age turned into the poll's
  clock;
- released (families 0: a Deck's setting put back, a Steam Controller's sensors off again) when Motion goes off and at
  shutdown;
- its reading has a source of its own in motion_poll (MOTION_SRC_HID), its serial the builder's, its name its family's,
  and the filter's learned bias kept by the builder's device id (8 kept, the oldest replaced; compiled here: a second
  controller of one kind starts unlearned);
- host/hid_imu.h (compiled here): the device table, the family names and hid_imu_over_pad, the same table as
  build_core::hid_imu's;
- the game opens no HID device: the C reader (hid_imu.c and its transports) does not come back.
The reader itself (the reports, the input signatures, the watched devices, the settings it writes, its timers) is
build_core::hid_imu's Rust unit tests.
Run: python -I tests/test_hid_imu.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cc", "{cc}"]

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves the check's own folder off the path)
from srccut import between  # noqa: E402

FIXTURE = r'''#include <stdio.h>
#include <string.h>
#include "hid_imu.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
int main(void) {
    /* the device table */
    CHECK(hid_imu_family(0x28DE, 0x1205) == HID_IMU_DECK);
    for (unsigned pid = 0x1302; pid <= 0x1305; pid++) CHECK(hid_imu_family(0x28DE, pid) == HID_IMU_TRITON);
    CHECK(hid_imu_family(0x28DE, 0x11FF) < 0);    /* Steam's stand-in pad, when it does not say what it stands for */
    CHECK(hid_imu_family(0x28DE, 0x1102) < 0);    /* the 2015 Steam Controller: another report, not read */
    CHECK(hid_imu_family(0x054C, 0x0CE6) == HID_IMU_DUALSENSE && hid_imu_family(0x054C, 0x0DF2) == HID_IMU_DUALSENSE);
    CHECK(hid_imu_family(0x054C, 0x09CC) < 0);    /* a DualShock 4: not a family yet */
    CHECK(hid_imu_family(0, 0) < 0);
    for (int i = 0; i < HID_IMU_DEVICES; i++)
        CHECK(hid_imu_devices[i].family < HID_IMU_FAMILIES && hid_imu_family_name(hid_imu_devices[i].family)[0] == 't');
    CHECK(!strcmp(hid_imu_family_name(HID_IMU_TRITON), "the Steam Controller"));
    CHECK(!strcmp(hid_imu_family_name(-1), "a controller"));
    /* the builder's numbers: bit n of the families wanted, the family read */
    CHECK(HID_IMU_DECK == 0 && HID_IMU_TRITON == 1 && HID_IMU_DUALSENSE == 2 && HID_IMU_FAMILIES == 3);
    printf("PASS: the device table knows the Deck, the Steam Controller and the DualSense, nothing else\n");
    /* the reader's controller or SDL's pad */
    CHECK(!hid_imu_over_pad(0, 0, 0, 0, 0));                    /* no reading: never */
    CHECK(hid_imu_over_pad(1, 0, 0, 0, 0));                     /* no pad with sensors: the reader */
    CHECK(!hid_imu_over_pad(1, 1, 0, 0, 5000));                 /* nothing moved on the reader's yet: the pad */
    CHECK(hid_imu_over_pad(1, 1, 0, 7000, 5000));               /* the reader's controller picked up after the pad */
    CHECK(!hid_imu_over_pad(1, 1, 0, 5000, 7000));              /* the pad used after it */
    CHECK(!hid_imu_over_pad(1, 1, 0, 5000, 5000));              /* a tie: the pad keeps it */
    CHECK(!hid_imu_over_pad(1, 1, 1, 7000, 5000));              /* a pad SDL reads: SDL's, no taking turns */
    CHECK(!hid_imu_over_pad(1, 1, 1, 5000 + 2000000000LL, 5000)); /* a pad SDL reads, a grip pressed 2 s later (a button
                                                                    SDL's pad doesn't count): still SDL's */
    CHECK(hid_imu_over_pad(1, 0, 1, 7000, 5000));               /* (no pad: the reader) */
    printf("PASS: SDL's pad or the reader's controller: whichever had its own input last\n");
    return 0;
}
'''


def source_checks():
    pad = (ROOT / "host" / "pad_sdl.c").read_text(encoding="utf-8")
    hdr = (ROOT / "host" / "hid_imu.h").read_text(encoding="utf-8")
    rs = (ROOT / "builder" / "crates" / "build-core" / "src" / "hid_imu.rs").read_text(encoding="utf-8")
    sw = (ROOT / "gpu" / "vk" / "switches.def").read_text(encoding="utf-8")
    defects = []
    if '"hid_imu.h"' not in pad:
        defects.append("pad_sdl.c does not include host/hid_imu.h")
    # asked of the builder while Motion controls is on, the families by their switches, the option by its own
    if ("if (!game_builder_hid_imu(want ? families : 0, options, prefer, accel, gyro, &fam, &ser, &age, &dev, &pd)) return 0;"
            not in pad):
        defects.append("pad_sdl.c: hid_poll does not ask the builder (game_builder_hid_imu) for the families wanted")
    if ('{"HOS_DECK_IMU", "HOS_STEAM_CONTROLLER_IMU", "HOS_DUALSENSE_IMU"}' not in pad
            or 'options = env_on_or("HOS_STEAM_CONTROLLER_IMU_ON", 1) ? 1u : 0u;' not in pad):
        defects.append("pad_sdl.c: the families or the Steam Controller's option are not their switches")
    if "*input_ns = age == UINT32_MAX ? 0 : now - (int64_t)age * 1000000LL;" not in pad:
        defects.append("pad_sdl.c: the reply's input age is not turned into the poll's clock")
    # beside SDL's pad, chosen by hid_imu_over_pad
    if ("hid_poll(want, prefer, now, hid_a, hid_g, &hid_family, &hid_serial, &hid_input_ns, &hid_device, &hid_pad);"
            not in pad) \
            or "const int hid_read = hid_ok && !read;" not in pad:
        defects.append("pad_sdl.c: the HID reader is not polled while Motion controls is on, or not read when SDL's isn't")
    if ("hid_imu_over_pad(hid_ok, pick >= 0, hid_same, hid_input_ns," not in pad
            or "const int read = pick >= 0 && !hid_newer &&" not in pad):
        defects.append("pad_sdl.c: the choice between SDL's pad and the reader's controller is not hid_imu_over_pad's")
    # the same controller by its node (the pad the builder names, its sensors read by SDL), never by its kind
    if ("if (pads[i].gc && pads[i].motion_on && (uint32_t)pads[i].id == hid_pad) hid_sdl = 1;" not in pad
            or "const int hid_same = pick >= 0 && hid_sdl;" not in pad
            or "if (pad) *pad = pd;" not in pad):
        defects.append("pad_sdl.c: the reader's controller is not told from SDL's pads by the pad on its node")
    if "== hid_family;" in pad:
        defects.append("pad_sdl.c: the reader's controller is still matched to SDL's pad by its kind (family)")
    # the stand-in pad used last is the hint
    if ("steam_pads_stand_in(pads[i].vendor, pads[i].product, pads[i].steam) &&" not in pad
            or "prefer = (uint32_t)pads[stand].vendor << 16 | pads[stand].product;" not in pad):
        defects.append("pad_sdl.c does not tell the builder which controller Steam's stand-in pad is")
    # released at shutdown
    shutdown = pad[pad.find("rh_shutdown();"):] if "rh_shutdown();" in pad else ""
    if "hid_poll(0, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL);" not in shutdown:
        defects.append("pad_sdl.c: the builder's HID reader is not released at shutdown")
    # a source of its own, the builder's serial, the family's name, the bias by family
    if ("const int src = hid_read ? MOTION_SRC_HID : pick;" not in pad
            or "const uint32_t src_serial = src >= 0 ? pads[src].serial : hid_serial;" not in pad
            or "hid_imu_family_name(hid_family);" not in pad):
        defects.append("pad_sdl.c: the HID reading has no source of its own in motion_poll (MOTION_SRC_HID, its serial)")
    if (pad.count("motion_keep_hid_bias();") != 2
            or "motion_hid_device = src == MOTION_SRC_HID ? hid_device : 0;" not in pad
            or "const int kept = motion_hid_bias_slot(motion_hid_device, 0);" not in pad
            or "if (device) *device = dev;" not in pad):
        defects.append("pad_sdl.c: the filter's learned bias is not kept by the builder's device id for the HID reader")
    if "motion_hid_family" in pad or "motion_hid_has_bias" in pad:
        defects.append("pad_sdl.c: the HID reader's learned bias is still kept by family")
    for gone in ("deck_poll", "game_builder_deck_imu", "MOTION_SRC_DECK"):
        if gone in pad:
            defects.append(f"pad_sdl.c still has {gone}")
    # the game opens no HID device: the reader is the builder's
    for f in ("hid_imu.c", "hid_imu_os.h", "hid_imu_linux.c", "hid_imu_win.c", "deck_imu.c", "deck_imu.h"):
        if (ROOT / "host" / f).exists():
            defects.append(f"host/{f}: the game reads no HID device (build_core::hid_imu)")
    if re.findall(r'#include\s*[<"]([^>"]+)', hdr) != ["stdint.h"] or "hos_log" in hdr:
        defects.append("host/hid_imu.h: not pure (no I/O, stdint.h alone)")
    # one table: host/hid_imu.h's and build_core::hid_imu's DEVICES
    c_ids = re.findall(r"\{0x([0-9A-Fa-f]{4}), 0x([0-9A-Fa-f]{4}), HID_IMU_(\w+)\}", hdr)
    rs_ids = re.findall(r"\(0x([0-9a-f]{4}), 0x([0-9a-f]{4}), Family::(\w+)\)", rs)
    names = {"DECK": "Deck", "TRITON": "Triton", "DUALSENSE": "DualSense"}
    if not c_ids or [(v.lower(), p.lower(), names.get(f)) for v, p, f in c_ids] != [(v, p, f) for v, p, f in rs_ids]:
        defects.append("host/hid_imu.h's device table is not build_core::hid_imu's DEVICES")
    # each family has its kill switch, and the Steam Controller's sensors turned on theirs
    for name in ("HOS_DECK_IMU", "HOS_STEAM_CONTROLLER_IMU", "HOS_STEAM_CONTROLLER_IMU_ON", "HOS_DUALSENSE_IMU"):
        if f'"{name}"' not in pad or f"SW({name}, kill, bool," not in sw:
            defects.append(f"{name}: not read in pad_sdl.c, or no kill row in gpu/vk/switches.def")
    return defects


BIAS_FIXTURE = r'''#include <stdio.h>
#include <stdint.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); return 1; } } while (0)
static struct { float bias[3], learned_t; } motion;
@TABLE@
/* the filter learned bias b of the device read now */
static void learned(uint32_t device, float b) {
    motion_hid_device = device, motion.bias[0] = b, motion.learned_t = 1;
    motion_keep_hid_bias();
}
static float kept(uint32_t device) {
    const int i = motion_hid_bias_slot(device, 0);
    return i < 0 ? -1 : motion_hid_bias[i].bias[0];
}
int main(void) {
    learned(0x1111, 0.5f);
    CHECK(kept(0x1111) == 0.5f);
    CHECK(kept(0x2222) == -1);                 /* a second controller of that kind: starts unlearned */
    learned(0x2222, 0.25f);
    CHECK(kept(0x1111) == 0.5f && kept(0x2222) == 0.25f);   /* each its own */
    learned(0x1111, 0.75f);
    CHECK(kept(0x1111) == 0.75f);              /* learned again: its own entry */
    CHECK(kept(0) == -1);                      /* (no device: nothing) */
    motion_hid_device = 0, motion.learned_t = 1, motion_keep_hid_bias();
    CHECK(motion_hid_bias_slot(0, 1) == -1);
    motion_hid_device = 0x3333, motion.learned_t = 0, motion_keep_hid_bias();
    CHECK(kept(0x3333) == -1);                 /* (nothing learned: nothing kept) */
    for (uint32_t d = 0x10; d < 0x10 + MOTION_HID_BIASES - 1; d++) learned(d, (float)d);
    CHECK(kept(0x2222) == -1);                 /* 8 kept: the one kept longest ago replaced */
    CHECK(kept(0x1111) == 0.75f && kept(0x10) == 16.0f);
    printf("PASS: the learned bias kept by device: a second controller of one kind starts unlearned, 8 kept\n");
    return 0;
}
'''


def bias_fixture():
    pad = (ROOT / "host" / "pad_sdl.c").read_text(encoding="utf-8")
    table = between(pad, "#define MOTION_HID_BIASES 8", "static int motion_head, motion_count, motion_live;",
                    where="host/pad_sdl.c")
    return BIAS_FIXTURE.replace("@TABLE@", table)


def compile_run(cc, d, name, src):
    c, exe = Path(d) / f"{name}.c", Path(d) / f"{name}.exe"
    c.write_text(src, encoding="utf-8")
    subprocess.run([cc, "-std=c11", "-Wall", "-Werror", "-I", str(ROOT / "host"), "-o", str(exe), str(c)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True)
    print(r.stdout, end="")
    if r.returncode:
        print(r.stderr, end="")
    return r.returncode


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC") or shutil.which("clang") or shutil.which("gcc") or "cc")
    a = p.parse_args()
    defects = source_checks()
    for d in defects:
        print("FAIL: " + d)
    if defects:
        return 1
    print("ok: the builder's HID reader asked beside SDL's pads, chosen by its input, and released")
    with tempfile.TemporaryDirectory() as d:
        if compile_run(a.cc, d, "hid_imu", FIXTURE) or compile_run(a.cc, d, "hid_bias", bias_fixture()):
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
