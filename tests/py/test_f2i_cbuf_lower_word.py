"""F2I_cbuf with an F64 source must read both constant buffer words.

An F2I_cbuf instruction with src_format F64 reads a 64-bit value from a constant
buffer: the low 32-bit word at the buffer's byte offset and the high 32-bit word
at the next one. UnpackCbuf only ever read the high word (byte offset * 4 + 4)
and packed a hardcoded 0 as the low word, so the converted integer was wrong
whenever the low word changed it (a negative high word, or a value the rounding
carries across the 2^32 boundary). The fix reads both words, like
GetDoubleCbuf and GetPackedCbuf do.

The fixture cuts UnpackCbuf from the real source and compiles it against stand-ins
for the IR layer that record the calls it makes (Imm32, GetCbuf,
CompositeConstruct, PackDouble2x32). It then calls the operand helper directly with a
crafted instruction (the rounding bits are 0; the fixture never dispatches F2I_cbuf)
and checks the IR: the constant buffer must be read twice (the low word at offset * 4
and the high word at offset * 4 + 4), and the low lane must be the word read at the
lower offset, not a hardcoded 0.

    python -I -B tests/py/test_f2i_cbuf_lower_word.py [--cxx g++]
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
import tempfile

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tests.py.support import block   # noqa: E402
SRC = ROOT / "gpu" / "vk" / "eden" / "shader_recompiler" / "frontend" / "maxwell" / "translate" / "impl" / "floating_point_conversion_integer.cpp"

FIXTURE = r"""
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "common/bit_field.h"

namespace Shader {

// Stand-in for the recompiler's exception (the real header pulls in fmt): the
// test only needs the type to exist, UnpackCbuf throws it for out-of-range
// inputs the test does not use.
class NotImplementedException : public std::runtime_error {
public:
    template <typename... Args>
    explicit NotImplementedException(const char* message, Args&&...) : std::runtime_error(message) {}
};

namespace IR {

// Stand-ins for the IR layer: they record the calls UnpackCbuf makes so the
// test can inspect the IR it produces, without compiling the real (boost, fmt)
// IR headers.
struct Value {
    int kind = 0;   // 1 = imm32, 2 = cbuf, 3 = composite
    u32 imm = 0;
    Value() = default;
    Value(int k, u32 i) : kind(k), imm(i) {}
};
using U32 = Value;
using F64 = Value;

struct IREmitter {
    mutable std::vector<std::string> calls;   // (const methods record into it)
    U32 Imm32(u32 value) const {
        calls.push_back("Imm32:" + std::to_string(value));
        return Value(1, value);
    }
    U32 GetCbuf(const U32& binding, const U32& byte_offset) const {
        calls.push_back("GetCbuf:binding=" + std::to_string(binding.imm) +
                        ":offset=" + std::to_string(byte_offset.imm));
        return Value(2, byte_offset.imm);   // (distinct per read: the test checks which word reaches which lane)
    }
    Value CompositeConstruct(const Value& e1, const Value& e2) const {
        calls.push_back("CompositeConstruct:lo=" + std::to_string(e1.kind) +
                        ":loimm=" + std::to_string(e1.imm) +
                        ":hi=" + std::to_string(e2.kind) +
                        ":hiimm=" + std::to_string(e2.imm));
        return Value(3, 0);
    }
    F64 PackDouble2x32(const Value& vector) const {
        calls.push_back("PackDouble2x32");
        return vector;
    }
};

}   // namespace IR
}   // namespace Shader

struct TranslatorVisitor {
    Shader::IR::IREmitter ir;
};

namespace Shader::Maxwell {
@@UNPACK_CBUF@@
}   // namespace Shader::Maxwell

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    const u64 insn = static_cast<u64>(std::stoull(argv[1]));
    TranslatorVisitor v;
    Shader::Maxwell::UnpackCbuf(v, insn);
    for (const auto& c : v.ir.calls) {
        std::printf("%s\n", c.c_str());
    }
    return 0;
}
"""


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="g++")
    args = parser.parse_args(argv)
    source = SRC.read_text(encoding="utf-8")
    unpack = block(source, "IR::F64 UnpackCbuf(TranslatorVisitor& v, u64 insn)")
    fixture = FIXTURE.replace("@@UNPACK_CBUF@@", unpack)
    vk = ROOT / "gpu" / "vk"
    with tempfile.TemporaryDirectory(prefix="f2i-cbuf-lower-word-") as tmp:
        tmp = Path(tmp)
        cpp, exe = tmp / "fixture.cpp", tmp / "fixture.exe"
        cpp.write_text(fixture, encoding="utf-8")
        r = subprocess.run([args.cxx, "-std=c++20", "-O1",
                            "-I" + str(vk / "compat"), "-I" + str(vk / "eden"), str(cpp),
                            "-o", str(exe)],
                           capture_output=True, text=True, timeout=600)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the fixture did not build")
        # The fixture calls UnpackCbuf directly with the offset and binding fields set
        # (offset=2, binding=1; the rounding bits are 0 and the fixture never dispatches
        # F2I_cbuf). The low word is at byte offset 8 and the high word at byte 12.
        insn = "17181966336"   # offset=2 (bit 21), binding=1 (bit 34): byte offset 8, low at 8, high at 12
        r = subprocess.run([str(exe), insn], capture_output=True, text=True, timeout=30)
        if r.returncode:
            print(r.stdout + r.stderr)
            raise SystemExit("FAIL: the fixture stopped")
        calls = [line for line in r.stdout.splitlines() if line]
        cbuf_calls = [c for c in calls if c.startswith("GetCbuf:")]
        composite_calls = [c for c in calls if c.startswith("CompositeConstruct:")]
        if len(cbuf_calls) != 2:
            raise SystemExit("FAIL: UnpackCbuf must read both constant buffer words "
                             "(two GetCbuf), got %d: %s" % (len(cbuf_calls), cbuf_calls))
        offsets = sorted(int(c.split("offset=")[1]) for c in cbuf_calls)
        if offsets != [8, 12]:
            raise SystemExit("FAIL: the two words must be read at byte offsets 8 (low) and 12 "
                             "(high), got %s" % offsets)
        # A nonzero binding: both reads must carry it, so a regression that dropped
        # the binding or read it from the wrong field would be caught here.
        bindings = [c.split("binding=")[1].split(":")[0] for c in cbuf_calls]
        if bindings != ["1", "1"]:
            raise SystemExit("FAIL: both GetCbuf reads must use binding 1, got %s" % bindings)
        # The low word must come from the buffer, not be a hardcoded 0.
        # The low lane must be the word read at byte offset 8 and the high lane the word
        # read at byte offset 12 (the stand-in returns the byte offset as the word's value,
        # so a swapped CompositeConstruct would put 12 in the low lane and be caught here).
        if not any("lo=2:loimm=8" in c and "hi=2:hiimm=12" in c for c in composite_calls):
            raise SystemExit("FAIL: the low lane must be the word from byte offset 8 and the high "
                             "lane the word from byte offset 12: %s" % composite_calls)
        print("two GetCbuf at offsets %s, low word from the buffer" % offsets)
    print("PASS: F2I_cbuf F64 reads both constant buffer words")
    return 0


class F2iCbufLowerWord(unittest.TestCase):
    def test_f2i_cbuf_f64_reads_both_words(self):
        cxx = os.environ.get("CXX", "")
        cxx = cxx if cxx else (shutil.which("clang++") or shutil.which("g++"))
        if not cxx:
            self.skipTest("needs a C++ compiler (CXX, clang++ or g++)")
        main(["--cxx", cxx])


if __name__ == "__main__":
    sys.exit(main())
