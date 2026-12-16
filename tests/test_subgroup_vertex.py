"""Warp operations of the vertex-side stages on MoltenVK as one-lane warps (Shader::Profile::supported_subgroup_stages,
gpu/vk/eden/shader_recompiler/backend/spirv/emit_spirv_warp.cpp StageSupportsSubgroups; reports/2026-11-14-subgroup-vertex.md),
without game files or a GPU.

Metal has SIMD-group functions and lane ids in kernel and fragment functions only (MSL 4.1 section 6.10; tables 5.2 and 5.3 list
no SIMD-group attribute for vertex and post-tessellation vertex functions), and SPIRV-Cross 6c09849f (MoltenVK 1.4.2's) refuses
SubgroupLocalInvocationId there ("Subgroup builtins are not available in this type of function.", spirv_msl.cpp 18440-18460), and
with it the lane masks, which it computes from that id (453-470, 775-815). MoltenVK lists fragment, compute and tessellation
control in subgroupSupportedStages; make_profile gives the stages Metal runs as vertex functions one-lane warps there.

The test builds this tree's make_profile against stub devices (MoltenVK and three others) for the stages each gets, then the back
end with tests/subgroup_vertex_ir.cpp: each warp operation in a vertex program (and five in a tessellation evaluation one), emitted
with every stage's subgroups ("native", every other GPU) and with MoltenVK's stages ("moltenvk"), each run on the CPU against the
guest's warp for lane 0 alone (the fixture's model). Every module goes through spirv-val. Then each module's subgroup constructs
are read here from SPIR-V's grammar: every moltenvk module of a vertex-side stage must have none (what SPIRV-Cross refuses or Metal
does not have), and every native one some. Against a tree without one-lane warps for MoltenVK (--tree, e.g. 0155d2f2) the moltenvk
modules are the native ones, and the test fails. --base-tree builds that tree's back end too and requires its native modules byte
for byte the same as this tree's (every other GPU's translation unchanged).

    python -I -B tests/test_subgroup_vertex.py --headers <SPIRV-Headers/include> --spirv-val spirv-val [--cxx clang++] [--jobs N]
        [--arch x86_64] [--tree <checkout>] [--base-tree <checkout>] [--stages HEX] [--keep <folder>] [--probe <folder>]

--stages gives the fixture MoltenVK's stages by hand (not make_profile's): with 0155d2f2's back end it shows the translator's
one-lane path as it was. --probe writes the vertex modules, inputs and expected words with subgroup-probe.json for the GPU packet.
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
ALL = 0x7fffffff
# (Shader::Stage, stage.h: VertexB 0, TessellationEval 2, Geometry 3, VertexA 6: the stages Metal runs as vertex functions)
VERTEX_FUNCTIONS = 1 << 0 | 1 << 2 | 1 << 3 | 1 << 6
# (VkShaderStageFlagBits)
VERTEX, TESS_CONTROL, TESS_EVAL, GEOMETRY, FRAGMENT, COMPUTE = 1, 2, 4, 8, 16, 32
MOLTENVK_STAGES = FRAGMENT | COMPUTE | TESS_CONTROL   # (MoltenVK 1.4.2 MVKDevice.mm populateSubgroupProperties, 1448-1452)
TASK_MESH_OUT = ALL & ~(1 << 7 | 1 << 8)
# (Shader::Stage bit for each VkShaderStageFlagBits: vertex is VertexA 6 and VertexB 0; task 7, mesh 8)
STAGE_BITS = {VERTEX: 1 << 0 | 1 << 6, TESS_CONTROL: 1 << 1, TESS_EVAL: 1 << 2, GEOMETRY: 1 << 3, FRAGMENT: 1 << 4, COMPUTE: 1 << 5,
              64: 1 << 7, 128: 1 << 8}


def listed_stages(vk):
    return sum(bits for flag, bits in STAGE_BITS.items() if vk & flag)

STUB = r'''
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include "shader_recompiler/profile.h"
#include "shader_recompiler/stage.h"
enum VkShaderStageFlagBits : uint32_t {
    VK_SHADER_STAGE_VERTEX_BIT = 1, VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT = 2, VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT = 4,
    VK_SHADER_STAGE_GEOMETRY_BIT = 8, VK_SHADER_STAGE_FRAGMENT_BIT = 16, VK_SHADER_STAGE_COMPUTE_BIT = 32,
    VK_SHADER_STAGE_TASK_BIT_EXT = 64, VK_SHADER_STAGE_MESH_BIT_EXT = 128, VK_SHADER_STAGE_ALL_GRAPHICS = 31,
    VK_SHADER_STAGE_ALL = 0x7fffffff,
};
using VkShaderStageFlags = uint32_t;
constexpr uint32_t VK_DRIVER_ID_AMD_PROPRIETARY = 1;
constexpr uint32_t VK_DRIVER_ID_NVIDIA_PROPRIETARY = 4;
constexpr uint32_t VK_DRIVER_ID_MESA_RADV = 3;
constexpr uint32_t VK_DRIVER_ID_MOLTENVK = 14;
constexpr uint32_t VK_DRIVER_ID_MESA_KOSMICKRISP = 28;   // (make_profile reads it: on Apple, Profile::materialize_image_reads too)
constexpr uint32_t VK_FALSE = 0;
enum { VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_32_BIT_ONLY = 0, VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_ALL = 1,
       VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE = 2 };
#define VK_MAKE_VERSION(major, minor, patch) ((((uint32_t)(major)) << 22U) | (((uint32_t)(minor)) << 12U) | ((uint32_t)(patch)))
struct {
    uint32_t sg32_stages = 0, subgroup_size = 32, subgroup_max = 32, driver_id = 0;
    uint32_t subgroup_stages = VK_SHADER_STAGE_ALL;
    struct { uint32_t shaderFloat16 = 1, shaderBufferInt64Atomics = 1, shaderStorageImageArrayNonUniformIndexing = 1,
             shaderUniformTexelBufferArrayNonUniformIndexing = 1, shaderStorageTexelBufferArrayNonUniformIndexing = 1; } vk12;
    struct { int denormBehaviorIndependence = 1, roundingModeIndependence = 1; uint32_t shaderDenormPreserveFloat32 = 1,
             shaderDenormFlushToZeroFloat32 = 1, shaderSignedZeroInfNanPreserveFloat16 = 1,
             shaderSignedZeroInfNanPreserveFloat32 = 1; } float_controls;
    bool float_atomic_add = false;
    bool null_descriptor = false;
    struct { uint32_t driverVersion = 0; struct { uint64_t minStorageBufferOffsetAlignment = 16; } limits; } props;
    struct { bool null_emulation = false, warp64 = false, frag_shuffle_fallback = false, gather_offset = false; } policy;
    struct { bool gather_offset = false; } fixes;
} dev;
struct { int frag_shuffle_fallback = 0; } settings_value;
const auto& settings_start() { return settings_value; }
bool texel_codecs_on() { return false; }
bool table_loops_on() { return false; }
bool local_zero_loop_on() { return false; }
'''

STUB_MAIN = r'''
int main(int argc, char** argv) {
    dev.driver_id = uint32_t(std::strtoul(argv[1], nullptr, 10));
    dev.subgroup_stages = uint32_t(std::strtoul(argv[2], nullptr, 16));
    std::printf("%#x\n", make_profile().supported_subgroup_stages);
}
'''


def section(source, start, end):
    first = source.index(start)
    return source[first:source.index(end, first)]


def profile_stages(args, tree, folder):
    """make_profile's supported_subgroup_stages from tree's vk_shader.cpp for stub devices: {(driver, device stages): stages}"""
    vk = tree / 'gpu/vk'
    shader = (vk / 'vk_shader.cpp').read_text(encoding='utf-8')
    internal = (vk / 'vk_internal.h').read_text(encoding='utf-8')
    source = (STUB + section(internal, 'inline uint64_t storage_binding_align()', '/// A range of guest memory')
              + section(shader, 'Shader::Profile make_profile(', 'Shader::HostTranslateInfo host_info()') + STUB_MAIN)
    cpp, exe = folder / 'profile-stub.cpp', folder / 'profile-stub.exe'
    cpp.write_text(source, encoding='utf-8')
    flags = ['-arch', args.arch] if args.arch else []
    subprocess.run([args.cxx, '-std=c++20', *flags, '-I', str(vk / 'eden'), '-I', str(tree / 'gpu/third_party/suyu'),
                    '-I', str(vk / 'compat'), str(cpp),
                    '-o', str(exe)], check=True, timeout=120)
    devices = [(14, MOLTENVK_STAGES), (14, ALL), (4, ALL), (3, VERTEX | FRAGMENT | COMPUTE), (1, COMPUTE)]
    found = {}
    for driver, stages in devices:
        command = [str(exe), str(driver), '%x' % stages]
        if args.arch and sys.platform == 'darwin':
            command = ['arch', '-' + args.arch, *command]
        found[driver, stages] = int(subprocess.run(command, check=True, capture_output=True, text=True, timeout=10).stdout, 16)
        print('PROFILE driver=%d device_subgroup_stages=%#x supported_subgroup_stages=%#x' % (driver, stages, found[driver, stages]),
              flush=True)
    return found


# ---- SPIR-V by its grammar ----

class Grammar:
    def __init__(self, headers):
        data = json.loads((Path(headers) / 'spirv/unified1/spirv.core.grammar.json').read_text(encoding='utf-8'))
        self.ops = {i['opcode']: i['opname'] for i in data['instructions']}
        kinds = {k['kind']: k for k in data['operand_kinds']}

        def enum(kind):
            names = {}
            for e in kinds[kind]['enumerants']:
                value = e['value'] if isinstance(e['value'], int) else int(e['value'], 0)
                names.setdefault(value, e['enumerant'])
            return names
        self.capabilities, self.builtins, self.models = enum('Capability'), enum('BuiltIn'), enum('ExecutionModel')


def subgroup_constructs(grammar, data):
    """(execution models, the module's subgroup constructs): capabilities, built-ins, group and subgroup instructions, and
    barriers of a subgroup's scope"""
    words = [int.from_bytes(data[i:i + 4], 'little') for i in range(0, len(data), 4)]
    constants, found, models, barriers = {}, set(), set(), []
    at = 5
    while at < len(words):
        count, opcode = words[at] >> 16, words[at] & 0xffff
        w = words[at + 1:at + count]
        name = grammar.ops.get(opcode, 'op%d' % opcode)
        if name == 'OpCapability':
            capability = grammar.capabilities.get(w[0], str(w[0]))
            if capability.startswith(('GroupNonUniform', 'Subgroup')):
                found.add('Capability ' + capability)
        elif name == 'OpEntryPoint':
            models.add(grammar.models.get(w[0], str(w[0])))
        elif name == 'OpDecorate' and w[1] == 11:   # (BuiltIn)
            builtin = grammar.builtins.get(w[2], str(w[2]))
            if builtin.startswith(('Subgroup', 'NumSubgroups')):
                found.add('BuiltIn ' + builtin)
        elif name == 'OpConstant' and len(w) == 3:
            constants[w[1]] = w[2]
        elif name.startswith(('OpGroupNonUniform', 'OpSubgroup')):
            found.add(name)
        elif name in ('OpControlBarrier', 'OpMemoryBarrier'):
            barriers.append((name, w[0]))
        at += max(count, 1)
    for name, scope in barriers:
        if constants.get(scope) == 3:   # (Scope Subgroup)
            found.add(name + ' Subgroup')
    return models, sorted(found)


def metal_verdict(models, constructs):
    """What MoltenVK 1.4.2 does with such a module in a vertex or post-tessellation vertex function"""
    if not models & {'Vertex', 'TessellationEvaluation'}:
        return 'not a vertex function'
    if not constructs:
        return 'none'
    lane = {'BuiltIn SubgroupLocalInvocationId', 'BuiltIn SubgroupEqMask', 'BuiltIn SubgroupGeMask', 'BuiltIn SubgroupGtMask',
            'BuiltIn SubgroupLeMask', 'BuiltIn SubgroupLtMask'}
    if lane & set(constructs):
        return 'SPIRV-Cross refuses (Subgroup builtins are not available in this type of function.)'
    if all(c.startswith(('OpControlBarrier', 'OpMemoryBarrier')) for c in constructs):
        # (emit_barrier prints no barrier outside compute, task, mesh and tessellation control functions: spirv_msl.cpp 11000-11008)
        return 'SPIRV-Cross drops the barrier (none in a vertex function)'
    return 'Metal refuses (SIMD-group functions in kernel and fragment functions only)'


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
    folder.mkdir(parents=True, exist_ok=True)
    objs = compile_all(args.cxx, flags, [ROOT / 'tests/subgroup_vertex_ir.cpp', *sources], folder, args.jobs)
    exe = folder / 'subgroup_vertex_ir.exe'
    subprocess.run([args.cxx, *flags, *map(str, objs), '-o', str(exe)], check=True)
    return exe


def run(args, exe, *argv, quiet=False):
    command = [str(exe), *map(str, argv)]
    if args.arch and sys.platform == 'darwin':
        command = ['arch', '-' + args.arch, *command]
    # (a clean environment for the translator's switches: RX_VK_* and EDEN_* change what it emits)
    env = {k: v for k, v in os.environ.items() if not k.startswith(('RX_', 'EDEN_'))}
    done = subprocess.run(command, capture_output=True, text=True, env=env)
    if not quiet:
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
    parser.add_argument('--base-tree', type=Path, default=None)
    parser.add_argument('--stages', default=None)
    parser.add_argument('--keep', type=Path, default=None)
    parser.add_argument('--probe', type=Path, default=None)
    args = parser.parse_args()
    grammar = Grammar(args.headers)
    failures = []
    with tempfile.TemporaryDirectory(prefix='subgroup-vertex-') as temp:
        folder = Path(temp).resolve()
        found = profile_stages(args, args.tree.resolve(), folder)
        # (make_profile: subgroups only in the stages the device lists, VUID-RuntimeSpirv-None-06343; on MoltenVK the vertex
        # functions it does not list lose them too. Task and mesh (bits 7, 8) are left out of the MoltenVK checks: a device not
        # listing them gets one-lane warps there although the mesh fallback runs them as compute shaders; reported, not modelled)
        for key in ((14, MOLTENVK_STAGES), (14, ALL), (4, ALL), (3, VERTEX | FRAGMENT | COMPUTE), (1, COMPUTE)):
            want = listed_stages(key[1])
            if key[0] == 14 and not key[1] & VERTEX:
                want &= ~VERTEX_FUNCTIONS
            mask = TASK_MESH_OUT if key[0] == 14 else ALL
            if found[key] & mask != want & mask:
                failures.append('driver %d (stages %#x) is told %#x, not %#x' % (key[0], key[1], found[key], want))
        stages = int(args.stages, 16) if args.stages else ALL & ~VERTEX_FUNCTIONS
        exe = build(args, args.tree.resolve(), folder / 'tree')
        out = folder / 'modules'
        if run(args, exe, out, '%x' % stages).returncode:
            failures.append('subgroup_vertex_ir failed')
        modules = sorted(out.glob('*.spv'))
        native_count = moltenvk_count = 0
        for spv in modules:
            result = subprocess.run([args.spirv_val, '--target-env', 'vulkan1.3', '--uniform-buffer-standard-layout', str(spv)],
                                    capture_output=True, text=True)
            if result.returncode:
                print(result.stdout, result.stderr, flush=True)
                failures.append(spv.name + ': spirv-val')
            models, constructs = subgroup_constructs(grammar, spv.read_bytes())
            verdict = metal_verdict(models, constructs)
            print('MODULE %s models=%s constructs=[%s] moltenvk_1_4_2=%s' % (spv.name, ','.join(sorted(models)),
                                                                             ', '.join(constructs), verdict), flush=True)
            if spv.stem.endswith('-moltenvk'):
                moltenvk_count += 1
                if constructs and verdict != 'not a vertex function':
                    failures.append('%s: %s' % (spv.name, verdict))
            else:
                native_count += 1
                if not constructs:
                    failures.append(spv.name + ': the native module has no subgroup construct, so the program tests nothing')
        if not native_count or native_count != moltenvk_count:
            failures.append('%d native and %d moltenvk modules' % (native_count, moltenvk_count))
        if args.base_tree:
            base = build(args, args.base_tree.resolve(), folder / 'base')
            base_out = folder / 'base-modules'
            # (its own checks do not apply, MoltenVK there being every stage, and are not printed: only its native modules count)
            run(args, base, base_out, '%x' % ALL, quiet=True)
            same = 0
            for spv in sorted(out.glob('*-native.spv')):
                other = base_out / spv.name
                if other.exists() and other.read_bytes() == spv.read_bytes():
                    same += 1
                else:
                    failures.append(spv.name + ': the native module differs from the base tree\'s')
            print('BASE %d of %d native modules byte-identical with %s' % (same, native_count, args.base_tree), flush=True)
        if args.keep:
            shutil.copytree(out, args.keep, dirs_exist_ok=True)
        if args.probe:
            write_probe(args, out, stages)
    if failures:
        raise SystemExit('FAIL: ' + '; '.join(failures))
    print('PASS: MoltenVK translates the vertex-side stages\' warp operations as one-lane warps, with no subgroup construct left; '
          'every module validates and gives the guest\'s lane 0 on the CPU; every driver keeps the stages it lists')


def write_probe(args, out, stages):
    """The vertex programs' modules (native: before; moltenvk: after), inputs and expected words, and subgroup-probe.json"""
    args.probe.mkdir(parents=True, exist_ok=True)
    entries = []
    for spv in sorted(out.glob('vertex-*.spv')):
        shutil.copyfile(spv, args.probe / spv.name)
        program, kind = spv.stem.rsplit('-', 1)
        entry = {'module': spv.name, 'program': program, 'part': 'after' if kind == 'moltenvk' else 'before',
                 'sha256': hashlib.sha256(spv.read_bytes()).hexdigest()}
        if kind == 'moltenvk':
            entry['expected'] = program + '-expected.bin'
        entries.append(entry)
    for blob in ['inputs.bin'] + sorted(p.name for p in out.glob('vertex-*-expected.bin')):
        shutil.copyfile(out / blob, args.probe / blob)
    probe = {'entry_point': 'main', 'stage': 'vertex', 'draw': 'one point list draw of `invocations` vertices from vertex 0, no '
             'vertex buffers or attributes, rasterizer discard', 'invocations': 32768, 'descriptor_set': 0,
             'push_constant_bytes': 0, 'moltenvk_supported_subgroup_stages': '%#x' % stages,
             'in': 'binding 0: a storage buffer of 4 uint words per vertex (inputs.bin), in[4*VertexIndex + k]',
             'out': 'binding 1: a storage buffer of 2 uint words per vertex, out[2*VertexIndex], out[2*VertexIndex + 1]',
             'modules': entries,
             'files': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(args.probe.glob('*.bin'))}}
    (args.probe / 'subgroup-probe.json').write_text(json.dumps(probe, indent=2, sort_keys=True) + '\n', encoding='utf-8')
    print('probe modules, inputs, expected words and subgroup-probe.json in', args.probe, flush=True)


if __name__ == '__main__':
    main()
