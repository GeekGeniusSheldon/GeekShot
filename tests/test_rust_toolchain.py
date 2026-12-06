"""scripts/rust_toolchain.py: the pinned Rust, a Cargo.lock's crates and a built program's headers (no network, no
Rust, nothing loaded or run). Over made-up PE and ELF images the readers give the machine, what is needed and what is
exported, and a file that is neither stops with a message, not a traceback. A Rust download whose SHA-256 is not the
pinned one is refused and not kept; a locked crate comes from the cache when it holds it, and only crates.io's, with
their checksums; a crate whose server is unreachable for a moment is asked again after a growing wait.

    python -I -B tests/test_rust_toolchain.py
"""
import contextlib
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import shutil
import struct
import tarfile
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


rt = load("rust_toolchain_under_test", ROOT / "scripts" / "rust_toolchain.py")
EXPORTS = ("one", "two", "three")
GOOD_IMPORTS = ("kernel32.dll", "ntdll.dll", "api-ms-win-core-synch-l1-2-0.dll", "api-ms-win-crt-heap-l1-1-0.dll")


def elf(needed=("libc.so.6", "libgcc_s.so.1", "libm.so.6"), exports=EXPORTS, machine=62):
    """A 64-bit ELF with three sections: .dynstr, .dynamic (DT_NEEDED each of `needed`), .dynsym (`exports`, defined)"""
    strtab = bytearray(b"\0")
    def add(name):
        at = len(strtab)
        strtab.extend(name.encode() + b"\0")
        return at
    needs = [add(n) for n in needed]
    syms = [add(n) for n in exports]
    dynamic = b"".join(struct.pack("<qQ", 1, n) for n in needs) + struct.pack("<qQ", 0, 0)
    dynsym = b"\0" * 24 + b"".join(struct.pack("<IBBHQQ", n, 0x12, 0, 7, 0x1000, 0) for n in syms)
    body = bytes(strtab), dynamic, dynsym
    at = 64
    offsets = []
    for part in body:
        offsets.append(at)
        at += len(part)
    shoff = at
    head = bytearray(64)
    head[0:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<H", head, 18, machine)
    struct.pack_into("<Q", head, 40, shoff)
    struct.pack_into("<HH", head, 58, 64, 4)
    # (Elf64_Shdr: name, type, flags, addr, offset, size, link, info, addralign, entsize: null, .dynstr, .dynamic, .dynsym)
    shdrs = struct.pack("<IIQQQQIIQQ", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
    shdrs += struct.pack("<IIQQQQIIQQ", 0, 3, 0, 0, offsets[0], len(body[0]), 0, 0, 1, 0)
    shdrs += struct.pack("<IIQQQQIIQQ", 0, 6, 0, 0, offsets[1], len(body[1]), 1, 0, 8, 16)
    shdrs += struct.pack("<IIQQQQIIQQ", 0, 11, 0, 0, offsets[2], len(body[2]), 1, 0, 8, 24)
    return bytes(head) + b"".join(body) + shdrs


def pe(imports=GOOD_IMPORTS, exports=EXPORTS, machine=0x8664, magic=0x20B):
    """A PE image with one .rdata section: an export directory naming `exports`, an import table naming `imports`"""
    rva = 0x1000
    body = bytearray()

    def put(data, align=4):
        while len(body) % align:
            body.append(0)
        at = rva + len(body)
        body.extend(data)
        return at

    strings = {name: put(name.encode() + b"\0", 1) for name in tuple(imports) + tuple(exports)}
    export_dir = put(b"\0" * 40)
    funcs = put(b"\0" * (4 * len(exports)))
    names = put(b"\0" * (4 * len(exports)))
    ords = put(b"\0" * (2 * len(exports)))
    for i, name in enumerate(exports):
        struct.pack_into("<I", body, names - rva + 4 * i, strings[name])
        struct.pack_into("<H", body, ords - rva + 2 * i, i)
    struct.pack_into("<IIIIII", body, export_dir - rva + 16, 1, len(exports), len(exports), funcs, names, ords)
    import_dir = put(b"\0" * 20 * (len(imports) + 1))
    for i, name in enumerate(imports):
        struct.pack_into("<I", body, import_dir - rva + 20 * i + 12, strings[name])

    opt_size = 240
    raw_at = 0x200
    raw_size = (len(body) + 0x1FF) // 0x200 * 0x200
    out = bytearray(0x40)
    out[0:2] = b"MZ"
    struct.pack_into("<I", out, 0x3C, 0x40)
    out += b"PE\0\0" + struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, opt_size, 0x2022)
    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, magic)
    dirs = 112 if magic == 0x20B else 96
    struct.pack_into("<IIII", opt, dirs, export_dir, 40, import_dir, 20 * (len(imports) + 1))
    out += opt
    # (Name, VirtualSize, VirtualAddress, SizeOfRawData, PointerToRawData)
    out += struct.pack("<8sIIII", b".rdata", len(body), rva, raw_size, raw_at)
    out += b"\0" * (raw_at - len(out))
    out += body + b"\0" * (raw_size - len(body))
    return bytes(out)


