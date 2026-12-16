"""The nesting of SPIRV-Cross's Metal source bounded on MoltenVK (Shader::Profile::bound_forwarded_depth,
gpu/vk/eden/shader_recompiler/backend/spirv/msl_depth.h; reports/2026-11-14-msl-depth.md), without game files or a GPU.

Metal's compiler refuses source nesting more than 256 brackets, and SPIRV-Cross (MoltenVK's translator) prints a value used once
inside its user's expression. The test builds two fixtures against a tree's back end: tests/msl_depth_ir.cpp emits six deep
single-use chains (texel fetches bound whole and as pieces, integer arithmetic, calls of a pure function, and calls returning a
uvec2 whose two scalar extracts SPIRV-Cross reads once: rebuilt by one OpCompositeConstruct, or one never used) with the flag off
and on and runs both on the CPU (tests/spirv_run.h) against the chain's reference; tests/seg_shader_ir.cpp emits its fixture modules
plain and again with the flag (--msl-depth), running its own CPU checks on them. Every module goes through spirv-val. Then each
module's worst-case forwarded depth is computed here, from SPIR-V's grammar (spirv.core.grammar.json, its operands and instruction
classes), on the model msl_depth.cpp states: a value's depth is 0 where SPIRV-Cross prints it by name (a temporary: certainly read
twice, by two instructions in reached blocks that take its text as they are emitted, a vector's scalar extracts counted both as the
places that print them and as reads, the fewer taken; a phi, parameter or variable), else 1 + its operands' deepest (an
assignment's operands at its own level). Every module made with the flag must be at most MSL_NESTING_LEVELS deep; the deep chains
without it must be deeper, and a fixture module may change only if it needed the bound. Against a tree without the bound or with
the first model (--tree, e.g. a7711f3c or 0155d2f2) the deep chains' "on" modules the bound misses are the plain ones, and the
test fails.

    python -I -B tests/test_msl_depth.py --headers <SPIRV-Headers/include> --spirv-val spirv-val [--cxx clang++] [--jobs N]
        [--arch x86_64] [--tree <checkout>] [--keep <folder>] [--probe <folder>]

--probe writes the deep chains' modules, the texel table and the expected words with depth-probe.json (bindings, hashes, the
model's depths and an estimate of SPIRV-Cross's bracket nesting for each) for the GPU probe packet.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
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
# (spirv-val: SPIRV-Tools comes with the Linux runner's packages, not on Windows)
RUN_ALL_SKIP = {"windows": "needs spirv-val: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]
DEEP = ('depth-plain', 'depth-seg', 'depth-arith', 'depth-call', 'depth-combine', 'depth-dead')


def levels_bound():
    """MSL_NESTING_LEVELS, from this tree's msl_depth.h"""
    text = (ROOT / 'gpu/vk/eden/shader_recompiler/backend/spirv/msl_depth.h').read_text(encoding='utf-8')
    return int(re.search(r'MSL_NESTING_LEVELS\s*=\s*(\d+)', text).group(1))


# ---- SPIR-V by its grammar ----

class Grammar:
    def __init__(self, headers):
        data = json.loads((Path(headers) / 'spirv/unified1/spirv.core.grammar.json').read_text(encoding='utf-8'))
        self.ops = {i['opcode']: i for i in data['instructions']}
        self.names = {i['opname']: i['opcode'] for i in data['instructions']}
        self.kinds = {k['kind']: k for k in data['operand_kinds']}

    def op(self, name):
        return self.names[name]


def as_int(value):
    return int(value, 0) if isinstance(value, str) else int(value)


