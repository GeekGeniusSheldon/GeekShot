"""Descriptors bound as pieces (Shader::RuntimeInfo::segmented, reports/2026-11-14-full-range-design.md section 4) and texel codecs
(Shader::RuntimeInfo::texel_codecs, reports/2026-11-14-texel-formats-design.md section 4) through the real back end, without game
files or a GPU: tests/seg_shader_ir.cpp emits synthetic IR programs plain, with descriptors in pieces and with texel codecs, checks
the modules' structure, and runs the codecs' decode and encode functions and whole entry points on the CPU (tests/spirv_run.h)
against reference conversions; every module goes through spirv-val as CI validates the back end's (Vulkan 1.3, uniform buffer
standard layout: the renderer's SPIR-V 1.6 on a device with every Vulkan 1.2 feature it has).

python -I -B tests/test_seg_shader.py --headers <SPIRV-Headers/include> --spirv-val spirv-val [--cxx clang++] [--jobs N]
    [--arch x86_64] [--base-tree <an older checkout or git archive>] [--changed-segmented] [--keep <folder>] [--arm-e <folder>]
    [--probe <folder>]
--base-tree builds the same fixture against that tree's back end and asserts every module it emits is byte for byte what this tree
emits: a tree without RuntimeInfo::segmented (SEG_SHADER_BASE) emits the plain programs, one with it but without texel codecs
(TEXEL_CODEC_BASE) the plain and segmented ones: with no descriptor in pieces and no codec nothing changed. A tree with both (this
back end's generation: the tree before a change that must leave every module as it was, such as a contract that adds fields and
constants only) emits the whole set, plain, segmented, codec, codec-in-pieces, arm E and the probe, and the same module names as
this tree. --arch x86_64 compiles for Intel and runs under Rosetta (macOS). --arm-e writes the GPU probe's arm E module and its
bindings (JSON) to a folder; --probe the texel codec probe's module, its bindings (JSON) and its input and expected output vectors.
Every module this tree emits must pass no pointer into a storage (or uniform) buffer descriptor array to a function
(array_pointer_calls): SPIRV-Cross's MSL passes such an element as the address of the pointer the array holds, which Metal refuses
(reports/2026-11-14-msl-arrayptr.md). --changed-segmented, with a base tree of this back end's generation: the modules of a
program with a descriptor in pieces may differ from the base's (each is listed), every other must be byte for byte the base's,
and the CPU runs of the compare-exchange loop programs (*.cpurun) must be the base's word for word.
(TexOrder) The order-* modules are made with Profile::materialize_image_reads: every image read stored at once, their CPU runs equal
to the modules without it. A base tree without the flag builds them with TEX_ORDER_BASE (the rule not applied) and they are not
compared; --source against such a tree applies the rule, and fails.
"""
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--spirv-val", "{spirv_val}"]
# (spirv-val: SPIRV-Tools comes with the Linux runner's packages, not on Windows)
RUN_ALL_SKIP = {"windows": "needs spirv-val: checked on Linux"}

ROOT = Path(__file__).resolve().parents[1]


def build_fixture(cxx, flags, sources, exe, jobs):
    """One object a source, jobs at once, then linked (as nx2/test_depth_sample_types.py builds its fixture)"""
    (exe.parent / 'obj').mkdir()
    objs = [exe.parent / 'obj' / ('%03d.o' % i) for i in range(len(sources))]
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        list(pool.map(lambda job: subprocess.run([cxx, *flags, '-c', str(job[0]), '-o', str(job[1])], check=True),
                      zip(sources, objs)))
    subprocess.run([cxx, *flags, *map(str, objs), '-o', str(exe)], check=True)


# (the capabilities a probe's JSON names: the ones the back end's compute modules declare)
CAPABILITY_NAMES = {1: 'Shader', 11: 'Int64', 22: 'Int16', 25: 'ImageGatherExtended', 39: 'Int8', 46: 'SampledBuffer',
                    47: 'ImageBuffer', 49: 'StorageImageExtendedFormats', 50: 'ImageQuery', 55: 'StorageImageReadWithoutFormat',
                    56: 'StorageImageWriteWithoutFormat', 4433: 'StorageBuffer16BitAccess', 4434: 'UniformAndStorageBuffer16BitAccess',
                    4448: 'StorageBuffer8BitAccess', 4449: 'UniformAndStorageBuffer8BitAccess', 4464: 'DenormPreserve',
                    4465: 'DenormFlushToZero', 4466: 'SignedZeroInfNanPreserve', 4467: 'RoundingModeRTE'}