class Headers(unittest.TestCase):
    def test_pe(self):
        self.assertEqual(rt.pe_info(pe()), (0x8664, list(GOOD_IMPORTS), list(EXPORTS)))

    def test_elf(self):
        self.assertEqual(rt.elf_info(elf()), (62, ["libc.so.6", "libgcc_s.so.1", "libm.so.6"], list(EXPORTS)))

    def test_neither(self):
        for read in (rt.pe_info, rt.elf_info):
            for data in (b"", b"MZ" + b"\0" * 10, b"\x7fELF" + b"\0" * 200, b"\x7fELF\x02\x01" + b"\xff" * 100):
                if read is rt.elf_info and data == b"\x7fELF" + b"\0" * 200:
                    continue
                with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    read(data)


class Downloads(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="rust-toolchain-")
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.cache = os.path.join(self.dir, "cache")

    def test_a_download_that_is_not_the_pin(self):
        class Body(io.BytesIO):
            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False
        with mock.patch.object(rt.helpers.urllib.request, "urlopen", lambda req, timeout=0: Body(b"not rust")), \
                contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()), \
                self.assertRaises(SystemExit):
            rt.fetch(("rustc-x", "0" * 64, 8, ["https://static.rust-lang.org/dist/rustc-x.tar.xz"]), self.cache)
        self.assertEqual(os.listdir(self.cache), [])

    def test_the_locked_crates(self):
        with open(ROOT / "Cargo.lock", encoding="utf-8") as f:
            crates = rt.locked_crates(f.read())
        self.assertIn("serde", [n for n, _, _ in crates])
        for name, version, sha in crates:
            self.assertRegex(sha, r"^[0-9a-f]{64}$", name)
        git = '[[package]]\nname = "x"\nversion = "1.0.0"\nsource = "git+https://example.invalid/x"\n'
        unsummed = '[[package]]\nname = "x"\nversion = "1.0.0"\nsource = "registry+https://github.com/rust-lang/crates.io-index"\n'
        for lock in (git, unsummed):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                rt.locked_crates(lock)

    def test_a_crate_from_the_cache(self):
        crate = os.path.join(self.dir, "made")
        os.makedirs(os.path.join(crate, "x-1.0.0"))
        with open(os.path.join(crate, "x-1.0.0", "Cargo.toml"), "w") as f:
            f.write("[package]\n")
        archive = os.path.join(self.cache, "crates", "x-1.0.0.crate")
        os.makedirs(os.path.dirname(archive))
        with tarfile.open(archive, "w:gz") as t:
            t.add(os.path.join(crate, "x-1.0.0"), "x-1.0.0")
        sha = hashlib.sha256(open(archive, "rb").read()).hexdigest()
        into = os.path.join(self.dir, "crates")

        def no_network(*a, **k):
            raise AssertionError("downloaded a crate the cache holds")
        with mock.patch.object(rt, "locked_crates", lambda lock: [("x", "1.0.0", sha)]), \
                mock.patch.object(rt.helpers, "download", no_network):
            rt.vendor_crates(self.cache, into, "Cargo.lock")
        self.assertTrue(os.path.isfile(os.path.join(into, "x-1.0.0", "Cargo.toml")))
        with open(os.path.join(into, "x-1.0.0", ".cargo-checksum.json"), encoding="utf-8") as f:
            self.assertIn('"package":"%s"' % sha, f.read())

    def test_a_crate_through_a_short_outage(self):
        # (Tiki's release runner, 2026-12-06: crates.io unreachable for a few seconds, mid-way through the crates)
        crate = os.path.join(self.dir, "made")
        os.makedirs(os.path.join(crate, "x-1.0.0"))
        with open(os.path.join(crate, "x-1.0.0", "Cargo.toml"), "w") as f:
            f.write("[package]\n")
        made = os.path.join(self.dir, "x-1.0.0.crate")
        with tarfile.open(made, "w:gz") as t:
            t.add(os.path.join(crate, "x-1.0.0"), "x-1.0.0")
        data = open(made, "rb").read()
        sha = hashlib.sha256(data).hexdigest()

        class Body(io.BytesIO):
            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False
        asked, waits = [], []

        def flaky(req, timeout=0):
            asked.append(req.full_url)
            if len(asked) < 3:
                raise OSError(101, "Network is unreachable")
            return Body(data)
        into = os.path.join(self.dir, "crates")
        with mock.patch.object(rt, "locked_crates", lambda lock: [("x", "1.0.0", sha)]), \
                mock.patch.object(rt.helpers.urllib.request, "urlopen", flaky), \
                mock.patch("time.sleep", waits.append), \
                contextlib.redirect_stdout(io.StringIO()):
            rt.vendor_crates(self.cache, into, "Cargo.lock")
        self.assertEqual(len(asked), 3)
        self.assertEqual(waits, [5, 10])
        self.assertTrue(os.path.isfile(os.path.join(into, "x-1.0.0", "Cargo.toml")))

    def test_every_part_is_pinned(self):
        triples = {"linux": "x86_64-unknown-linux-gnu", "windows": "x86_64-pc-windows-gnullvm"}
        self.assertEqual(sorted(rt.RUST), sorted(triples))
        for system, parts in rt.RUST.items():
            self.assertEqual(sorted(parts), ["cargo", "rust-std", "rustc"])
            for component, (name, sha, size, urls) in parts.items():
                self.assertEqual(name, "%s-%s-%s" % (component, rt.RUST_VERSION, triples[system]))
                self.assertRegex(sha, r"^[0-9a-f]{64}$", name)
                self.assertTrue(size > 0 and urls[0] == "https://static.rust-lang.org/dist/%s.tar.xz" % name)


if __name__ == "__main__":
    unittest.main()
