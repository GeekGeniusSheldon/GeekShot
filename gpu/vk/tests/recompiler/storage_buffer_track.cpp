// The storage buffer pass's base search (Track) takes no constant buffer word that only a truth value leads to: Gerudo
// Valley's far rock wall (mesh cddf4f2cc7c3d037) built its probe index with a select whose condition compares c0[0x790],
// and the search took that word for the base and read the probes through the vertex buffer. Track, BreadthFirstSearch and
// the pass's small structs are cut from the sources and run over a stand-in IR.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <queue>
#include <type_traits>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include "check.h"
#include <boost/container/small_vector.hpp>
using u32 = std::uint32_t;
using u64 = std::uint64_t;
namespace Common {
template <typename T> constexpr bool IsAligned(T value, std::size_t alignment) { return (value & (alignment - 1)) == 0; }
}
namespace Shader::IR {   // (a stand-in for the IR: what Track and BreadthFirstSearch use of it)
enum class Opcode { GetCbufU32, GetCbufU32x2, IAdd32, IMul32, ShiftLeftLogical32, SelectU32, ULessThan, IEqual, LogicalNot,
                    LoadGlobal32, LoadGlobal64, CompositeExtractU32x2, BitFieldUExtract, Phi };
enum class Type { Void, U1, U32, U64 };
class Inst;
class Value {
public:
    Value() = default;
    Value(Inst* i) : inst_{i} {}
    explicit Value(u32 v) : imm_{true}, value_{v} {}
    bool IsImmediate() const { return imm_; }
    Inst* InstRecursive() const { return inst_; }
    u32 U32() const { return value_; }
private:
    Inst* inst_{};
    bool imm_{};
    u32 value_{};
};
using U32 = Value;
class Inst {
public:
    Inst(Opcode op, Type type, std::vector<Value> args) : op_{op}, type_{type}, args_{std::move(args)} {}
    Opcode GetOpcode() const { return op_; }
    IR::Type Type() const { return type_; }
    std::size_t NumArgs() const { return args_.size(); }
    Value Arg(std::size_t i) const { return args_[i]; }
private:
    Opcode op_;
    IR::Type type_;
    std::vector<Value> args_;
};
#include "cut/sbt_bfs.inc"

}   // namespace Shader::IR
namespace Shader::Optimization {
namespace IR = Shader::IR;
bool IsGlobalMemory(const IR::Inst& inst) {
    return inst.GetOpcode() == IR::Opcode::LoadGlobal32 || inst.GetOpcode() == IR::Opcode::LoadGlobal64;
}
#include "cut/sbt_storage_buffer_addr.inc"
;
#include "cut/sbt_bias.inc"
;
#include "cut/sbt_meets_bias.inc"
#include "cut/sbt_track.inc"

}   // namespace Shader::Optimization
using namespace Shader;
using Op = IR::Opcode;
using Ty = IR::Type;
static std::vector<std::unique_ptr<IR::Inst>> pool;
static IR::Inst* mk(Op op, Ty type, std::vector<IR::Value> args) {
    pool.push_back(std::make_unique<IR::Inst>(op, type, std::move(args)));
    return pool.back().get();
}
static IR::Value imm(u32 v) { return IR::Value{v}; }
static IR::Inst* cbuf(u32 index, u32 offset) { return mk(Op::GetCbufU32, Ty::U32, {imm(index), imm(offset)}); }
static IR::Inst* add(IR::Value a, IR::Value b) { return mk(Op::IAdd32, Ty::U32, {a, b}); }
TEST_CASE("the storage buffer search takes no base that only a truth value leads to") {
    using Optimization::Track;
    // the pointer: read from the probe pointer table (a global load at c0[0x780] + 24), not a constant buffer word
    IR::Inst* const table{mk(Op::LoadGlobal64, Ty::U64, {add(cbuf(0, 0x780), imm(24))})};
    IR::Inst* const pointer{mk(Op::CompositeExtractU32x2, Ty::U32, {table, imm(0)})};
    IR::Inst* const vertex{mk(Op::LoadGlobal32, Ty::U32, {add(cbuf(0, 0x790), imm(88))})};   // (a vertex record field)
    {   // the wall: index = select(c0[0x790] < v, v * 16, v): the comparison's word is not the base
        IR::Inst* const below{mk(Op::ULessThan, Ty::U1, {cbuf(0, 0x790), vertex})};
        IR::Inst* const scaled{mk(Op::IMul32, Ty::U32, {vertex, imm(16)})};
        IR::Inst* const index{mk(Op::SelectU32, Ty::U32, {below, scaled, vertex})};
        IR::Inst* const address{add(index, pointer)};
        CHECK_UNARY(!Track(IR::Value{address}, nullptr));
        CHECK_UNARY(!Track(IR::Value{address}, nullptr, true));
        // through a select's condition two deep, and a negation of it: the same
        IR::Inst* const same{mk(Op::IEqual, Ty::U1, {mk(Op::BitFieldUExtract, Ty::U32, {cbuf(0, 0x790), imm(0), imm(8)}), imm(0)})};
        IR::Inst* const notsame{mk(Op::LogicalNot, Ty::U1, {same})};
        IR::Inst* const deep{add(mk(Op::SelectU32, Ty::U32, {notsame, imm(4), imm(8)}), pointer)};
        CHECK_UNARY(!Track(IR::Value{deep}, nullptr));
    }
    {   // still tracked: a constant buffer word summed into the address, beside a selected index
        IR::Inst* const below{mk(Op::ULessThan, Ty::U1, {cbuf(0, 0x7a0), vertex})};
        IR::Inst* const index{mk(Op::SelectU32, Ty::U32, {below, vertex, imm(0)})};
        const auto found{Track(IR::Value{add(cbuf(0, 0x790), index)}, nullptr)};
        CHECK_UNARY(found && found->index == 0 && found->offset == 0x790);
    }
    {   // still tracked: a select between two constant buffer pointers (its values, not its condition)
        IR::Inst* const below{mk(Op::ULessThan, Ty::U1, {cbuf(0, 0x7a0), vertex})};
        IR::Inst* const either{mk(Op::SelectU32, Ty::U32, {below, cbuf(0, 0x790), cbuf(0, 0x790)})};
        const auto found{Track(IR::Value{add(either, imm(64))}, nullptr)};
        CHECK_UNARY(found && found->offset == 0x790);
    }
    {   // and, as before, a pointer loaded from memory is not followed back to its own descriptor
        CHECK_UNARY(!Track(IR::Value{add(pointer, imm(64))}, nullptr));
    }
}
