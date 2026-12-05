// SPDX-License-Identifier: GPL-3.0-or-later
// What a fragment program EMITS, as a recipe: the types of rt_emit_spirv.h's analysis (the account of what emission is and how it is found
// is there). Nothing of Vulkan here. The nodes, samples and the module reading are rt_roles_spirv.h's (included, not changed): the
// emission's colour is a tree of the same kind of nodes, in the same Roles container.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "rt_roles_spirv.h"

namespace rt_emit_spirv {

namespace rr = rt_roles_spirv;
constexpr uint32_t kNone = rr::kNone;
constexpr uint32_t kVersion = 1;

/// What the analysis says of a program
enum class Verdict : uint8_t {
    kRefused,   // (the colour could not be lifted: `why` and `fail` say what stopped it)
    kNone,      // (a lit program: with every light's term 0 its colour is 0)
    kLiteral,   // (a lit program: with the lights off its colour is a constant of the program's own, no draw word, texture or vertex data: a floor, not an emitter)
    kEmits,     // (a lit program: with the lights off its colour is E, which depends on the draw)
    kUnlit,     // (no lighting loop: the colour is the whole output tree, nothing taken out)
};
inline const char* verdict_text(Verdict v) {
    static const char* const t[] = {"refused", "none", "literal", "emits", "unlit"};
    return t[static_cast<size_t>(v)];
}

/// What E is, of a lit program that has one: kSolid: a draw word of the material block (c5) switches it off and nothing per pixel is in it, an
/// emission (a glowing texture, a tint, an intensity); kPixel: the same, with a per-pixel factor (a falloff from a point, a normal's cosine, a rim);
/// kResidue: no material word switches it off (fog and atmosphere, a volume's march, baked light that no lamp or probe gives: not emission)
enum class Cls : uint8_t { kNone, kSolid, kPixel, kResidue };
inline const char* cls_text(Cls c) {
    static const char* const t[] = {"none", "solid", "pixel", "residue"};
    return t[static_cast<size_t>(c)];
}
/// The light block's word that scales the emission (not a light: the dark evaluation keeps it as a draw's word; rt_emit_spirv.h Dark::scale_word)
constexpr uint32_t kEmissionScaleWord = 225;
constexpr uint32_t kMaterialBlock = 5;   // (the constant block of the draw's material words: lit programs read it as c5)

/// How E (or an unlit colour) depends on the pixel: kSolid: draw words, per-vertex data and textures at coordinates the vertex stage makes;
/// kView: also a varying the vertex stage derives (a normal, a view vector: a rim); kScreen: also the fragment position, a derivative, the
/// front-facing flag or a texture at a screen coordinate (fog, a depth term, a screen-space buffer)
enum class Dep : uint8_t { kSolid, kView, kScreen };
inline const char* dep_text(Dep d) { return d == Dep::kSolid ? "solid" : d == Dep::kView ? "view" : "screen"; }

/// A texture channel's part in E: a mask (the same channel in every colour channel: a scalar factor), a colour (colour channel c reads its own
/// channel c), or neither of these
enum class TexRole : uint8_t { kMask, kColour, kMixed };
inline const char* role_text(TexRole r) { return r == TexRole::kMask ? "mask" : r == TexRole::kColour ? "colour" : "mixed"; }

struct TexUse {
    uint32_t sample = 0, cbuf = 0, offset = 0;   // (Roles::samples' index, and the descriptor c<cbuf> + offset)
    uint32_t chans[3] = {0, 0, 0};               // (per colour channel: the bits of the texture's channels E's tree reads)
    TexRole role = TexRole::kMixed;
    bool screen = false;                         // (the coordinate is made from the fragment position)
    bool volume = false;                         // (a three-component coordinate: a cube or a volume)
};

/// A word of a constant block (the draw's)
struct Word {
    uint16_t block = 0;
    uint32_t word = 0;
    bool operator<(const Word& o) const { return block != o.block ? block < o.block : word < o.word; }
    bool operator==(const Word& o) const { return block == o.block && word == o.word; }
};

/// What E is made of
struct Leaves {
    std::vector<Word> words;                 // (the draw's words in the tree, sorted)
    std::vector<uint16_t> tables;            // (blocks read at an index the program computes: the colour table)
    std::vector<uint16_t> storage;           // (storage blocks read: per-instance data)
    std::vector<uint16_t> attrs;             // (vertex attributes used as values)
    std::vector<uint16_t> derived;           // (varyings the vertex stage derives)
    std::vector<TexUse> tex;
    bool frag_coord = false, front = false, derivatives = false, wave = false, instance_index = false, unknown = false;
    uint32_t nodes = 0;
};

/// A point the program's tree measures a distance from: three consecutive words of a constant block, each subtracted from something the
/// vertices or pixels make (the lanterns' glow: c5[56..58])
struct Point {
    bool found = false;
    uint16_t block = 0;
    uint32_t word = 0;   // (the first of three)
};

struct Emission {
    rr::Roles roles;                          // (nodes, samples, unknowns and the varyings' vertex expressions: the container of all the trees)
    Verdict verdict = Verdict::kRefused;
    rr::Reason why = rr::Reason::kFound;      // (the refusal's reason when verdict is kRefused)
    rr::Fail fail;
    bool lit = false;
    std::string light_block;                  // (the constant block that holds the lights, "c6" in most programs; empty when the program has no lamp loop: rt_emit_spirv.h's find_light_block)
    uint32_t loops = 0, accumulators = 0;     // (lighting loops and their accumulators: each phi's value is 0 in the dark)
    uint32_t zero_ids = 0;                    // (module ids the dark evaluation knew to be 0: the light's sources and what only they make)
    uint32_t outputs = 0;                     // (colour attachments the fragment stage writes)
    uint32_t colour[3] = {kNone, kNone, kNone};   // (E's nodes per colour channel; the whole colour for an unlit program)
    uint32_t alpha = kNone;                   // (the output's alpha, simplified like the colour: kNone when the program stores no alpha that is not a literal; a blend's weight)
    uint32_t alpha_read = 0;                  // (the output's alpha is not a literal)
    Leaves leaves;
    Dep dep = Dep::kSolid;
    Cls cls = Cls::kNone;
    Point point;
    std::vector<Word> kills;                  // (words whose value 0 makes E 0, whatever the rest is)
    bool gated = false;                       // (a word of the material block is among `kills`)
    std::vector<Word> factors;                // (words that multiply E as a whole: on its product spine)
    bool hdr_literal = false;                 // (a literal above 1 is in the tree)
    uint64_t shape = 0;                       // (a hash of the tree's shape, constants and textures abstracted: the family's key)
    std::string family;                       // (the family's short name: rt_emit_class.h)
    std::string shape_text;                   // (the shape, as text, cut to 240 characters)
};

}   // namespace rt_emit_spirv
