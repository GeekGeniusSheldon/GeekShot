"""Sirit's Module::OpImageSparseRead emits OpImageSparseTexelsResident (316) instead of
OpImageSparseRead (320): a copy-paste from the sparse-texels-resident emitter two lines above
(gpu/vk/sirit/src/instructions/image.cpp). Every sparse texture read the renderer emits through
EmitImageRead (texture_fetch/gather/gradient/load with a sparse result) then carries the wrong
opcode: OpImageSparseTexelsResident takes one operand (a resident code) and returns a bool, so the
extra image and coordinate operands desync the module and the shader is invalid for spirv-val.

This game-free check compiles the repository's own Sirit sources against a tiny fixture that calls
Module::OpImageSparseRead on a sparse 2D image and verifies the assembled module contains exactly
one OpImageSparseRead (320) with the image and coordinate operands and no
OpImageSparseTexelsResident (316). When spirv-val is on PATH it also validates the module for
vulkan1.3 (a bonus: the opcode check above is what catches the bug and runs everywhere).

    python -I -B tests/test_sirit_sparse_read.py --cxx <g++/clang++> --headers <SPIRV-Headers/include>
"""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (python -I leaves this folder off the path)
import check_libs  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}", "--headers", "{spirv_headers}", "--lib", "{lib:sirit}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <array>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <vector>
#include <sirit/sirit.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using u32 = std::uint32_t;
using Sirit::Id;

int main() {
    Sirit::Module ctx{0x00010600};
    ctx.AddCapability(spv::Capability::Shader);
    ctx.AddCapability(spv::Capability::SparseResidency);
    ctx.AddCapability(spv::Capability::StorageImageReadWithoutFormat);
    ctx.SetMemoryModel(spv::AddressingModel::Logical, spv::MemoryModel::GLSL450);
    const Id f32{ctx.TypeFloat(32)};
    const Id i32{ctx.TypeInt(32, true)};
    const Id u32_t{ctx.TypeUInt(32)};
    const Id texel_t{ctx.TypeVector(f32, 4)};
    const Id sparse_t{ctx.TypeStruct(std::array<Id, 2>{u32_t, texel_t})};
    const Id coord_t{ctx.TypeVector(i32, 2)};
    const Id image_t{ctx.TypeImage(f32, spv::Dim::Dim2D, 0, false, false, 2, spv::ImageFormat::Unknown)};
    const Id void_t{ctx.TypeVoid()};
    const Id image_ptr{ctx.TypePointer(spv::StorageClass::UniformConstant, image_t)};
    const Id image{ctx.AddGlobalVariable(image_ptr, spv::StorageClass::UniformConstant)};
    ctx.Decorate(image, spv::Decoration::NonWritable);
    ctx.Decorate(image, spv::Decoration::DescriptorSet, 0);
    ctx.Decorate(image, spv::Decoration::Binding, 0);
    const Id ic0{ctx.Constant(i32, 0)};
    const Id ic1{ctx.Constant(i32, 0)};
    const Id coord{ctx.ConstantComposite(coord_t, std::array<Id, 2>{ic0, ic1})};
    const Id fn_t{ctx.TypeFunction(void_t, std::span<const Id>{})};
    const Id main_fn{ctx.OpFunction(void_t, spv::FunctionControlMask::MaskNone, fn_t)};
    ctx.AddEntryPoint(spv::ExecutionModel::Fragment, main_fn, "main", image);
    ctx.AddExecutionMode(main_fn, spv::ExecutionMode::OriginUpperLeft);
    ctx.AddLabel();
    const Id image_val{ctx.OpLoad(image_t, image)};
    (void)ctx.OpImageSparseRead(sparse_t, image_val, coord, std::nullopt, std::span<const Id>{});
    ctx.OpReturn();
    ctx.OpFunctionEnd();
    const std::vector<u32> code{ctx.Assemble()};
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 3;
#endif
    if (std::fwrite(code.data(), sizeof(u32), code.size(), stdout) != code.size()) return 3;
    if (std::fflush(stdout) != 0) return 3;
    return 0;
}
"""

OP_IMAGE_SPARSE_READ = 320
OP_IMAGE_SPARSE_TEXELS_RESIDENT = 316


def ops(path):
    data = path.read_bytes()
    words = struct.unpack("<%dI" % (len(data) // 4), data)
    found = []
    i = 5
    while i < len(words):
        op = words[i] & 0xFFFF
        cnt = words[i] >> 16
        found.append((op, cnt))
        i += cnt
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--headers", type=Path, required=True)
    parser.add_argument("--lib", help="libsirit.a (tests/check_libs.py; built here when not given)")
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args()

    sirit = ROOT / "gpu" / "vk" / "sirit"
    with tempfile.TemporaryDirectory(prefix="sirit-sparse-read-") as tmp:
        tmp = Path(tmp)
        cpp, exe = tmp / "fixture.cpp", tmp / "fixture.exe"
        cpp.write_text(FIXTURE, encoding="utf-8")
        r = subprocess.run(
            [args.cxx, "-std=c++20", "-O1", "-D_CRT_SECURE_NO_WARNINGS",
             "-I" + str(sirit / "include"), "-I" + str(sirit / "src"),
             "-I" + str(args.headers), str(cpp),
             *check_libs.inputs("sirit", args.cxx, args.headers, given=args.lib), "-o", str(exe)],
            capture_output=True, text=True, timeout=600)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: fixture did not build")
        spv = tmp / "sparse_read.spv"
        result = subprocess.run([str(exe)], stdout=subprocess.PIPE, check=True, timeout=30)
        spv.write_bytes(result.stdout)
        found = ops(spv)
        reads = [c for op, c in found if op == OP_IMAGE_SPARSE_READ]
        residents = [c for op, c in found if op == OP_IMAGE_SPARSE_TEXELS_RESIDENT]
        if len(reads) != 1:
            raise SystemExit(
                "FAIL: expected 1 OpImageSparseRead (320), got %d (OpImageSparseRead is a copy-paste "
                "of OpImageSparseTexelsResident in image.cpp; the sparse read emits the wrong opcode)"
                % len(reads))
        if reads[0] != 5:
            raise SystemExit("FAIL: OpImageSparseRead has %d words, expected 5 (opcode, result type, result, image, coordinate)" % reads[0])
        if residents:
            raise SystemExit("FAIL: module contains %d OpImageSparseTexelsResident (316)" % len(residents))
        suffix = ""
        spirv_val = shutil.which("spirv-val")
        if spirv_val:
            val = subprocess.run([spirv_val, "--target-env", "vulkan1.3", str(spv)],
                                 capture_output=True, text=True, timeout=120)
            if val.returncode:
                print(val.stdout + val.stderr)
                raise SystemExit("FAIL: spirv-val rejects the module")
            suffix = "; spirv-val passes"
    print("ok: Module::OpImageSparseRead emits OpImageSparseRead (320) with image and coordinate, no OpImageSparseTexelsResident" + suffix)


if __name__ == "__main__":
    main()
