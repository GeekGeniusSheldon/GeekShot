"""The pinned Rust, the locked crates and a built program's headers, for the scripts that build or check the builder
(scripts/longshot_builder.py): tools.lock's Rust downloaded and checked by its SHA-256, a Cargo.lock's crates made a
cargo directory source, and PE and ELF headers read without a tool and without loading anything.
"""
import hashlib
import os
import re
import shutil
import struct
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # (python -I leaves the script's folder off the path)
import helpers  # noqa: E402

def _rust():
    """(version, {system: {component: (archive's name, SHA-256, size, URLs)}}) of tools.lock's rust, the one pin"""
    version, parts = None, {}
    for target, system in (("linux", "linux-x64"), ("windows", "windows-x64")):
        parts[target] = {}
        for v, sha256, size, prefix, urls in helpers.lock_lines("rust", system):
            name = prefix.split("/")[0]   # (rustc-1.99.1-x86_64-unknown-linux-gnu/rustc)
            parts[target][name.split("-%s-" % v)[0]] = (name, sha256, size, urls)
            version = v
    return version, parts


RUST_VERSION, RUST = _rust()
# (Windows' own: present on every Windows 10 and 11, as they are for longshot-game.exe, which llvm-mingw links to the UCRT too)
SYSTEM_IMPORT = re.compile(r"^(kernel32|ntdll|advapi32|user32|bcrypt|bcryptprimitives|userenv|ws2_32|ucrtbase|"
                           r"api-ms-win-[a-z0-9-]+)\.dll$")
# (every Linux system's own: the C library's parts, and GCC's unwinder, which every desktop system carries)
SYSTEM_NEEDED = re.compile(r"^(libc|libm|libdl|libpthread|librt|libgcc_s|ld-linux-x86-64)\.so\.\d+$")
CRATES = "https://static.crates.io/crates/"
# (each download: 5 tries, 5, 10, 20 and 40 s apart: a release runner can lose its route to the server for a moment)
TRIES, WAIT = 5, 5


def fail(message):
    print("rust_toolchain: " + message, file=sys.stderr)
    raise SystemExit(1)


# ---- the file's own headers: no tool, and nothing loaded ----

def pe_info(data):
    """(machine, imported DLL names in lower case, exported names) of a PE image's bytes; SystemExit when it is not one"""
    try:
        if data[:2] != b"MZ":
            raise ValueError("no MZ header")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("no PE header")
        machine, sections, _, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe + 4)
        opt = pe + 24
        magic = struct.unpack_from("<H", data, opt)[0]
        if magic not in (0x10B, 0x20B):
            raise ValueError("optional header magic %#x" % magic)
        dirs = opt + (112 if magic == 0x20B else 96)
        table = opt + opt_size

        def at(rva):
            for i in range(sections):
                _, vsize, vaddr, rawsize, rawptr = struct.unpack_from("<8sIIII", data, table + i * 40)
                if vaddr <= rva < vaddr + max(vsize, rawsize):
                    return rawptr + (rva - vaddr)
            raise ValueError("%#x is in no section" % rva)

        def name(rva):
            start = at(rva)
            return data[start:data.index(b"\0", start)].decode("ascii", "replace")

        imports = []
        rva = struct.unpack_from("<I", data, dirs + 8)[0]
        if rva:
            off = at(rva)
            while len(data[off:off + 20]) == 20 and data[off:off + 20] != b"\0" * 20:
                n = struct.unpack_from("<I", data, off + 12)[0]
                if n:
                    imports.append(name(n).lower())
                off += 20
        exports = []
        rva = struct.unpack_from("<I", data, dirs)[0]
        if rva:
            d = at(rva)
            count, names = struct.unpack_from("<I", data, d + 24)[0], struct.unpack_from("<I", data, d + 32)[0]
            if names:
                base = at(names)
                exports = [name(struct.unpack_from("<I", data, base + 4 * i)[0]) for i in range(min(count, 4096))]
        return machine, imports, exports
    except (struct.error, ValueError, OverflowError) as e:
        fail("not a usable PE image (%s)" % e)


def elf_info(data):
    """(machine, DT_NEEDED names, defined dynamic symbols) of a 64-bit little-endian ELF's bytes; SystemExit otherwise"""
    try:
        if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
            raise ValueError("not a 64-bit little-endian ELF")
        machine = struct.unpack_from("<H", data, 18)[0]
        shoff = struct.unpack_from("<Q", data, 40)[0]
        shentsize, shnum = struct.unpack_from("<HH", data, 58)
        sections = [struct.unpack_from("<IIQQQQIIQQ", data, shoff + i * shentsize) for i in range(shnum)]

        def strings(index, off):
            base = sections[index][4] + off
            return data[base:data.index(b"\0", base)].decode("ascii", "replace")
        needed, symbols = [], []
        for _, kind, _, _, offset, size, link, _, _, entsize in sections:
            if kind == 6:   # SHT_DYNAMIC: {d_tag, d_val} pairs, DT_NEEDED = 1
                for at in range(offset, offset + size, 16):
                    tag, val = struct.unpack_from("<qQ", data, at)
                    if tag == 0:
                        break
                    if tag == 1:
                        needed.append(strings(link, val))
            elif kind == 11:   # SHT_DYNSYM: Elf64_Sym, 24 bytes; a defined one has a section index (not 0)
                for at in range(offset + 24, offset + size, entsize or 24):
                    name, info, _, shndx = struct.unpack_from("<IBBH", data, at)
                    if name and shndx:
                        symbols.append(strings(link, name))
        return machine, needed, symbols
    except (struct.error, ValueError, IndexError, OverflowError) as e:   # (an offset past the file: OverflowError)
        fail("not a usable ELF image (%s)" % e)


