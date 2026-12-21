// The mods' program hooks (gfx.programs, program_hooks.h; MkwVkHost 72, CURVE and HISTORY 73): matching and patching run
// game-free; the ABI and the draw path's asks read in the source; gpu/vk names no game's program, tone map or shadow tweak.
#include "check.h"
#include "source_text.h"
#include <cmath>
#include <filesystem>
#include <regex>
#include <set>
#include "gpu/vk/program_hooks.h"
#define T(...) CHECK((__VA_ARGS__))
using program_hooks::Bias;
using program_hooks::Targets;

GameTargetShape any_shape() { return {GAME_HOOK_ANY, GAME_HOOK_ANY, GAME_HOOK_ANY, 0, 0}; }

GameProgramHook hook(uint32_t kind, uint64_t program) {
    GameProgramHook h{};
    h.id = program ^ kind;
    h.kind = kind;
    h.program = program;
    h.shape = any_shape();
    h.factor = 1.0f;
    h.power = 1;
    return h;
}

const uint32_t kIdentity[4][4] = {{GAME_CURVE_ADD, 3, 3, 0}, {GAME_CURVE_MUL, 0, 3, 0}, {GAME_CURVE_MUL, 1, 3, 0},
                                  {GAME_CURVE_MUL, 2, 3, 0}};

GameProgramHook curve(const float* find, uint32_t finds, const uint32_t* ops, uint32_t n) {
    GameProgramHook h = hook(GAME_HOOK_CURVE, 0);
    h.id = 77;
    h.curve_find = find, h.curve_find_count = finds;
    h.curve_weights[0] = 0.3f, h.curve_weights[1] = 0.6f, h.curve_weights[2] = 0.1f;
    h.curve_ops = ops, h.curve_op_count = n;
    return h;
}

GameProgramHook constant(uint64_t program, uint32_t buffer, uint32_t word, float factor, int32_t power) {
    GameProgramHook h = hook(GAME_HOOK_CONSTANT, program);
    h.buffer = buffer, h.word = word, h.factor = factor, h.power = power;
    return h;
}

GameProgramHook history(uint64_t program, float weight, uint32_t radius, uint32_t channels) {
    GameProgramHook h = hook(GAME_HOOK_HISTORY, program);
    h.history_weight = weight, h.history_radius = radius, h.history_channels = channels;
    return h;
}

std::shared_ptr<const program_hooks::Table> table(const std::vector<GameProgramHook>& hooks, uint64_t gen = 1) {
    const GameProgramHookList l{gen, (uint32_t)hooks.size(), hooks.data()};
    return program_hooks::take(&l);
}

TEST_CASE("no list is an empty table") {
    T(program_hooks::take(nullptr)->empty());
    T(table({})->empty());
}

TEST_CASE("draw skips follow the current hooks") {
    const auto t = table({hook(GAME_HOOK_SKIP_DRAWS, 20), hook(GAME_HOOK_SKIP_DRAWS, 10),
                          hook(GAME_HOOK_SKIP_DRAWS, 20), hook(GAME_HOOK_SKIP_DRAWS, 0)});
    T(!t->empty());
    T(t->skipped_draws == std::vector<uint64_t>{10, 20});
    T(t->skips_draws(10) && t->skips_draws(20) && !t->skips_draws(15));
    T(t->refused.size() == 1);
    const auto next = table({hook(GAME_HOOK_SKIP_DRAWS, 20)}, 2);
    T(!next->skips_draws(10) && next->skips_draws(20));
}

