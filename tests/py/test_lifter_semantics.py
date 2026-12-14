"""The new lifter's instruction semantics against Unicorn, instruction by instruction: random words over every integer,
memory, system, floating-point and Advanced SIMD encoding group, each lifted as a function of its own (`longshot-builder
dev words`), compiled with clang and run from random register, flag, SIMD and FP register, FPCR and memory states (floats
rich in NaNs, infinities, zeros and subnormals; FPCR with FZ and DN at random; a register offset's index with the bits
its extend drops or sign-extends at random); Unicorn (its "max" CPU: LSE, FlagM, CRC32, FP16, RDM, the dot product,
AES, SHA) runs the same word from the same state; every general register, SP, the flags, TPIDR_EL0, the 32 V registers,
FPSR.QC and the memory page must come out the same, and every 4 KB page of it the word changed must be marked written
for the GPU (the runtime's a64_dirty), unless it wrote through SP. Game-free: every word is generated.

Two more kinds of run use the same comparison. Fixed edge states (edge_cases), for what random states seldom reach:
SDIV and UDIV of the most negative number by -1 and by 0, CMP and CMN of the signed extremes and their neighbours,
CCMP and CCMN under every condition, TBL and TBX with indices at and past the table's end (and tables that wrap from
V31 to V0), EXT at every position; each of those words must lift. And sequences (--sequences): random runs of 2 to
SEQ_MAX of the covered words, lifted as one function (`dev words --seq`, `lift::straight`) and run by Unicorn from the
first to the last, so that one word's result is the next one's input and the IR passes see more than one instruction.
Each memory word's base register points at the page at the start; a run where Unicorn's accesses leave the page (an
earlier word changed the base) is not made in the lifted code, and at least half the runs must stay. Sequences run
with FPCR.FZ clear (see min_normal_kept below) and leave out LDSMAX and LDSMIN of less than 8 bytes (signed_minmax).

The float operations have a fast path (the host's IEEE operation) and a slow one (the exact semantics, out of line:
builder/crates/sem/src/fpfast.rs). The functions count how often each ran (`words --count-checks`), and the check fails
unless both did: the NaN-rich and subnormal-rich lanes, with FZ at random, send many runs down the slow path.

A slow path of FPAdd, FPSub, FPMul, FPDiv, FPMulX or FPMulAdd may have a middle path (a lift's hot units have it with
LONGSHOT_FP_NAN_MID=1, off by default since 2026-11-29; the other units never; `dev words --fp-nan-mid`): where no
operand lane and no lane of the fast value is subnormal, the NaN choice inline instead of the helper. `--fp-nan-mid`
lifts every word and sequence so, and the check then fails unless the middle path and the helper both ran
(`lifter_mid_checks`, the third counter). Whatever it says, fixed NaN cases (nan_cases: one quiet NaN lane beside finite
ones, NaNs in both operands, a signalling NaN behind a quiet one, invalid operations of no NaN, a subnormal beside a NaN
lane, a subnormal result; scalars of each precision, vectors of two and four lanes, by element, fused) are lifted in
modules of their own and run under every FPCR of FZ and DN: without the middle path, with it (both must match Unicorn,
and each other state for state, and the second must have run the fast path, the middle path and the helper) and with its
wrong test (`--fp-nan-mid-broken`: the operands' lanes untested), which must differ: the negative control.

A build leaves the fast paths of FPAdd, FPSub, FPMul, FPDiv, FPMulAdd and FPSqrt without their check
(LONGSHOT_FP_NATIVE, on unless an off word; `dev words --fp-native`: builder/crates/sem/src/fpfast.rs `native`), and a
game thread's MXCSR has FTZ and DAZ as its FPCR has FZ. There the host's NaN stands where the architecture's would
(x86's default NaN is negative, FPCR.DN is not followed, and which operand's NaN passes on can differ). `--fp-native`
lifts every word and sequence so and makes each run under that MXCSR (the runtime's lifter_call); then a lane of those
forms (NATIVE_FORMS, at the precision the word's text names) may hold another NaN than Unicorn's, and nothing else may
differ (min_normal_kept aside): every other form, the ones that keep their check, is held to the exact model under that
MXCSR too. The sequences leave those forms out there (a NaN's bits can reach a general register through a later word).
Whatever it says, the fixed NaN cases also run so (a fourth module, under every FPCR of FZ and DN): those forms must
have no check left (no fast path counted) and FMULX its own, and their results must match Unicorn but for NaN bits.

`--hot-flags` compiles the words as a hot unit is compiled with the hot split on (the default; LONGSHOT_HOT_SPLIT=0
turns it off): at the hot units' -O2 with the build's -ffp-contract=off and the hot units' flags
(builder/crates/build-compile/src/hotsplit.rs), plus a splitting threshold of HOT_SPLIT_THRESHOLD so that every region
LLVM takes for cold moves out, however small: a float's slow path
(its helper is `cold`) is then a call of an outlined cold function and back. The check fails unless the module has
outlined functions. `--hot-split` (with `--hot-flags`) also lifts them as the switch makes a hot unit (`words
--hot-split`), so that `--hot-flags` alone and `--hot-split` compare the writer's two modes at the same compile. (A
word's function has no branch with profile counts, so the writer's weights are not reached here: the lifted code with
them is run in builder/crates/longshot-builder/tests/hot_split.rs.) Both apply to the NaN cases' modules too, so that
`--fp-nan-mid --hot-flags --hot-split` runs the middle path as a build's hot unit has it. `--march` compiles the lifted
code for that CPU level (x86-64-v2, x86-64-v3: the shipped builds' targets; none: clang's default), as a player's build
is. `--slim` lifts every module with those parts written smaller (a build's LONGSHOT_SLIM; `marks,slow,sync` is its on):
with `marks` the marks ask the GPU's page bitmap, where the window's pages and the page before them are set.

    python -I tests/py/test_lifter_semantics.py --cargo <cargo> --cxx <clang++> [--words N] [--trials N]
                                                [--sequences N] [--seed N] [--fp-nan-mid] [--hot-flags [--hot-split]]
                                                [--march LEVEL] [--fp-native] [--slim PARTS]

As a unittest (tests/test.py py) it runs the defaults with cargo and clang++ from PATH ($CXX if it is a clang), in
every run: about 5 s warm, 8 s with the modules to compile (12 threads), plus a dev build of longshot-builder when it
is not current (the Rust tests build it too; none with LONGSHOT_BUILDER_RELEASE, which names a builder to use). Where the time goes: the words are lifted and compiled
in chunks of about 2000 functions at once (each word's function stands alone; the lifter's helpers are internal to
each module), each object kept in the build folder (LS_BUILD, which test.py gives; --cache) under the hash of its .ll,
the flags and the compiler, and each lift's output under its input and the builder's file, so an unchanged lifter
lifts and compiles nothing; and the runs go in batches to a worker process a
CPU (forked, each with its own Unicorn), each batch drawing its states from a generator of its own seed, so a --seed
gives the same states however many run (LS_LIFTER_SEM_JOBS sets how many; LS_LIFTER_SEM_TIMES=1 prints each phase's
seconds).

Not compared, because there the lifter follows the host model rather than the architecture (or Unicorn models what the
Switch does not): pointer authentication and its hints (the identity here: PAC*, AUT*, XPAC*, LDRAA, LDRAB, HINT), the
exclusive monitor (the host runtime's: LDXR, LDAXR, STXR, STLXR, LDXP, LDAXP, STXP, STLXP, CLREX), MRS and MSR of every
system register but NZCV and TPIDR_EL0 (FPCR and FPSR, the counters, the cache and ZVA identification), literal loads
(they read near the code address, which only Unicorn maps), and SYS of XZR (address 0, which neither maps). A word the
lifter does not lift (undefined here, or not covered: it traps there) is not listed by `words` and so not run. The
page marks are checked to cover the pages written; a mark of a page left unchanged (a compare and swap that failed, a
store of the bytes already there) is not an error.

Floating point follows the host model of builder/crates/sem/src/fp.rs, which differs from the architecture on purpose,
so these are not compared: FPCR.RMode other than round to nearest (FPCR is drawn with RMode 0; FRINTX and FRINTI round
to nearest), FPSR's cumulative exception flags (IOC, DZC, OFC, UFC, IXC, IDC: not raised; QC is compared), FPCR.AHP and
FZ16 (drawn clear), and the FP16 forms the lifter does not cover (fused, estimates, fixed point: it traps there, and
`words` leaves them out); FEAT_FP16's other arithmetic is compared. One difference can show and is not drawn on
purpose: under FZ, a result tiny before rounding that rounds to the smallest normal stays that normal (the architecture
flushes it to zero); the check lets that lane differ (min_normal_kept), and nothing else.

Unicorn 2.1 compares the byte, halfword and word forms of LDSMAX and LDSMIN unsigned (its QEMU base gives the
operation no sign: LDSMAXH of 0xffff and 1 stores 0xffff). For those the memory they leave is the Arm ARM's, worked
out here (signed_minmax), not Unicorn's.
"""
import argparse
import collections
import ctypes
import hashlib
import os
import random
import re
import struct
import subprocess
import sys
import shutil
import tempfile
import threading
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CODE = 0x80000000          # (the words' addresses: f_<CODE + 4 i>)
SEQ_CODE = 0x90000000      # (the sequences' addresses: f_<SEQ_CODE + SEQ_STRIDE k>)
SEQ_STRIDE = 0x40
SEQ_MAX = 8                # (words in a sequence: 2 to this)
NAN_CODE = 0x9C000000      # (the fixed NaN cases' words: f_<NAN_CODE + 4 i>)
PAGE = 0x20000000          # (the memory the accesses use, mapped in both)
PAGE_SIZE = 0x40000
BASE_AT = PAGE + 0x10000   # (where a base register points: offsets reach -0x1000 .. +0x10000 from it)
CTX_SIZE = 864
HOT_SPLIT_THRESHOLD = -100   # (--hot-flags: LLVM's -hotcoldsplit-threshold, its default 2: here every cold region moves)
NZCV_AT = 264
VREG_AT = 272
TPIDR_AT = 784
FPCR_AT = 800
FPSR_AT = 808
FPSR_QC = 1 << 27
FPCR_FZ, FPCR_DN = 1 << 24, 1 << 25
QREGS_AT, REGS_SIZE = 31 * 8, 31 * 8 + 32 * 16 + 5 * 8   # (Checker's buffer of Unicorn's registers)
DIRTY_FIRST, DIRTY_PAGES = PAGE >> 12, PAGE_SIZE >> 12   # (the window's entries in the runtime's a64_dirty)
# (the window's group in the marks' summary after them, a byte per 256 pages: rt/a64.h A64_DIRTY_SUM; the window is
# one group's, and a lifted store sets its first page's group's byte)
DIRTY_SUM_AT = (1 << 27) + (DIRTY_FIRST >> 8)
assert DIRTY_FIRST >> 8 == (DIRTY_FIRST + DIRTY_PAGES - 1) >> 8

