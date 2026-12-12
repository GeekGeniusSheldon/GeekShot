// The ocarina's note icons follow the Controls tab's Ocarina controls row (kingo's #1303): host/prompts.c texture_runs (cut,
// note_icons.c) chooses with Switch 2 the notes of each button's bound input, with N64 / GameCube the A button's input for
// the low D and the arrows; the builder writes the flags it reads, and the start's file and the live writes follow the row.
#include "check.h"
#include "source_text.h"

#include <cstdint>
#include <vector>

extern "C" int note_icon_chosen(const uint8_t (*entries)[4], const uint32_t* offs, int n, const int* bind, int n64, uint32_t off);
extern "C" int sw_count(void);
extern "C" int sw_a(void);

enum : uint8_t { SW_A = 0, SW_L = 6, SW_R = 7, SOUTH = 0, EAST = 1, LSHOULDER = 9, RSHOULDER = 10, ALWAYS = 0xFF };
// (button, pad input, flags as a u16): what textures.rs writes for a face, in its order; each with its run's offset
static const uint8_t kEntries[][4] = {{SW_L, LSHOULDER, 1, 0}, {SW_L, RSHOULDER, 1, 0}, {SW_R, RSHOULDER, 1, 0},   // (Switch 2's notes)
                                      {SW_A, SOUTH, 2, 0}, {SW_A, EAST, 2, 0}, {ALWAYS, 0, 2, 0},   // (low D on A's input, the arrows)
                                      {SW_A, SOUTH, 0, 0}, {ALWAYS, 0, 0, 0}};   // (a letter on A's input; the controller picture)
static const uint32_t kOffs[] = {100, 101, 102, 200, 201, 202, 300, 301};

TEST_CASE("the note icons follow the Ocarina controls row") {
    REQUIRE(sw_a() == SW_A);
    std::vector<int> bind(sw_count(), -1);
    bind[SW_A] = SOUTH, bind[SW_L] = LSHOULDER, bind[SW_R] = RSHOULDER;
    const auto chosen = [&](int n64, uint32_t off) { return note_icon_chosen(kEntries, kOffs, 8, bind.data(), n64, off) != 0; };
    // (Switch 2: each note its button's bound input, none of the N64's; the rest as before)
    CHECK((chosen(0, 100) && !chosen(0, 101) && chosen(0, 102)));
    CHECK((!chosen(0, 200) && !chosen(0, 201) && !chosen(0, 202)));
    CHECK((chosen(0, 300) && chosen(0, 301)));
    // (N64 / GameCube: the A button's input for the low D, the arrows; none of the Switch 2's notes)
    CHECK((!chosen(1, 100) && !chosen(1, 102)));
    CHECK((chosen(1, 200) && !chosen(1, 201) && chosen(1, 202)));
    CHECK((chosen(1, 300) && chosen(1, 301)));
    bind[SW_A] = EAST;   // (A on the east input, a Nintendo layout: its icon for the low D)
    CHECK((!chosen(1, 200) && chosen(1, 201)));
}
