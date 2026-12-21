#!/usr/bin/env python3
"""What holds a running game's memory, from outside it and read-only: every range of its address space put under what it is
(the game's own memory, a module, a file, the C heaps, stacks...), as memory.json for update_map.py's Memory view.

    python -I scripts/function_map/memory_map.py PID RUN_FOLDER/memory.json

Windows: VirtualQueryEx and the working set (a page in RAM or not); Linux: /proc/PID/smaps, and pagemap for where the
game's pages are. Take it while the game plays the
scene to look at: it is one moment, and reading it costs the game some time, so not inside a run that is timed. The file is
made from a run of the game: it stays on the PC, as the map does.

memory.json: {"system", "taken", "rows": [[group, name, held, in_ram], ...], "guest": [[2 MB block of the guest's address space,
held, in_ram], ...]}, bytes. held: Windows, what is committed (the system promised memory for it; a shared file or module
page counts only as far as it is in RAM); Linux, in RAM or in swap. Standard library only."""
import collections
import ctypes
import json
import re
import struct
import sys
import time
from pathlib import Path

GUEST_BASE, GUEST_SIZE = 0x100000000000, 1 << 39   # (builder/rt/a64_config.h A64_HOST_BASE, host/hos.h HOS_GUEST_SPACE)
BLOCK = 2 << 20
PAGE = 4096