TEST_CASE("a constant word is scaled where it is positive") {
    constexpr uint64_t radius = 0x1111, fade = 0x2222, other = 0x3333;
    const auto t = table({constant(radius, 3, 75, 4.0f, 1), constant(fade, 3, 46, 4.0f, -1), constant(fade, 3, 47, 4.0f, -1)});
    T(t->has_constants(radius, 3, 400) && t->has_constants(fade, 3, 400) && !t->has_constants(other, 3, 400));
    T(!t->has_constants(radius, 4, 400));
    T(!t->has_constants(radius, 3, 75 * sizeof(float)));
    T(t->has_constants(radius, 3, 76 * sizeof(float)));
    T(t->has_constants(fade, 3, 47 * sizeof(float)));
    for (uint64_t key : {radius, fade, other}) {
        float data[100];
        for (float& v : data) v = 12.0f;
        int told = 0;
        const int n = t->patch(key, 3, data, sizeof data, [&](uint32_t, float, float) { told++; });
        for (unsigned i = 0; i < 100; i++) {
            const float want = key == radius && i == 75 ? 48.0f : key == fade && (i == 46 || i == 47) ? 3.0f : 12.0f;
            T(data[i] == want);
        }
        T(n == told && n == (key == radius ? 1 : key == fade ? 2 : 0));
    }
    float data[100] = {};
    data[46] = -4.0f, data[47] = 8.0f, data[75] = 8.0f;
    auto never = [](uint32_t, float, float) { FAIL(""); };
    T(t->patch(radius, 4, data, sizeof data, never) == 0);
    T(t->patch(fade, 3, data, 47 * sizeof(float), never) == 0);
    T(data[46] == -4.0f && data[47] == 8.0f && data[75] == 8.0f);
    data[75] = INFINITY;
    T(t->patch(radius, 3, data, sizeof data, never) == 0);
}

TEST_CASE("the flower update keeps its 60 Hz blend on short frames, even as the frame rate changes") {
    constexpr uint64_t flowers = 7, other = 8;
    constexpr float blend = 1.0f - 0.866f;
    const auto t = table({constant(flowers, 3, 42, blend, 0)});
    for (float fps : {60.f, 90.f, 97.f, 120.f, 144.f, 240.f, 30.f, 60.f}) {
        float data[44] = {};
        const float step = 60.f / fps;
        const float original = data[42] = 1.f - std::pow(0.866f, step);
        const float damping = data[43] = std::pow(0.99f, step);
        const auto patch = [&](uint64_t key) {
            return t->patch(key, 3, data, sizeof data, [](uint32_t, float, float) {});
        };
        T(patch(other) == 0 && data[42] == original);
        T(patch(flowers) == (fps > 60.f ? 1 : 0));
        T(data[42] == (fps > 60.f ? blend : original));
        T(data[43] == damping);
        T(patch(flowers) == 0);
    }
}

TEST_CASE("two hooks on a word both apply in order") {
    const auto t = table({constant(7, 5, 2, 2.0f, 1), constant(7, 5, 2, 3.0f, 1)});
    float data[4] = {1, 1, 1, 1};
    T(t->patch(7, 5, data, sizeof data, [](uint32_t, float, float) {}) == 2);
    T(data[2] == 6.0f);
}

