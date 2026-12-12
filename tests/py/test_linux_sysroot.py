"""The Linux sysroot's recipe (builder/tools/linux-x64/sysroot.sh): the system libraries' aliases carried as their bytes,
its one relative link kept (as tools.lock's archive packs it)."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


@unittest.skipUnless(sys.platform.startswith("linux"), "the Linux sysroot's copy loop")
class Sysroot(unittest.TestCase):
    def test_system_aliases_round_trip_as_library_bytes(self):
        script = (ROOT / "builder/tools/linux-x64/sysroot.sh").read_text(encoding="utf-8")
        start = script.index("for f in crt1.o ")
        loop = script[start:script.index("\ndone", start) + len("\ndone")]
        with tempfile.TemporaryDirectory(prefix="longshot-sysroot-") as tmp:
            system, source = Path(tmp) / "system", Path(tmp) / "sysroot"
            system.mkdir()
            real, alias = system / "libmvec.so.1", system / "libmvec.so"
            real.write_bytes(b"private library bytes")
            alias.symlink_to(real)
            (source / "usr/lib/x86_64-linux-gnu").mkdir(parents=True)
            (source / "lib").symlink_to("usr/lib")
            subprocess.run(["bash", "-euo", "pipefail", "-c", loop], env=dict(os.environ, M=str(system), S=str(source)),
                           check=True)
            copied = source / "usr/lib/x86_64-linux-gnu" / alias.name
            self.assertFalse(copied.is_symlink(), "the sysroot must carry the alias's bytes, not an absolute target")
            self.assertEqual(copied.read_bytes(), b"private library bytes")
            self.assertEqual(os.readlink(source / "lib"), "usr/lib")
            self.assertEqual((os.readlink(alias), real.read_bytes()), (str(real), b"private library bytes"))


if __name__ == "__main__":
    unittest.main()