# (mask, value) of the encoding groups the words are drawn from: as tests of the decoder (builder/crates/a64/tests)
GROUPS = [
    (0x1E000000, 0x10000000),   # data processing, immediate
    (0x0E000000, 0x0A000000),   # data processing, register
    (0x0A000000 | 1 << 26, 0x08000000),   # loads and stores of general registers
    (0x3F000000, 0x08000000),   # exclusive, ordered, compare and swap
    (0x3F200C00 | 1 << 26, 0x38200000),   # atomics
    (0x3F200C00 | 1 << 26, 0x38200800),   # register offset
    (0x3B000000 | 1 << 26, 0x39000000),   # unsigned offset
    (0x3A000000 | 1 << 26, 0x28000000),   # pairs
    (0x7FE00000, 0x5AC00000),   # data processing, 1 source
    (0x5FE00000, 0x1AC00000),   # data processing, 2 sources
    (0x1FE00000, 0x1A000000),   # carry, RMIF, SETF
    (0x1FE00000, 0x1A400000),   # conditional compare
    (0x1FE00000, 0x1A800000),   # conditional select
    (0x1F000000, 0x1B000000),   # 3 sources
    (0xFFFFF01F, 0xD503301F),   # barriers, CLREX
    (0xFFDFFFE0, 0xD51B4200),   # MRS and MSR of NZCV (Rt at random)
    (0xFFDFFFE0, 0xD51BD040),   # MRS and MSR of TPIDR_EL0
    (0xFFFFFFE0, 0xD50B7420),   # DC ZVA
    (0x1E000000, 0x0E000000),   # floating point and Advanced SIMD (x111)
    (0x5F200000, 0x1E200000),   # scalar FP
    (0x5F000000, 0x1F000000),   # FP 3 sources
    (0x5F200000, 0x1E000000),   # FP and fixed-point conversions
    (0x9F200400, 0x0E200400),   # vector three same
    (0x9F200C00, 0x0E200000),   # vector three different
    (0x9F3E0C00, 0x0E200800),   # vector two-register miscellaneous
    (0x9F3E0C00, 0x0E300800),   # across lanes
    (0x9F200400, 0x0E000400),   # copy, three same extra
    (0xBF208000, 0x0E000000),   # table, permute, extract
    (0x9F800400, 0x0F000400),   # shift by immediate, modified immediate
    (0x9F000400, 0x0F000000),   # by element
    (0xDF000000, 0x5E000000),   # scalar Advanced SIMD, crypto
    (0xDF000400, 0x5F000000),   # scalar shift, by element
    (0xBF800000, 0x0C000000),   # structure loads and stores, multiple
    (0xBF800000, 0x0C800000),   # the same, post-index
    (0xBF800000, 0x0D000000),   # structure loads and stores, single
    (0xBF800000, 0x0D800000),   # the same, post-index
    (0x3F000000, 0x3D000000),   # loads and stores of SIMD and FP registers, unsigned offset
    (0x3F000000, 0x3C000000),   # the same, other addressing
    (0x3E000000, 0x2C000000),   # pairs of SIMD and FP registers
]
# (forms whose behaviour is the host model's, not the architecture's: see the docstring)
LEFT_OUT = ("pac", "aut", "xpac", "ldraa", "ldrab", "hint", "ldxr", "ldaxr", "stxr", "stlxr", "ldxp", "ldaxp", "stxp",
            "stlxp", "clrex")
# (the system registers compared: the rest are the host model's)
SYSREGS_COMPARED = ("NZCV", "TPIDR_EL0")
# (the forms whose fast path a build leaves without its check, `dev words --fp-native`: FPAdd, FPSub, FPMul, FPDiv,
# FPMulAdd and FPSqrt, alone or under a negation or an absolute value)
NATIVE_FORMS = ("fadd", "faddp", "fsub", "fabd", "fmul", "fnmul", "fdiv", "fmla", "fmls", "fmadd", "fmsub", "fnmadd",
                "fnmsub", "fsqrt")


def left_out(mnemonic, text):
    """Whether the form's behaviour is the host model's (the docstring's list), so that it is not compared"""
    if mnemonic in ("mrs", "msr"):
        return not any(r in text.replace(",", " ").split() for r in SYSREGS_COMPARED)
    if mnemonic == "sys" and text.endswith("xzr"):
        return True   # (a cache operation on XZR: address 0, which neither side maps)
    return mnemonic.startswith(LEFT_OUT)


def index_value(rng, text):
    """A register offset's index: small, so that the access stays in the page, with what the extend drops or
    sign-extends set at random (the upper 32 bits of a W index; a negative index of either width)"""
    small = rng.randrange(0, 0x40)
    negative = rng.random() < 0.5
    if "uxtw" in text:
        return rng.getrandbits(32) << 32 | small
    if "sxtw" in text:
        low = -small & 0xFFFFFFFF if negative else small
        return rng.getrandbits(32) << 32 | low
    return -small & (1 << 64) - 1 if negative else small
SPECIAL = [0, 1, 0xFFFFFFFFFFFFFFFF, 0x8000000000000000, 0x7FFFFFFFFFFFFFFF, 0x80000000, 0x7FFFFFFF, 0xFFFFFFFF]


