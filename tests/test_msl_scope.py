"""The control flow nesting of SPIRV-Cross's Metal source bounded on MoltenVK (Shader::Profile::bound_scope_nesting,
gpu/vk/eden/shader_recompiler/backend/spirv/msl_scope.h; reports/2026-11-14-compile-gaps.md), without game files or a GPU.

Metal's compiler refuses more than 256 braces open at once (clang's -fbracket-depth; the function's own brace is the first), and
SPIRV-Cross (MoltenVK's translator) prints each selection, switch and loop construct as a scope of its own, 4 spaces deeper: a
function whose constructs nest 256 deep has its 257th brace at column 1025 of its line, as a Mac start's compute programs did
(`program_source:2591:1025`). The test writes modules in the back end's shapes (an If's OpSelectionMerge and OpBranchConditional
to its body and merge, a Loop's OpLoopMerge with the condition in its continue block, a Break's conditional branch to the loop's
merge with no merge of its own, an OpReturn deep inside, nested switches, phis at every merge and a value made in a header read
after its merge), runs tests/msl_scope_ir.cpp's bound on each, validates every module (spirv-val), runs each before and after on
the CPU (tests/spirv_run.h) for 64 lanes, each going a different number of levels deep, and compares the words with the
program's own, computed here. The nesting is measured here on the model msl_scope.cpp states (a block's levels: the headers that
structurally dominate it whose merge does not, a selection 1, a switch 2, a loop 2), computed independently: deeper than
MSL_SCOPE_LEVELS before, within it after, and a module that needs no bound comes back byte for byte. With --spirv-cross, MoltenVK's
translator's own Metal source is measured too: the braces open at once, more than 256 before (the 257th at column 1025) and at most
MSL_SCOPE_LEVELS + 3 after.

    python -I -B tests/test_msl_scope.py --headers <SPIRV-Headers/include> --spirv-val spirv-val [--spirv-as spirv-as]
        [--cxx clang++] [--arch x86_64] [--tree <checkout>] [--spirv-cross spirv-cross] [--keep <folder>] [--probe <folder>]

--probe writes the modules, their expected words and scope-probe.json for the GPU probe packet.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}"]
# (spirv-val and spirv-as: SPIRV-Tools comes with the Linux runner's packages, not on Windows)
RUN_ALL_SKIP = {"windows": "needs spirv-val and spirv-as: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]
LANES = 64
MASK = 0xFFFFFFFF


def levels_bound(tree):
    """MSL_SCOPE_LEVELS, from the tree's msl_scope.h"""
    text = (tree / 'gpu/vk/eden/shader_recompiler/backend/spirv/msl_scope.h').read_text(encoding='utf-8')
    return int(re.search(r'MSL_SCOPE_LEVELS\s*=\s*(\d+)', text).group(1))


# ---- the programs: SPIR-V assembly and the same program here ----

class Break(Exception):
    def __init__(self, value):
        self.value = value


class Continue(Exception):
    def __init__(self, value):
        self.value = value


class Return(Exception):
    def __init__(self, value):
        self.value = value