def base_kind(tree):
    """The fixture's macro for an older tree: SEG_SHADER_BASE without RuntimeInfo::segmented, TEXEL_CODEC_BASE with it but without
    RuntimeInfo::texel_codecs, NULL_SHADER_BASE with both but without the back end's Profile::emulate_null_descriptors (its
    EmitContext::PresenceBit; None: this tree's back end, which has all three)"""
    runtime_info = (tree / 'gpu/vk/eden/shader_recompiler/runtime_info.h').read_text(encoding='utf-8')
    if 'texel_codecs' in runtime_info:
        context = (tree / 'gpu/vk/eden/shader_recompiler/backend/spirv/spirv_emit_context.h').read_text(encoding='utf-8')
        return None if 'PresenceBit' in context else '-DNULL_SHADER_BASE=1'
    return '-DTEXEL_CODEC_BASE=1' if 'segmented' in runtime_info else '-DSEG_SHADER_BASE=1'


NULL_PREFIXES = ('null-', 'nullseg-', 'nullcodec-', 'nullcodecseg-')   # (NullShader's modules, Profile::emulate_null_descriptors on)
# (TexOrder's modules: Profile::materialize_image_reads on where the tree has it; a base tree without the flag emits them unchanged)
ORDER_PREFIX = 'order-'


def has_order_flag(tree):
    return 'materialize_image_reads' in (tree / 'gpu/vk/eden/shader_recompiler/profile.h').read_text(encoding='utf-8')


def presence_programs_text(path, folder):
    """reports/TexelDesc-files/presence-programs.json in the fixture's text form (program and stage lines)"""
    lines = []
    for program in json.loads(Path(path).read_text(encoding='utf-8'))['programs']:
        lines.append('program %s' % program['name'])
        for stage in program['stages']:
            lists = [','.join(str(c) for c in stage[k]) or '-' for k in ('texture_buffers', 'image_buffers', 'textures', 'images')]
            lines.append('stage %s %s' % (stage['stage'], ' '.join(lists)))
    out = folder / 'presence-programs.txt'
    out.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    return out


def write_presence_map(path, stdout):
    """presence-map.json from the fixture's PRESENCE lines, in the schema agreed with TexelDesc: {"programs": [{"name", "stages",
    "bits": [[stage_index, kind, desc_index, element, bit], ...] in bit order, "total", "words"}]} sorted by name, indent 1"""
    fields = lambda line: dict(field.split('=', 1) for field in line.split()[1:])
    programs = {}
    for line in stdout.splitlines():
        if line.startswith('PRESENCE '):
            f = fields(line)
            programs.setdefault(f['program'], {'bits': []})['bits'].append(
                [int(f['stage']), f['kind'], int(f['desc']), int(f['element']), int(f['bit'])])
        elif line.startswith('PRESENCE_PROGRAM '):
            f = fields(line)
            p = programs.setdefault(f['name'], {'bits': []})
            p.update({'name': f['name'], 'stages': f['stages'].split(','), 'total': int(f['total']), 'words': int(f['words'])})
    out = []
    for name in sorted(programs):
        p = programs[name]
        p['bits'].sort(key=lambda b: b[4])
        out.append(p)
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    Path(path).write_text(json.dumps({'programs': out}, indent=1, sort_keys=True) + '\n', encoding='utf-8')
    print('presence map of %d programs in %s' % (len(out), path), flush=True)


def capabilities(code):
    words = [int.from_bytes(code[i:i + 4], 'little') for i in range(0, len(code), 4)]
    out, at = [], 5
    while at < len(words):
        count, op = words[at] >> 16, words[at] & 0xffff
        if op == 17:   # (OpCapability)
            out.append(CAPABILITY_NAMES.get(words[at + 1], str(words[at + 1])))
        at += max(count, 1)
    return sorted(out)


# (MslArrayPtr) the ops array_pointer_calls follows: what makes a pointer from a pointer, and a call
OP_NAME, OP_TYPE_ARRAY, OP_TYPE_RUNTIME_ARRAY, OP_TYPE_POINTER, OP_FUNCTION_CALL, OP_VARIABLE, OP_DECORATE = 5, 28, 29, 32, 57, 59, 71
POINTER_OPS = {65, 66, 67, 70, 83}   # (OpAccessChain, OpInBoundsAccessChain, OpPtrAccessChain, OpInBoundsPtrAccessChain, OpCopyObject)
OP_SELECT, OP_PHI = 169, 245


