// SPDX-License-Identifier: GPL-3.0-or-later
// The recipe of a base colour (rt_roles_spirv.h has the account of what it is and how it is found): its nodes, samples, coordinates, cones
// and the Roles structure roles_find fills. Nothing of Vulkan here. Split from rt_roles_spirv.h, which includes it, so that no file is
// larger than a reviewer can hold: rt_roles_types.h (this: what the recipe is), rt_roles_lift.h (how a module is read and lifted into
// it), rt_roles_spirv.h (where in a lit program it is found, and the entry point).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// (rt_refl_spirv.h's instruction table, shared as it is, nothing of that header changed; its unused variable glsl_seen is no fault
// of this header's, so a build that makes warnings errors is not stopped by it here)
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-variable"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#endif
#include "rt_refl_spirv.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace rt_roles_spirv {

constexpr uint32_t kNone = 0xffffffffu;
constexpr uint32_t kVersion = 1;
constexpr uint32_t kMaxDepth = 1500;       // (the lifting's recursion: a deeper cone is refused)
constexpr uint32_t kMaxNodes = 40000;      // (a recipe larger than this is refused)

enum class Reason : uint8_t {
    kFound = 0,
    kNotSpirv, kBroken, kNotFragment, kNotVertex, kNoNames,
    kNoLoop,            // (no loop with lighting accumulators: not a lit program)
    kNoAccumulators,    // (a loop, but no accumulator of the form acc + product)
    kNoDiffuse,         // (accumulators, but no triple with one channel-specific invariant factor)
    kOp,                // (an instruction the lifting does not know: detail = the opcode)
    kExtOp,             // (a GLSL.std.450 instruction it does not know: detail = its number)
    kInteger,           // (integer arithmetic on something that is not a literal: detail = the opcode)
    kType,              // (a value that is not a 32-bit scalar or a vector of them)
    kMemory,            // (a load from something that is not an input or a constant block)
    kDynamicIndex,      // (a constant block read at an index the module computes)
    kPhi,               // (a phi that is neither a loop-invariant carry nor the end of a diamond)
    kSampleShape,       // (a texture sample with operands the lifting does not know, or a descriptor with no name)
    kDepth, kSize,
    kCoordinate,        // (a texture's coordinate whose vertex-stage expression is not understood)
    kDiscard,           // (a discard whose condition is not one branch)
    kVertexStore,       // (the vertex stage's store of a varying is not one plain store)
    kNoMaterial,        // (the factor the lighting multiplies is made of per-pixel terms alone: no texture, vertex colour or draw colour)
    kCount
};
inline const char* reason_text(Reason r) {
    static const char* const text[] = {
        "found", "not SPIR-V", "a broken instruction", "not a fragment module", "not a vertex module", "the module has no names",
        "no lighting loop", "a loop with no accumulators", "no diffuse accumulators with a channel-specific factor",
        "an instruction the lifting does not know", "a GLSL.std.450 instruction the lifting does not know", "integer arithmetic",
        "a value of a type the lifting does not know", "a load from memory the lifting does not know", "a constant block read at a computed index",
        "a phi that is not a carry or a diamond's end", "a texture sample the lifting does not know", "an expression too deep",
        "a recipe too large", "a coordinate the vertex stage does not make plainly", "a discard the lifting does not know",
        "a varying the vertex stage does not store plainly", "a factor of per-pixel terms alone, with no material texture or colour"};
    return static_cast<size_t>(r) < sizeof text / sizeof *text ? text[static_cast<size_t>(r)] : "?";
}