class Program:
    """Levels from the outermost, each 'if' (its body holds the deeper levels), 'loop', 'switch' (case 1 holds them) or 'ret' (an
    early return, then the deeper levels after its merge); breaks and continues: the 'if' levels that leave the loop around them.
    A lane goes deeper while the level's number is below its limit, (lane * 5) % (levels + 1)"""

    def __init__(self, name, kinds, breaks=(), continues=(), trips=None):
        self.name, self.kinds = name, kinds
        self.breaks, self.continues = set(breaks), set(continues)
        self.trips = trips or {}
        self.lines, self.blocks, self.constants, self.counter = [], [], set(), 0

    # (assembly)
    def fresh(self, stem):
        self.counter += 1
        return '%%%s%d' % (stem, self.counter)

    def k(self, value):
        value &= MASK
        self.constants.add(value)
        return '%%k%d' % value

    def block(self, label):
        self.blocks.append([label + ' = OpLabel'])
        return len(self.blocks) - 1

    def put(self, b, line):
        self.blocks[b].append(line)

    def level(self, i, x, cur, loops):
        """Level i from the open block cur, x its value: (the result, the open block it ends in)"""
        n = len(self.kinds)
        if i == n:
            t, y = self.fresh('t'), self.fresh('y')
            self.put(cur, '%s = OpIMul %%uint %s %s' % (t, x, self.k(3)))
            self.put(cur, '%s = OpIAdd %%uint %s %s' % (y, t, self.k(7)))
            return y, cur
        kind = self.kinds[i]
        c = self.fresh('c')
        self.put(cur, '%s = OpULessThan %%bool %s %%lim' % (c, self.k(i)))
        if kind == 'if':
            key, body, merge = self.fresh('key'), self.fresh('B'), self.fresh('M')
            self.put(cur, '%s = OpBitwiseXor %%uint %s %s' % (key, x, self.k(i)))
            self.put(cur, 'OpSelectionMerge %s None' % merge)
            self.put(cur, 'OpBranchConditional %s %s %s' % (c, body, merge))
            b = self.block(body)
            t, x1 = self.fresh('t'), self.fresh('x')
            self.put(b, '%s = OpIMul %%uint %s %s' % (t, x, self.k(3)))
            self.put(b, '%s = OpIAdd %%uint %s %s' % (x1, t, self.k(i + 1)))
            for wanted, kind_name, mark in ((i in self.breaks, 'break', 0x5A), (i in self.continues, 'continue', 0xA5)):
                if not wanted:
                    continue
                low, hit, rest = self.fresh('low'), self.fresh('hit'), self.fresh('R')
                self.put(b, '%s = OpBitwiseAnd %%uint %s %s' % (low, x1, self.k(0xFF)))
                self.put(b, '%s = OpIEqual %%bool %s %s' % (hit, low, self.k(mark)))
                loop = loops[-1]
                target = loop['merge'] if kind_name == 'break' else loop['continue']
                loop['break_in' if kind_name == 'break' else 'continue_in'].append((x1, self.label(b)))
                self.put(b, 'OpBranchConditional %s %s %s' % (hit, target, rest))
                b = self.block(rest)
                body = rest
            r, open_ = self.level(i + 1, x1, b, loops)
            self.put(open_, 'OpBranch %s' % merge)
            m = self.block(merge)
            p, z = self.fresh('p'), self.fresh('z')
            self.put(m, '%s = OpPhi %%uint %s %s %s %s' % (p, r, self.label(open_), x, self.label(cur)))
            self.put(m, '%s = OpIAdd %%uint %s %s' % (z, p, key))
            return z, m
        if kind == 'switch':
            low, one, sel, merge, b1, b2 = (self.fresh('low'), self.fresh('one'), self.fresh('sel'), self.fresh('M'),
                                            self.fresh('S'), self.fresh('S'))
            self.put(cur, '%s = OpBitwiseAnd %%uint %s %s' % (low, x, self.k(1)))
            self.put(cur, '%s = OpIAdd %%uint %s %s' % (one, low, self.k(1)))
            self.put(cur, '%s = OpSelect %%uint %s %s %s' % (sel, c, one, self.k(0)))
            self.put(cur, 'OpSelectionMerge %s None' % merge)
            self.put(cur, 'OpSwitch %s %s 1 %s 2 %s' % (sel, merge, b1, b2))
            s1 = self.block(b1)
            x1 = self.fresh('x')
            self.put(s1, '%s = OpIAdd %%uint %s %s' % (x1, x, self.k(i)))
            r, open_ = self.level(i + 1, x1, s1, loops)
            self.put(open_, 'OpBranch %s' % merge)
            s2 = self.block(b2)
            x2 = self.fresh('x')
            self.put(s2, '%s = OpBitwiseXor %%uint %s %s' % (x2, x, self.k(0x55)))
            self.put(s2, 'OpBranch %s' % merge)
            m = self.block(merge)
            p = self.fresh('p')
            self.put(m, '%s = OpPhi %%uint %s %s %s %s %s %s' % (p, r, self.label(open_), x2, b2, x, self.label(cur)))
            return p, m
        if kind == 'ret':
            low, same, hit, back, merge = (self.fresh('low'), self.fresh('same'), self.fresh('hit'), self.fresh('E'),
                                           self.fresh('M'))
            self.put(cur, '%s = OpBitwiseAnd %%uint %s %s' % (low, x, self.k(0x1F)))
            self.put(cur, '%s = OpIEqual %%bool %s %s' % (same, low, self.k(i & 0x1F)))
            self.put(cur, '%s = OpLogicalAnd %%bool %s %s' % (hit, c, same))
            self.put(cur, 'OpSelectionMerge %s None' % merge)
            self.put(cur, 'OpBranchConditional %s %s %s' % (hit, back, merge))
            e = self.block(back)
            v = self.fresh('v')
            self.put(e, '%s = OpIAdd %%uint %s %s' % (v, x, self.k(0x1000)))
            self.put(e, 'OpStore %outp ' + v)
            self.put(e, 'OpReturn')
            m = self.block(merge)
            return self.level(i + 1, x, m, loops)
        # (a loop: the header's phis, a break where the lane goes no deeper, the deeper levels, the continue block's condition)
        header, body, deeper, cont, merge = (self.fresh('L'), self.fresh('B'), self.fresh('N'), self.fresh('C'), self.fresh('M'))
        xh, cnt, stop, x1 = self.fresh('xh'), self.fresh('cnt'), self.fresh('stop'), self.fresh('x')
        self.put(cur, 'OpBranch %s' % header)
        loop = {'merge': merge, 'continue': cont, 'break_in': [], 'continue_in': []}
        h = self.block(header)
        xc, cn = self.fresh('xc'), self.fresh('cn')
        self.put(h, '%s = OpPhi %%uint %s %s %s %s' % (xh, x, self.label(cur), xc, cont))
        self.put(h, '%s = OpPhi %%uint %s %s %s %s' % (cnt, self.k(0), self.label(cur), cn, cont))
        self.put(h, 'OpLoopMerge %s %s None' % (merge, cont))
        self.put(h, 'OpBranch %s' % body)
        b = self.block(body)
        self.put(b, '%s = OpLogicalNot %%bool %s' % (stop, c))
        self.put(b, 'OpBranchConditional %s %s %s' % (stop, merge, deeper))
        d = self.block(deeper)
        t = self.fresh('t')
        self.put(d, '%s = OpIMul %%uint %s %s' % (t, xh, self.k(5)))
        self.put(d, '%s = OpIAdd %%uint %s %s' % (x1, t, self.k(i)))
        r, open_ = self.level(i + 1, x1, d, loops + [loop])
        self.put(open_, 'OpBranch %s' % cont)
        cb = self.block(cont)
        rr, again = self.fresh('rr'), self.fresh('again')
        pairs = ' '.join('%s %s' % pair for pair in [(r, self.label(open_))] + loop['continue_in'])
        self.put(cb, '%s = OpPhi %%uint %s' % (rr, pairs))
        self.put(cb, '%s = OpIAdd %%uint %s %s' % (cn, cnt, self.k(1)))
        self.put(cb, '%s = OpBitwiseXor %%uint %s %s' % (xc, rr, cn))
        self.put(cb, '%s = OpULessThan %%bool %s %s' % (again, cn, self.k(self.trips.get(i, 1))))
        self.put(cb, 'OpBranchConditional %s %s %s' % (again, header, merge))
        m = self.block(merge)
        xm = self.fresh('xm')
        pairs = ' '.join('%s %s' % pair for pair in [(xh, body), (xc, cont)] + loop['break_in'])
        self.put(m, '%s = OpPhi %%uint %s' % (xm, pairs))
        return xm, m

    def label(self, b):
        return self.blocks[b][0].split(' ')[0]

    def assembly(self):
        n = len(self.kinds)
        entry = self.block('%entry')
        self.put(entry, '%lidv = OpLoad %v3 %lid')
        self.put(entry, '%lane = OpCompositeExtract %uint %lidv 0')
        self.put(entry, '%%x0 = OpIMul %%uint %%lane %s' % self.k(0x9E3779B9))
        self.put(entry, '%%l5 = OpIMul %%uint %%lane %s' % self.k(5))
        self.put(entry, '%%lim = OpUMod %%uint %%l5 %s' % self.k(n + 1))
        self.put(entry, '%%outp = OpAccessChain %%pu %%buf %s %%lane' % self.k(0))
        z, open_ = self.level(0, '%x0', entry, [])
        self.put(open_, 'OpStore %outp ' + z)
        self.put(open_, 'OpReturn')
        head = ['OpCapability Shader', 'OpMemoryModel Logical GLSL450', 'OpEntryPoint GLCompute %main "main" %lid',
                'OpExecutionMode %main LocalSize 64 1 1', 'OpDecorate %lid BuiltIn LocalInvocationId',
                'OpDecorate %rt ArrayStride 4', 'OpMemberDecorate %blk 0 Offset 0', 'OpDecorate %blk Block',
                'OpDecorate %buf DescriptorSet 0', 'OpDecorate %buf Binding 0', '%void = OpTypeVoid',
                '%fnv = OpTypeFunction %void', '%uint = OpTypeInt 32 0', '%bool = OpTypeBool', '%v3 = OpTypeVector %uint 3',
                '%pin = OpTypePointer Input %v3', '%lid = OpVariable %pin Input', '%rt = OpTypeRuntimeArray %uint',
                '%blk = OpTypeStruct %rt', '%pbuf = OpTypePointer StorageBuffer %blk', '%buf = OpVariable %pbuf StorageBuffer',
                '%pu = OpTypePointer StorageBuffer %uint']
        head += ['%%k%d = OpConstant %%uint %d' % (v, v) for v in sorted(self.constants)]
        body = ['%main = OpFunction %void None %fnv'] + [line for b in self.blocks for line in b] + ['OpFunctionEnd']
        return '\n'.join(head + body) + '\n'

    # (the same program here)
    def run(self, i, x, lim):
        n = len(self.kinds)
        if i == n:
            return (x * 3 + 7) & MASK
        kind, c = self.kinds[i], i < lim
        if kind == 'if':
            key = x ^ i
            if not c:
                return (x + key) & MASK
            x1 = (x * 3 + i + 1) & MASK
            if i in self.breaks and (x1 & 0xFF) == 0x5A:
                raise Break(x1)
            if i in self.continues and (x1 & 0xFF) == 0xA5:
                raise Continue(x1)
            return (self.run(i + 1, x1, lim) + key) & MASK
        if kind == 'switch':
            sel = 1 + (x & 1) if c else 0
            if sel == 1:
                return self.run(i + 1, (x + i) & MASK, lim)
            return x ^ 0x55 if sel == 2 else x
        if kind == 'ret':
            if c and (x & 0x1F) == (i & 0x1F):
                raise Return((x + 0x1000) & MASK)
            return self.run(i + 1, x, lim)
        xh, cnt = x, 0
        while True:
            if not c:
                return xh
            x1 = (xh * 5 + i) & MASK
            try:
                r = self.run(i + 1, x1, lim)
            except Continue as e:
                r = e.value
            except Break as e:
                return e.value
            cn = cnt + 1
            xc = r ^ cn
            if cn < self.trips.get(i, 1):
                xh, cnt = xc, cn
                continue
            return xc

    def expected(self):
        words = []
        for lane in range(LANES):
            lim = (lane * 5) % (len(self.kinds) + 1)
            try:
                words.append(self.run(0, (lane * 0x9E3779B9) & MASK, lim))
            except Return as e:
                words.append(e.value)
        return words