def array_pointer_calls(code):
    """(MslArrayPtr) Each OpFunctionCall argument that is a pointer into a storage or uniform buffer descriptor array: a variable of
    StorageBuffer or Uniform storage whose type is an array of Block or BufferBlock structs, or a pointer made from one (access
    chains, copies, selects, phis). -> [(callee's name, the array variable's name)]"""
    words = [int.from_bytes(code[i:i + 4], 'little') for i in range(0, len(code), 4)]
    names, pointers, arrays, blocks, root, calls = {}, {}, {}, set(), {}, []
    at = 5
    while at < len(words):
        count, op = words[at] >> 16, words[at] & 0xffff
        w = words[at + 1:at + count]
        if op == OP_NAME:
            names[w[0]] = b''.join(x.to_bytes(4, 'little') for x in w[1:]).split(b'\0')[0].decode()
        elif op == OP_DECORATE and w[1] in (2, 3):   # (Block, BufferBlock)
            blocks.add(w[0])
        elif op in (OP_TYPE_ARRAY, OP_TYPE_RUNTIME_ARRAY):
            arrays[w[0]] = w[1]
        elif op == OP_TYPE_POINTER:
            pointers[w[0]] = w[2]
        elif op == OP_VARIABLE and w[2] in (2, 12) and arrays.get(pointers.get(w[0])) in blocks:   # (Uniform, StorageBuffer)
            root[w[1]] = w[1]
        elif op in POINTER_OPS and w[2] in root:
            root[w[1]] = root[w[2]]
        elif op == OP_SELECT and (w[3] in root or w[4] in root):
            root[w[1]] = root.get(w[3], root.get(w[4]))
        elif op == OP_PHI and any(v in root for v in w[2::2]):
            root[w[1]] = next(root[v] for v in w[2::2] if v in root)
        elif op == OP_FUNCTION_CALL:
            calls += [(names.get(w[2], '%%%d' % w[2]), names.get(root[a], '%%%d' % root[a])) for a in w[3:] if a in root]
        at += max(count, 1)
    return calls


def segmented_module(name):
    """(MslArrayPtr) A module of a program with a descriptor bound as pieces (RuntimeInfo::segmented), by the fixture's names"""
    return name.startswith(('seg-', 'nullseg-', 'codecseg-', 'nullcodecseg-')) or '-seg' in name or name == 'arm-e.spv'