TEST_CASE("bad hooks are refused with a reason") {
    GameProgramHook nan_bias = hook(GAME_HOOK_PIPELINE, 9);
    nan_bias.bias_constant = NAN;
    const float find[2] = {2.5f, 0.5f};
    const uint32_t early[3][4] = {{GAME_CURVE_ADD, 0, 6, 0}, {GAME_CURVE_IMM, 0, 0, 0}, {GAME_CURVE_IMM, 0, 0, 0}};
    const uint32_t typed[3][4] = {{GAME_CURVE_GT, 0, 1, 0}, {GAME_CURVE_ADD, 5, 0, 0}, {GAME_CURVE_IMM, 0, 0, 0}};
    const uint32_t unknown[3][4] = {{99, 0, 0, 0}, {GAME_CURVE_IMM, 0, 0, 0}, {GAME_CURVE_IMM, 0, 0, 0}};
    const uint32_t bool_out[3][4] = {{GAME_CURVE_IMM, 0, 0, 0}, {GAME_CURVE_IMM, 0, 0, 0}, {GAME_CURVE_LT, 0, 1, 0}};
    const auto bad_curve = [&](const uint32_t (*ops)[4], uint32_t n, uint32_t finds = 2, float w1 = 0.6f) {
        GameProgramHook h = curve(&find[0], finds, &ops[0][0], n);
        h.curve_weights[1] = w1;
        return h;
    };
    const std::vector<GameProgramHook> bad = {
        hook(GAME_HOOK_WATCH, 0),             // no program
        constant(9, 2, 0, 2.0f, 1),           // a driver bank, not a uniform buffer
        constant(9, 19, 0, 2.0f, 1),          // past the 16 uniform buffers
        constant(9, 3, 16384, 2.0f, 1),       // past 64 KiB
        constant(9, 3, 0, 0.0f, 1),           // factor 0
        constant(9, 3, 0, 1e9f, 1),           // factor out of range
        constant(9, 3, 0, 2.0f, 2),           // power neither 1 nor -1
        nan_bias,
        bad_curve(early, 3), bad_curve(typed, 3), bad_curve(unknown, 3), bad_curve(bool_out, 3),
        bad_curve(early, 2),                  // fewer than three operations
        bad_curve(kIdentity, 4, 1),           // one constant to find
        bad_curve(kIdentity, 4, 2, 0.3f),     // two channels' weights the same
        hook(99, 9),                          // unknown kind
        history(0, 0.5f, 0, 0xF),             // no program
        history(9, 0.0f, 0, 0xF),             // weight 0
        history(9, 0.96f, 0, 0xF),            // weight past 0.95
        history(9, NAN, 0, 0xF),              // weight not a number
        history(9, 0.5f, 5, 0xF),             // radius past 4
        history(9, 0.5f, 0, 0),               // no channel
        history(9, 0.5f, 0, 0x10),            // a channel past A
    };
    for (const GameProgramHook& h : bad) T(program_hooks::refuse(h) != nullptr);
    const auto t = table(bad);
    T(t->empty());
    T(t->refused.size() == bad.size());
}

TEST_CASE("watched programs are sorted once") {
    const auto t = table({hook(GAME_HOOK_WATCH, 30), hook(GAME_HOOK_WATCH, 10), hook(GAME_HOOK_WATCH, 30)});
    T((t->watched == std::vector<uint64_t>{10, 30}));
    T(t->is_watched(10) && t->is_watched(30) && !t->is_watched(20));
}

TEST_CASE("depth bias by program and by shape") {
    GameProgramHook by_prog = hook(GAME_HOOK_PIPELINE, 0xabc);
    by_prog.bias_constant = 3, by_prog.bias_slope = 4;
    GameProgramHook square_small = hook(GAME_HOOK_PIPELINE, 0);   // (the characters' maps: square, depth only, up to 768)
    square_small.by_shape = 1;
    square_small.shape = {0, 1, 1, 0, 768};
    square_small.bias_constant = 250000;
    GameProgramHook replace = hook(GAME_HOOK_PIPELINE, 0xdef);
    replace.bias_replace = 1;   // (no bias at all for it)
    const auto t = table({by_prog, square_small, replace});
    const Targets map512{0, true, 512, 512}, map2048{0, true, 2048, 2048}, scene{1, true, 1920, 1080};
    Bias b{1, 0, 1, true};
    T(t->bias(0xabc, scene, b));
    T(b.constant == 4 && b.slope == 5 && b.on);
    b = {};
    T(t->bias(0x123, map512, b));
    T(b.constant == 250000 && b.slope == 0 && b.on);
    b = {};
    T(!t->bias(0x123, map2048, b) && !b.on);
    b = {};
    T(t->bias(0xabc, map512, b));   // (both: the program's, then the shape's)
    T(b.constant == 250003 && b.slope == 4);
    b = {5, 1, 5, true};
    T(t->bias(0xdef, scene, b));
    T(!b.on && b.constant == 0 && b.slope == 0 && b.clamp == 0);
}