def decode(grammar, w, int_width):
    """One instruction's words: (opcode, result type, result, its <id> operands in order). int_width(id): a selector's width"""
    opcode = w[0] & 0xffff
    spec = grammar.ops.get(opcode)
    if spec is None:
        raise SystemExit('FAIL: opcode %d is not in the grammar' % opcode)
    state = {'pos': 1, 'type': 0, 'result': 0, 'ids': []}

    def read(kind):
        pos = state['pos']
        if pos >= len(w):
            return
        if kind == 'IdResultType':
            state['type'] = w[pos]
            state['pos'] += 1
        elif kind == 'IdResult':
            state['result'] = w[pos]
            state['pos'] += 1
        elif kind in ('IdRef', 'IdScope', 'IdMemorySemantics'):
            state['ids'].append(w[pos])
            state['pos'] += 1
        elif kind == 'LiteralString':
            while state['pos'] < len(w):
                word = w[state['pos']]
                state['pos'] += 1
                if any(((word >> (8 * b)) & 0xff) == 0 for b in range(4)):
                    break
        elif kind == 'LiteralContextDependentNumber':   # (OpConstant's value: the rest)
            state['pos'] = len(w)
        elif kind == 'PairIdRefIdRef':
            state['ids'] += w[pos:pos + 2]
            state['pos'] += 2
        elif kind == 'PairIdRefLiteralInteger':
            state['ids'].append(w[pos])
            state['pos'] += 2
        elif kind == 'PairLiteralIntegerIdRef':   # (OpSwitch: a literal of the selector's width)
            words = 2 if int_width(state['ids'][0]) == 64 else 1
            state['ids'].append(w[pos + words])
            state['pos'] += words + 1
        elif kind.startswith('Literal'):
            state['pos'] += 1
        else:
            entry = grammar.kinds[kind]
            value = w[pos]
            state['pos'] += 1
            if entry['category'] == 'ValueEnum':
                for e in entry.get('enumerants', []):
                    if as_int(e['value']) == value:
                        for p in e.get('parameters', []):
                            read(p['kind'])
                        break
            elif entry['category'] == 'BitEnum':
                for e in sorted(entry.get('enumerants', []), key=lambda e: as_int(e['value'])):
                    bit = as_int(e['value'])
                    if bit and value & bit:
                        for p in e.get('parameters', []):
                            read(p['kind'])

    for operand in spec.get('operands', []):
        quantifier = operand.get('quantifier')
        if quantifier == '*':
            while state['pos'] < len(w):
                before = state['pos']
                read(operand['kind'])
                if state['pos'] == before:
                    break
        elif quantifier == '?':
            if state['pos'] < len(w):
                read(operand['kind'])
        else:
            read(operand['kind'])
    return opcode, state['type'], state['result'], state['ids']


def instructions(code):
    words = [int.from_bytes(code[i:i + 4], 'little') for i in range(0, len(code), 4)]
    if len(words) < 5 or words[0] != 0x07230203:
        raise SystemExit('FAIL: not SPIR-V')
    at = 5
    while at < len(words):
        count = words[at] >> 16
        if count == 0 or at + count > len(words):
            raise SystemExit('FAIL: malformed SPIR-V at word %d' % at)
        yield at, words[at:at + count]
        at += count


class Module:
    """A module decoded: its types, and each function's instructions as (word, opcode, type, result, ids)"""
    def __init__(self, grammar, code):
        self.g = grammar
        self.types = {}      # (id: (opcode name, words))
        self.result_type = {}
        self.words = {}      # (an instruction's first word: its words)
        self.glsl = set()    # (the OpExtInstImport results of GLSL.std.450)
        self.functions = []
        self.function_ids = {}   # (OpFunction's result: the function's index)
        current = None
        width = lambda id_: self.types.get(self.result_type.get(id_), ('', [0, 0, 32]))[1][2]
        names = {v: k for k, v in grammar.names.items()}
        for at, w in instructions(code):
            opcode, type_, result, ids = decode(grammar, w, width)
            self.words[at] = w
            name = names[opcode]
            if name.startswith('OpType'):
                self.types[result] = (name, w)
            if name == 'OpExtInstImport':
                text = b''.join(x.to_bytes(4, 'little') for x in w[2:]).split(b'\0')[0]
                if text == b'GLSL.std.450':
                    self.glsl.add(result)
            if result and type_:
                self.result_type[result] = type_
            if name == 'OpFunction':
                self.function_ids[result] = len(self.functions)
                current = []
            elif name == 'OpFunctionEnd':
                self.functions.append(current)
                current = None
            elif current is not None:
                current.append((at, name, type_, result, ids))

    def type_name(self, type_):
        return self.types.get(type_, ('',))[0]