def host():
    import platform
    if platform.machine().lower() not in ("x86_64", "amd64"):
        fail("Rust is pinned for x86-64 Linux and Windows only, not %s" % platform.machine())
    return "windows" if os.name == "nt" else "linux"


def fetch(part, cache):
    """<cache>/<name>.tar.xz of a Rust part, downloaded when missing or not the pinned bytes; SystemExit when the download
    is not them"""
    name, want, size, urls = part
    path = os.path.join(cache, name + ".tar.xz")
    if not (os.path.isfile(path) and helpers.sha256_file(path) == want):
        print("downloading %s.tar.xz" % name, flush=True)
        try:
            helpers.download(urls, path, want, size=size, timeout=300, tries=TRIES, wait=WAIT)
        except (OSError, ValueError) as e:
            fail(str(e))
    return path


def unpack_component(archive, name, prefix):
    """A Rust dist part's files into prefix: each component folder inside it (rustc/, cargo/, rust-std-<target>/) holds a
    tree laid out as the installed one (bin/, lib/), which install.sh would copy; merged here without running it"""
    with tempfile.TemporaryDirectory(dir=os.path.dirname(prefix)) as tmp:
        helpers.extract(archive, tmp)
        top = os.path.join(tmp, name)
        with open(os.path.join(top, "components"), encoding="utf-8") as f:
            components = f.read().split()
        for c in components:
            src = os.path.join(top, c)
            for dirpath, _, files in os.walk(src):
                rel = os.path.relpath(dirpath, src)
                for fn in files:
                    if rel == "." and fn == "manifest.in":
                        continue
                    dst = os.path.join(prefix, rel, fn)
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    shutil.copy2(os.path.join(dirpath, fn), dst)


def toolchain(cache, target):
    """The pinned Rust (tools.lock's) for target (linux, windows), unpacked once under cache (a folder named by the parts' hashes): its
    bin/ folder. Its .complete note names every part's SHA-256 and is written last, so a folder another pin or a stopped
    unpack left is made again. An unpacked folder is trusted as this machine made it: CI keeps only the downloads, which
    fetch() checks by their SHA-256 each time, never an unpacked Rust (a restored one would run unchecked)"""
    # (rustc and cargo for this system, the target's standard library, and this system's own when it is not the target's,
    # for build scripts, which run here)
    here = RUST[host()]
    parts = [here["rustc"], here["cargo"]] + [RUST[t]["rust-std"] for t in dict.fromkeys((target, host()))]
    key = hashlib.sha256("".join(p[1] for p in parts).encode()).hexdigest()[:16]
    prefix = os.path.join(cache, "rust-%s-%s" % (RUST_VERSION, key))
    done = os.path.join(prefix, ".complete")
    note = "".join("%s %s\n" % p[:2] for p in parts)
    try:
        with open(done, encoding="utf-8") as f:
            complete = f.read() == note
    except OSError:
        complete = False
    if not complete:
        shutil.rmtree(prefix, ignore_errors=True)
        os.makedirs(prefix)
        for part in parts:
            unpack_component(fetch(part, cache), part[0], prefix)
        with open(done, "w", encoding="utf-8") as f:
            f.write(note)
    return os.path.join(prefix, "bin")


def locked_crates(lock):
    """[(name, version, sha256)] of Cargo.lock's crates.io packages (the build's dependencies; a path's are the tree's
    own). Any other source is refused"""
    out = []
    for block in lock.split("[[package]]")[1:]:
        f = dict(re.findall(r'^(name|version|source|checksum) = "([^"]*)"', block, re.M))
        if f.get("source", "").startswith("registry+"):
            if not re.fullmatch(r"[0-9a-f]{64}", f.get("checksum", "")):
                fail("Cargo.lock's %s %s has no checksum" % (f.get("name"), f.get("version")))
            out.append((f["name"], f["version"], f["checksum"]))
        elif "source" in f:
            fail("Cargo.lock's %s comes from %s, not crates.io" % (f.get("name"), f["source"]))
    return out


def vendor_crates(cache, into, lock):
    """The crates of the Cargo.lock at lock, each downloaded once into cache and checked by its SHA-256,
    unpacked into into/ as a cargo directory source (the .cargo-checksum.json cargo asks for, with the package's checksum,
    which --locked compares)"""
    with open(lock, encoding="utf-8") as f:
        crates = locked_crates(f.read())
    os.makedirs(into)
    for name, version, want in crates:
        archive = os.path.join(cache, "crates", "%s-%s.crate" % (name, version))
        if not (os.path.isfile(archive) and helpers.sha256_file(archive) == want):
            print("downloading the %s %s crate" % (name, version), flush=True)
            os.makedirs(os.path.dirname(archive), exist_ok=True)
            try:
                helpers.download("%s%s/%s-%s.crate" % (CRATES, name, name, version), archive, want, timeout=300,
                                 tries=TRIES, wait=WAIT)
            except (OSError, ValueError) as e:
                fail(str(e))
        helpers.extract(archive, into)   # (a gzipped tar of <name>-<version>/; checked by its SHA-256 above)
        with open(os.path.join(into, "%s-%s" % (name, version), ".cargo-checksum.json"), "w", encoding="utf-8") as f:
            f.write('{"files":{},"package":"%s"}' % want)
    return crates
