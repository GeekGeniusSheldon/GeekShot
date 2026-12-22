// Which lit variant a draw takes while the wanted one is being made (vk_rt_lit.cpp lit_variant, lit_choice and lit_drawn, cut): a ray
// tracing row switched while a coat lies keeps the coat, by the variant last drawn with, and the new one goes on from its fade.
#include "std_all.h"

#include "check.h"
#include "coat_view.h"

namespace {

struct Program {
    uint64_t key = 0, variant = 0;
    bool compute = false, failed = false;
    std::atomic<bool> ready{true};
    uint8_t coat_set = 0, coat_fade = 0;
    std::atomic<uint8_t> lit_none{0};
    std::atomic<Program*> rt_lit[4]{};
};

constexpr int kCoat = 4, kGI = 4, kRefl = 8;
int rows_on = 0;
int mode() { return rows_on; }
bool scene_supported() { return true; }
int gi_state() { return 1; }
int refl_state() { return 1; }
constexpr uint64_t lit_mark(int bits) { return 0x5254000000004c49ull ^ static_cast<uint64_t>(bits) << 48; }

enum class Made : uint8_t { None, Building, Ready, Impossible };
struct Slot {
    Made made = Made::None;
    std::unique_ptr<Program> program;
};
struct Entry {
    const Program* plain = nullptr;
    Slot slot[8];
};
std::mutex mu;
std::unordered_map<uint64_t, Entry> entries;
std::vector<std::unique_ptr<Program>> let_be;
std::vector<Program*> coming;
uint64_t entry_key(const Program& p) { return p.key; }
std::unique_ptr<Program> snapshot(const Program& p) {
    auto c = std::make_unique<Program>();
    c->key = p.key, c->variant = p.variant;
    return c;
}
int made = 0;
bool possible = true;
std::unique_ptr<Program> make(const Program& p, int bits) {
    made++;
    if (!possible) return nullptr;
    auto v = snapshot(p);
    v->variant ^= lit_mark(bits), v->coat_set = bits & kCoat ? 1 : 0;
    return v;
}
std::vector<std::function<void()>> jobs;
void jobs_push_late(std::function<void()> fn, void*, std::function<void()>) { jobs.push_back(std::move(fn)); }
void work() {
    for (auto& j : std::exchange(jobs, {})) j();
}
void logf(const char*, ...) {}

#include "cut/lit_choice.inc"

/// What a draw takes, every pipeline of a made variant being there: its bits, -1 the game's own
int drawn(Program& p, bool coated) {
    const bool rows = rows_on != 0;
    for (int nth = 0; nth < 3; nth++)
        if (Program* v = lit_choice(p, coated, rows, nth)) {
            lit_drawn(p, *v);
            for (int bits = 1; bits < 8; bits++)
                if ((v->variant ^ p.variant) == lit_mark(bits)) return bits;
        }
    return -1;
}

}   // namespace

TEST_CASE("a row switched while a coat lies never takes the coat away, nor its fade back") {
    Program p;
    p.key = 7;
    CHECK(drawn(p, true) == -1);   // (being made)
    work();
    CHECK(drawn(p, true) == 4);
    Program& coat = *p.rt_lit[0].load();
    CHECK(coat.coat_fade == 1);
    coat.coat_fade = 5;
    for (const int rows : {kGI, kGI | kRefl, kRefl, 0}) {
        CAPTURE(rows);
        const int before = drawn(p, true);
        rows_on = rows;
        const int wanted = 4 | (rows & kGI ? 1 : 0) | (rows & kRefl ? 2 : 0);
        if (rows) CHECK(drawn(p, true) == before);   // (the one before, while the new one is made; back at none it is there)
        work();
        CHECK(drawn(p, true) == wanted);
        CHECK(p.rt_lit[0].load()->coat_fade == 5);
    }
    // (each came in half way, so each goes on coming in; the one gone back to is there once)
    CHECK(coming.size() == 4);
}

TEST_CASE("a coat coming takes no traced light away, and a draw without it takes no coat") {
    rows_on = kGI;
    coming.clear();
    Program p;
    p.key = 8;
    CHECK(drawn(p, false) == -1);
    work();
    CHECK(drawn(p, false) == 1);
    CHECK(drawn(p, true) == 1);   // (the rows' own, until the one with both is made)
    work();
    CHECK(drawn(p, true) == 5);
    CHECK(drawn(p, false) == 1);
    CHECK(p.rt_lit[0].load()->coat_fade == 1);
    CHECK(coming.size() == 1);
}

TEST_CASE("a variant a program cannot have is tried once") {
    rows_on = kGI;
    made = 0, possible = false;
    Program p;
    p.key = 9;
    CHECK(drawn(p, true) == -1);
    work();
    CHECK(drawn(p, true) == -1);
    CHECK(p.lit_none == 1 << 5);
    entries.clear();   // (not looked for in the table again)
    CHECK(drawn(p, true) == -1);
    CHECK(jobs.empty());
    CHECK(made == 1);
    possible = true;
}
