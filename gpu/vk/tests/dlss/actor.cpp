// NVIDIA DLSS's actor motion (gpu/vk/dlss_actor.h): draw names, index addresses, copies paired by place, a draw's place.
// Also the push constants of shaders/dlss_actor.vert/.frag against dlss_actor::Push.
#include "check.h"
#include "gpu/vk/dlss_actor.h"
#include <array>
#include <cstdio>

TEST_CASE("DLSS's actor names, index starts, pairing and places") {
    namespace da = dlss_actor;
    // names: the same draw keeps its name, another draw of the same model is the next one, another model another name
    const uint64_t a0 = da::key(0x1000, 0x2000, 9702, 0, 0xabc, 0), a1 = da::key(0x1000, 0x2000, 9702, 0, 0xabc, 1);
    CHECK_MESSAGE((a0 == da::key(0x1000, 0x2000, 9702, 0, 0xabc, 0)), "the same draw, the same name");
    CHECK_MESSAGE((a0 != a1 && da::same_model(a0, a1)), "the second draw of a model is another");
    CHECK_MESSAGE((!da::same_model(a0, da::key(0x1000, 0x2000, 9702, 3, 0xabc, 0)) &&
                               !da::same_model(a0, da::key(0x1040, 0x2000, 9702, 0, 0xabc, 0)) &&
                               !da::same_model(a0, da::key(0x1000, 0x2000, 9702, 0, 0xabd, 0))), "another model");
    CHECK_MESSAGE((da::same_model(a0, da::key(0x1000, 0x2000, 9702, 0, 0xabc, 900))), "many draws of one model");
    // where a draw's indices start for the shader, which reads 32-bit words: the address 4-aligned down, the first index in it
    uint64_t at = 0;
    uint32_t first = 0;
    da::index_start(0x10002, 1, &at, &first);
    CHECK_MESSAGE((at == 0x10000 && first == 1), "16-bit at +2: the second half of the word");
    da::index_start(0x10003, 0, &at, &first);
    CHECK_MESSAGE((at == 0x10000 && first == 3), "8-bit at +3: the fourth byte");
    da::index_start(0x10008, 2, &at, &first);
    CHECK_MESSAGE((at == 0x10008 && first == 0), "32-bit, aligned");
    da::index_start(0x10004, 1, &at, &first);
    CHECK_MESSAGE((at == 0x10004 && first == 0), "16-bit, aligned");
    // copies of a model pair with the frame before's copies by place, all at once, the nearest pairs first, within a reach
    using P = da::Placed;
    const auto same = [](const std::vector<int>& a, std::vector<int> b) { return a == b; };
    // (the four Gossip Stones: 2.3 units apart in a row, still)
    const std::vector<P> stones = {{{39.4f, 102.8f, -11.9f}, 0}, {{39.4f, 102.8f, -9.6f}, 1}, {{39.4f, 102.8f, -7.3f}, 2},
                                   {{39.4f, 102.8f, -5.0f}, 3}};
    CHECK_MESSAGE((same(da::pair_by_place(stones, stones, 1.0f), {0, 1, 2, 3})), "still copies in the same order: themselves");
    const std::vector<P> turned = {stones[2], stones[0], stones[3], stones[1]};
    CHECK_MESSAGE((same(da::pair_by_place(turned, stones, 1.0f), {2, 0, 3, 1})), "still copies drawn in another order: themselves");
    // (run C, 19.58 s: the first stone comes into view; the frame before had the other three only)
    const std::vector<P> three = {{{39.4f, 102.8f, -9.6f}, 0}, {{39.4f, 102.8f, -7.3f}, 1}, {{39.4f, 102.8f, -5.0f}, 2}};
    CHECK_MESSAGE((same(da::pair_by_place(stones, three, 1.0f), {-1, 0, 1, 2})), "a copy new in view takes no neighbour's place");
    CHECK_MESSAGE((same(da::pair_by_place(stones, three, 100.0f), {-1, 0, 1, 2})), "... nor with a reach wider than the row");
    // (a stone drawn by the other model in the frame before: this model's only copy then is another stone)
    const std::vector<P> lone_now = {stones[3]}, lone_then = {stones[1]};
    CHECK_MESSAGE((same(da::pair_by_place(lone_now, lone_then, 1.0f), {-1})), "a lone copy further than the reach: none");
    const std::vector<P> moved = {{{39.9f, 102.8f, -5.2f}, 0}};
    CHECK_MESSAGE((same(da::pair_by_place(moved, lone_now, 1.0f), {0})), "a lone copy that moved a little: it");
    // (two of one model passing each other, drawn in the other order than the frame before)
    const std::vector<P> walkers_then = {{{0.1f, 0, 0}, 0}, {{0.4f, 0, 0}, 1}}, walkers_now = {{{0.5f, 0, 0}, 0}, {{0.0f, 0, 0}, 1}};
    CHECK_MESSAGE((same(da::pair_by_place(walkers_now, walkers_then, 1.0f), {1, 0})), "two passing each other: each itself");
    // (two of one model 0.6 apart, both moving 0.35 and drawn in the same order: the first's new place is nearest the
    // second's old one, and nearest first alone would swap them. By draw order 0.35 each, against 0.25 and 0.95)
    const std::vector<P> pair_then = {{{0.0f, 0, 0}, 0}, {{0.6f, 0, 0}, 1}}, pair_now = {{{0.35f, 0, 0}, 0}, {{0.95f, 0, 0}, 1}};
    CHECK_MESSAGE((same(da::pair_by_place(pair_now, pair_then, 1.0f), {0, 1})), "two moving fast for their spacing, in draw order: each itself");
    // (0.9 apart, both moving 0.5: nearest first pairs only one, the first's new place with the second's old one at 0.4,
    // and leaves the other 1.4 away, past the reach. Draw order pairs both at 0.5: more pairs win over a smaller total)
    const std::vector<P> wide_then = {{{0.0f, 0, 0}, 0}, {{0.9f, 0, 0}, 1}}, wide_now = {{{0.5f, 0, 0}, 0}, {{1.4f, 0, 0}, 1}};
    CHECK_MESSAGE((same(da::pair_by_place(wide_now, wide_then, 1.0f), {0, 1})), "draw order pairing more copies wins over nearest first's smaller total");
    // (a stone changes model: the frame before's copies of this model were the first two stones, this frame's are the second
    // and third. Within the reach actor_motion keeps at the most (2), the second stone is itself and the third has none; with
    // a reach past the stones' 2.3, draw order pairs two to nearest first's one and moves both toward their neighbour)
    const std::vector<P> row_then = {stones[0], stones[1]}, row_now = {{{39.4f, 102.8f, -9.6f}, 0}, {{39.4f, 102.8f, -7.3f}, 1}};
    CHECK_MESSAGE((same(da::pair_by_place(row_now, row_then, 2.0f), {1, -1})), "a row whose model changed, within a reach of 2: itself and none");
    CHECK_MESSAGE((same(da::pair_by_place(row_now, row_then, 3.3f), {0, 1})), "... and past the stones' spacing, each takes its neighbour (why the reach is capped)");
    // (the same geometry drawn twice for one object: both copies at one place, each keeps its own n-th)
    const std::vector<P> twice = {{{5, 5, 5}, 0}, {{5, 5, 5}, 1}}, twice_swapped = {{{5, 5, 5}, 1}, {{5, 5, 5}, 0}};
    CHECK_MESSAGE((same(da::pair_by_place(twice, twice, 1.0f), {0, 1}) &&
                                                   same(da::pair_by_place(twice, twice_swapped, 1.0f), {1, 0})), "a tie at one place: the same n-th");
    const std::vector<P> once = {{{5, 5, 5}, 0}};
    CHECK_MESSAGE((same(da::pair_by_place(once, {twice[1]}, 1.0f), {0})), "a tie at one place, its own n-th gone: the other");
    const std::vector<P> lost = {{{std::nanf(""), 0, 0}, 0}};
    CHECK_MESSAGE((same(da::pair_by_place(lost, once, 1.0f), {-1})), "a place that is not finite: none");
    CHECK_MESSAGE((da::pair_by_place(stones, {}, 1.0f) == std::vector<int>(4, -1) &&
                                     da::pair_by_place({}, stones, 1.0f).empty()), "none then, none now");
    // a draw's place: its origin plus its bones' mean translation (copies at one origin, placed by their bones, differ)
    const auto pose_of = [](float ox, float oy, float oz, std::vector<std::array<float, 3>> moves) {
        std::vector<uint8_t> p(16 + moves.size() * 48, 0);
        const float o[4] = {ox, oy, oz, 0.0f};
        std::memcpy(p.data(), o, sizeof o);
        for (size_t b = 0; b < moves.size(); b++) {
            const float m[12] = {1, 0, 0, moves[b][0], 0, 1, 0, moves[b][1], 0, 0, 1, moves[b][2]};
            std::memcpy(p.data() + 16 + b * 48, m, sizeof m);
        }
        return p;
    };
    float place[3];
    const auto by_origin = pose_of(100, 0, 5, {{0, 0, 0}, {0, 2, 0}});
    da::place_of(by_origin.data(), 2, place);
    CHECK_MESSAGE((place[0] == 100 && place[1] == 1 && place[2] == 5), "placed by its origin");
    const auto by_bones = pose_of(0, 0, 0, {{300, 0, 7}, {300, 4, 7}});
    da::place_of(by_bones.data(), 2, place);
    CHECK_MESSAGE((place[0] == 300 && place[1] == 2 && place[2] == 7), "placed by its bones, at a shared origin");
    auto bad = pose_of(10, 0, 0, {{2, 0, 0}, {0, 0, 0}});
    const float nan = std::nanf("");
    std::memcpy(bad.data() + 16 + 48 + 3 * 4, &nan, 4);
    da::place_of(bad.data(), 2, place);
    CHECK_MESSAGE((place[0] == 12 && place[1] == 0), "a bone that is not finite is left out");
    da::place_of(by_origin.data(), 0, place);
    CHECK_MESSAGE((place[0] == 100 && place[1] == 0 && place[2] == 5), "no bones: the origin");
}
#include <regex>
#include "source_text.h"

