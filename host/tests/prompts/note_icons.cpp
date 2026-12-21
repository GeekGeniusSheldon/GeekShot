// The ocarina's note icons follow the inputs that play the notes: host/prompts.c texture_runs and note_binds (cut,
// note_icons.c) choose each note's picture by its Ocarina note row's input in the column the face shows (a pad input on a
// pad face, a way of the right stick among them: its disc; a key on the keyboard face), else by its Switch button's; the
// other pictures (a letter, the controller) by the buttons alone, whatever the rows.
#include "check.h"

#include <cstdint>
#include <vector>

extern "C" int note_icon_chosen(const uint8_t (*entries)[4], const uint32_t* offs, int n, const int* bind, int face, uint32_t off);
extern "C" int n64_a_built_in(const uint8_t (*entries)[4], const uint32_t* offs, int n, int cut);
extern "C" int n64_a_after_runs(int input);
extern "C" void set_keyboard_textures(int on);
extern "C" int sw_count(void);
extern "C" int binds_count(void);
extern "C" int note_row_pad(void);
extern "C" int note_row_key(void);

enum : uint8_t { SW_A = 0, SW_L = 6, SW_R = 7, SOUTH = 0, EAST = 1, LSHOULDER = 9, RSHOULDER = 10, RS_UP = 26, RS_DOWN = 27,
                 N64_A = 30, ALWAYS = 0xFF };
enum { ROW_L = 0, ROW_R = 1, ROW_A = 2, XBOX = 1, KEYBOARD = 5 };
// (button, pad input, flags as a u16): what textures.rs writes for a pad face, in its order; each with its run's offset
static const uint8_t kPad[][4] = {{SW_L, LSHOULDER, 1, 0}, {SW_L, RSHOULDER, 1, 0}, {SW_R, RSHOULDER, 1, 0},   // (the notes)
                                  {SW_L, RS_UP, 1, 0}, {SW_R, RS_DOWN, 1, 0},                                 // (discs)
                                  {SW_A, SOUTH, 0, 0}, {ALWAYS, 0, 0, 0}};   // (a letter on A's input; the controller picture)
static const uint32_t kPadOffs[] = {100, 101, 102, 103, 104, 300, 301};
// (the keyboard face's: the notes by key)
static const uint8_t kKeys[][4] = {{SW_L, 'F', 1, 0}, {SW_L, 'J', 1, 0}};
static const uint32_t kKeyOffs[] = {400, 401};

TEST_CASE("the note icons follow the note rows, column by column") {
    std::vector<int> bind(binds_count(), 0);
    for (int r = 0; r < 5; r++) bind[note_row_pad() + r] = -1;
    bind[SW_A] = SOUTH, bind[SW_L] = LSHOULDER, bind[SW_R] = RSHOULDER;
    bind[sw_count() + SW_L] = 'F';
    const auto pad = [&](uint32_t off) { return note_icon_chosen(kPad, kPadOffs, 7, bind.data(), XBOX, off) != 0; };
    const auto key = [&](uint32_t off) { return note_icon_chosen(kKeys, kKeyOffs, 2, bind.data(), KEYBOARD, off) != 0; };
    // (no row set: each note its button's input, no disc; the rest as bound)
    CHECK((pad(100) && !pad(101) && pad(102) && !pad(103) && !pad(104)));
    CHECK((pad(300) && pad(301)));
    CHECK((key(400) && !key(401)));
    // (the L row on the right stick's up, the R row on its down: their discs, not their buttons' inputs)
    bind[note_row_pad() + ROW_L] = RS_UP, bind[note_row_pad() + ROW_R] = RS_DOWN;
    CHECK((!pad(100) && pad(103) && !pad(102) && pad(104)));
    CHECK((key(400) && !key(401)));   // (the keyboard face: L's row has no key, so L's key plays it)
    // (the A row on another input: A's letter still follows the A button)
    bind[note_row_pad() + ROW_A] = EAST;
    CHECK(pad(300));
    // (the R row on a key alone: on a pad R's button's input again; the L row's key on the keyboard face)
    bind[note_row_pad() + ROW_R] = -1, bind[note_row_key() + ROW_R] = 'K', bind[note_row_key() + ROW_L] = 'J';
    CHECK((pad(102) && !pad(104) && pad(103)));
    CHECK((!key(400) && key(401)));
    // (a build without the keyboard face's textures: the Switch's, chosen by the buttons alone, no row's key)
    set_keyboard_textures(0);
    CHECK((key(400) && !key(401)));
    set_keyboard_textures(1);
}

// (hos_prompts_n64_a: a base older than the N64's A has no picture for it, whatever else it has; one with the font alone
// may be as old)
TEST_CASE("a build has the N64's A when an entry of its textures is for it, and not with no textures") {
    static const uint8_t kA[][4] = {{SW_L, LSHOULDER, 1, 0}, {SW_L, RS_UP, 1, 0}, {SW_L, N64_A, 1, 0}};
    CHECK(n64_a_built_in(kA, kPadOffs, 3, 0));
    CHECK(!n64_a_built_in(kPad, kPadOffs, 7, 0));
    CHECK(!n64_a_built_in(kA, kPadOffs, -1, 0));
    CHECK(!n64_a_built_in(kA, kPadOffs, 3, 17));   // (the file ends before the A's entry)
    CHECK(!n64_a_built_in(kA, kPadOffs, 3, 18));   // (and inside the run before it)
    CHECK(n64_a_after_runs(N64_A));
    CHECK(!n64_a_after_runs(LSHOULDER));   // (a run's bytes are no entry)
}