TEST_CASE("shape bias hooks leave programs to the packed state") {
    GameProgramHook shape = hook(GAME_HOOK_PIPELINE, 0);
    shape.by_shape = 1, shape.shape = {0, 1, 1, 769, 0}, shape.bias_constant = 3;
    T(!table({shape})->pipelines_by_program);   // (vk_draw.cpp's fast path holds: the shape is in its packed state)
    T(table({shape, hook(GAME_HOOK_PIPELINE, 0xabc)})->pipelines_by_program);
    GameProgramHook chars = shape, sun = shape;
    chars.shape = {0, 1, 1, 0, 768}, chars.bias_constant = 250000;
    sun.shape = {0, 1, 1, 4097, 0}, sun.bias_constant = 3, sun.bias_slope = 4;
    const auto t = table({chars, sun});
    for (uint32_t side : {256u, 512u, 768u, 769u, 2048u, 4096u, 4097u, 5120u}) {
        Bias b{};
        const bool hit = t->bias(1, {0, true, side, side}, b);
        T(hit == (side <= 768 || side > 4096));
        if (side <= 768) T(b.constant == 250000 && b.slope == 0);
        if (side > 4096) T(b.constant == 3 && b.slope == 4);   // (once: never the characters' too)
    }
    Bias b{};
    T(!t->bias(1, {1, true, 512, 512}, b));   // (a colour target: no shadow map)
    T(!t->bias(1, {0, true, 512, 256}, b));   // (not square)
}

TEST_CASE("one history a program with its options") {
    const auto t = table({history(0x77, 0.85f, 0, 0x6), history(0x77, 0.5f, 2, 0xF), history(0x88, 0.95f, 4, 0x1)});
    T(t->histories.size() == 2 && t->refused.size() == 1);
    T(!t->empty());
    const program_hooks::History* h = t->history(0x77);
    T(h && h->weight == 0.85f && h->radius == 0 && h->channels == 0x6);   // (the first in the list's order)
    h = t->history(0x88);
    T(h && h->weight == 0.95f && h->radius == 4 && h->channels == 0x1);
    T(!t->history(0x99));
}

TEST_CASE("shapes match field by field") {
    GameTargetShape s = any_shape();
    T(program_hooks::shape_matches(s, {3, false, 10, 20}));
    s.colors = 0;
    T(!program_hooks::shape_matches(s, {1, true, 10, 10}));
    s = any_shape(), s.depth = 0;
    T(!program_hooks::shape_matches(s, {0, true, 10, 10}) && program_hooks::shape_matches(s, {0, false, 10, 10}));
    s = any_shape(), s.square = 0;
    T(!program_hooks::shape_matches(s, {0, true, 10, 10}) && program_hooks::shape_matches(s, {0, true, 10, 11}));
    s = any_shape(), s.min_side = 769;
    T(!program_hooks::shape_matches(s, {0, true, 768, 768}) && program_hooks::shape_matches(s, {0, true, 769, 769}));
}

TEST_CASE("a large shader does not match a curve without its constants") {
    const float find[] = {2.5f, 0.5f, 7.25f};
    const auto t = table({curve(find, 3, &kIdentity[0][0], 4)});
    std::vector<uint8_t> code(64 * 1024 + 3);
    uint32_t word = 1;
    for (size_t i = 0; i + sizeof word <= code.size(); i += sizeof word) {
        word = word * 1664525u + 1013904223u;
        std::memcpy(code.data() + i, &word, sizeof word);
    }
    size_t held = 0;   // (none of the constants in the code)
    for (const float constant : find)
        for (size_t i = 0; i + sizeof constant <= code.size(); i += sizeof constant) held += !std::memcmp(code.data() + i, &constant, sizeof constant);
    T(held == 0);
    T(!t->curve_for(program_hooks::Words::of(code.data(), code.size())));

    std::memcpy(code.data() + 4, &find[0], sizeof find[0]);
    std::memcpy(code.data() + 16 * 1024, &find[1], sizeof find[1]);
    std::memcpy(code.data() + code.size() - 7, &find[2], sizeof find[2]);
    T(t->curve_for(program_hooks::Words::of(code.data(), code.size())) == t->curves[0]);
}