def programs():
    mixed = ['if', 'if', 'loop', 'if', 'ret', 'if', 'switch', 'if'] * 30
    loops = [i for i, kind in enumerate(mixed) if kind == 'loop']
    inside = [i for i, kind in enumerate(mixed) if kind == 'if' and i > loops[0]]
    return [
        # (the game's shape: Ifs, each holding the rest, a phi at every merge and the header's value read after it)
        Program('scope-if', ['if'] * 300),
        # (loops with breaks where a lane goes no deeper, breaks and continues from Ifs inside them, early returns, switches;
        # the innermost loops run twice)
        Program('scope-mixed', mixed, breaks=inside[::5], continues=inside[2::7], trips={i: 2 for i in loops[-2:]}),
        Program('scope-switch', ['switch'] * 150),
        Program('scope-ret', ['if', 'ret'] * 140),
        # (within the bound: left as it is)
        Program('scope-shallow', ['if'] * 100),
    ]


# ---- SPIR-V read here: the model ----

def instructions(code):
    at = 5
    while at < len(code):
        count, op = code[at] >> 16, code[at] & 0xFFFF
        if count == 0:
            raise ValueError('a zero word count')
        yield op, code[at + 1:at + count]
        at += count


OP_TYPE_INT, OP_CONSTANT, OP_FUNCTION, OP_FUNCTION_END, OP_LABEL, OP_BRANCH, OP_BRANCH_COND, OP_SWITCH = 21, 43, 54, 56, 248, 249, 250, 251
OP_SELECTION_MERGE, OP_LOOP_MERGE = 247, 246