BY_NAME = {'OpPhi', 'OpVariable', 'OpFunctionParameter', 'OpUndef', 'OpLabel'}
SUPPRESSED = {'OpLoad', 'OpAccessChain', 'OpInBoundsAccessChain', 'OpPtrAccessChain', 'OpCopyObject', 'OpImage',
              'OpSampledImage', 'OpCompositeExtract', 'OpVectorShuffle', 'OpExpectKHR'}
ASSIGNMENT = {'OpStore', 'OpReturnValue', 'OpCopyMemory'}
VALUE_TYPES = {'OpTypeInt', 'OpTypeFloat', 'OpTypeBool', 'OpTypeVector', 'OpTypeStruct', 'OpTypeArray', 'OpTypeMatrix'}
SCALAR_TYPES = {'OpTypeInt', 'OpTypeFloat', 'OpTypeBool'}
# (instruction classes whose every <id> operand's text SPIRV-Cross takes as it emits them: emit_op's callers)
EAGER_CLASSES = {'Arithmetic', 'Bit', 'Relational_and_Logical', 'Conversion', 'Derivative', 'Atomic', 'Group', 'Non-Uniform'}
EAGER_COMPOSITES = {'OpCompositeConstruct', 'OpCompositeInsert', 'OpVectorShuffle', 'OpVectorExtractDynamic',
                    'OpVectorInsertDynamic', 'OpCopyObject', 'OpTranspose'}
LAZY = {'OpLoad', 'OpAccessChain', 'OpInBoundsAccessChain', 'OpPtrAccessChain'}   # (take their operands' text where printed)


def users(body):
    """Each local result's distinct using instructions"""
    defined = {r for _, _, _, r, _ in body if r}
    count = {}
    for _, _, _, _, ids in body:
        for id_ in set(ids):
            if id_ in defined:
                count[id_] = count.get(id_, 0) + 1
    return defined, count


def reached(body):
    """The indices of body's instructions in blocks a branch reaches from the first (SPIRV-Cross prints no other)"""
    blocks, first, current = {}, None, None
    for k, (_, name, _, result, _) in enumerate(body):
        if name == 'OpLabel':
            current = result
            blocks[result] = []
            first = result if first is None else first
        if current is not None:
            blocks[current].append(k)
    reach, pending, seen = set(), [first] if first is not None else [], set()
    while pending:
        label = pending.pop()
        if label in seen or label not in blocks:
            continue
        seen.add(label)
        reach.update(blocks[label])
        _, name, _, _, ids = body[blocks[label][-1]]
        if name == 'OpBranch':
            pending += ids[:1]
        elif name == 'OpBranchConditional':
            pending += ids[1:3]
        elif name == 'OpSwitch':
            pending += ids[1:]
    return reach