TEST_CASE("a curve takes the programs that hold its constants") {
    const float find[3] = {2.5f, 0.5f, 7.25f};
    const auto t = table({curve(find, 3, &kIdentity[0][0], 4)});
    T(t->curves.size() == 1 && t->refused.empty() && t->curves_hash != 0);
    const auto& c = *t->curves[0];
    T(c.find.size() == 3 && c.ops.size() == 16 && c.id == 77 && c.weights[1] == 0.6f);
    std::vector<uint8_t> code(64, 0);
    std::memcpy(&code[4], &find[0], 4), std::memcpy(&code[20], &find[1], 4), std::memcpy(&code[40], &find[2], 4);
    T(t->curve_for(program_hooks::Words::of(code.data(), code.size())) == t->curves[0]);
    std::memset(&code[40], 0, 4);
    T(!t->curve_for(program_hooks::Words::of(code.data(), code.size())));
    T(!t->curve_for(program_hooks::Words{}));
    std::vector<uint32_t> ops(&kIdentity[0][0], &kIdentity[0][0] + 16);
    const auto u = table({curve(find, 3, ops.data(), 4)});
    ops[1] = 2;
    T(u->curves[0]->ops[1] == 3);
    T(u->curves[0]->hash == c.hash && u->curves_hash == t->curves_hash);
    const uint32_t other[4][4] = {{GAME_CURVE_ADD, 3, 3, 0}, {GAME_CURVE_MUL, 0, 3, 0}, {GAME_CURVE_MUL, 1, 3, 0},
                                  {GAME_CURVE_MUL, 2, 4, 0}};
    const auto v = table({curve(find, 3, &other[0][0], 4)});
    T(v->curves[0]->hash != c.hash && v->curves_hash != t->curves_hash);
    T(table({})->curves_hash == 0);
}

TEST_CASE("a small shader does not shadow a later matching curve") {
    const float missing[] = {2.5f, 0.5f}, present[] = {0.625f, 0.375f};
    auto first = curve(missing, 2, &kIdentity[0][0], 4);
    auto second = curve(present, 2, &kIdentity[0][0], 4);
    ++second.id;
    const auto t = table({first, second});
    std::vector<uint8_t> code(1024);
    uint32_t word = 395;
    for (size_t i = 0; i < code.size(); i += sizeof word) {
        word = word * 1664525u + 1013904223u;
        std::memcpy(code.data() + i, &word, sizeof word);
    }
    std::memcpy(code.data() + 128, present, sizeof present);
    T(t->curve_for(program_hooks::Words::of(code.data(), code.size())) == t->curves[1]);
}

TEST_CASE("an unmatched curve warns once and a match prevents a warning") {
    const float find[] = {2.5f, 0.5f};
    const auto t = table({curve(find, 2, &kIdentity[0][0], 4)});
    const program_hooks::Words empty;
    const auto& c = *t->curves[0];
    T(!c.take_unmatched_warning());
    uint32_t got = 0;   // (one CHECK, not one per call: the limit is 100000)
    for (uint32_t i = 1; i < program_hooks::Curve::kUnmatchedLimit; ++i) got += !!t->curve_for(empty);
    T(got == 0);
    T(!c.take_unmatched_warning());
    T(!t->curve_for(empty));
    T(c.take_unmatched_warning());
    T(!c.take_unmatched_warning());

    const auto matched = table({curve(find, 2, &kIdentity[0][0], 4)});
    const auto words = program_hooks::Words::of(reinterpret_cast<const uint8_t*>(find), sizeof find);
    T(matched->curve_for(words) == matched->curves[0]);
    got = 0;
    for (uint32_t i = 0; i < program_hooks::Curve::kUnmatchedLimit; ++i) got += !!matched->curve_for(empty);
    T(got == 0);
    T(!matched->curves[0]->take_unmatched_warning());
}

TEST_CASE("seen counts presents and carries over") {
    program_hooks::Seen s({10, 20});
    int64_t ago[2];
    s.ago(5, ago);
    T(ago[0] == -1 && ago[1] == -1);
    s.mark(10, 3);
    s.mark(15, 3);   // (not watched: nothing)
    s.ago(5, ago);
    T(ago[0] == 2 && ago[1] == -1);
    s.mark(20, 5);
    s.ago(5, ago);
    T(ago[1] == 0);
    program_hooks::Seen next({20, 30});
    next.carry(s);
    next.ago(6, ago);
    T(ago[0] == 1 && ago[1] == -1);
}