enum class Kind : uint8_t { kLit, kConst, kVertex, kVarying, kFragCoord, kFrontFacing, kSample, kOp, kUnknown, kConstAt, kStorage, kTexSize, kTexLod, kBuiltin, kWave };
enum class Op : uint8_t {
    kNone, kAdd, kSub, kMul, kDiv, kRcp, kFma, kMin, kMax, kNeg, kAbs, kSqrt, kRsqrt, kExp2, kLog2, kPow, kFloor, kFract,
    kSelect,                                     // (a ? b : c: a is a value that is not 0)
    kLt, kLe, kGt, kGe, kEq, kNe,                // (comparisons: 1 or 0; `bits` 0: floats as C compares them, 1: unsigned words, 2: signed words, 3: floats, unordered (true on NaN),
                                                 //  4: floats, not-equal ordered (false on NaN))
    kAnd, kOr, kNot, kIsNan,
    kS2F, kU2F, kF2U, kF2S, kRoundEven, kTrunc, kCeil, kSin, kCos,        // (conversions and rounding; the words of an integer are its bits)
    kIAdd, kISub, kIMul, kShl, kShr, kBand, kBor, kBxor, kBnot, kBfx,    // (integer words: kBfx = unsigned bit-field extract of a at b, c bits)
    kSMin, kSMax, kUMin, kUMax,
    kDdx, kDdy, kFwidth, kUMsb,                                                 // (screen-space derivatives: per pixel; apply() has no value for them)
};

/// One node of the DAG. kLit: word = the literal's bits (a float; a bool is 1.0 or 0.0). kConst: block (the constant block's number)
/// and word (its 4-byte word). kVertex: loc, comp: the vertex stage's input attribute. kVarying: loc, comp: the fragment stage's input;
/// a = the vertex stage's expression for it (kNone when it was not asked for or is not understood). kFragCoord: comp. kSample: word =
/// kWave: what the subgroup's lanes make (a ballot of the active lanes, word = its component; "any lane": the translator's uniformity
/// helpers): a value of the wave, none of the hit. kBuiltin: the vertex stage's instance or vertex index (loc = the builtin's number, 43 or 42). kTexLod: the level of detail the
/// hardware picks for the sample word at comp 0 (clamped) or 1 (raw). kTexSize: the size of the texture word = cbuf << 16 | offset at the level a, channel comp. kConstAt: a word of constant block `block` at the word index node a (a table of the draw's own). kStorage: the same for the storage block
/// ssbo<block> (an address the draw's words make). The sample's index in Roles::samples, comp the channel. kOp: op, a, b, c, bits. kUnknown: an arm of a select that could not be lifted
/// (word = its index in Roles::unknowns): it is no fault while a select above it decides against it, and the refusal when it is not.
struct Node {
    Kind kind = Kind::kLit;
    Op op = Op::kNone;
    uint8_t comp = 0, bits = 0;
    uint16_t block = 0, loc = 0;
    uint32_t word = 0, a = kNone, b = kNone, c = kNone;
};

/// A texture sample: the descriptor (the texture at constant block `cbuf` + `offset`, as the module names it) and the coordinate's
/// components (nodes), and the explicit level when there is one
struct Sample {
    uint32_t cbuf = 0, offset = 0, lanes = 2, coord[3] = {kNone, kNone, kNone}, lod = kNone;
    uint32_t gather = 0;   // (0: a sample; 1 + c: a gather of channel c: the four texels' channel c, the node's comp their index)
};

/// A coefficient: lit * c_a * c_b (a constant block's words, each present or not)
struct Coef {
    float lit = 1.0f;
    bool has_a = false, has_b = false;
    uint16_t block_a = 0, block_b = 0;
    uint32_t word_a = 0, word_b = 0;
};

/// How a texture's coordinate is made. kVarying: the fragment stage reads it from a varying, and the vertex stage makes that varying
/// from attribute `attr` by u' = m0 u + m2 v + m4, v' = m1 u + m3 v + m5 (kIdentity: u' = u, v' = v; a Coef is 0 when it is absent
/// from the expression). kComputed: the fragment stage makes it (a node tree in Sample::coord). kInstanced: the vertex stage makes it
/// from the instance's record in a storage block (and the instance index): lifted, in Node::a of the varying, and not a matrix.
/// kUnknown: refused.
struct UvForm {
    enum Kind : uint8_t { kUnknown, kIdentity, kAffine, kComputed, kInstanced } kind = kUnknown;
    uint16_t attr = 0, varying = 0;
    bool present[6] = {false, false, false, false, false, false};
    Coef m[6];
};

struct Fail {
    Reason reason = Reason::kFound;
    uint32_t detail = 0;       // (the opcode, or the GLSL number, or the id)
    uint32_t id = 0;           // (the module's id the lifting stopped at)
    std::vector<uint32_t> path;   // (the ids it was lifting on the way there, the last ones: what a refusal's cone looked like)
    bool failed() const { return reason != Reason::kFound; }
};