// The field names of a block: "uint a, b[2];" -> {a, b[2]}
static std::vector<std::string> fields(const std::string& text, const std::string& start, const std::string& end) {
    const size_t at = src_at(text, start);
    if (at == std::string::npos) return {};
    std::string body = text.substr(at + start.size());
    body = body.substr(0, body.find(end));
    body = std::regex_replace(body, std::regex("//[^\n]*"), "");
    std::vector<std::string> out;
    std::stringstream decls(body);
    std::string decl;
    const std::regex type("^\\s*(uint64_t|uint32_t|int32_t|uint|int)\\s+");
    while (std::getline(decls, decl, ';')) {
        if (decl.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        std::stringstream names(std::regex_replace(decl, type, ""));
        std::string n;
        while (std::getline(names, n, ',')) {
            const size_t a = n.find_first_not_of(" \t\r\n"), b = n.find_last_not_of(" \t\r\n");
            out.push_back(n.substr(a, b + 1 - a));
        }
    }
    return out;
}

TEST_CASE("the actor shaders' push constants are dlss_actor::Push's") {
    const auto want = fields(read_repo_file("gpu/vk/dlss_actor.h"), "struct Push {", "};");
    CHECK(want.size() == 16u);
    for (const char* name : {"dlss_actor.vert", "dlss_actor.frag"}) {
        CAPTURE(name);
        CHECK(fields(read_repo_file(std::string("gpu/vk/shaders/") + name), "uniform P {", "} pc;") == want);
    }
    const std::string chain = read_repo_file("gpu/vk/vk_temporal.cpp");
    CHECK(src_has(chain, "using ActorPush = dlss_actor::Push;"));
    CHECK(src_has(chain, "dlss_actor::index_start("));
}