def reads(module, body):
    """SPIRV-Cross's reads of body's values (msl_depth.cpp Reads, from the grammar's classes and operand names): the results it
    certainly reads twice (temporaries) and, for the bracket estimate, each value's reading instructions as SPIRV-Cross 6c09849f
    counts them (a vector's scalar extracts as the places that print them; a load's and an access chain's not counted)"""
    defined = {r: k for k, (_, _, _, r, _) in enumerate(body) if r}
    read, other, extracts = {}, {}, []
    for k in sorted(reached(body)):
        at, name, type_, result, ids = body[k]
        spec = module.g.ops[module.g.op(name)]
        cls = spec.get('class')
        taken = []
        if name == 'OpCompositeExtract':
            base = ids[0]
            if (len(module.words[at]) == 5 and module.type_name(type_) in SCALAR_TYPES and base in defined
                    and module.type_name(body[defined[base]][2]) == 'OpTypeVector'):
                extracts.append((base, k))
                continue
            taken = ids[:1]
        elif name == 'OpStore':
            taken = ids[1:2]
        elif name in ('OpBranchConditional', 'OpSwitch', 'OpReturnValue'):
            taken = ids[:1]
        elif name == 'OpExtInst':
            taken = ids[1:] if ids and ids[0] in module.glsl else []
        elif name == 'OpFunctionCall':
            taken = ids[1:]
        elif cls == 'Image':   # (the coordinate; a buffer drops a level, a sample index)
            if any('Coordinate' in o.get('name', '') for o in spec.get('operands', [])):
                taken = ids[1:2]
        elif cls in EAGER_CLASSES or name in EAGER_COMPOSITES:
            taken = ids
        for v in set(taken):
            if v in defined:
                read.setdefault(v, set()).add(k)
        if name not in LAZY:
            for v in set(ids) - set(taken):
                if v in defined:
                    other.setdefault(v, set()).add(k)
    lazy = {v: set(s) for v, s in read.items()}
    alt = {v: set(s) for v, s in read.items()}
    for v, e in extracts:
        lazy.setdefault(v, set()).update(read.get(body[e][3], set()))
        alt.setdefault(v, set()).add(e)
    temporaries = {v for v in defined if len(lazy.get(v, ())) >= 2 and len(alt.get(v, ())) >= 2}
    counted = {v: lazy.get(v, set()) | other.get(v, set()) for v in defined}
    return temporaries, counted


def forwarded_depth(module):
    """The model's deepest expression (msl_depth.cpp): (depth, the function's index, its word, its opcode)"""
    deepest = (0, -1, 0, '')
    for index, body in enumerate(module.functions):
        defined, _ = users(body)
        temporaries, _ = reads(module, body)
        depth = {}
        for at, name, type_, result, ids in body:
            if name in BY_NAME:
                depth[result] = 0
                continue
            deep = max([depth.get(i, 0) for i in ids if i in defined] or [0])
            raw = deep if name in ASSIGNMENT else deep + 1
            if raw > deepest[0]:
                deepest = (raw, index, at, name)
            if result:
                temporary = result in temporaries and name not in SUPPRESSED and module.type_name(type_) in VALUE_TYPES
                depth[result] = 0 if temporary else raw
    return deepest


# ---- an estimate of SPIRV-Cross 6c09849f's bracket nesting (the probe's predictions; the GPU's dump measures it) ----

IMPURE = {'OpImageWrite', 'OpControlBarrier', 'OpMemoryBarrier', 'OpKill', 'OpDemoteToHelperInvocation', 'OpTerminateInvocation',
          'OpEmitMeshTasksEXT', 'OpSetMeshOutputsEXT', 'OpEmitVertex', 'OpEndPrimitive'}
SIGNED_CAST = {'OpSDiv', 'OpSMod', 'OpSRem', 'OpShiftRightArithmetic', 'OpSLessThan', 'OpSLessThanEqual', 'OpSGreaterThan',
               'OpSGreaterThanEqual', 'OpConvertSToF', 'OpSConvert', 'OpConvertFToS'}


def weight(name):
    """The brackets an operand's text gets inside name's text (spirv_glsl.cpp emit_binary_op 7369-7381 (an enclosing pair),
    emit_binary_op_cast 7511-7544 and the signed operations (a cast and the operand's cast), bitcast_glsl_op (as_type<T>(x)), the
    texel fetch (tex.read(uint(c))), a call's argument list)"""
    if name in SIGNED_CAST:
        return 2
    if name in ('OpImageFetch', 'OpImageRead', 'OpImageSampleExplicitLod', 'OpImageSampleImplicitLod'):
        return 2
    if name in ('OpLoad', 'OpCopyObject'):
        return 0
    return 1


