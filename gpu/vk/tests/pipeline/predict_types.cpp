// The prediction (vk_predict.cpp, cut) leaves out pipelines no draw can ask for: a candidate whose types differ from what the
// module declares (Locations, spirv_locations, types_fit on hand-made SPIR-V); the signature fallback picks the most common
// class that fits; predict_run builds each key once and finds the programs read in already.
#include "check.h"
#include "source_text.h"
#include <cstddef>
#include "std_all.h"
#include <utility>
namespace Shader {
enum class AttributeType : uint8_t { Float, SignedInt, UnsignedInt, SignedScaled, UnsignedScaled, Disabled };
}
#include "cut/predict_locations.inc"
#include "cut/predict_types_fit.inc"
using Class = std::vector<uint32_t>;
#include "cut/predict_seen.inc"
static uint32_t op(uint32_t code, uint32_t n) { return n << 16 | code; }
TEST_CASE("a module's locations, the types they fit, the candidates") {
    std::vector<uint32_t> w = {0x07230203, 0x10000, 0, 30, 0};
    const auto add = [&](std::initializer_list<uint32_t> words) { w.insert(w.end(), words); };
    add({op(71, 4), 20, 30, 0}); add({op(71, 4), 21, 30, 6}); add({op(71, 4), 22, 30, 7});
    add({op(71, 4), 23, 30, 0}); add({op(71, 4), 24, 30, 1}); add({op(71, 4), 25, 30, 3});
    add({op(22, 3), 1, 32});            // float
    add({op(21, 4), 2, 32, 0});         // uint
    add({op(21, 4), 3, 32, 1});         // int
    add({op(23, 4), 4, 1, 4}); add({op(23, 4), 5, 2, 4}); add({op(23, 4), 6, 3, 4});
    add({op(43, 4), 2, 11, 2});         // (a constant: not a type)
    add({op(28, 4), 12, 4, 11});        // float vec4[2]
    add({op(32, 4), 7, 1, 4}); add({op(32, 4), 8, 1, 5}); add({op(32, 4), 9, 1, 6});
    add({op(32, 4), 10, 3, 5}); add({op(32, 4), 13, 3, 4}); add({op(32, 4), 14, 3, 12});
    add({op(59, 4), 7, 20, 1}); add({op(59, 4), 8, 21, 1}); add({op(59, 4), 9, 22, 1});
    add({op(59, 4), 10, 23, 3}); add({op(59, 4), 13, 24, 3}); add({op(59, 4), 14, 25, 3});
    add({op(59, 4), 7, 26, 1});         // (an input without a location: a built-in)
    const Locations in = spirv_locations(w, 1), out = spirv_locations(w, 3);
    CHECK(in.mask == (1u | 1u << 6 | 1u << 7));
    CHECK(in.ints == (1u << 6 | 1u << 7));
    CHECK(in.sign == 1u << 7);
    CHECK(out.mask == (1u | 2u | 8u));
    CHECK((out.ints == 1u && out.sign == 0));
    using T = Shader::AttributeType;
    const auto types = [](std::initializer_list<std::pair<int, T>> at) {
        std::vector<uint8_t> t(16, (uint8_t)T::Float);
        for (const auto& [i, type] : at) t[i] = (uint8_t)type;
        return t;
    };
    std::vector<uint8_t> t = types({{6, T::UnsignedInt}, {7, T::SignedInt}});
    CHECK(types_fit(in, in.mask, t.data(), 16));
    t = types({{7, T::SignedInt}});                                   // (float bone indices, the module reads unsigned ones)
    CHECK(!types_fit(in, in.mask, t.data(), 16));
    t = types({{6, T::UnsignedInt}, {7, T::UnsignedInt}});            // (the other signedness)
    CHECK(!types_fit(in, in.mask, t.data(), 16));
    t = types({{0, T::UnsignedInt}, {6, T::UnsignedInt}, {7, T::SignedInt}});   // (an integer where it reads a float)
    CHECK(!types_fit(in, in.mask, t.data(), 16));
    t = types({{6, T::UnsignedScaled}, {7, T::SignedScaled}});
    CHECK(types_fit(in, in.mask, t.data(), 16));
    t = types({{0, T::SignedScaled}, {6, T::UnsignedInt}, {7, T::SignedInt}});   // (scaled where it reads a float)
    CHECK(!types_fit(in, in.mask, t.data(), 16));
    t = types({{6, T::SignedScaled}, {7, T::SignedInt}});                         // (scaled of the other signedness)
    CHECK(!types_fit(in, in.mask, t.data(), 16));
    t = types({{3, T::UnsignedInt}, {6, T::UnsignedInt}, {7, T::SignedInt}});   // (a location it does not read)
    CHECK(types_fit(in, in.mask, t.data(), 16));
    uint8_t o[8]{(uint8_t)T::UnsignedInt};
    CHECK(types_fit(out, out.mask, o, 8));
    o[0] = (uint8_t)T::Float;                                          // (a float target for an integer output)
    CHECK(!types_fit(out, out.mask, o, 8));
    o[0] = (uint8_t)T::UnsignedInt, o[1] = (uint8_t)T::SignedInt;      // (an integer target for a float output)
    CHECK(!types_fit(out, out.mask, o, 8));
    std::vector<uint32_t> cut(w.begin(), w.begin() + 12);             // (a cut module: what was read)
    cut.push_back(op(59, 9));
    (void)spirv_locations(cut, 1);
    Seen sig, exact;
    const Class common{1, 6, 2}, rare{1, 6, 1}, other{3};
    for (uint64_t k = 0; k < 3; k++) sig.add(common, {k, 0});
    sig.add(rare, {9, 0});
    const auto only = [](const Class& want) { return [want](const Class& c) { return c == want; }; };
    const auto all = [](const Class&) { return true; };
    const auto none = [](const Class&) { return false; };
    CHECK(candidates(nullptr, &sig, all) == std::vector<Class>{common});
    CHECK(candidates(nullptr, &sig, only(rare)) == std::vector<Class>{rare});
    CHECK(candidates(nullptr, &sig, none).empty());
    CHECK(candidates(nullptr, nullptr, all).empty());
    exact.add(other, {5, 0}), exact.add(common, {5, 1});
    CHECK(candidates(&exact, &sig, none) == (std::vector<Class>{other, common}));   // (an exact module's: all, filtered after)
}

