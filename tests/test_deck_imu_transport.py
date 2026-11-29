"""The Deck IMU reader's transport (host/deck_imu.c): the feature replies it reads and the setting it writes.

tests/deck_imu_transport.c is the check: it compiles the production reader with the hidraw ioctls and `read` replaced, so
a reply's framing, its actual count, a stream of zeros, a reply that arrives late and the ownership of the setting are
all exercised without a Deck.

python -I -B tests/test_deck_imu_transport.py [--cc clang]
"""
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RUN_ALL_ARGS = ["--cc", "{cc}"]
RUN_ALL_SKIP = {"windows": "tests/deck_imu_transport.c compiles host/deck_imu.c, which is Linux only: hidraw ioctls"}
SOURCE = ROOT / "tests" / "deck_imu_transport.c"


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", default=os.environ.get("CC", "gcc"))
    a = p.parse_args()
    # (run_all skips this on Windows; run directly there, say why instead of failing to compile the Linux reader)
    if not sys.platform.startswith("linux"):
        print("SKIP: the transport fixture compiles the Linux reader (hidraw feature ioctls)")
        return
    if not SOURCE.exists():   # (a reader without the transport checks: the file came with them)
        print("FAIL: tests/deck_imu_transport.c is missing")
        raise SystemExit(1)
    with tempfile.TemporaryDirectory() as d:
        exe = Path(d) / "deck_imu_transport"
        # (only -Wall: the reader carries warnings of its own that are not this check's to fail on)
        built = subprocess.run([a.cc, "-std=c11", "-Wall", "-I", str(ROOT / "host"), "-o", str(exe), str(SOURCE)],
                               capture_output=True, text=True)
        if built.returncode or not exe.exists():
            print("FAIL: tests/deck_imu_transport.c does not build against host/deck_imu.c")
            print(built.stderr[-2000:], end="")
            raise SystemExit(1)
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        print(r.stdout, end="")
        if r.returncode:
            print(r.stderr, end="")
            raise SystemExit(1)


if __name__ == "__main__":
    main()