def build_and_run(args, tree, folder, base, extra=(), defines=()):
    vk = tree / 'gpu/vk'
    sources = sorted({p for directory in ('eden/shader_recompiler/backend/spirv',
                      'eden/shader_recompiler/frontend/ir', 'eden/shader_recompiler/ir_opt', 'sirit/src')
                      for p in (vk / directory).rglob('*.cpp')})
    flags = ['-std=c++20', '-include', str(vk / 'compat' / 'longshot_env.h'), '-O1', '-w', '-D_CRT_SECURE_NO_WARNINGS',
             '-DVK_NO_PROTOTYPES', '-DMKWVK_INCLUDES=2', *defines]
    if base:
        flags.append(base)
    if args.arch:
        flags += ['-arch', args.arch]
    for header in ('algorithm', 'cstdio', 'cstdlib', 'cstring', 'functional', 'string', 'vector'):
        flags += ['-include', header]
    flags += ['-I' + str(p) for p in (vk / 'compat', tree / 'gpu/compat', vk / 'eden', tree / 'gpu/third_party/suyu',
                                      vk / 'sirit/include', vk / 'sirit/src', args.headers)]
    exe = folder / 'fixture.exe'
    build_fixture(args.cxx, flags, [ROOT / 'tests/seg_shader_ir.cpp', *sources], exe, args.jobs)
    modules = folder / 'modules'
    run = [str(exe), str(modules), *map(str, extra)]
    if args.arch and sys.platform == 'darwin':
        run = ['arch', '-' + args.arch, *run]
    # (a clean environment for the translator's switches: RX_VK_* and EDEN_* change what it emits)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('RX_', 'EDEN_'))}
    emitted = subprocess.run(run, capture_output=True, text=True, env=env)
    print(emitted.stdout, end='', flush=True)
    print(emitted.stderr, end='', flush=True)
    return emitted, modules


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cxx', default='clang++')
    parser.add_argument('--headers', type=Path, required=True)
    parser.add_argument('--spirv-val', default='spirv-val')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 2)
    parser.add_argument('--arch', default=None)
    parser.add_argument('--base-tree', type=Path, default=None)
    parser.add_argument('--keep', type=Path, default=None)
    parser.add_argument('--arm-e', type=Path, default=None)
    parser.add_argument('--probe', type=Path, default=None)
    # (NullShader) the presence programs (reports/TexelDesc-files/presence-programs.json; default the fixture's copy) and where the
    # presence map goes; --source: the back end under test (default this tree), --expect-fail: exit 0 only if the checks fail (a
    # negative run against a tree without the change)
    parser.add_argument('--presence-programs', type=Path, default=None)
    parser.add_argument('--presence-map', type=Path, default=None)
    parser.add_argument('--source', type=Path, default=None)
    parser.add_argument('--expect-fail', action='store_true')
    # (MslArrayPtr) with a base tree of this generation: segmented modules may differ (listed), every other the base's byte for
    # byte, and the CPU runs (*.cpurun) the base's word for word
    parser.add_argument('--changed-segmented', action='store_true')
    args = parser.parse_args()
    failures = []
    with tempfile.TemporaryDirectory(prefix='seg-shader-') as temp:
        folder = Path(temp).resolve()
        (folder / 'tree').mkdir()
        extra = [presence_programs_text(args.presence_programs, folder)] if args.presence_programs else []
        emitted, modules = build_and_run(args, (args.source or ROOT).resolve(), folder / 'tree', None, extra)
        if emitted.returncode:
            failures.append('fixture exit %d' % emitted.returncode)
        spvs = sorted(modules.glob('*.spv'))
        for spv in spvs:
            # (the renderer's target: Vulkan 1.3 with every 1.2 feature the GPU has, uniformBufferStandardLayout among them, as
            # .forgejo/workflows/ci.yml validates the back end's modules)
            result = subprocess.run([args.spirv_val, '--target-env', 'vulkan1.3', '--uniform-buffer-standard-layout', str(spv)],
                                    capture_output=True, text=True)
            print(spv.name, 'sha256', hashlib.sha256(spv.read_bytes()).hexdigest(), 'spirv-val', result.returncode, flush=True)
            if result.returncode:
                print(result.stdout, result.stderr, flush=True)
                failures.append(spv.name + ': spirv-val')
        if not any(p.name.startswith('seg-') for p in spvs):
            failures.append('no segmented module')
        if not any(p.name.startswith('codec-') for p in spvs) or not any(p.name.startswith('codecseg-') for p in spvs):
            failures.append('no texel codec module')
        if not any(p.name.startswith('null-presence-') for p in spvs) or not any(p.name.startswith('nullseg-') for p in spvs):
            failures.append('no NullShader module (Profile::emulate_null_descriptors)')
        # (MslArrayPtr) no module passes a pointer into a storage buffer descriptor array to a function
        passing = {spv.name: array_pointer_calls(spv.read_bytes()) for spv in spvs}
        for name, calls in passing.items():
            if calls:
                print('%s: %d calls pass a pointer into a buffer array: %s' % (
                    name, len(calls), ', '.join(sorted({'%s(%s)' % c for c in calls}))), flush=True)
                failures.append('%s: %d calls pass a pointer into a storage buffer array' % (name, len(calls)))
        print('array pointers: %d of %d modules pass no pointer into a buffer descriptor array to a function' % (
            sum(not c for c in passing.values()), len(passing)), flush=True)
        if not any(p.name.startswith('msl-') for p in spvs) or not any(modules.glob('*.cpurun')):
            failures.append('no MslArrayPtr module or CPU run')
        if not any(p.name.startswith(ORDER_PREFIX) for p in spvs):
            failures.append('no TexOrder module (Profile::materialize_image_reads)')
        if args.presence_map:
            write_presence_map(args.presence_map, emitted.stdout)
        if args.base_tree:
            (folder / 'base').mkdir()
            kind = base_kind(args.base_tree.resolve())
            # (TexOrder: a base without Profile::materialize_image_reads emits its order- modules plain, the rule not applied there)
            defines = () if has_order_flag(args.base_tree.resolve()) else ('-DTEX_ORDER_BASE=1',)
            base_emitted, base_modules = build_and_run(args, args.base_tree.resolve(), folder / 'base', kind, defines=defines)
            if base_emitted.returncode:
                failures.append('base fixture exit %d' % base_emitted.returncode)
            theirs = sorted(base_modules.glob('*.spv'))
            if not any(p.name.startswith('plain-') for p in theirs):
                failures.append('the base tree emitted no plain module')
            if not kind:   # (this back end's generation: every kind of module compared, and the same set as this tree's)
                for prefix in ('seg-', 'codec-', 'codecseg-'):
                    if not any(p.name.startswith(prefix) for p in theirs):
                        failures.append('the base tree emitted no %s module' % prefix.rstrip('-'))
                if sorted(p.name for p in theirs) != sorted(p.name for p in spvs):
                    failures.append('the base tree emitted another set of modules than this tree')
            elif kind == '-DNULL_SHADER_BASE=1':   # (every module of the base's generation compared; ours adds the null ones)
                if sorted(p.name for p in theirs) != sorted(p.name for p in spvs if not p.name.startswith(NULL_PREFIXES + ('msl-', ORDER_PREFIX))):
                    failures.append('the base tree emitted another set of modules than this tree without its null ones')
            # (a base without the flag emits the order- modules without it: theirs are the plain programs, not compared)
            skip_order = not has_order_flag(args.base_tree.resolve())
            same, changed, skipped = 0, [], 0
            for spv in theirs:
                ours = modules / spv.name
                if skip_order and spv.name.startswith(ORDER_PREFIX):
                    skipped += 1
                elif ours.exists() and ours.read_bytes() == spv.read_bytes():
                    same += 1
                elif ours.exists() and not kind and args.changed_segmented and segmented_module(spv.name):
                    changed.append(spv.name)
                else:
                    failures.append(spv.name + ': not byte for byte the base tree\'s')
            if changed:
                print('changed segmented modules (%d): %s' % (len(changed), ', '.join(changed)), flush=True)
            if skipped:
                print('base tree without Profile::materialize_image_reads: its %d order- modules not compared' % skipped, flush=True)
            if not kind:   # (MslArrayPtr: the CPU runs, word for word)
                runs, base_runs = sorted(modules.glob('*.cpurun')), sorted(base_modules.glob('*.cpurun'))
                if [p.name for p in runs] != [p.name for p in base_runs]:
                    failures.append('the base tree made another set of CPU runs than this tree')
                equal = sum((base_modules / p.name).exists() and (base_modules / p.name).read_bytes() == p.read_bytes()
                            for p in runs)
                for p in runs:
                    if not (base_modules / p.name).exists() or (base_modules / p.name).read_bytes() != p.read_bytes():
                        failures.append(p.name + ': the CPU run differs from the base tree\'s')
                print('CPU runs: %d of %d word for word the base tree\'s (%s)' % (equal, len(runs), ', '.join(
                    '%s %s' % (p.name, hashlib.sha256(p.read_bytes()).hexdigest()[:16]) for p in runs)), flush=True)
            print('base tree %s (%s): %d of %d modules byte-identical (%d plain, %d segmented, %d codec, %d codec in pieces)' % (
                args.base_tree, kind or 'this back end', same, len(theirs), sum(p.name.startswith('plain-') for p in theirs),
                sum(p.name.startswith('seg-') for p in theirs), sum(p.name.startswith('codec-') for p in theirs),
                sum(p.name.startswith('codecseg-') for p in theirs)), flush=True)
            if args.keep:
                shutil.copytree(base_modules, args.keep / 'base-modules', dirs_exist_ok=True)
        if args.keep:
            shutil.copytree(modules, args.keep / 'modules', dirs_exist_ok=True)
        if args.arm_e and (modules / 'arm-e.spv').exists():
            args.arm_e.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(modules / 'arm-e.spv', args.arm_e / 'arm-e.spv')
            line = next(text for text in emitted.stdout.splitlines() if text.startswith('ARM_E '))
            abi: dict[str, int | str] = {k: int(v) for k, v in (field.split('=') for field in line.split()[1:])}
            abi.update({'module': 'arm-e.spv', 'sha256': hashlib.sha256((modules / 'arm-e.spv').read_bytes()).hexdigest(),
                        'entry_point': 'main', 'descriptor_set': 0, 'push_constant_bytes': 0,
                        'uniform': 'binding uniform_binding: a uniform buffer, uint words at words_offset, uint mode at mode_offset',
                        'segmented': 'binding segmented_binding: an array of pieces storage buffers, each a whole number of 16 bytes '
                                     'but the last; word w is in the piece the pieces\' lengths summed in order reach',
                        'out': 'binding out_binding: one storage buffer',
                        'behaviour': 'w = WorkgroupId.x * local_size_x + LocalInvocationId.x; for w < words: mode 0: out[w] = '
                                     'segmented word w; mode 1: segmented word w = out[w]'})
            (args.arm_e / 'arm-e.json').write_text(json.dumps(abi, indent=2, sort_keys=True) + '\n', encoding='utf-8')
            print('arm E module and bindings in', args.arm_e, flush=True)
        if args.probe and (modules / 'texel-probe.spv').exists():
            write_probe(args.probe, modules, emitted.stdout)
    if args.expect_fail:
        if not failures:
            raise SystemExit('FAIL: expected a failure, and every check passed')
        print('EXPECTED FAILURE (%d): %s' % (len(failures), '; '.join(failures)))
        return
    if failures:
        raise SystemExit('FAIL: ' + '; '.join(failures))
    print('PASS: segmented descriptors, texel codecs and the null-descriptor emulation through the real back end; every module '
          'validates')