TEST_CASE("the prediction filters its candidates by their types, builds each key once and finds the programs read in") {
    const std::string decide = src_block(read_repo_file("gpu/vk/vk_predict.cpp"), "std::vector<std::unique_ptr<PipeNote>> predict_pipelines(");
    for (const char* need : {"types_fit(f.vs_in, f.vs_locs", "types_fit(f.fs_out, f.fs_locs", "vertex_fits(f, *vdonor.at(v))", "output_fits(f, *odonor.at(o))",
                             "counts.notes_unfit +=", "candidates(vx, vs, vfit)", "candidates(fx, fs, ofit)",
                             "(vc0.size() - std::min(vc0.size(), vc.size())) * oc0.size()", "attribute_type_of(", "note_color_types("})
        CHECK_MESSAGE(src_has(decide, need), need);
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), run = src_block(draw, "void predict_run(");
    CHECK(src_has(run, "built.insert(mix(pipeline_key("));   // (per program key, not per borrowed record)
    CHECK(src_at(run, "std::unordered_set<uint64_t> built;") < src_at(run, "program_cache_borrow("));
    CHECK((src_has(draw, "void note_color_types(const PipeNote& n, uint8_t types[8])") && src_has(draw, "color_types_of(note_targets(n), types)")));
    const std::string load = src_block(read_repo_file("gpu/vk/vk_progcache.cpp"),
                                       "void program_cache_load(uint64_t key, std::vector<std::unique_ptr<Program>>& variants, bool keep) {");
    const std::string keep = load.substr(src_at(load, "if (keep)"));
    CHECK(src_has(keep.substr(0, src_at(keep, "} else {")), "disk_taken.find(key)"));   // (67,106 predicted, 65,449 made)
}