def min_normal_kept(ours, theirs):
    """Whether two V registers differ only where ours holds the smallest normal and the architecture's a zero of the
    same sign, in lanes of single or double precision: the docstring's one difference under FZ (a result tiny before
    rounding that rounds to the smallest normal)"""
    for bits, min_normal in ((64, 1 << 52), (32, 1 << 23)):
        mask, sign = (1 << bits) - 1, 1 << (bits - 1)
        ok = True
        for i in range(128 // bits):
            a, b = ours >> (bits * i) & mask, theirs >> (bits * i) & mask
            if a != b and not (a & ~sign == min_normal and b == a & sign):
                ok = False
                break
        if ok:
            return True
    return False


def native_bits(text):
    """The lane size of a NATIVE_FORMS word (16, 32 or 64), from its text: its first arrangement's (".4s", ".s[1]") or
    else its first register's (s0); None for any other form"""
    if text.split(" ")[0] not in NATIVE_FORMS:
        return None
    m = re.search(r"\.\d*([hsd])\b", text) or re.search(r"\b([hsd])\d+\b", text)
    return {"h": 16, "s": 32, "d": 64}[m.group(1)] if m else None


def nan_lanes_only(ours, theirs, bits, fz):
    """Whether two V registers differ only in lanes of `bits` bits where both hold a NaN (the host's for the
    architecture's: NATIVE_FORMS under --fp-native) or, under FZ, where min_normal_kept lets them"""
    frac = {16: 10, 32: 23, 64: 52}[bits]
    mask, sign = (1 << bits) - 1, 1 << (bits - 1)
    exponent = ((1 << (bits - 1 - frac)) - 1) << frac

    def nan(x):
        return (x & exponent) == exponent and (x & ((1 << frac) - 1)) != 0
    for i in range(128 // bits):
        a, b = ours >> (bits * i) & mask, theirs >> (bits * i) & mask
        if a == b or (nan(a) and nan(b)):
            continue
        if fz and bits > 16 and (a & ~sign) == 1 << frac and b == (a & sign):
            continue
        return False
    return True


def _fp_format(bits):
    frac = {16: 10, 32: 23, 64: 52}[bits]
    exp_bits = bits - 1 - frac
    exp_all = ((1 << exp_bits) - 1) << frac
    return (frac, exp_bits, bits - 1, exp_all, (1 << (exp_bits - 1)) - 1, exp_all | 1 << (frac - 1),
            [1 << frac, exp_all - (1 << frac) | ((1 << frac) - 1), ((1 << frac) - 1)])


# (each format's constants, worked out once: fp_lane draws millions of lanes a run)
FP_FORMATS = {bits: _fp_format(bits) for bits in (16, 32, 64)}


def fp_lane(rng, bits):
    """a float of `bits` bits worth testing: the special values, subnormals, the edges, small numbers, anything"""
    frac, exp_bits, sign_at, exp_all, bias, quiet, edges = FP_FORMATS[bits]
    getrandbits = rng.getrandbits
    sign = getrandbits(1) << sign_at
    r = rng.random()
    if r < 0.08:
        return sign                                           # zero
    if r < 0.14:
        return sign | exp_all                                 # infinity
    if r < 0.20:
        return sign | quiet | getrandbits(frac - 1)           # quiet NaN
    if r < 0.25:
        return sign | exp_all | (getrandbits(frac - 1) or 1)  # signalling NaN
    if r < 0.33:
        return sign | getrandbits(frac)                       # subnormal (or zero)
    if r < 0.37:
        return sign | rng.choice(edges)
    if r < 0.55:
        e = bias + rng.randrange(-4, 34)                      # small numbers, integers among them
        return sign | e << frac | (getrandbits(frac) & ~((1 << max(0, frac - rng.randrange(0, 12))) - 1))
    if r < 0.75:
        return sign | rng.randrange(1, (1 << exp_bits) - 1) << frac | getrandbits(frac)
    return getrandbits(bits)


def vreg_value(rng):
    """a SIMD and FP register's 128 bits: lanes of one float format, or integers"""
    r = rng.random()
    if r < 0.25:
        return rng.getrandbits(128)
    if r < 0.35:
        return sum(reg_value(rng) % (1 << 64) << 64 * k for k in range(2))
    bits = rng.choice([32, 32, 64, 16])
    v = 0
    for k in range(0, 128, bits):   # (the lanes drawn in the same order as before: the same states for a seed)
        v |= fp_lane(rng, bits) << k
    return v


def fpcr_value(rng):
    """FPCR: round to nearest (the lifter's model), FZ and DN at random"""
    return rng.choice([0, 0, FPCR_FZ, FPCR_DN, FPCR_FZ | FPCR_DN])


def words(rng, per_group):
    out = []
    for mask, value in GROUPS:
        for _ in range(per_group):
            out.append((rng.getrandbits(32) & ~mask & 0xFFFFFFFF) | value)
    return out


def reg_value(rng):
    r = rng.random()
    if r < 0.15:
        return rng.choice(SPECIAL)
    if r < 0.4:
        return rng.getrandbits(8)
    if r < 0.55:
        return rng.getrandbits(32)
    return rng.getrandbits(64)


def changed_pages(before, after):
    """The 4 KB pages (their indices) where two images of the window differ"""
    if before == after:
        return set()
    return {k for k in range(len(before) >> 12) if before[k << 12:(k + 1) << 12] != after[k << 12:(k + 1) << 12]}


def signed_minmax(mnemonic, word, size, x, sp, rn, page):
    """The page as the Arm ARM leaves it after LDSMAX* / LDSMIN* of `size` bytes (below 8): where Unicorn is wrong.
    None for any other instruction"""
    if not mnemonic.startswith(("ldsmax", "ldsmin")) or size >= 8:
        return None
    at = (sp if rn == 31 else x[rn]) - PAGE
    bits = 8 * size

    def signed(v):
        v &= (1 << bits) - 1
        return v - (1 << bits) if v >> (bits - 1) else v
    rs = (word >> 16) & 31
    old = signed(int.from_bytes(page[at:at + size], "little"))
    operand = signed(0 if rs == 31 else x[rs])
    new = max(old, operand) if mnemonic.startswith("ldsmax") else min(old, operand)
    return page[:at] + (new & ((1 << bits) - 1)).to_bytes(size, "little") + page[at + size:]


MASK64 = (1 << 64) - 1
MIN64, MAX64 = 1 << 63, (1 << 63) - 1
EDGES = [0, 1, MASK64, MIN64, MAX64, MIN64 + 1, MAX64 - 1]   # (-1, the signed extremes and their neighbours)


def edge_cases(rng):
    """The fixed states: (word, what the state must hold) for the edges random states seldom reach. SDIV and UDIV of
    the most negative number by -1, by 0 and by 1; CMP and CMN (SUBS and ADDS, to XZR and to a register) of every pair
    of 0, 1, -1, the signed extremes and their neighbours, where the signed overflow sets V; CCMP and CCMN, register and
    immediate, under every condition from flags that pass and fail it; TBL and TBX of one to four registers, with
    indices just inside and just past the table (16 n - 1, 16 n), 255, and tables that wrap from V31 to V0 or hold the
    index or the destination register; EXT at every position. A W form's operands carry garbage in their upper 32 bits,
    which it must ignore. What is not given is drawn at random as for any word."""
    cases = []

    def width(value, sf):
        return value if sf else rng.getrandbits(32) << 32 | value & 0xFFFFFFFF

    for sf in (0, 1):
        top = 1 << (63 if sf else 31)
        pairs = [(top, MASK64), (top, 1), (top, 0), (1, 0), (MASK64, MASK64), (top, top), (top - 1, MASK64),
                 (7, -2 & MASK64), (-7 & MASK64, 2)]
        for base in (0x1AC00C00, 0x1AC00800):   # SDIV, UDIV
            for n, m in pairs:
                cases.append((base | sf << 31 | 2 << 16 | 1 << 5 | 0, {"x": {1: width(n, sf), 2: width(m, sf)}}))
        edges = EDGES if sf else [0, 1, 0xFFFFFFFF, 0x80000000, 0x7FFFFFFF, 0x80000001, 0x7FFFFFFE]
        for base in (0x6B000000, 0x2B000000):   # SUBS (CMP), ADDS (CMN)
            for rd in (31, 0):
                for n in edges:
                    for m in edges:
                        cases.append((base | sf << 31 | 2 << 16 | 1 << 5 | rd, {"x": {1: width(n, sf), 2: width(m, sf)}}))
        for base in (0x7A400000, 0x3A400000):   # CCMP, CCMN (register)
            for cond in range(16):
                for flags in (0, 0xF, 0b0110, 0b1001):
                    for n, m in ((top, 1), (top - 1, MASK64), (0, top), (top, top), (1, top - 1)):
                        nzcv = rng.getrandbits(4)
                        cases.append((base | sf << 31 | 2 << 16 | cond << 12 | 1 << 5 | nzcv,
                                      {"x": {1: width(n, sf), 2: width(m, sf)}, "nzcv": flags}))
                    for n, imm in ((top, 1), (top - 1, 31), (0, 0), (top + 1 & MASK64, 1)):
                        nzcv = rng.getrandbits(4)
                        cases.append((base | sf << 31 | imm << 16 | cond << 12 | 1 << 11 | 1 << 5 | nzcv,
                                      {"x": {1: width(n, sf)}, "nzcv": flags}))
    indices = [0, 1, 8, 15, 16, 17, 31, 32, 33, 47, 48, 49, 63, 64, 128, 255]
    for q in (0, 1):
        for length in range(4):
            for op in (0, 1):   # TBL, TBX
                for rn, rm, rd in ((1, 9, 0), (1, 2, 0), (30, 9, 0), (31, 9, 0), (31, 9, 1)):
                    for _ in range(2):
                        order = indices[:]
                        rng.shuffle(order)
                        vm = sum(b << 8 * k for k, b in enumerate(order))
                        cases.append((0x0E000000 | q << 30 | rm << 16 | length << 13 | op << 12 | rn << 5 | rd,
                                      {"v": {rm: vm}}))
        for imm in range(16 if q else 8):
            for rn, rm, rd in ((1, 2, 0), (1, 1, 0), (1, 2, 1), (1, 2, 2)):
                cases.append((0x2E000000 | q << 30 | rm << 16 | imm << 11 | rn << 5 | rd, {}))
    return cases


# (the fixed NaN cases' values, by name, in each precision: quiet NaNs of two payloads and signs, signalling ones, the
# infinities and zeros, a subnormal and the smallest normals, a big number whose product with the subnormal is normal)
NAN_VALUES = {
    32: {"one": 0x3F800000, "two": 0x40000000, "half": 0x3F000000, "-three": 0xC0400000, "four": 0x40800000,
         "1.5": 0x3FC00000, "qa": 0x7FC12345, "qb": 0xFFC54321, "sa": 0x7F812345, "sb": 0xFF800ABC, "inf": 0x7F800000,
         "-inf": 0xFF800000, "0": 0, "-0": 0x80000000, "sub": 0x00200000, "min": 0x00800000, "2min": 0x01000000,
         "big": 0x71800000},
    64: {"one": 0x3FF0000000000000, "two": 0x4000000000000000, "half": 0x3FE0000000000000,
         "-three": 0xC008000000000000, "four": 0x4010000000000000, "1.5": 0x3FF8000000000000,
         "qa": 0x7FF8000000012345, "qb": 0xFFF8000000054321, "sa": 0x7FF0000000012345, "sb": 0xFFF0000000000ABC,
         "inf": 0x7FF0000000000000, "-inf": 0xFFF0000000000000, "0": 0, "-0": 1 << 63, "sub": 1 << 50,
         "min": 1 << 52, "2min": 2 << 52, "big": 1623 << 52},
    16: {"one": 0x3C00, "two": 0x4000, "half": 0x3800, "-three": 0xC200, "four": 0x4400, "1.5": 0x3E00, "qa": 0x7E12,
         "qb": 0xFE34, "sa": 0x7C12, "sb": 0xFC34, "inf": 0x7C00, "-inf": 0xFC00, "0": 0, "-0": 0x8000, "sub": 0x0200,
         "min": 0x0400, "2min": 0x0800, "big": 0x6400},
}
# (each case: the four lanes of the first operand (V1), the second (V2) and the addend (V0 and V3); a vector of two
# lanes, a scalar take the first ones)
NAN_CASES = [
    ("one quiet NaN lane", ["1.5", "two", "-three", "qa"], ["two", "half", "four", "one"], ["one"] * 4),
    ("finite lanes only", ["one", "two", "half", "four"], ["two", "two", "-three", "1.5"], ["one", "half", "0", "-0"]),
    ("NaNs in both operands", ["qa", "one", "qa", "two"], ["qb", "qb", "one", "qb"], ["qb", "one", "qa", "one"]),
    ("a signalling NaN behind a quiet one", ["qa", "qa", "one", "qa"], ["sb", "one", "sb", "sb"],
     ["one", "sa", "one", "qb"]),
    ("the second lane's NaN alone", ["1.5", "one", "two", "four"], ["two", "qb", "one", "-three"], ["one"] * 4),
    ("the first operand's second lane NaN alone", ["1.5", "qa", "two", "four"], ["two", "one", "one", "-three"],
     ["one"] * 4),
    ("invalid operations of no NaN", ["inf", "inf", "inf", "0"], ["0", "-inf", "inf", "0"],
     ["qa", "one", "-inf", "one"]),
    ("zeros of each sign", ["-0", "one", "qa", "-0"], ["-0", "-0", "one", "four"], ["0", "-0", "-0", "one"]),
    ("a subnormal operand beside a NaN lane", ["qa", "sub", "sub", "2min"], ["one", "big", "min", "sub"],
     ["one", "0", "0", "one"]),
    ("a subnormal operand in the first lane", ["sub", "qa", "one", "one"], ["big", "one", "one", "one"],
     ["0", "one", "one", "one"]),
    ("a subnormal result beside a NaN lane", ["qa", "min", "half", "one"], ["one", "half", "min", "one"],
     ["one", "0", "0", "one"]),
]
# (the words: Rd 0, Rn 1, Rm 2, Ra 3 (the accumulating forms' addend is V0), with their mnemonic and precision; every
# kind with a middle path: add, subtract, multiply, divide, FMULX, the fused forms; by element too)
NAN_WORDS = [
    (0x4E22D420, "fadd v0.4s", 32), (0x4EA2D420, "fsub v0.4s", 32), (0x6E22DC20, "fmul v0.4s", 32),
    (0x6E22FC20, "fdiv v0.4s", 32), (0x4E22DC20, "fmulx v0.4s", 32), (0x4E22CC20, "fmla v0.4s", 32),
    (0x4EA2CC20, "fmls v0.4s", 32), (0x4FA29020, "fmul v0.4s", 32), (0x4FA21020, "fmla v0.4s", 32),
    (0x4E62D420, "fadd v0.2d", 64), (0x4EE2D420, "fsub v0.2d", 64), (0x6E62DC20, "fmul v0.2d", 64),
    (0x6E62FC20, "fdiv v0.2d", 64), (0x4E62DC20, "fmulx v0.2d", 64), (0x4E62CC20, "fmla v0.2d", 64),
    (0x0E22D420, "fadd v0.2s", 32), (0x2E22DC20, "fmul v0.2s", 32),
    (0x1E222820, "fadd s0", 32), (0x1E223820, "fsub s0", 32), (0x1E220820, "fmul s0", 32), (0x1E221820, "fdiv s0", 32),
    (0x1E228820, "fnmul s0", 32), (0x5E22DC20, "fmulx s0", 32), (0x1F020C20, "fmadd s0", 32),
    (0x1F028C20, "fmsub s0", 32), (0x1F220C20, "fnmadd s0", 32),
    (0x1E622820, "fadd d0", 64), (0x1E620820, "fmul d0", 64), (0x1E621820, "fdiv d0", 64), (0x1F420C20, "fmadd d0", 64),
    (0x1EE22820, "fadd h0", 16), (0x1EE20820, "fmul h0", 16),
]


def nan_lanes(names, bits):
    """A V register of the named values, as many lanes as `bits` gives 128 bits (the four names again past four)"""
    vals = NAN_VALUES[bits]
    return sum(vals[names[k % 4]] << (bits * k) for k in range(128 // bits))


def nan_cases():
    """The fixed NaN cases: (word, its text, case name, V registers given)"""
    out = []
    for w, text, bits in NAN_WORDS:
        for name, a, b, addend in NAN_CASES:
            out.append((w, text, name, {1: nan_lanes(a, bits), 2: nan_lanes(b, bits), 0: nan_lanes(addend, bits),
                                        3: nan_lanes(addend, bits)}))
    return out


def small_signed_minmax(mnemonic, size):
    """LDSMAX* / LDSMIN* of a byte, halfword or word: Unicorn's are unsigned (see the docstring)"""
    return mnemonic.startswith(("ldsmax", "ldsmin")) and (size or 0) < 8


def sequences(rng, rows, count, native=False):
    """`count` runs of 2 to SEQ_MAX words drawn from the lifted ones (no literal loads, nothing left out, no LDSMAX or
    LDSMIN that Unicorn gets wrong; with `native`, none of NATIVE_FORMS), as lists of rows"""
    pool = [r for r in rows if r[2] != "lit" and not left_out(r[6].split(" ")[0], r[6])
            and not small_signed_minmax(r[6].split(" ")[0], r[5])
            and not (native and r[6].split(" ")[0] in NATIVE_FORMS)]
    return [[rng.choice(pool) for _ in range(rng.randint(2, SEQ_MAX))] for _ in range(count)]


def hot_split_flags():
    """The hot units' flags with the hot split on, the default (build_compile::hotsplit::flags)"""
    path = os.path.join(ROOT, "builder", "crates", "build-compile", "src", "hotsplit.rs")
    with open(path, encoding="utf-8") as f:
        m = re.search(r"^    \[(\"-mllvm\"[^\]]*)\]\s*\.map\(String::from\)", f.read(), re.M)
    if not m:
        raise SystemExit("test_lifter_semantics: %s has no flags' array before .map(String::from)" % path)
    return re.findall(r'"([^"]+)"', m.group(1))


def compile_flags(a):
    """How the module is compiled: -O1 (the lifted units' level), or as a hot unit with --hot-flags (its level, the
    build's -ffp-contract=off, the hot split's flags)"""
    flags = ["-O1"]
    if a.hot_flags:
        flags = ["-O2", "-ffp-contract=off"] + hot_split_flags()
        flags += ["-mllvm", "-hotcoldsplit-threshold=%d" % HOT_SPLIT_THRESHOLD]
    return flags + (["-march=" + a.march] if a.march else [])


_T0 = [None, 0.0]


def _cpu():
    """This process's CPU seconds and its waited children's"""
    import resource
    return sum(getattr(resource.getrusage(w), f) for w in (resource.RUSAGE_SELF, resource.RUSAGE_CHILDREN)
               for f in ("ru_utime", "ru_stime"))


def phase(what):
    """With LS_LIFTER_SEM_TIMES=1: the seconds since the last phase, and the CPU seconds (where the check's time goes)"""
    import time
    now = time.monotonic()
    if os.environ.get("LS_LIFTER_SEM_TIMES") != "1":
        return
    cpu = _cpu()
    if _T0[0] is not None:
        print("test_lifter_semantics: [time] %s %.2f s (CPU %.1f s)" % (what, now - _T0[0], cpu - _T0[1]), flush=True)
    _T0[0], _T0[1] = now, cpu


def jobs():
    """How many lifts, compiles and run batches at once: the CPUs this process may use (LS_LIFTER_SEM_JOBS overrides)"""
    if os.environ.get("LS_LIFTER_SEM_JOBS"):
        return max(1, int(os.environ["LS_LIFTER_SEM_JOBS"]))
    try:
        return max(1, len(os.sched_getaffinity(0)))
    except AttributeError:
        return os.cpu_count() or 1


_BUILDER = {}


def release_builder(a):
    """The longshot-builder that lifts: LONGSHOT_BUILDER_RELEASE or LONGSHOT_BUILDER (one built already, as CI's build job hands the
    checks), else the dev build, built here with cargo once per run (a no-op when it is current, and the one the Rust
    tests build anyway). Not the release build: its fat LTO took minutes cold, and the dev build lifts the same code
    (with debug assertions on) in about the same wall time here, the compiles and runs being most of it."""
    for name in ("LONGSHOT_BUILDER_RELEASE", "LONGSHOT_BUILDER"):
        if os.environ.get(name):
            return os.environ[name]
    if "exe" not in _BUILDER:
        out = subprocess.run([a.cargo, "build", "--locked", "-q", "-p", "longshot-builder",
                              "--message-format=json-render-diagnostics"],
                             cwd=os.path.join(ROOT, "builder"), check=True, stdout=subprocess.PIPE, text=True).stdout
        import json
        exes = [m["executable"] for m in map(json.loads, out.splitlines())
                if m.get("reason") == "compiler-artifact" and m.get("executable")
                and m["target"]["name"] == "longshot-builder"]
        if not exes:
            raise SystemExit("test_lifter_semantics: cargo built no longshot-builder executable")
        _BUILDER["exe"] = exes[-1]
    return _BUILDER["exe"]


def cache_dir(a, tmp):
    """Where compiled modules are kept, keyed by what they are made from: the build folder's (LS_BUILD, which tests/test.py
    gives, or --cache), else the run's own temporary folder (nothing kept)"""
    base = a.cache or (os.path.join(os.environ["LS_BUILD"], "lifter-semantics") if os.environ.get("LS_BUILD") else "")
    if not base:
        return tmp
    os.makedirs(base, exist_ok=True)
    return base


def compiler_id(a):
    """What names the compiler in a cache key: its version text and its program's size and time"""
    if "cxx" not in _BUILDER:
        out = subprocess.run([a.cxx, "--version"], check=True, stdout=subprocess.PIPE, text=True).stdout
        real = shutil.which(a.cxx) or a.cxx
        st = os.stat(os.path.realpath(real))
        _BUILDER["cxx"] = "%s|%d|%d" % (out, st.st_size, st.st_mtime_ns)
    return _BUILDER["cxx"]


def file_hash(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def cached_compile(a, cache, out_suffix, cmd_of):
    """The output of a compile or a link (cmd_of(out) makes the command), kept in `cache` under the hash of the whole
    command and the compiler, each input file by its bytes: compiled only when that output is not there yet"""
    key = [compiler_id(a), out_suffix]
    for arg in cmd_of("@OUT@"):   # (the key and the command are one list: a flag added to the command is in the key)
        if arg == "@OUT@" or os.path.dirname(arg) == cache:   # (the cache's own files are named by their key)
            key.append(arg)
        elif os.path.isfile(arg):   # (an input in a temporary folder: its bytes, never its path)
            key.append("@" + file_hash(arg))
        else:
            key.append(arg)
    h = hashlib.sha256("\0".join(key).encode())
    out = os.path.join(cache, h.hexdigest()[:32] + out_suffix)
    if os.path.exists(out):
        os.utime(out)   # (used: prune_cache keeps it)
    else:
        part = "%s.%d.%d.part" % (out, os.getpid(), threading.get_ident())
        subprocess.run(cmd_of(part), check=True)
        os.replace(part, out)
    return out


def prune_cache(cache, days=7):
    """Drops the cache's objects and libraries no run used for `days` days"""
    import time
    old = time.time() - days * 86400
    for name in os.listdir(cache):
        path = os.path.join(cache, name)
        try:
            if name.endswith((".o", ".so", ".part", ".lift0", ".lift1", ".liftout")) and os.stat(path).st_mtime < old:
                os.remove(path)
        except OSError:
            pass


BUILDER_IDS = {}
BUILDER_IDS_LOCK = threading.Lock()


def builder_id(exe):
    """What names the lifting builder in a cache key: the hash of its executable's bytes (two builds of the same
    sources give the same; a path, size and time could match two different builds). Hashed once a run"""
    with BUILDER_IDS_LOCK:
        if exe not in BUILDER_IDS:
            # (a builder named by its name alone is found as the shell would: PATH)
            BUILDER_IDS[exe] = file_hash(shutil.which(exe) or exe)
        return BUILDER_IDS[exe]


def cached_lift(a, tmp, cmd, inputs, outputs):
    """Runs `dev words` (`cmd`, whose `outputs` it writes) and gives its stdout, or the same from the cache when this
    builder already lifted the same input files with the same arguments: the dev build's lift costs more CPU than the
    compile it feeds, and its output is the builder's alone (keyed by builder_id, as cached_compile by compiler_id)"""
    cache = cache_dir(a, tmp)
    if cache == tmp:
        return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True).stdout
    key = [builder_id(cmd[0])]
    for arg in cmd[1:]:
        if arg in inputs:
            key.append("@" + file_hash(arg))
        elif arg in outputs:
            key.append("@OUT%d@" % outputs.index(arg))   # (where it goes is not what it is)
        else:
            key.append(arg)
    h = hashlib.sha256("\0".join(key).encode()).hexdigest()[:32]
    kept = [os.path.join(cache, "%s.lift%d" % (h, k)) for k in range(len(outputs))]
    out_file = os.path.join(cache, h + ".liftout")
    # (the whole entry read, or a miss: another run's prune_cache may drop it between any two of these reads, even
    # after some outputs are copied; the lift below then writes every output again)
    try:
        with open(out_file) as f:
            out = f.read()
        for src, dst in zip(kept, outputs):
            shutil.copyfile(src, dst)
        for path in kept + [out_file]:
            os.utime(path)   # (used: prune_cache keeps it)
        return out
    except OSError:   # (FileNotFoundError among them)
        pass
    out = subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True).stdout
    part = ".%d.%d.part" % (os.getpid(), threading.get_ident())
    for src, dst in zip(outputs, kept):
        shutil.copyfile(src, dst + part)
        os.replace(dst + part, dst)
    with open(out_file + part, "w") as f:
        f.write(out)
    os.replace(out_file + part, out_file)   # (last: its presence says the outputs are whole)
    return out


def lift_chunk(a, tmp, name, word_list, pc, seq_lines, flags):
    """`dev words` of one chunk: its .ll and listing, and the counts it printed"""
    exe = release_builder(a)
    words_in, seq_in, ll, listing = (os.path.join(tmp, name + n) for n in (".txt", ".seq.txt", ".ll", ".list.txt"))
    with open(words_in, "w") as f:
        f.write("".join("%08x\n" % w for w in word_list))
    with open(seq_in, "w") as f:
        f.write("".join(seq_lines))
    hot = (["--hot-split"] if a.hot_split else []) + (["--slim", a.slim] if a.slim else [])
    out = cached_lift(a, tmp, [exe, "dev", "words", "--in", words_in, "--pc", "%x" % pc, "--out", ll, "--list",
                               listing, "--seq", seq_in, "--count-checks"] + list(flags) + hot,
                      [words_in, seq_in], [ll, listing])
    counts = {}
    for line in out.splitlines():
        for key in ("fp nan mid: ", "fp native: "):
            if key in line:
                counts[key] = int(line.split(key)[1].split()[0])
        m = re.search(r"dev words: (\d+) functions", line)
        if m:
            counts["functions"] = int(m.group(1))
    return ll, counts


def build(a, tmp, pool, word_list, seq_words, flags=(), name="words", pc=CODE):
    """The module of `word_list` (from `pc`) and `seq_words` (from SEQ_CODE), lifted with `dev words`'s `flags`
    (and --hot-split's), compiled (compile_flags) and loaded; the count of fast paths given a middle path, and of those
    left without their check (each None: not asked). Lifted and compiled in chunks at once on `pool` (each word's and
    sequence's function stands alone, and the lifter's helpers are internal to each module), each object kept in the
    cache by its .ll's hash, then linked into one library."""
    seq_lines = ["%x %s\n" % (SEQ_CODE + SEQ_STRIDE * k, " ".join("%08x" % w for w in ws))
                 for k, ws in enumerate(seq_words)]
    n = max(1, (len(word_list) + len(seq_lines)) // 2000)   # (not by jobs(): the same chunks, so the same cache keys)
    wstep, sstep = -(-len(word_list) // n), -(-len(seq_lines) // n)
    chunks = [(word_list[c * wstep:(c + 1) * wstep], pc + 4 * c * wstep, seq_lines[c * sstep:(c + 1) * sstep])
              for c in range(n)]
    cflags = compile_flags(a)
    cache = cache_dir(a, tmp)

    def one(c):
        ws, at, sl = chunks[c]
        ll, counts = lift_chunk(a, tmp, "%s.%d" % (name, c), ws, at, sl, flags)
        obj = cached_compile(a, cache, ".o",
                             lambda out: [a.cxx, "-c", "-fPIC", "-mcx16", "-Wno-override-module"] + cflags
                             + ["-x", "ir", ll, "-o", out])
        with open(obj, "rb") as f:
            outlined = set(re.findall(rb"f_[0-9a-f]+\.cold\.[0-9]+", f.read()))
        return obj, counts, outlined
    parts = list(pool.map(one, range(n)))
    if n == 1:   # (the listing under the module's own name: the NaN cases read it)
        os.replace(os.path.join(tmp, name + ".0.list.txt"), os.path.join(tmp, name + ".list.txt"))
    objs = [p[0] for p in parts]
    outlined = len(set().union(*(p[2] for p in parts)))
    total = collections.Counter()
    for p in parts:
        total.update(p[1])
    asked = {k: (total[k] if any(k in p[1] for p in parts) else None) for k in ("fp nan mid: ", "fp native: ")}
    for k, v in asked.items():
        if v is not None:
            print("longshot-builder dev words: %s%d" % (k, v))
    print("longshot-builder dev words: %d functions (%s, %d chunks)" % (total["functions"], name, n))
    print("test_lifter_semantics: compiled %s %s: %d outlined cold functions" % (name, " ".join(cflags), outlined))
    if a.hot_flags and outlined == 0:
        raise SystemExit("test_lifter_semantics: --hot-flags, but no region moved out: the check would prove nothing")
    if not a.hot_flags and outlined:
        raise SystemExit("test_lifter_semantics: cold functions outlined without --hot-flags")
    rt = os.path.join(os.path.dirname(os.path.abspath(__file__)), "lifter_semantics_rt.c")
    so = cached_compile(a, cache, ".so",
                        lambda out: [a.cxx, "-shared", "-fPIC", "-O1", "-mcx16"] + objs + ["-x", "c", rt, "-o", out])
    return ctypes.CDLL(so), asked["fp nan mid: "], asked["fp native: "]


def lift_listing(a, tmp, pool, word_list):
    """The listing of `dev words` for `word_list` alone: which words lift, and their operands (lifted in chunks at
    once on `pool`, from their own addresses)"""
    exe = release_builder(a)
    n = max(1, min(jobs() * 2, len(word_list) // 4000))
    step = -(-len(word_list) // n)

    def one(c):
        words_in, ll, listing = (os.path.join(tmp, "listing.%d%s" % (c, x)) for x in (".txt", ".ll", ".list.txt"))
        with open(words_in, "w") as f:
            f.write("".join("%08x\n" % w for w in word_list[c * step:(c + 1) * step]))
        cached_lift(a, tmp, [exe, "dev", "words", "--in", words_in, "--pc", "%x" % (CODE + 4 * c * step), "--out", ll,
                             "--list", listing], [words_in], [ll, listing])
        rows = []
        with open(listing) as f:
            for line in f:
                i, w, kind, rn, rm, size, text = line.rstrip("\n").split(" ", 6)
                rows.append((int(i) + c * step, int(w, 16), kind, None if rn == "-" else int(rn),
                             None if rm == "-" else int(rm), None if size == "-" else int(size), text))
        return rows
    return [r for rows in pool.map(one, range(n)) for r in rows]


def random_state(rng, fz=True):
    """A random starting state: general registers, SP (in the page), flags, TPIDR_EL0, V registers, FPCR, the page"""
    return {"x": [reg_value(rng) for _ in range(31)], "sp": BASE_AT + 16 * rng.randrange(0, 0x100),
            "nzcv": rng.getrandbits(4), "tpidr": rng.getrandbits(64), "v": [vreg_value(rng) for _ in range(32)],
            "fpcr": fpcr_value(rng) if fz else rng.choice([0, 0, FPCR_DN]),
            "page": rng.randbytes(256) * (PAGE_SIZE // 256)}


def place(rng, st, row):
    """Points a memory word's base register at the page and its index register at a small offset"""
    _, _, kind, rn, rm, _, text = row
    if kind != "mem":
        return
    base = BASE_AT + 16 * rng.randrange(0, 0x100)
    if rn == 31:
        st["sp"] = base
    else:
        st["x"][rn] = base
    if rm is not None and rm != 31:
        st["x"][rm] = index_value(rng, text)   # (rm: a register offset's index)


class Checker:
    """Runs a function of the lifted module and Unicorn from one state, and compares what they leave"""

    def __init__(self, lib, uc, A, native=False):
        self.lib, self.uc, self.A = lib, uc, A
        self.native = native   # (each run under the MXCSR its FPCR gives a game thread: --fp-native)
        self.call = lib.lifter_call
        self.call.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint64, ctypes.c_int]
        self.xregs = [getattr(A, "UC_ARM64_REG_X%d" % n) for n in range(31)]
        self.qregs = [getattr(A, "UC_ARM64_REG_Q%d" % n) for n in range(32)]
        self.checks = ctypes.c_uint64.in_dll(lib, "lifter_fast_checks")
        self.slow_checks = ctypes.c_uint64.in_dll(lib, "lifter_slow_checks")
        self.mid_checks = ctypes.c_uint64.in_dll(lib, "lifter_mid_checks")
        self.dirty = (ctypes.c_uint8 * ((1 << 27) + (1 << 19))).in_dll(lib, "a64_dirty")
        self.outside = False   # (set by the watch: an access left the page)
        self.watch = None
        # (Unicorn's registers in one batch call each way, through its C library: X0-X30, Q0-Q31, then SP, NZCV,
        # TPIDR_EL0, FPCR and FPSR, each in a slot of this buffer; the binding's per-register Python costs more than
        # the run)
        from unicorn.unicorn_py3.unicorn import uclib
        self.uclib = uclib
        ids = self.xregs + self.qregs + [A.UC_ARM64_REG_SP, A.UC_ARM64_REG_NZCV, A.UC_ARM64_REG_TPIDR_EL0,
                                         A.UC_ARM64_REG_FPCR, A.UC_ARM64_REG_FPSR]
        self.regbuf = ctypes.create_string_buffer(REGS_SIZE)
        at = [8 * n for n in range(31)] + [QREGS_AT + 16 * n for n in range(32)] + [
            QREGS_AT + 512 + 8 * n for n in range(5)]
        self.reg_ids = (ctypes.c_int * len(ids))(*ids)
        self.reg_ptrs = (ctypes.c_void_p * len(ids))(*(ctypes.addressof(self.regbuf) + x for x in at))

    def watch_page(self):
        """From now on, note any access Unicorn makes outside the page (a sequence's base register an earlier word
        changed): such a run is not made in the lifted code, which has nothing mapped there"""
        from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE

        def hook(uc, access, address, size, value, data):
            if address < PAGE or address + size > PAGE + PAGE_SIZE:
                self.outside = True
        self.watch = self.uc.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, hook)

    def theirs(self, st, start, count):
        """Unicorn's result from `st`, or None if it faulted (or, watching, went outside the page)"""
        from unicorn import UcError
        uc = self.uc
        buf = self.regbuf
        struct.pack_into("<31Q", buf, 0, *st["x"])
        buf[QREGS_AT:QREGS_AT + 512] = b"".join(v.to_bytes(16, "little") for v in st["v"])
        struct.pack_into("<5Q", buf, QREGS_AT + 512, st["sp"], st["nzcv"] << 28, st["tpidr"], st["fpcr"], 0)
        if self.uclib.uc_reg_write_batch(uc._uch, self.reg_ids, self.reg_ptrs, len(self.reg_ids)):
            raise RuntimeError("uc_reg_write_batch failed")
        uc.mem_write(PAGE, st["page"])
        self.outside = False
        try:
            uc.emu_start(start, start + 4 * count, count=count)
        except UcError:
            return None
        if self.outside:
            return None
        ctypes.memset(self.regbuf, 0, REGS_SIZE)
        if self.uclib.uc_reg_read_batch(uc._uch, self.reg_ids, self.reg_ptrs, len(self.reg_ids)):
            raise RuntimeError("uc_reg_read_batch failed")
        raw = self.regbuf.raw
        sp, nzcv, tpidr, _, fpsr = struct.unpack_from("<5Q", raw, QREGS_AT + 512)
        return {"x": list(struct.unpack_from("<31Q", raw, 0)), "sp": sp, "nzcv": nzcv >> 28 & 15,
                "page": bytes(uc.mem_read(PAGE, PAGE_SIZE)), "qc": fpsr & FPSR_QC, "tpidr": tpidr,
                "v": [int.from_bytes(raw[QREGS_AT + 16 * n:QREGS_AT + 16 * n + 16], "little") for n in range(32)]}

    def ours(self, st, start):
        """The lifted function's result from `st`, with the float paths it ran and the pages it marked"""
        lib = self.lib
        fn = ctypes.cast(getattr(lib, "f_%08x" % start), ctypes.c_void_p)
        ctx = (ctypes.c_uint8 * CTX_SIZE)()
        nzcv = st["nzcv"]
        struct.pack_into("<31Q", ctx, 0, *st["x"])
        struct.pack_into("<Q", ctx, 31 * 8, st["sp"])
        struct.pack_into("<4B", ctx, NZCV_AT, nzcv >> 3 & 1, nzcv >> 2 & 1, nzcv >> 1 & 1, nzcv & 1)
        struct.pack_into("<Q", ctx, TPIDR_AT, st["tpidr"])
        for n in range(32):
            struct.pack_into("<QQ", ctx, VREG_AT + 16 * n, st["v"][n] & MASK64, st["v"][n] >> 64)
        struct.pack_into("<QQ", ctx, FPCR_AT, st["fpcr"], 0)
        lib.window_write(ctypes.c_uint64(PAGE), st["page"], ctypes.c_uint64(PAGE_SIZE))
        ctypes.c_int.in_dll(lib, "trapped").value = 0
        ctypes.memset(ctypes.addressof(self.dirty) + DIRTY_FIRST, 0, DIRTY_PAGES)
        self.dirty[DIRTY_SUM_AT] = 0
        self.checks.value = self.slow_checks.value = self.mid_checks.value = 0
        self.call(fn, ctypes.addressof(ctx), st["fpcr"], int(self.native))
        f = struct.unpack_from("<4B", ctx, NZCV_AT)
        page = ctypes.create_string_buffer(PAGE_SIZE)
        lib.window_read(ctypes.c_uint64(PAGE), page, ctypes.c_uint64(PAGE_SIZE))
        return {"x": list(struct.unpack_from("<31Q", ctx, 0)), "sp": struct.unpack_from("<Q", ctx, 31 * 8)[0],
                "nzcv": (f[0] & 1) << 3 | (f[1] & 1) << 2 | (f[2] & 1) << 1 | (f[3] & 1),
                "v": [lo | hi << 64 for lo, hi in (struct.unpack_from("<QQ", ctx, VREG_AT + 16 * n) for n in range(32))],
                "qc": struct.unpack_from("<Q", ctx, FPSR_AT)[0] & FPSR_QC,
                "tpidr": struct.unpack_from("<Q", ctx, TPIDR_AT)[0], "page": page.raw,
                "marked": bytes(self.dirty[DIRTY_FIRST:DIRTY_FIRST + DIRTY_PAGES]), "summary": self.dirty[DIRTY_SUM_AT],
                "runs": self.checks.value, "slow": self.slow_checks.value, "mid": self.mid_checks.value}


# (what the batches of runs share: set before the workers fork, so each has the loaded modules and the window page)
W = {}


def new_result():
    return {"failures": collections.defaultdict(list), "n": collections.Counter(),
            "paths": {fz: collections.Counter() for fz in (False, True)},
            "by_mnemonic": collections.defaultdict(collections.Counter), "faulted": collections.Counter(),
            "nan_paths": {name: collections.Counter() for name in ("plain", "mid")}}


def merge(into, r):
    for k, v in r["failures"].items():
        into["failures"][k] += v
    into["n"].update(r["n"])
    into["faulted"].update(r["faulted"])
    for fz in (False, True):
        into["paths"][fz].update(r["paths"][fz])
    for m, c in r["by_mnemonic"].items():
        into["by_mnemonic"][m].update(c)
    for name in ("plain", "mid"):
        into["nan_paths"][name].update(r["nan_paths"][name])


def new_unicorn():
    """A Unicorn of the "max" CPU with the words, the sequences, the NaN cases' words and the page mapped"""
    from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM
    from unicorn import arm64_const as A
    uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    uc.ctl_set_cpu_model(A.UC_CPU_ARM64_MAX)
    uc.mem_map(CODE, (len(W["code"]) + 0xFFF) & ~0xFFF or 0x1000)
    uc.mem_write(CODE, W["code"])
    uc.mem_map(PAGE, PAGE_SIZE)
    uc.mem_map(SEQ_CODE, (len(W["seq_code"]) + 0xFFF) & ~0xFFF or 0x1000)
    uc.mem_write(SEQ_CODE, W["seq_code"])
    uc.mem_map(NAN_CODE, 0x1000)
    uc.mem_write(NAN_CODE, b"".join(struct.pack("<I", w) for w in W["nan_words"]))
    return uc, A


def checkers():
    """This process's checkers: the words' module on a Unicorn of its own, and one watching the page for the sequences"""
    if "check" not in W:
        uc, A = new_unicorn()
        W["check"] = Checker(W["lib"], uc, A, W["a"].fp_native)
        uc2, _ = new_unicorn()
        W["seq_check"] = Checker(W["lib"], uc2, A, W["a"].fp_native)
        W["seq_check"].watch_page()
    return W["check"], W["seq_check"]


def tally(r, st, mnemonic, ours):
    t = r["paths"][bool(st["fpcr"] & FPCR_FZ)]
    t["runs"] += ours["runs"]
    t["slow"] += ours["slow"]
    t["mid"] += ours["mid"]
    r["by_mnemonic"][mnemonic]["runs"] += ours["runs"]
    r["by_mnemonic"][mnemonic]["slow"] += ours["slow"]


def run_words(rng, lo, hi):
    """Each word of rows[lo:hi] on its own, from random states"""
    a, r = W["a"], new_result()
    check, _ = checkers()
    for row in W["rows"][lo:hi]:
        i, w, kind, rn, rm, size, text = row
        mnemonic = text.split(" ")[0]
        if i in W["edge_rows"]:
            continue
        if kind == "lit" or left_out(mnemonic, text):
            r["n"]["skipped"] += 1
            continue
        for _ in range(a.trials):
            if kind == "mem" and rm is not None and rm == rn:
                continue
            st = random_state(rng)
            place(rng, st, row)
            theirs = check.theirs(st, CODE + 4 * i, 1)
            if theirs is None:
                r["n"]["emulator_faults"] += 1
                r["faulted"][mnemonic] += 1
                continue
            ours = check.ours(st, CODE + 4 * i)
            tally(r, st, mnemonic, ours)
            fixed = signed_minmax(mnemonic, w, size or 0, st["x"], st["sp"], rn, st["page"])
            if fixed is not None:
                theirs["page"] = fixed
            r["n"]["compared"] += 1
            diffs = differences(st, ours, theirs, rn != 31, native_bits(text) if a.fp_native else None)
            if diffs:
                r["failures"][mnemonic].append("%08x %s (fpcr %#x): %s" % (w, text, st["fpcr"], "; ".join(diffs[:4])))
                break
    return r


def run_edges(rng, lo, hi):
    """The edges of edges[lo:hi], each from its fixed state"""
    a, r = W["a"], new_result()
    check, _ = checkers()
    for w, given in W["edges"][lo:hi]:
        text = W["texts"][w]
        mnemonic = text.split(" ")[0]
        st = random_state(rng)
        for n, value in given.get("x", {}).items():
            st["x"][n] = value
        for n, value in given.get("v", {}).items():
            st["v"][n] = value
        if "nzcv" in given:
            st["nzcv"] = given["nzcv"]
        at = CODE + 4 * W["edge_at"][w]
        theirs = check.theirs(st, at, 1)
        if theirs is None:
            r["failures"]["edge " + mnemonic].append("%08x %s: Unicorn faulted" % (w, text))
            continue
        ours = check.ours(st, at)
        tally(r, st, mnemonic, ours)
        r["n"]["edge_compared"] += 1
        diffs = differences(st, ours, theirs, False, native_bits(text) if a.fp_native else None)
        if diffs:
            r["failures"]["edge " + mnemonic].append("%08x %s from %s: %s" % (
                w, text, ", ".join("x%d %#x" % kv for kv in given.get("x", {}).items()) or "the state drawn",
                "; ".join(diffs[:4])))
    return r


def run_sequences(rng, lo, hi):
    """Sequences seqs[lo:hi]: each word's result the next one's input. FZ is left clear here, so that the one
    difference the check lets pass (min_normal_kept) cannot reach a register or a flag through a later word."""
    a, r = W["a"], new_result()
    _, check = checkers()
    for k in range(lo, hi):
        s = W["seqs"][k]
        start = SEQ_CODE + SEQ_STRIDE * k
        for _ in range(a.trials):
            st = random_state(rng, fz=False)
            for row in reversed(s):   # (the first word's base wins where two share a register)
                place(rng, st, row)
            theirs = check.theirs(st, start, len(s))
            if theirs is None:
                r["n"]["seq_outside"] += 1
                continue
            ours = check.ours(st, start)
            tally(r, st, "sequence", ours)
            r["n"]["seq_compared"] += 1
            diffs = differences(st, ours, theirs, all(x[3] != 31 for x in s if x[2] == "mem"))
            if diffs:
                r["failures"]["sequence"].append("%s: %s" % (" ; ".join("%08x %s" % (x[1], x[6]) for x in s),
                                                             "; ".join(diffs[:4])))
                break
    return r


def run_nan_cases(rng, lo, hi):
    """The fixed NaN cases cases[lo:hi], each under every FPCR of FZ and DN: without the middle path and with it, each
    against Unicorn and the two against each other state for state; the broken test's module must differ somewhere;
    and as a build lifts them (--fp-native)"""
    r = new_result()
    check, _ = checkers()
    uc, A = check.uc, check.A
    if "nan_checks" not in W:
        W["nan_checks"] = tuple(Checker(W[n], uc, A) for n in ("plain", "mid", "broken")) + (
            Checker(W["native_lib"], uc, A, True),)
    plain_check, mid_check, broken_check, native_check = W["nan_checks"]

    def same_state(x, y):
        return all(x[k] == y[k] for k in ("x", "sp", "nzcv", "v", "qc", "tpidr", "page"))
    word_bits = {w: bits for w, _, bits in NAN_WORDS}
    failures, n = r["failures"], r["n"]
    for w, text, case, given_v in W["cases"][lo:hi]:
        start = NAN_CODE + 4 * W["nan_words"].index(w)
        for fpcr in (0, FPCR_FZ, FPCR_DN, FPCR_FZ | FPCR_DN):
            st = random_state(rng)
            st["fpcr"] = fpcr
            for k, value in given_v.items():
                st["v"][k] = value
            what = "%08x %s, %s (fpcr %#x)" % (w, text, case, fpcr)
            theirs = check.theirs(st, start, 1)
            if theirs is None:
                failures["NaN case"].append("%s: Unicorn faulted" % what)
                continue
            off, on = plain_check.ours(st, start), mid_check.ours(st, start)
            n["nan_compared"] += 1
            for name, ours in (("plain", off), ("mid", on)):
                t = r["nan_paths"][name]
                t["runs"] += ours["runs"]
                t["slow"] += ours["slow"]
                t["mid"] += ours["mid"]
                diffs = differences(st, ours, theirs, False)
                if diffs:
                    failures["NaN case, " + ("with" if name == "mid" else "without") + " the middle path"].append(
                        "%s: %s" % (what, "; ".join(diffs[:4])))
            if not same_state(off, on):
                failures["NaN case, the middle path"].append("%s: not the state the lift without it leaves" % what)
            if not same_state(off, broken_check.ours(st, start)):
                n["broken_differ"] += 1
                n["broken_differ_fz_clear"] += not fpcr & FPCR_FZ
            # (as a build lifts it, under the MXCSR a game thread has with this FPCR: a NATIVE_FORMS word with no check
            # left and its NaN lanes free to hold the host's NaN, FMULX with its check and held to Unicorn's bits)
            nat = native_check.ours(st, start)
            native_form = text.split(" ")[0] in NATIVE_FORMS
            if native_form and nat["runs"]:
                failures["NaN case, --fp-native"].append("%s: %d fast paths counted: a check left" % (what, nat["runs"]))
            if not native_form and not nat["runs"]:
                failures["NaN case, --fp-native"].append("%s: no fast path counted: its check gone" % what)
            diffs = differences(st, nat, theirs, False, word_bits[w] if native_form else None)
            if diffs:
                failures["NaN case, --fp-native"].append("%s: %s" % (what, "; ".join(diffs[:4])))
            elif nat["v"] != theirs["v"]:
                n["native_nan_bits"] += 1
    return r


RUNS = {"words": run_words, "edges": run_edges, "sequences": run_sequences, "nan": run_nan_cases}


def run_batch(task):
    """One batch of runs in a worker: (kind, first, end, its random generator's seed)"""
    kind, lo, hi, seed = task
    return RUNS[kind](random.Random(seed), lo, hi)


def batches(seed, kind, count, size):
    """`count` items of `kind` in batches of about `size`, each with its own seed (the same batches and states for
    the same --seed, however many workers run them)"""
    return [(kind, lo, min(count, lo + size), "%d-%s-%d" % (seed, kind, lo)) for lo in range(0, count, size)]


def differences(st, ours, theirs, check_marks, nan_bits=None):
    """What differs between the two results, as text (empty: none); `check_marks`: also that every page the run
    changed is marked written; `nan_bits`: a NATIVE_FORMS word's lane size under --fp-native, whose NaN lanes may hold
    another NaN (nan_lanes_only)"""
    diffs = ["x%d %#x, Unicorn %#x" % (n, ours["x"][n], theirs["x"][n]) for n in range(31)
             if ours["x"][n] != theirs["x"][n]]
    if ours["sp"] != theirs["sp"]:
        diffs.append("sp %#x, Unicorn %#x" % (ours["sp"], theirs["sp"]))
    diffs += ["v%d %#034x, Unicorn %#034x" % (n, ours["v"][n], theirs["v"][n]) for n in range(32)
              if ours["v"][n] != theirs["v"][n]
              and not (st["fpcr"] & FPCR_FZ and min_normal_kept(ours["v"][n], theirs["v"][n]))
              and not (nan_bits and nan_lanes_only(ours["v"][n], theirs["v"][n], nan_bits, st["fpcr"] & FPCR_FZ))]
    if ours["qc"] != theirs["qc"]:
        diffs.append("FPSR.QC %d, Unicorn %d" % (ours["qc"] != 0, theirs["qc"] != 0))
    if ours["tpidr"] != theirs["tpidr"]:
        diffs.append("tpidr_el0 %#x, Unicorn %#x" % (ours["tpidr"], theirs["tpidr"]))
    if ours["nzcv"] != theirs["nzcv"]:
        diffs.append("nzcv %s, Unicorn %s" % (format(ours["nzcv"], "04b"), format(theirs["nzcv"], "04b")))
    if ours["page"] != theirs["page"]:
        at = next(k for k in range(PAGE_SIZE) if ours["page"][k] != theirs["page"][k])
        diffs.append("memory differs from %#x" % (PAGE + at))
    elif check_marks:
        # (a store marks the pages it writes, for the GPU: unless through SP, whose stack the GPU never reads)
        unmarked = sorted(changed_pages(st["page"], ours["page"]) - {k for k in range(DIRTY_PAGES) if ours["marked"][k]})
        if unmarked:
            diffs.append("page %#x written, not marked" % (PAGE + (unmarked[0] << 12)))
        elif any(ours["marked"]) and not ours["summary"]:
            diffs.append("pages marked, their group's summary byte not set (the host's walk would not read them)")
    return diffs


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--cargo", required=True)
    ap.add_argument("--cxx", required=True)
    ap.add_argument("--words", type=int, default=3000, help="random words per encoding group (3000)")
    ap.add_argument("--trials", type=int, default=3, help="random states per word (3)")
    ap.add_argument("--sequences", type=int, default=4000, help="random sequences of words (4000)")
    ap.add_argument("--seed", type=int, default=20261122)
    ap.add_argument("--fp-nan-mid", action="store_true",
                    help="lift with the float slow paths' middle path (as a build's hot units)")
    ap.add_argument("--hot-flags", action="store_true",
                    help="compile as the build compiles a hot unit (the hot split on), every cold region outlined")
    ap.add_argument("--hot-split", action="store_true",
                    help="with --hot-flags: lift as the build makes a hot unit (the hot split on) too")
    ap.add_argument("--march", default="", help="compile the lifted code for this CPU level (x86-64-v2, x86-64-v3)")
    ap.add_argument("--slim", default="", help="lift with these parts written smaller (marks,mark_calls,slow,sync)")
    ap.add_argument("--cache", default="", help="keep the compiled modules here (default: $LS_BUILD/lifter-semantics)")
    ap.add_argument("--fp-native", action="store_true",
                    help="lift as a build does (NATIVE_FORMS without their check), each run under a game thread's MXCSR")
    a = ap.parse_args(argv)
    if a.hot_split and not a.hot_flags:
        ap.error("--hot-split compares with --hot-flags at the same compile: give both")
    if "clang" not in os.path.basename(a.cxx):
        print("test_lifter_semantics: skipped, %s is no clang (the lifted code is LLVM IR)" % a.cxx)
        return 0

    phase("start")
    rng = random.Random(a.seed)
    where = a.cache or os.environ.get("LS_BUILD") or None
    if where:
        os.makedirs(where, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="longshot-lifter-sem-", dir=where)
    try:
        return check_all(a, rng, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def check_all(a, rng, tmp):
    import concurrent.futures
    import multiprocessing
    pool = concurrent.futures.ThreadPoolExecutor(jobs())
    edges = edge_cases(rng)
    edge_words = sorted({w for w, _ in edges})
    word_list = words(rng, a.words) + edge_words
    rows = lift_listing(a, tmp, pool, word_list)
    phase("lift listing")
    edge_at = {w: i for i, w, *_ in rows if i >= len(word_list) - len(edge_words)}
    not_lifted = [w for w in edge_words if w not in edge_at]
    if not_lifted:
        print("test_lifter_semantics: %d edge words do not lift: %s" % (
            len(not_lifted), " ".join("%08x" % w for w in not_lifted[:10])))
        return 1
    seqs = sequences(rng, [r for r in rows if r[0] < len(word_list) - len(edge_words)], a.sequences, a.fp_native)
    # (the fixed NaN cases (from NAN_CODE) in modules of their own: without the middle path, with it, with its wrong
    # test (the negative control), and as a build lifts them (--fp-native)); all five modules at once
    nan_words = [w for w, *_ in NAN_WORDS]
    specs = [(word_list, [[r[1] for r in s] for s in seqs],
              (["--fp-nan-mid"] if a.fp_nan_mid else []) + (["--fp-native"] if a.fp_native else []), "words", CODE),
             (nan_words, [], [], "nan-plain", NAN_CODE), (nan_words, [], ["--fp-nan-mid"], "nan-mid", NAN_CODE),
             (nan_words, [], ["--fp-nan-mid-broken"], "nan-broken", NAN_CODE),
             (nan_words, [], ["--fp-native"], "nan-native", NAN_CODE)]
    with concurrent.futures.ThreadPoolExecutor(len(specs)) as outer:
        built = list(outer.map(lambda s: build(a, tmp, pool, *s), specs))
    pool.shutdown()
    if cache_dir(a, tmp) != tmp:
        prune_cache(cache_dir(a, tmp))
    phase("lift and compile")
    (lib, given, native), (plain, _, _), (mid, mid_given, _), (broken, _, _), (native_lib, _, native_given) = built
    if a.fp_nan_mid and not given:
        print("test_lifter_semantics: --fp-nan-mid, and no fast path has a middle path")
        return 1
    if a.fp_native and not native:
        print("test_lifter_semantics: --fp-native, and no fast path was left without its check")
        return 1
    cases = nan_cases()
    if mid_given != len(nan_words):
        print("test_lifter_semantics: %s of the %d NaN case words have a middle path" % (mid_given, len(nan_words)))
        return 1
    native_words = sum(1 for _, text, _ in NAN_WORDS if text.split(" ")[0] in NATIVE_FORMS)
    if native_given != native_words:
        print("test_lifter_semantics: --fp-native left %s fast paths of the NaN cases without their check, not the %d "
              "of NATIVE_FORMS" % (native_given, native_words))
        return 1
    with open(os.path.join(tmp, "nan-mid.list.txt")) as f:
        nan_texts = {int(i): text for i, _, _, _, _, _, text in (line.rstrip("\n").split(" ", 6) for line in f)}
    for i, (w, want, _) in enumerate(NAN_WORDS):
        if not nan_texts.get(i, "").startswith(want):
            print("test_lifter_semantics: NaN case word %08x is %r, not %r" % (w, nan_texts.get(i), want))
            return 1
    if lib.map_window(ctypes.c_uint64(PAGE), ctypes.c_uint64(PAGE_SIZE)) != 0:
        print("test_lifter_semantics: could not map the window page at the host base")
        return 1
    code = bytearray(4 * (max(r[0] for r in rows) + 1))
    for i, w, *_ in rows:
        struct.pack_into("<I", code, 4 * i, w)
    W.update(a=a, lib=lib, plain=plain, mid=mid, broken=broken, native_lib=native_lib, rows=rows, seqs=seqs,
             edges=edges, edge_at=edge_at, edge_rows=set(edge_at.values()), texts={r[1]: r[6] for r in rows},
             cases=cases, nan_words=nan_words, code=bytes(code),
             seq_code=b"".join(b"".join(struct.pack("<I", r[1]) for r in s).ljust(SEQ_STRIDE, b"\0") for s in seqs))

    # The runs, in batches over worker processes (forked: each has the modules loaded and the window mapped, and its
    # own Unicorn): every word on its own from random states, the edges from their fixed states, the sequences, the
    # fixed NaN cases. Each batch draws its states from a generator of its own seed.
    tasks = (batches(a.seed, "nan", len(cases), 64) + batches(a.seed, "edges", len(edges), 512)
             + batches(a.seed, "sequences", len(seqs), 200) + batches(a.seed, "words", len(rows), 1000))
    res = new_result()
    workers = min(jobs(), len(tasks))
    if workers > 1:
        with multiprocessing.get_context("fork").Pool(workers) as procs:
            for r in procs.imap_unordered(run_batch, tasks):
                merge(res, r)
    else:
        for t in tasks:
            merge(res, run_batch(t))
    phase("runs (%d batches, %d workers)" % (len(tasks), workers))
    failures, n, paths = res["failures"], res["n"], res["paths"]
    print("test_lifter_semantics: %d runs compared over %d words, %d words left out, %d emulator faults" % (
        n["compared"], len(rows) - n["skipped"] - len(edge_at), n["skipped"], n["emulator_faults"]))
    print("test_lifter_semantics: %d fixed edge states compared over %d words" % (n["edge_compared"], len(edge_at)))
    t = res["nan_paths"]["mid"]
    if not (t["runs"] > t["slow"] and t["mid"] and t["slow"] > t["mid"]):
        failures["NaN case, the middle path"].append(
            "%d fast paths, %d slow, %d of them the middle path: the fast path, the middle path and the helper must "
            "all run" % (t["runs"], t["slow"], t["mid"]))
    if res["nan_paths"]["plain"]["mid"]:
        failures["NaN case, without the middle path"].append("%d middle paths ran" % res["nan_paths"]["plain"]["mid"])
    if not n["broken_differ"] or n["broken_differ_fz_clear"]:
        failures["the broken middle path"].append(
            "%d runs differ, %d of them with FZ clear: it must differ, and only under FZ" % (
                n["broken_differ"], n["broken_differ_fz_clear"]))
    print("test_lifter_semantics: %d runs of %d fixed NaN cases compared; with the middle path their fast paths ran %d "
          "times, %d slow, %d of them the middle path; its broken test differed in %d runs" % (
              n["nan_compared"], len(cases), t["runs"], t["slow"], t["mid"], n["broken_differ"]))
    print("test_lifter_semantics: as a build lifts them (--fp-native), %d of those runs hold another NaN than Unicorn's, "
          "and no other difference" % n["native_nan_bits"])
    print("test_lifter_semantics: %d runs of %d sequences compared (%d left the page or faulted in Unicorn)" % (
        n["seq_compared"], len(seqs), n["seq_outside"]))
    faulted, by_mnemonic, seq_compared = res["faulted"], res["by_mnemonic"], n["seq_compared"]
    if faulted:
        print("test_lifter_semantics: Unicorn faulted on %s" % ", ".join("%s %d" % kv for kv in faulted.most_common(12)))
    for fz in (False, True):
        t = paths[fz]
        print("test_lifter_semantics: FZ %s: %d float fast paths ran, %d took the slow path (%.1f%%), %d of them the "
              "middle path" % ("set" if fz else "clear", t["runs"], t["slow"], 100.0 * t["slow"] / max(1, t["runs"]),
                               t["mid"]))
    one_path = sorted(m for m, t in by_mnemonic.items() if t["runs"] and t["slow"] in (0, t["runs"]))
    print("test_lifter_semantics: %d mnemonics ran fast paths, %d of them only one of the two%s" % (
        sum(1 for t in by_mnemonic.values() if t["runs"]), len(one_path),
        (": " + ", ".join(one_path[:20])) if one_path else ""))
    if failures:
        total = sum(len(v) for v in failures.values())
        print("test_lifter_semantics: %d words differ from Unicorn, by mnemonic:" % total)
        for m, cases in sorted(failures.items(), key=lambda kv: -len(kv[1])):
            print("  %s: %d" % (m, len(cases)))
            for c in cases[:3]:
                print("    " + c)
        return 1
    if seqs and seq_compared < a.trials * len(seqs) // 2:
        print("test_lifter_semantics: only %d of %d sequence runs stayed in the page: too few compared" % (
            seq_compared, a.trials * len(seqs)))
        return 1
    for fz in (False, True):
        t = paths[fz]
        if t["slow"] == 0 or t["slow"] == t["runs"]:
            print("test_lifter_semantics: with FZ %s, %d of %d fast paths took the slow path: both must run" % (
                "set" if fz else "clear", t["slow"], t["runs"]))
            return 1
        if a.fp_nan_mid and not (t["mid"] and t["slow"] > t["mid"]):
            print("test_lifter_semantics: with FZ %s, %d of %d slow paths took the middle path: it and the helper must "
                  "both run" % ("set" if fz else "clear", t["mid"], t["slow"]))
            return 1
    print("test_lifter_semantics: ok")
    return 0


class LifterSemantics(unittest.TestCase):
    def test_words_and_sequences_match_unicorn(self):
        if sys.platform == "win32":
            self.skipTest("maps a page at a fixed host address (POSIX mmap): checked on Linux")
        cxx = os.environ.get("CXX", "")
        cxx = cxx if "clang" in os.path.basename(cxx) else shutil.which("clang++")
        cargo = shutil.which("cargo")
        self.assertTrue(cxx and cargo, "needs clang++ and cargo on PATH")
        try:
            import unicorn  # noqa: F401
        except ImportError:
            self.fail("needs the unicorn Python module (pip install unicorn)")
        self.assertEqual(main(["--cargo", cargo, "--cxx", cxx]), 0)
        # (and the smaller code, LONGSHOT_SLIM: fewer states, the same words; a process of its own, as each maps the window)
        self.assertEqual(subprocess.run([sys.executable, "-I", os.path.abspath(__file__), "--cargo", cargo, "--cxx", cxx,
                                         "--trials", "1", "--slim", "marks,slow,sync"]).returncode, 0)


if __name__ == "__main__":
    sys.exit(main())
