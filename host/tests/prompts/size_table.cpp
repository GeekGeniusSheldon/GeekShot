// A mod's resource size table is served with the button prompts' larger entries merged in (host/prompts_sizes.c), else
// the prompts' font went off with a mod's table loaded; and the game's own table gets the font's entry raised by what the
// prompts' font is larger (#1109, #1192; host/restbl.c). On made-up tables, no game data.
#include "check.h"
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
extern "C" {
#include "host/prompts_parts.h"
#include "host/restbl.h"
}

using Bytes = std::string;
using Hashed = std::vector<std::pair<uint32_t, uint32_t>>;
using Named = std::vector<std::pair<std::string, uint32_t>>;
static const char* FONT_ROMFS = "Font2/Scalable/External.Nin_Ounce_NVN2.bfotf.zs";
static const uint32_t FONT_CRC = 0x8909365f;   // (crc32 of the path without .zs: the table's key)
static uint64_t game_font;                    // (the RomFS's font, decompressed: 0 none)
extern "C" uint64_t hos_zs_romfs_content_size(const char* rel) { return std::strcmp(rel, FONT_ROMFS) ? 0 : game_font; }

static void put32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b += char(v >> (8 * i)); }
static uint32_t get32(const Bytes& b, size_t at) { uint32_t v; std::memcpy(&v, b.data() + at, 4); return v; }

// A size table as the game's: hashed (CRC, size) and named (path, size) entries, in the order given.
static Bytes restbl(const Hashed& hashed, const Named& named = {}, uint32_t name_size = 160, const char* magic = "RESTBL") {
    Bytes out(magic, 6);
    for (uint32_t v : {1u, name_size, uint32_t(hashed.size()), uint32_t(named.size())}) put32(out, v);
    for (auto [c, s] : hashed) put32(out, c), put32(out, s);
    for (auto& [n, s] : named) out += n + Bytes(name_size - n.size(), '\0'), put32(out, s);
    return out;
}

// What the merge should make: each entry the larger of the two, sorted.
static Bytes merged(const Bytes& a, const Bytes& b) {
    std::map<uint32_t, uint32_t> h;
    std::map<std::string, uint32_t> n;
    const uint32_t ns = get32(a, 10);
    for (const Bytes* t : {&a, &b}) {
        const uint32_t nh = get32(*t, 14), nn = get32(*t, 18);
        for (uint32_t i = 0; i < nh; i++) h[get32(*t, 22 + 8 * i)] = std::max(h[get32(*t, 22 + 8 * i)], get32(*t, 26 + 8 * i));
        for (uint32_t i = 0; i < nn; i++) {
            const size_t at = 22 + 8 * nh + (ns + 4) * i;
            const std::string name = t->substr(at, ns).c_str();
            n[name] = std::max(n[name], get32(*t, at + ns));
        }
    }
    return restbl(Hashed(h.begin(), h.end()), Named(n.begin(), n.end()), ns);
}

static std::optional<std::pair<int, Bytes>> merge(const Bytes& a, const Bytes& b) {
    size_t n = 0;
    int raised = 0;
    uint8_t* t = hos_prompts_merge_restbl((const uint8_t*)a.data(), a.size(), (const uint8_t*)b.data(), b.size(), &n, &raised);
    if (!t) return std::nullopt;
    Bytes out((const char*)t, n);
    std::free(t);
    return std::pair{raised, out};
}

TEST_CASE("a mod's table with the prompts' entries merged in; tables it cannot merge refused") {
    const uint32_t need = 32 + 300 - 16;   // (the prompts' font with the game's allowance over its own)
    const Named game_named = {{"Collide/A", 50}, {"Collide/B", 60}};
    const Bytes ours = restbl({{0x10, 100}, {0x20, 200}, {0x40, 400}, {FONT_CRC, need}}, game_named);
    const Bytes mod = restbl({{0x10, 100}, {0x20, 250}, {0x40, 400}, {0x50, 500}, {FONT_CRC, 300}}, {{"Collide/A", 50}, {"Collide/B", 70}});
    auto r = merge(mod, ours);
    REQUIRE(r);
    CHECK(r->second == merged(mod, ours));
    CHECK(r->first == 1);   // (the font's)
    CHECK((get32(r->second, 22 + 32) == FONT_CRC && get32(r->second, 26 + 32) == need));
    CHECK((get32(r->second, 22 + 8) == 0x20 && get32(r->second, 26 + 8) == 250));   // (the mod's grown entry kept)
    const Bytes a = restbl({{5, 1}, {0x20, 999}, {0xFFFFFFF0, 7}}, {{"B", 9}, {"D", 1}});
    const Bytes b = restbl({{1, 3}, {0x20, 10}, {0x30, 4}}, {{"A", 2}, {"B", 10}, {"C", 3}});
    r = merge(a, b);
    CHECK((r && r->second == merged(a, b) && r->first == 5));
    r = merge(restbl({}), b);
    CHECK((r && r->second == b && r->first == 6));
    const std::pair<Bytes, Bytes> refused[] = {{restbl({{1, 1}}, {}, 160, "RESTBX"), ours}, {mod + '\0', ours},
                                               {Bytes("RESTBL") + Bytes(10, '\0'), ours}, {restbl({{1, 1}}, {}, 128), ours},
                                               {restbl({{2, 1}, {1, 1}}), ours}, {restbl({{1, 1}, {1, 2}}), ours},
                                               {mod, restbl({}, {{"B", 1}, {"A", 1}})}};
    for (size_t i = 0; i < std::size(refused); i++) {
        CAPTURE(i);   // (not a RESTBL, a wrong length, short, other name fields, out of order, twice, named out of order)
        CHECK(!merge(refused[i].first, refused[i].second));
    }
}

TEST_CASE("the game's table with the font's entry raised by what the prompts' font needs, and only then") {
    TempDir game;
    std::filesystem::create_directories(game.path / "prompts");
    const std::string font = game / "prompts/External.bfotf";
    // (the prompts' font, the game's, the entry: the entry wanted after, 0 for nothing raised)
    const struct { int ours; uint64_t game; uint32_t want; } cases[] = {{400, 300, 460}, {250, 300, 360}, {-1, 300, 0}, {400, 0, 0}};
    for (const auto& c : cases) {
        CAPTURE(c.ours);
        CAPTURE(c.game);
        std::filesystem::remove(font);
        if (c.ours >= 0) write_file(font, Bytes(c.ours, '\0').data(), c.ours);
        game_font = c.game;
        const Bytes in = restbl({{0x10, 100}, {FONT_CRC, 360}, {0xFFFFFFF0, 7}});
        Restbl* t = restbl_parse((const uint8_t*)in.data(), in.size());
        char key[256];
        uint32_t entry = 0;
        REQUIRE((t && restbl_get(t, restbl_key(FONT_ROMFS, key, sizeof key), &entry) && entry == 360));
        const uint32_t need = hos_prompts_font_need((game.path.string() + "/").c_str(), entry);
        CHECK(need == c.want);
        size_t wn = 0;
        uint8_t* w = need && need != entry && restbl_raise(t, key, need) ? restbl_write(t, &wn) : nullptr;
        CHECK((w != nullptr) == (c.want == 460));
        if (w) CHECK(Bytes((const char*)w, wn) == restbl({{0x10, 100}, {FONT_CRC, 460}, {0xFFFFFFF0, 7}}));
        std::free(w);
        restbl_free(t);
    }
}