def storage_class(module, pointer):
    """The storage class of pointer's type (Function, 7, when unknown)"""
    name, words = module.types.get(module.result_type.get(pointer), ('', []))
    return words[2] if name == 'OpTypePointer' else 7


def impure_functions(module):
    """The functions SPIRV-Cross calls impure (spirv_cross.cpp block_is_pure 193-270): stores outside Function memory, image
    writes, atomics, barriers, kills, and calls of impure ones"""
    impure, calls = set(), {}
    for index, body in enumerate(module.functions):
        calls[index] = []
        for _, name, _, _, ids in body:
            if name in IMPURE or name.startswith('OpAtomic') or (name == 'OpStore' and storage_class(module, ids[0]) != 7):
                impure.add(index)
            elif name == 'OpFunctionCall':
                calls[index].append(module.function_ids.get(ids[0], -1))
    grown = True
    while grown:
        grown = False
        for index, targets in calls.items():
            if index not in impure and any(t == -1 or t in impure for t in targets):
                impure.add(index)
                grown = True
    return impure


def nesting_estimate(module):
    """SPIRV-Cross's forwarding replayed: a result forwarded when used once (or a suppressed kind) and every operand carries
    fewer than 64 dependencies (should_forward, spirv_glsl.cpp 12068-12072); dependencies inherited through operations
    (spirv_cross.cpp 2674-2716), none through a pure call (spirv_glsl.cpp 13424-13447); atomics and impure calls temporaries.
    Returns the deepest statement's bracket estimate"""
    impure = impure_functions(module)
    deepest = 0
    for body in module.functions:
        defined, _ = users(body)
        _, counted = reads(module, body)   # (a vector's scalar extracts read it where printed: reads)
        brackets, deps, forwarded, named = {}, {}, {}, set()
        for _, name, type_, result, ids in body:
            if name in BY_NAME:   # (variables in SPIRV-Cross, not expressions: no dependency)
                named.add(result)
                continue
            operands = [i for i in ids if i in defined]
            inner = max([brackets.get(i, 0) for i in operands if forwarded.get(i)] or [0])
            text = inner + (0 if name in ASSIGNMENT else weight(name))
            if not result or not type_:
                deepest = max(deepest, text + (1 if name in ('OpBranchConditional', 'OpSwitch', 'OpFunctionCall') else 0))
                continue
            single = len(counted.get(result, ())) < 2 or name in SUPPRESSED
            capped = any(len(deps.get(i, ())) >= 64 for i in operands if forwarded.get(i))
            call = name == 'OpFunctionCall'
            temporary = name.startswith('OpAtomic') or (call and module.function_ids.get(ids[0], -1) in impure)
            forwarded[result] = single and not capped and not temporary
            if forwarded[result]:
                brackets[result] = text
                dependencies = set()
                if not call:
                    for i in operands:
                        if i not in named and i in brackets:
                            dependencies.add(i)
                            if forwarded.get(i):
                                dependencies |= deps[i]
                deps[result] = dependencies
            else:
                brackets[result], deps[result] = 0, set()
                deepest = max(deepest, text)
    return deepest


# ---- the build ----