def write_probe(folder, modules, stdout):
    """The texel codec probe's module, its vectors and its bindings (texel-probe.json) for a GPU probe arm"""
    folder.mkdir(parents=True, exist_ok=True)
    files = ['texel-probe.spv'] + ['probe-%s.bin' % n for n in ('texbuf', 'imgbuf', 'colors', 'expected-out', 'expected-imgbuf')]
    for name in files:
        shutil.copyfile(modules / name, folder / name)
    line = next(text for text in stdout.splitlines() if text.startswith('PROBE '))
    abi: dict[str, object] = {k: int(v) for k, v in (field.split('=') for field in line.split()[1:])}
    code = (modules / 'texel-probe.spv').read_bytes()
    abi.update({
        'module': 'texel-probe.spv', 'sha256': hashlib.sha256(code).hexdigest(), 'entry_point': 'main', 'descriptor_set': 0,
        'push_constant_bytes': 0, 'capabilities': capabilities(code),
        'files': {name: {'bytes': (modules / name).stat().st_size, 'sha256': hashlib.sha256((modules / name).read_bytes()).hexdigest()}
                  for name in files},
        'out': 'binding out_binding: a storage buffer of lanes * out_words_per_lane uint, zeroed before the dispatch',
        'colors': 'binding colors_binding: a storage buffer, probe-colors.bin (4 uint a lane: the float bits each lane writes)',
        'texbuf': 'binding texbuf_binding: a uniform texel buffer, a VK_FORMAT_R32_UINT view of texbuf_elements elements over '
                  'probe-texbuf.bin (R32G32B32_SFLOAT texels, 3 elements each, and 2 elements of a texel past the last whole one); '
                  'the codec reads texel t at elements 3t .. 3t + 2',
        'imgbuf': 'binding imgbuf_binding: a storage texel buffer, a VK_FORMAT_R8_UINT view of imgbuf_elements elements over '
                  'probe-imgbuf.bin (R8G8B8_UNORM texels, 3 bytes each, and 1 byte past the last whole one), read and then written '
                  'by the dispatch',
        'views': 'both buffers with VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT, as LS imports '
                 'carry them; view offsets 16-byte aligned (minTexelBufferOffsetAlignment). The native R32G32B32_SFLOAT and '
                 'R8G8B8_UNORM formats are the expected gate: no texel buffer features on MoltenVK 1.4.2',
        'dispatch': 'workgroups x 1 x 1 of local_size_x lanes; lane w = WorkgroupId.x * local_size_x + LocalInvocationId.x',
        'behaviour': 'out[12w .. 12w + 3] = texture buffer texel w as float bits (R, G, B, 1.0), (0, 0, 0, 0) from texbuf_texels on; '
                     'out[12w + 4 .. 12w + 7] = image buffer texel w as float bits (R, G, B, 1.0) as read before this lane writes it, '
                     '(0, 0, 0, 0) from imgbuf_texels on; out[12w + 8] = texbuf_texels (the size query); then image buffer texel w = '
                     'colors[4w .. 4w + 2] clamped to [0, 1] and rounded to the nearest 255th (half to even, NaN 0), nothing written '
                     'from imgbuf_texels on',
        'expected': 'after the dispatch, out equals probe-expected-out.bin and the image buffer\'s bytes equal '
                    'probe-expected-imgbuf.bin, bit for bit (the reference conversions of tests/seg_shader_ir.cpp; the module run on '
                    'the CPU over the same vectors gave them too)'})
    (folder / 'texel-probe.json').write_text(json.dumps(abi, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    print('texel codec probe module, bindings and vectors in', folder, flush=True)


if __name__ == '__main__':
    main()
