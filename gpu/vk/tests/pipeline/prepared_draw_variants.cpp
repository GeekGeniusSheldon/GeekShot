// A portable state resolves the standard program. Prepare the alternate draw too, and let Create load both.
#include "check.h"
#include "std_all.h"

namespace {
using VkPrimitiveTopology = int;
struct Program { uint64_t key; bool layout = true; };
struct State { int topo = 3; };
struct Signature { int vattr = 0, color_types = 0; };
uint64_t program_created_key(uint64_t serial, int, int) { return serial; }
[[maybe_unused]] uint64_t turf_program_key(uint64_t key, bool actor) { return actor ? key + 1 : key; }

std::vector<uint64_t> at_create(bool mesh, bool kept) {
    const struct { bool mesh; } made{mesh};
    const struct { uint64_t serial; } prog{17};
    const Signature index_signatures[2]{};
    std::unordered_set<uint64_t> index_kept{17}, index_notes{17, 18};
    if (kept) index_kept.insert(18);
    std::vector<uint64_t> keys;
    (void)made;
#include "cut/prepared_create_keys.inc"
    return keys;
}

TEST_CASE("Create queues each kept turf layout once, only for mesh programs") {
    CHECK(at_create(true, true) == std::vector<uint64_t>({17, 18}));
    CHECK(at_create(true, false) == std::vector<uint64_t>({17}));
    CHECK(at_create(false, true) == std::vector<uint64_t>({17}));
}

TEST_CASE("the original and specialized programs get distinct notes for the same resolved state") {
    const Program stock{17}, alternate{18};
    const Program* p = &stock;
    const State r{};
    const int state = 0, *s = &state, at = 0;
    const bool rgba16f = true;
    bool rgba16f_note_failed = false;
    size_t added = 0, rgba16f_noted = 0;
    std::vector<uint64_t> notes;
    const auto ensure_layout = [](Program&) {};
    const auto pipeline_topology = [](const Program&, int t) { return t; };
    const auto pipeline_key = [](const Program& prog, int, int, int) { return prog.key; };
    const auto pipeline_note = [&](uint64_t key, const Program& prog, int, int, int, void*, bool* recorded) {
        CHECK(key == prog.key);
        notes.push_back(key);
        if (recorded) *recorded = true;
        return true;
    };
    [[maybe_unused]] const auto specialized = [&](const Program&, const State&) { return &alternate; };
#include "cut/prepared_draw_notes.inc"
    CHECK(notes == std::vector<uint64_t>({17, 18}));
    CHECK(added == 2);
    CHECK(rgba16f_noted == 1);
    CHECK_FALSE(rgba16f_note_failed);
}
} // namespace