/// What a tree is made of (roles_classify): the evaluator's view of a cone of nodes
struct Cone {
    uint32_t nodes = 0, selects = 0, gates = 0;   // (gates: selects whose condition is made of constant words and literals alone: a draw decides)
    std::vector<uint32_t> samples;                // (the samples' indices)
    std::vector<uint16_t> vertex_data;            // (varyings read as values that are one vertex attribute itself: locations)
    std::vector<uint16_t> derived;                // (varyings read as values that the vertex stage computes, or that were not understood)
    std::vector<uint16_t> coord_varyings;         // (varyings that only make a sample's coordinate)
    uint32_t blocks = 0;                          // (bit b: a word of constant block b is read)
    uint32_t sizes = 0;                           // (texture size queries)
    bool derivatives = false;                     // (a screen-space derivative is read)
    bool wave = false;                            // (a value of the subgroup's lanes is read: a ballot, a vote)
    uint32_t tables = 0, storage = 0;             // (reads of a constant block at a computed index; bit b: storage block ssbo<b> is read)
    bool frag_coord = false, front_facing = false;   // (the fragment position, the front-facing flag is read)
    bool computed_coord = false;                  // (a sample's coordinate is made by the fragment stage, not a varying pair)
    uint32_t unknown = kNone;                     // (an arm that could not be lifted and was not decided against: its index in Roles::unknowns)
};

/// What roles_find says of a program
struct Roles {
    Fail fail;                                 // (what stopped the whole recipe: the base colour, or a coordinate of its textures)
    std::vector<Node> nodes;
    std::vector<Sample> samples;
    std::vector<UvForm> uv;                    // (per sample: how its coordinate is made)
    std::vector<Fail> unknowns;                // (what each kUnknown node stands for)
    // the base colour: the diffuse accumulators' channel-specific invariant factor, per channel (nodes; kNone when not lifted),
    // with the module's ids they were lifted from, and the other invariant factors of those accumulators (their product, a node)
    uint32_t albedo[3] = {kNone, kNone, kNone};
    uint32_t albedo_id[3] = {0, 0, 0};
    uint32_t scale = kNone;
    uint32_t scale_ids = 0;                    // (how many invariant factors besides the literals make `scale`)
    bool pi_factor = false;                    // (the accumulators had the 1/pi factor: the best sign that this is the diffuse term)
    uint32_t accumulators = 0;                 // (how many accumulators the loops have)
    bool keep_map = false;                     // (set by the caller: keep which node each module id and lane was lifted to, for a checker)
    std::vector<std::array<uint32_t, 3>> id_map, vertex_id_map;   // (id, lane, node), of the fragment stage's module and of the vertex stage's
    bool channels_known = false;               // (the three channels are in r, g, b order by the sun's colour words; else the header's order, a guess)
    uint32_t loop_label = 0;                   // (the module's label of the header of the loop whose accumulators gave the base colour)
    // the discard
    uint32_t kills = 0;                        // (how many discards the stage has)
    Fail discard_fail;                         // (why the discard's condition is not lifted, when it is not)
    uint32_t discard = kNone;                  // (node: 1 when the fragment is discarded)
    uint32_t alpha_sample = kNone, alpha_comp = 0, alpha_ref = kNone;   // (the discard compares this sample's channel with this node)
    Op alpha_cmp = Op::kNone;
    // the normal map: the sample whose x and y go through 2 x - 1 (plain: with -1 literally), and whether another does too
    uint32_t normal_sample = kNone, normal_others = 0;
    bool normal_plain = false;
    // what the vertex stage said, per fragment varying (the counts of varyings that were and were not understood)
    uint32_t varyings_read = 0, varyings_refused = 0;
    uint32_t skipped_loops = 0;                // (diamonds the base colour passes where the game's overlay loop is skipped: its value without the loop)
    Fail vertex_fail;
    Cone albedo_cone, albedo_dry, discard_cone;   // (albedo_dry: the same with every gate (a select on the draw's words) decided as words of 0 decide it)
};

}   // namespace rt_roles_spirv