def functions(code):
    """Each function's blocks: label, successors, merge, continue target, kind ('selection', 'switch', 'loop' or None)"""
    out, blocks, current = [], None, None
    for op, w in instructions(code):
        if op == OP_FUNCTION:
            blocks = []
        elif op == OP_FUNCTION_END:
            out.append(blocks)
            blocks = None
        elif blocks is None:
            continue
        elif op == OP_LABEL:
            current = {'label': w[0], 'succ': [], 'merge': None, 'cont': None, 'kind': None}
            blocks.append(current)
        elif op == OP_SELECTION_MERGE:
            current['merge'], current['kind'] = w[0], 'selection'
        elif op == OP_LOOP_MERGE:
            current['merge'], current['cont'], current['kind'] = w[0], w[1], 'loop'
        elif op == OP_BRANCH:
            current['succ'] = [w[0]]
        elif op == OP_BRANCH_COND:
            current['succ'] = [w[1], w[2]]
            if current['kind'] is None:   # (a conditional break or continue: SPIRV-Cross prints the rest in an `else`)
                current['kind'] = 'branch'
        elif op == OP_SWITCH:
            current['succ'] = [w[1]] + list(w[3::2])
            if current['kind'] == 'selection':
                current['kind'] = 'switch'
    return out


def nesting(code):
    """The model's deepest function, in levels: per block, the weights of the headers that structurally dominate it (the graph
    with each header's merge and continue target as successors) whose merge does not dominate it, and of the conditional breaks
    and continues above it (SPIRV-Cross prints `if (c) { break; } else { ... }`, the rest of the chain in the `else`)"""
    weight = {'selection': 1, 'switch': 2, 'loop': 2, 'branch': 1, None: 0}
    deepest = 0
    for blocks in functions(code):
        index = {b['label']: i for i, b in enumerate(blocks)}
        succ = [[index[t] for t in b['succ'] + [b['merge'], b['cont']] if t is not None] for b in blocks]
        order, seen, stack = [], {0}, [(0, iter(succ[0]))]
        while stack:
            v, it = stack[-1]
            t = next(it, None)
            if t is None:
                order.append(v)
                stack.pop()
            elif t not in seen:
                seen.add(t)
                stack.append((t, iter(succ[t])))
        order.reverse()
        rank = {v: i for i, v in enumerate(order)}
        preds = {v: [] for v in order}
        for v in order:
            for t in succ[v]:
                preds[t].append(v)
        idom = {0: 0}
        changed = True
        while changed:
            changed = False
            for v in order[1:]:
                new = None
                for p in preds[v]:
                    if p not in idom:
                        continue
                    if new is None:
                        new = p
                        continue
                    a, b = p, new
                    while a != b:
                        while rank[a] > rank[b]:
                            a = idom[a]
                        while rank[b] > rank[a]:
                            b = idom[b]
                    new = a
                if idom.get(v) != new:
                    idom[v], changed = new, True

        def dominators(v):
            chain = [v]
            while v != 0:
                v = idom[v]
                chain.append(v)
            return chain

        for v in order:
            above = dominators(v)
            levels = 0
            for h in above[1:]:
                b = blocks[h]
                if b['kind'] and (b['merge'] is None or index[b['merge']] not in above):
                    levels += weight[b['kind']]
            deepest = max(deepest, levels)
    return deepest