TEST_CASE("the world hook names the composite") {
    const auto none = table({hook(GAME_HOOK_WATCH, 7)});
    T(none->world == 0);
    const auto t = table({hook(GAME_HOOK_WORLD, 42)});
    T(t->world == 42 && t->refused.empty() && t->empty() && !t->is_watched(42));
    const auto bad = table({hook(GAME_HOOK_WORLD, 0)});
    T(bad->world == 0 && bad->refused.size() == 1);
}


TEST_CASE("the ABI and the draw path ask the table") {
    const std::string api = read_repo_file("gpu/vk/vk_api.h"), game = read_repo_file("game/game.h");
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp");
    const std::string host = src_block(api, "typedef struct MkwVkHost {");
    size_t at = 0;   // (the four members together, in order: nothing between them)
    for (const char* n : {"(*clipboard_put)", "(*game_program_hooks)", "(*game_programs_seen)", "(*scene_rgba16f)"}) {
        CAPTURE(n);
        const size_t next = src_at(host, n, at);
        if (at) CHECK(src_count(host.substr(at, next - at), "(*") <= 1);
        at = next + 1;
    }
    const std::string gp = src_block(game, "typedef struct GamePass {");
    CHECK(src_at(gp, "uint64_t program;") > src_at(gp, "const struct GameOutStep *out;"));   // (the passes grow at the end)
    CHECK(src_count(draw, "program_hooks_drawn(") == 2);   // (a draw's and a dispatch's)
}

TEST_CASE("gpu/vk knows no game's program, tone map or shadow tweak") {
    namespace fs = std::filesystem;
    for (const char* f : {"program_hooks.h", "vk_program_hooks.cpp", "vk_program_hooks.h", "shaders/history_blend.comp"})
        CHECK_FALSE(std::regex_search(read_repo_file(std::string("gpu/vk/") + f), std::regex("0x[0-9a-fA-F]{16}")));
    const std::vector<std::string> gone{"3427a1dbefd5e02c", "RX_VK_MASK_BLEND", "RX_VK_MASK_RADIUS", "RX_VK_SHADOW_BIAS",
        "RX_VK_CASCADE_BIAS", "RX_VK_LOG_CASCADE_BIAS", "mask_weight", "MaskGuard", "mask_stabilize", "shadow_stab",
        "scene_tonemap", "hdr_tonemap"};
    const std::regex psycho("psycho", std::regex::icase), fit(R"((^|[^\d.])(2\.51f|0\.03f|2\.43f|0\.59f|0\.14f))");
    const std::set<std::string> exts{".cpp", ".h", ".hpp", ".c", ".comp", ".frag", ".vert", ".glsl", ".def", ".inc"};
    for (const auto& e : fs::recursive_directory_iterator(repo_path("gpu/vk"))) {
        if (!e.is_regular_file() || !exts.count(e.path().extension().string()) || src_has(e.path().generic_string(), "/tests/")) continue;
        std::istringstream in(read_file(e.path().string()));
        for (std::string line; std::getline(in, line);) {
            if (line.rfind("GONE(", 0) == 0) continue;   // (a removed switch keeps its name)
            INFO(e.path().string(), ": ", line);
            const bool def = e.path().filename() == "switches.def";
            for (const auto& g : gone)
                if (src_has(line, def && g.rfind("RX_VK_", 0) == 0 ? "SW(" + g : g)) FAIL_CHECK("names " << g);
            if (std::regex_search(line, psycho)) FAIL_CHECK("names PsychoV35");
            if (std::distance(std::sregex_iterator(line.begin(), line.end(), fit), std::sregex_iterator()) >= 2) FAIL_CHECK("a tone map fit");
        }
    }
    CHECK(src_has(read_repo_file("game/mods/shadows/src/draw.rs"), "pub const TREE_MASK: &str = \"3427a1dbefd5e02c\";"));
}