def compile_all(cxx, flags, sources, folder, jobs):
    objs = [folder / ('%03d-%s.o' % (i, s.stem)) for i, s in enumerate(sources)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        for job in [pool.submit(subprocess.run, [cxx, *flags, '-c', str(s), '-o', str(o)], check=True)
                    for s, o in zip(sources, objs)]:
            job.result()
    return objs


def build(args, tree, folder):
    vk = tree / 'gpu/vk'
    sources = sorted({p for directory in ('eden/shader_recompiler/backend/spirv', 'eden/shader_recompiler/frontend/ir',
                      'eden/shader_recompiler/ir_opt', 'sirit/src') for p in (vk / directory).rglob('*.cpp')})
    flags = ['-std=c++20', '-include', str(vk / 'compat' / 'longshot_env.h'), '-O1', '-w', '-D_CRT_SECURE_NO_WARNINGS',
             '-DVK_NO_PROTOTYPES', '-DMKWVK_INCLUDES=2']
    if args.arch:
        flags += ['-arch', args.arch]
    for header in ('algorithm', 'cstdio', 'cstdlib', 'cstring', 'functional', 'string', 'vector'):
        flags += ['-include', header]
    flags += ['-I' + str(p) for p in (vk / 'compat', tree / 'gpu/compat', vk / 'eden', tree / 'gpu/third_party/suyu',
                                      vk / 'sirit/include', vk / 'sirit/src', args.headers)]
    objs = compile_all(args.cxx, flags, [ROOT / 'tests/msl_depth_ir.cpp', ROOT / 'tests/seg_shader_ir.cpp', *sources], folder,
                       args.jobs)
    exes = []
    for i, name in enumerate(('msl_depth_ir', 'seg_shader_ir')):
        exe = folder / (name + '.exe')
        subprocess.run([args.cxx, *flags, str(objs[i]), *map(str, objs[2:]), '-o', str(exe)], check=True)
        exes.append(exe)
    return exes


def run(args, exe, *argv):
    command = [str(exe), *map(str, argv)]
    if args.arch and sys.platform == 'darwin':
        command = ['arch', '-' + args.arch, *command]
    # (a clean environment for the translator's switches: RX_VK_* and EDEN_* change what it emits)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('RX_', 'EDEN_'))}
    done = subprocess.run(command, capture_output=True, text=True, env=env)
    print(done.stdout, end='', flush=True)
    print(done.stderr, end='', flush=True)
    return done


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='clang++')
    parser.add_argument('--headers', type=Path, required=True)
    parser.add_argument('--spirv-val', default='spirv-val')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 2)
    parser.add_argument('--arch', default=None)
    parser.add_argument('--tree', type=Path, default=ROOT)
    parser.add_argument('--keep', type=Path, default=None)
    parser.add_argument('--probe', type=Path, default=None)
    args = parser.parse_args()
    levels = levels_bound()
    grammar = Grammar(args.headers)
    failures = []
    with tempfile.TemporaryDirectory(prefix='msl-depth-') as temp:
        folder = Path(temp).resolve()
        depth_exe, seg_exe = build(args, args.tree.resolve(), folder)
        deep, seg, seg_depth = folder / 'deep', folder / 'seg', folder / 'seg-depth'
        for exe, out, extra, what in ((depth_exe, deep, (), 'msl_depth_ir'), (seg_exe, seg, (), 'seg_shader_ir'),
                                      (seg_exe, seg_depth, ('--msl-depth',), 'seg_shader_ir --msl-depth')):
            if run(args, exe, out, *extra).returncode:
                failures.append(what + ' failed')
        modules = sorted(deep.glob('*.spv')) + sorted(seg.glob('*.spv')) + sorted(seg_depth.glob('*.spv'))
        depths = {}
        for spv in modules:
            result = subprocess.run([args.spirv_val, '--target-env', 'vulkan1.3', '--uniform-buffer-standard-layout', str(spv)],
                                    capture_output=True, text=True)
            if result.returncode:
                print(result.stdout, result.stderr, flush=True)
                failures.append('%s/%s: spirv-val' % (spv.parent.name, spv.name))
            module = Module(grammar, spv.read_bytes())
            depths[spv.parent.name, spv.name] = forwarded_depth(module)
        for name in DEEP:
            off, on = depths.get(('deep', name + '-off.spv')), depths.get(('deep', name + '-on.spv'))
            if off is None or on is None:
                failures.append(name + ': not emitted')
                continue
            estimate_off = nesting_estimate(Module(grammar, (deep / (name + '-off.spv')).read_bytes()))
            estimate_on = nesting_estimate(Module(grammar, (deep / (name + '-on.spv')).read_bytes()))
            print('DEPTH %s off=%d on=%d bound=%d brackets_estimate_off=%d brackets_estimate_on=%d (deepest on: function %d word %d %s)'
                  % (name, off[0], on[0], levels, estimate_off, estimate_on, on[1], on[2], on[3]), flush=True)
            if off[0] <= levels:
                failures.append('%s: the chain without the bound is only %d deep' % (name, off[0]))
            if on[0] > levels:
                failures.append('%s: %d deep with the bound, over %d' % (name, on[0], levels))
        same = changed = 0
        for spv in sorted(seg.glob('*.spv')):
            other = seg_depth / spv.name
            if not other.exists():
                failures.append(spv.name + ': not emitted with the flag')
                continue
            depth_on = depths['seg-depth', spv.name][0]
            depth_off = depths['seg', spv.name][0]
            if depth_on > levels:
                failures.append('%s: %d deep with the bound, over %d' % (spv.name, depth_on, levels))
            if other.read_bytes() == spv.read_bytes():
                same += 1
            else:
                changed += 1
                print('CHANGED %s: %d deep without the bound, %d with it' % (spv.name, depth_off, depth_on), flush=True)
                if depth_off <= levels:
                    failures.append(spv.name + ': changed by the flag though it needed no bound')
        deepest = max((depths['seg', p.name][0] for p in seg.glob('*.spv')), default=0)
        print('fixture modules: %d emitted, %d byte for byte the same with the flag, %d changed; the deepest %d (bound %d)'
              % (same + changed, same, changed, deepest, levels), flush=True)
        if args.keep:
            for sub in (deep, seg, seg_depth):
                shutil.copytree(sub, args.keep / sub.name, dirs_exist_ok=True)
        if args.probe:
            write_probe(args, grammar, deep, depths, levels)
    if failures:
        raise SystemExit('FAIL: ' + '; '.join(failures))
    print('PASS: every module made with the bound is at most %d instructions deep; the deep chains without it are deeper; '
          'every module validates and runs on the CPU as without the bound' % levels)