class Tally:
    """Rows added up by (group, name), the guest window's by its 2 MB blocks"""

    def __init__(self):
        self.rows, self.guest = collections.defaultdict(lambda: [0, 0]), collections.defaultdict(lambda: [0, 0])

    def add(self, group, name, held, ram):
        r = self.rows[(group, name)]
        r[0] += held
        r[1] += ram

    def add_guest(self, at, held, ram):   # (a range inside one block)
        r = self.guest[(at - GUEST_BASE) // BLOCK]
        r[0] += held
        r[1] += ram

    def out(self, system):
        return {"system": system, "taken": time.strftime("%Y-%m-%d %H:%M:%S"),
                "rows": sorted(([g, n, h, r] for (g, n), (h, r) in self.rows.items() if h or r), key=lambda x: -x[2]),
                "guest": [[b, h, r] for b, (h, r) in sorted(self.guest.items()) if h or r]}


def in_guest(at):
    return GUEST_BASE <= at < GUEST_BASE + GUEST_SIZE


# ---- Linux ----
SMAPS = re.compile(r"([0-9a-f]+)-([0-9a-f]+) (\S{4}) \S+ \S+ \d+ *(.*)$")


def present(pagemap, lo, hi):
    """{address of a 2 MB block: [the bytes of lo..hi in it that are in RAM, those of them not this process's alone, the bytes
    in swap]}, from the open /proc/PID/pagemap"""
    out, per, step = {}, BLOCK // PAGE * 8, 8 << 20   # (8 bytes a page; the last one's bits: 7 in RAM, 6 in swap, 0 this process's alone)
    for off in range(lo // BLOCK * per, (hi + BLOCK - 1) // BLOCK * per, step):
        pagemap.seek(off)
        n = min(step, (hi + BLOCK - 1) // BLOCK * per - off)
        buf = pagemap.read(n)
        if len(buf) < n:
            raise OSError("the process ended while its pages were read")
        if buf.count(0) == len(buf):   # (nearly all of the 512 GB window)
            continue
        for k in range(0, len(buf), per):
            at = (off + k) // 8 * PAGE
            a, b = max(lo - at, 0) // PAGE, min(hi - at, BLOCK) // PAGE
            tops = collections.Counter(buf[k + 8 * a + 7:k + 8 * b:8]).items()
            got = [PAGE * sum(c for x, c in tops if x & mask == want) for mask, want in ((0x80, 0x80), (0x81, 0x80), (0xC0, 0x40))]
            if any(got):
                out[at] = got
    return out


EDGE = "the game's or the host's, not known"


def from_smaps(text, where=lambda lo, hi: {}):
    """memory.json's content from /proc/PID/smaps. smaps says how much of a mapping is in RAM, not which pages: where(lo, hi)
    (present) does, for the guest window's. What it can't place is a row of its own: a shared page in swap (nowhere in
    pagemap), and in a mapping with no file the pages in RAM that may be the kernel's one page of zeros (memory read but never
    written: in pagemap, not in smaps' Rss)."""
    t, cur, kb = Tally(), None, {}

    def done():
        if not cur:
            return
        lo, hi, perm, path = cur
        ram, swap = kb.get("Rss", 0) << 10, kb.get("Swap", 0) << 10
        held = ram + swap
        if lo < GUEST_BASE + GUEST_SIZE and hi > GUEST_BASE:
            blocks, private = where(lo, hi) if held else {}, not path or path.startswith("[anon")
            found, maybe, out = (sum(b[k] for b in blocks.values()) for k in range(3))
            # (of the pages that may be the page of zeros, as many are the process's as smaps has beyond the others: all, or it isn't known which)
            real = min(maybe, max(0, ram - (found - maybe)))
            unsure = private and real < maybe
            for at, (n, m, s) in blocks.items():
                n -= m if unsure else 0
                if in_guest(at):
                    t.add_guest(at, n + s, n)
                else:   # (the kernel can merge a mapping with its neighbour past the window's edge: that part is the host's)
                    t.add("direct", "memory with no name", n + s, n)
            ram_left = real if unsure else 0 if blocks else ram
            # (in swap: what smaps holds that pagemap didn't find, at most smaps' own Swap less what pagemap has in swap. pagemap
            # is read after smaps: pages that came back to RAM in between count in RAM and come off swap, pagemap's count wins;
            # pages that left RAM in between are in neither, and the sum is short by them)
            swap_left = max(0, min(swap - out, held - out - ram_left - (found - maybe if unsure else found)))
            if lo < GUEST_BASE or hi > GUEST_BASE + GUEST_SIZE:
                t.add("direct", EDGE, ram_left + swap_left, ram_left)
            else:
                t.add("guest", "in RAM, place not known", ram_left, ram_left)
                t.add("guest", "in swap, place not known", swap_left, 0)
            return
        name = path.rsplit("/", 1)[-1].removesuffix(" (deleted)")
        if path.startswith("[stack"):
            t.add("stacks", "thread stacks", held, ram)
        elif path == "[heap]":
            t.add("heap", "the C heap's first part", held, ram)
        elif not path or path.startswith("[anon"):
            t.add("direct", path[6:-1] if path.startswith("[anon:") else "memory with no name", held, ram)
        elif path.startswith("["):
            t.add("code", name, held, ram)
        elif path.startswith(("/dev/dri/", "/dmabuf:")):
            t.add("gpu", GPU, held, ram)
        elif path.startswith(("/dev/", "anon_inode:", "/memfd:", "/SYSV")):
            t.add("shared", name, held, ram)
        else:
            t.add("code" if re.search(r"\.so(\.\d+)*$", name) or "x" in perm or (path in programs) else "files", name, held, ram)
    heads = [m for line in text.splitlines() if (m := SMAPS.match(line))]
    programs = {m[4] for m in heads if "x" in m[3] and m[4].startswith("/")}   # (a program's read-only and data parts go with it)
    for line in text.splitlines():
        if m := SMAPS.match(line):
            done()
            cur, kb = (int(m[1], 16), int(m[2], 16), m[3], m[4].strip()), {}
        elif cur:
            k, _, v = line.partition(":")
            if k in ("Rss", "Swap"):
                kb[k] = int(v.split()[0])
    done()
    return t.out("linux")


# ---- Windows ----
COMMIT, FREE, IMAGE, MAPPED, PRIVATE, NOACCESS, GUARD, WRITECOMBINE = 0x1000, 0x10000, 0x1000000, 0x40000, 0x20000, 0x1, 0x100, 0x400
GPU = "buffers and images mapped by its driver"


def heap_part(head, size):
    """Whether a private allocation of size bytes whose first committed bytes are head is the C heap's: a segment of a heap (its signature), or
    a large block with an allocation of its own, whose header holds its size (HEAP_VIRTUAL_ALLOC_ENTRY's ReserveSize)"""
    if len(head) < 0x30:
        return None
    if struct.unpack_from("<I", head, 0x10)[0] in (0xFFEEFFEE, 0xDDEEDDEE):
        return "small blocks"
    flink, blink = struct.unpack_from("<QQ", head)
    commit, reserve = struct.unpack_from("<QQ", head, 0x20)
    if flink and blink and not (flink | blink) & 15 and 0 < commit <= reserve and reserve == size:
        return "large blocks (about 1 MB and more)"
    return None


SEGMENT = 16 << 20


def segment_key(base, size, head):
    """What a segment of Windows' segment heap (the game's, by its manifest) shares with the heap's other segments: 16 MB at a
    16 MB address, two list links, then its signature, the segment's address XORed with one value for the whole list. None:
    not one. Only a value two allocations share says they are the heap's."""
    if size != SEGMENT or base % SEGMENT or len(head) < 24:
        return None
    flink, blink, signature = struct.unpack_from("<3Q", head)
    return signature ^ base if flink and blink and not (flink | blink) & 7 else None


def from_windows(pid):
    if sys.maxsize < 1 << 32:
        raise OSError("this needs a 64-bit Python")
    k32, psapi = ctypes.WinDLL("kernel32", use_last_error=True), ctypes.WinDLL("psapi", use_last_error=True)
    P, S, D, H = ctypes.c_void_p, ctypes.c_size_t, ctypes.c_uint32, ctypes.c_void_p

    class Info(ctypes.Structure):   # MEMORY_BASIC_INFORMATION
        _fields_ = [("base", S), ("alloc", S), ("alloc_protect", D), ("partition", D), ("size", S), ("state", D), ("protect", D), ("type", D)]
    k32.OpenProcess.restype, k32.OpenProcess.argtypes = H, [D, ctypes.c_int, D]
    k32.VirtualQueryEx.restype, k32.VirtualQueryEx.argtypes = S, [H, P, ctypes.POINTER(Info), S]
    k32.ReadProcessMemory.argtypes = [H, P, P, S, ctypes.POINTER(S)]
    psapi.GetMappedFileNameW.argtypes = [H, P, ctypes.c_wchar_p, D]
    psapi.QueryWorkingSetEx.argtypes = [H, P, D]
    k32.CloseHandle.argtypes = [H]
    proc = k32.OpenProcess(0x0410, 0, pid)   # PROCESS_QUERY_INFORMATION | PROCESS_VM_READ
    if not proc:
        raise OSError(f"process {pid} can't be opened ({ctypes.WinError(ctypes.get_last_error())})")
    chunk = 1 << 16
    pages = (S * (2 * chunk))()   # PSAPI_WORKING_SET_EX_INFORMATION: the address, then its flags (bit 0: in RAM)

    def in_ram(at, n):
        """The pages in RAM of n from at, in runs: (first, count)"""
        for first in range(0, n, chunk):
            k = min(chunk, n - first)
            pages[0:2 * k:2] = range(at + first * PAGE, at + (first + k) * PAGE, PAGE)
            if not psapi.QueryWorkingSetEx(proc, pages, 16 * k):
                raise OSError(f"the working set can't be read ({ctypes.WinError(ctypes.get_last_error())})")
            yield first, [v & 1 for v in pages[1:2 * k:2]]

    def file_of(at):
        s = ctypes.create_unicode_buffer(1024)
        return s.value.rsplit("\\", 1)[-1] if psapi.GetMappedFileNameW(proc, at, s, 1024) else None

    t, at, info, allocs = Tally(), 0, Info(), []   # allocs: [base, size, held, in RAM, its special pages (GUARD, WRITECOMBINE), type, its first committed bytes or its file] of each allocation
    try:
        head = ctypes.create_string_buffer(0x40)
        while k32.VirtualQueryEx(proc, at, ctypes.byref(info), ctypes.sizeof(info)):
            if info.state != FREE:
                held = ram = 0
                guest = in_guest(info.base)
                if info.state == COMMIT:
                    for first, live in in_ram(info.base, info.size // PAGE):
                        ram += PAGE * sum(live)
                        if guest:
                            per = BLOCK // PAGE
                            lead = (info.base // PAGE + first) % per
                            cuts = [0, *range(per - lead, len(live), per), len(live)]
                            for a, b in zip(cuts, cuts[1:]):
                                t.add_guest(info.base + (first + a) * PAGE, PAGE * (b - a), PAGE * sum(live[a:b]))
                    held = info.size if info.type == PRIVATE else ram
                if not guest:
                    if not allocs or allocs[-1][0] != info.alloc:
                        allocs.append([info.alloc, 0, 0, 0, 0, info.type, None])
                    a = allocs[-1]
                    a[1] += info.size
                    a[2] += held
                    a[3] += ram
                    if info.state == COMMIT and a[6] is None:   # (a large heap block starts a random few pages in. Read now: freed later, another may take its place)
                        if info.type != PRIVATE:
                            a[6] = file_of(info.base) or ""
                        elif info.protect & GUARD:   # (a stack. Its guard page is never touched: an access can use it up, and the stack can't grow then)
                            a[6] = b""
                        elif not info.protect & NOACCESS:
                            a[6] = head.raw if k32.ReadProcessMemory(proc, info.base, head, len(head), None) else b""
                    a[4] |= info.protect & (GUARD | WRITECOMBINE) if info.state == COMMIT else 0
            at = info.base + info.size
        if (e := ctypes.get_last_error()) != 87:   # (ERROR_INVALID_PARAMETER: past the last address. Anything else: the game has gone)
            raise OSError(f"the process can't be read to its end ({ctypes.WinError(e)})")
        keys = collections.Counter(segment_key(a[0], a[1], a[6]) for a in allocs if a[5] == PRIVATE and a[6])
        for base, size, held, ram, special, kind, first in allocs:
            if not held and not ram:
                continue
            if kind == PRIVATE:
                key = segment_key(base, size, first or b"")
                if part := "small blocks" if key is not None and keys[key] > 1 else heap_part(first or b"", size):
                    t.add("heap", part, held, ram)
                elif special & WRITECOMBINE:   # (only a graphics driver maps memory so)
                    t.add("gpu", GPU, held, ram)
                elif special & GUARD:
                    t.add("stacks", "thread stacks", held, ram)
                else:
                    low = next((n for lim, n in ((1 << 20, "under 1 MB each"), (16 << 20, "1 to 16 MB each"), (256 << 20, "16 to 256 MB each"))
                                if size < lim), "256 MB each and more")
                    t.add("direct", "blocks of " + low if low[0].isdigit() else "blocks " + low, held, ram)
            else:
                t.add("code" if kind == IMAGE else "files" if first else "shared", first or "shared memory with no file", held, ram)
    finally:
        k32.CloseHandle(proc)
    return t.out("windows")


def main():
    if len(sys.argv) != 3 or not sys.argv[1].isdigit():
        sys.exit(__doc__)
    pid, out = int(sys.argv[1]), Path(sys.argv[2])
    try:
        if sys.platform == "win32":
            m = from_windows(pid)
        else:
            with open(f"/proc/{pid}/pagemap", "rb") as pages:
                m = from_smaps(Path(f"/proc/{pid}/smaps").read_text(encoding="utf-8", errors="replace"), lambda lo, hi: present(pages, lo, hi))
    except OSError as e:
        sys.exit(f"memory_map: {e}")
    if not m["rows"]:
        sys.exit(f"memory_map: nothing to read in process {pid}: it has ended")
    out.write_text(json.dumps(m), encoding="utf-8")
    both = [sum(r[k] for r in m["rows"]) + sum(r[k - 1] for r in m["guest"]) for k in (2, 3)]
    print(f"{both[0] >> 20} MB held, {both[1] >> 20} MB of it in RAM: {out}")


if __name__ == "__main__":
    main()