def brace_nesting(text):
    """The most braces open at once in Metal source, and the line:column of the 257th"""
    depth, most, at = 0, 0, None
    for number, line in enumerate(text.split('\n'), 1):
        for column, ch in enumerate(line, 1):
            if ch == '{':
                depth += 1
                most = max(most, depth)
                if depth == 257 and at is None:
                    at = '%d:%d' % (number, column)
            elif ch == '}':
                depth -= 1
    return most, at


# ---- the build ----

def build(args, tree, folder):
    vk = tree / 'gpu/vk'
    flags = ['-std=c++20', '-O1', '-w', '-I' + str(vk / 'compat'), '-I' + str(vk / 'eden'), '-I' + str(ROOT / 'tests'),
             '-I' + str(args.headers)]
    if args.arch:
        flags += ['-arch', args.arch]
    exe = folder / 'msl_scope_ir.exe'
    subprocess.run([args.cxx, *flags, str(ROOT / 'tests/msl_scope_ir.cpp'),
                    str(vk / 'eden/shader_recompiler/backend/spirv/msl_scope.cpp'), '-o', str(exe)], check=True)
    return exe


def run(args, exe, *argv):
    command = [str(exe), *map(str, argv)]
    if args.arch and sys.platform == 'darwin':
        command = ['arch', '-' + args.arch, *command]
    done = subprocess.run(command, capture_output=True, text=True)
    print(done.stdout, end='', flush=True)
    print(done.stderr, end='', flush=True)
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='clang++')
    parser.add_argument('--headers', type=Path, required=True)
    parser.add_argument('--spirv-val', default='spirv-val')
    parser.add_argument('--spirv-as', default=None)
    parser.add_argument('--spirv-cross', default=None)
    parser.add_argument('--arch', default=None)
    parser.add_argument('--tree', type=Path, default=ROOT)
    parser.add_argument('--keep', type=Path, default=None)
    parser.add_argument('--probe', type=Path, default=None)
    args = parser.parse_args()
    if args.spirv_as is None:
        sibling = Path(args.spirv_val).with_name('spirv-as')
        args.spirv_as = str(sibling) if sibling.parent != Path('.') and sibling.exists() else 'spirv-as'
    tree = args.tree.resolve()
    levels = levels_bound(tree)
    failures, entries = [], []
    with tempfile.TemporaryDirectory(prefix='msl-scope-') as temp:
        folder = Path(temp).resolve()
        exe = build(args, tree, folder)
        for program in programs():
            name = program.name
            source = folder / (name + '.spvasm')
            source.write_text(program.assembly(), encoding='utf-8')
            off, on = folder / (name + '-off.spv'), folder / (name + '-on.spv')
            subprocess.run([args.spirv_as, '--target-env', 'spv1.3', str(source), '-o', str(off)], check=True)
            done = run(args, exe, 'bound', off, on)
            if done.returncode or not done.stdout.startswith('BOUND'):
                failures.append(name + ': the bound failed')
                continue
            moved = int(re.search(r'moved=(\d+)', done.stdout).group(1))
            for spv in (off, on):
                result = subprocess.run([args.spirv_val, '--target-env', 'vulkan1.3', str(spv)], capture_output=True, text=True)
                if result.returncode:
                    print(result.stdout, result.stderr, flush=True)
                    failures.append(spv.name + ': spirv-val')
            code_off = list(memoryview(off.read_bytes()).cast('I'))
            code_on = list(memoryview(on.read_bytes()).cast('I'))
            depth_off, depth_on = nesting(code_off), nesting(code_on)
            expected = program.expected()
            words = {}
            for tag, spv in (('off', off), ('on', on)):
                out = folder / ('%s-%s.out' % (name, tag))
                if run(args, exe, 'run', spv, out, LANES).returncode:
                    failures.append('%s-%s: the CPU run failed' % (name, tag))
                    continue
                words[tag] = list(memoryview(out.read_bytes()).cast('I'))
                if words[tag] != expected:
                    bad = [lane for lane in range(LANES) if words[tag][lane] != expected[lane]]
                    failures.append('%s-%s: %d of %d lanes differ from the program (first lane %d)' % (name, tag, len(bad), LANES, bad[0]))
            reached = sorted({(lane * 5) % (len(program.kinds) + 1) for lane in range(LANES)})
            line = ('SCOPE %s levels_off=%d levels_on=%d bound=%d moved=%d words_off=%d words_on=%d lanes_equal=%s deepest_lane=%d'
                    % (name, depth_off, depth_on, levels, moved, len(code_off), len(code_on),
                       'yes' if words.get('off') == expected and words.get('on') == expected else 'no', reached[-1]))
            if args.spirv_cross:
                for tag, spv in (('off', off), ('on', on)):
                    metal = folder / ('%s-%s.metal' % (name, tag))
                    result = subprocess.run([args.spirv_cross, '--msl', '--msl-version', '30000', str(spv), '--output', str(metal)],
                                            capture_output=True, text=True)
                    if result.returncode:
                        print(result.stdout, result.stderr, flush=True)
                        failures.append('%s-%s: spirv-cross failed' % (name, tag))
                        continue
                    most, at = brace_nesting(metal.read_text(encoding='utf-8'))
                    line += ' braces_%s=%d%s' % (tag, most, ' (257th at %s)' % at if at else '')
                    model = depth_off if tag == 'off' else depth_on
                    if most > model + 2:   # (the function's brace, and a break's own `if`, which nests nothing)
                        failures.append('%s-%s: %d braces open, more than the model\'s %d levels allow' % (name, tag, most, model))
                    if tag == 'on' and most > levels + 3:
                        failures.append('%s: %d braces open in the Metal source with the bound' % (name, most))
                    if tag == 'off' and depth_off >= 256 and (most <= 256 or not at.endswith(':1025')):
                        failures.append('%s: %d braces open without the bound, the 257th at %s' % (name, most, at))
            print(line, flush=True)
            if depth_off > levels:
                if depth_on > levels:
                    failures.append('%s: %d levels with the bound, over %d' % (name, depth_on, levels))
                if not moved:
                    failures.append(name + ': nothing moved')
            elif off.read_bytes() != on.read_bytes():
                failures.append(name + ': changed though it needed no bound')
            entries.append({'program': name, 'off': off.name, 'on': on.name, 'levels_off': depth_off, 'levels_on': depth_on,
                            'moved': moved, 'sha256_off': hashlib.sha256(off.read_bytes()).hexdigest(),
                            'sha256_on': hashlib.sha256(on.read_bytes()).hexdigest(), 'expected': name + '-expected.bin'})
            (folder / (name + '-expected.bin')).write_bytes(b''.join(w.to_bytes(4, 'little') for w in expected))
        if args.keep:
            shutil.copytree(folder, args.keep, dirs_exist_ok=True, ignore=shutil.ignore_patterns('*.exe'))
        if args.probe:
            args.probe.mkdir(parents=True, exist_ok=True)
            for entry in entries:
                for key in ('off', 'on', 'expected'):
                    shutil.copyfile(folder / entry[key], args.probe / entry[key])
                entry['sha256_expected'] = hashlib.sha256((folder / entry['expected']).read_bytes()).hexdigest()
            probe = {'entry_point': 'main', 'local_size_x': LANES, 'workgroups': 1, 'descriptor_set': 0,
                     'out': 'binding 0: a storage buffer of 64 uint words, out[lane]', 'levels': levels, 'modules': entries}
            (args.probe / 'scope-probe.json').write_text(json.dumps(probe, indent=2, sort_keys=True) + '\n', encoding='utf-8')
            print('probe modules, expected words and scope-probe.json in', args.probe, flush=True)
    if failures:
        raise SystemExit('FAIL: ' + '; '.join(failures))
    print('PASS: every module deeper than %d levels is within them with the bound, the others are left as they are; every '
          'module validates and runs on the CPU to the program\'s words' % levels)


if __name__ == '__main__':
    main()