def write_probe(args, grammar, deep, depths, levels):
    """The deep chains' modules, table and expected words, and depth-probe.json, for the GPU probe packet"""
    args.probe.mkdir(parents=True, exist_ok=True)
    entries = []
    for spv in sorted(deep.glob('*.spv')):
        shutil.copyfile(spv, args.probe / spv.name)
        name = spv.stem.rsplit('-', 1)[0]
        entries.append({'module': spv.name, 'program': name, 'bound': spv.stem.endswith('-on'),
                        'sha256': hashlib.sha256(spv.read_bytes()).hexdigest(), 'depth': depths['deep', spv.name][0],
                        'brackets_estimate': nesting_estimate(Module(grammar, spv.read_bytes())),
                        'expected': name + '-expected.bin', 'texel_table': name in ('depth-plain', 'depth-seg'),
                        'pieces': [96, 96, 64] if name == 'depth-seg' else []})
    for blob in sorted(deep.glob('*.bin')):
        shutil.copyfile(blob, args.probe / blob.name)
    probe = {'entry_point': 'main', 'local_size_x': 64, 'workgroups': 1, 'descriptor_set': 0, 'push_constant_bytes': 0,
             'out': 'binding 0: a storage buffer of 64 uint words, out[lane]',
             'texel_table': 'binding 1: a uniform texel buffer of 256 R32_SFLOAT texels (depth-table.bin); depth-seg: an array '
                            'of 3 texel buffer views at binding 1, texels 0-95, 96-191 and 192-255 in that order',
             'levels': levels, 'modules': entries,
             'tables': {b.name: hashlib.sha256(b.read_bytes()).hexdigest() for b in sorted(args.probe.glob('*.bin'))}}
    (args.probe / 'depth-probe.json').write_text(json.dumps(probe, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    print('probe modules, vectors and depth-probe.json in', args.probe, flush=True)


if __name__ == '__main__':
    main()
