// The game's menu font reader (gpu/vk/vk_game_font.h) with the vendored zstd decoder, on a romfs folder of its own making:
// the good case gives the font back; truncated frames, a bad name offset, an inexact name, a wrong size word or font tag,
// and a font with no Latin letters (issue 1279: the menu falls back to Libertinus) give nothing. No game file is read.
#include "check.h"
#include "gpu/vk/vk_game_font.h"

#include "std_all.h"
#include <array>
#include <bit>
#include <filesystem>

#define CHECK_ROW(name, ...) CHECK_MESSAGE((__VA_ARGS__), name)
using Bytes = std::vector<unsigned char>;
namespace fs = std::filesystem;
using namespace mkwvk::game_font;

static void put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) b.push_back((unsigned char)(v >> (8 * i)));
}
/// A zstd frame of raw blocks, its content size in its header (single segment)
static Bytes zframe(const Bytes& data) {
    Bytes f;
    put32(f, 0xFD2FB528u);
    if (data.size() < 256) f.push_back(0x20), f.push_back((unsigned char)data.size());   // (single segment, a 1-byte size)
    else {
        f.push_back(0x60);   // (single segment, a 2-byte size less 256)
        const unsigned v = (unsigned)data.size() - 256;
        f.push_back((unsigned char)v), f.push_back((unsigned char)(v >> 8));
    }
    size_t at = 0;
    do {
        const size_t n = std::min<size_t>(data.size() - at, 1000);
        const uint32_t h = (at + n == data.size() ? 1u : 0u) | (0u << 1) | (uint32_t)n << 3;   // (last?, raw, size)
        f.push_back((unsigned char)h), f.push_back((unsigned char)(h >> 8)), f.push_back((unsigned char)(h >> 16));
        f.insert(f.end(), data.begin() + at, data.begin() + at + n);
        at += n;
    } while (at < data.size());
    return f;
}
/// A SARC of one file (name, data); name_offset_words: the name's offset as the node gives it (0: right)
static Bytes sarc(const char* name, const Bytes& data, uint32_t name_offset_words = 0) {
    Bytes names(name, name + strlen(name) + 1);
    while (names.size() % 4) names.push_back(0);
    const uint32_t header = 0x14, sfat = 12 + 16, sfnt = 8, data_at = header + sfat + sfnt + (uint32_t)names.size();
    Bytes a;
    a.insert(a.end(), {'S', 'A', 'R', 'C', 0x14, 0, 0xFF, 0xFE});
    put32(a, data_at + (uint32_t)data.size());
    put32(a, data_at);
    a.insert(a.end(), {0, 1, 0, 0});
    a.insert(a.end(), {'S', 'F', 'A', 'T', 0x0C, 0, 1, 0});
    put32(a, 0x65);
    put32(a, 0);                                    // (the name's hash: not read)
    put32(a, 0x01000000u | name_offset_words);      // (a name, at this many words into the names)
    put32(a, 0);
    put32(a, (uint32_t)data.size());
    a.insert(a.end(), {'S', 'F', 'N', 'T', 0x08, 0, 0, 0});
    a.insert(a.end(), names.begin(), names.end());
    a.insert(a.end(), data.begin(), data.end());
    return a;
}
/// A .bfotf: the font XOR-ed with key behind its header (size_delta: a wrong size word)
static Bytes bfotf(const Bytes& font, uint32_t key, int size_delta = 0) {
    Bytes b;
    put32(b, 0x18029a7fu ^ key);
    const uint32_t size = (uint32_t)font.size() + size_delta;
    const unsigned char be[4] = {(unsigned char)(size >> 24), (unsigned char)(size >> 16), (unsigned char)(size >> 8), (unsigned char)size};
    for (int i = 0; i < 4; i++) b.push_back(be[i] ^ (unsigned char)(key >> (8 * i)));
    for (size_t i = 0; i < font.size(); i++) b.push_back(font[i] ^ (unsigned char)(key >> (8 * (i & 3))));
    return b;
}
static void write(const fs::path& p, const Bytes& b) {
    fs::create_directories(p.parent_path());
    FILE* f = fopen(p.string().c_str(), "wb");
    fwrite(b.data(), 1, b.size(), f);
    fclose(f);
}


/// A TrueType font with an empty .notdef and one square glyph, mapped from each codepoint
static Bytes ttf(std::initializer_list<uint32_t> codepoints) {
    Bytes b;
    const auto be = [](Bytes& o, std::initializer_list<long long> v, int size) {
        for (long long x : v)
            for (int i = size - 1; i >= 0; i--) o.push_back((unsigned char)(x >> (8 * i)));
    };
    Bytes glyf;
    be(glyf, {1, 100, 0, 900, 800, 3, 0}, 2);
    glyf.insert(glyf.end(), 4, 1);
    be(glyf, {100, 800, 0, -800, 0, 0, 800, 0}, 2);
    while (glyf.size() % 4) glyf.push_back(0);
    Bytes loca, head, hhea, maxp, hmtx, cmap, sub;
    be(loca, {0, 0, (long long)glyf.size() / 2}, 2);
    be(head, {0x10000, 0x10000, 0, 0x5F0F3CF5}, 4), be(head, {0, 1000}, 2), be(head, {0, 0}, 8);
    be(head, {0, 0, 1000, 1000, 0, 8, 2, 0, 0}, 2);
    be(hhea, {0x10000}, 4), be(hhea, {800, -200, 0, 1000, 0, 0, 1000, 1, 0, 0, 0, 0, 0, 0, 0, 2}, 2);
    be(maxp, {0x5000}, 4), be(maxp, {2}, 2);
    be(hmtx, {500, 0, 1000, 100}, 2);
    std::vector<std::array<long long, 3>> segs;
    std::vector<uint32_t> cps(codepoints);
    std::sort(cps.begin(), cps.end());
    for (uint32_t c : cps) segs.push_back({c, c, (1 - (long long)c) & 0xFFFF});
    segs.push_back({0xFFFF, 0xFFFF, 1});
    const long long n = (long long)segs.size(), sel = std::bit_width((unsigned long long)n) - 1;
    be(sub, {4, 16 + 8 * n, 0, 2 * n, 2LL << sel, sel, 2 * n - (2LL << sel)}, 2);
    for (auto& s : segs) be(sub, {s[1]}, 2);
    be(sub, {0}, 2);
    for (auto& s : segs) be(sub, {s[0]}, 2);
    for (auto& s : segs) be(sub, {s[2]}, 2);
    for (long long i = 0; i < n; i++) be(sub, {0}, 2);
    sub[2] = (unsigned char)(sub.size() >> 8), sub[3] = (unsigned char)sub.size();
    be(cmap, {0, 1, 3, 1}, 2), be(cmap, {12}, 4);
    cmap.insert(cmap.end(), sub.begin(), sub.end());
    const std::pair<const char*, Bytes*> tables[] = {{"cmap", &cmap}, {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
                                                     {"hmtx", &hmtx}, {"loca", &loca}, {"maxp", &maxp}};
    be(b, {0x10000}, 4), be(b, {7, 0, 0, 0}, 2);
    Bytes body;
    for (auto& [tag, data] : tables) {
        b.insert(b.end(), tag, tag + 4);
        be(b, {0, 12 + 16 * 7 + (long long)body.size(), (long long)data->size()}, 4);
        body.insert(body.end(), data->begin(), data->end());
        while (body.size() % 4) body.push_back(0);
    }
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

/// a folder's files as the host's romfs_read serves them (vk_paint.cpp's reader)
static RomfsRead folder(const fs::path& dir) {
    return [dir](const std::string& rel, Bytes& out) { return read_file((dir / rel).string(), out); };
}

TEST_CASE("the game font reader on synthetic files") {
    TempDir tmp;
    const fs::path root = tmp.path;
    const Bytes latin = ttf({'A', 'a'}), hebrew = ttf({0x05D0});
    Bytes dict(64);
    for (size_t i = 0; i < dict.size(); i++) dict[i] = (unsigned char)(i * 7 + 3);
    const Bytes& font = latin;
    CHECK_ROW("the Latin font has Latin letters", has_latin(latin));
    CHECK_ROW("the Hebrew font has none", !has_latin(hebrew));
    CHECK_ROW("not a font at all", !has_latin(Bytes(64, 7)));
    const uint32_t key = 0xA1B2C3D4u;
    const char* scalable = "Font2/Scalable/";
    auto set_up = [&](const fs::path& dir, const Bytes& pack, const Bytes& raw_font) {
        write(dir / "Pack/ZsDic.pack.zs", pack);
        write(dir / (std::string(scalable) + "Test.Nin_Ounce_NVN2.bfotf.zs"), raw_font);
    };

    // ---- good: the font's own bytes ----
    set_up(root / "good", zframe(sarc("zs.zsdic", dict)), zframe(bfotf(font, key)));
    {
        Reader r;
        CHECK_ROW("opens", r.open(folder(root / "good")));
        CHECK_ROW("the font back", r.read("Test") == font);
        CHECK_ROW("a font it does not have", r.read("Other").empty());
    }
    // ---- a TrueType font (its tag 00 01 00 00) too ----
    {
        Bytes ttf = font;
        ttf[0] = 0, ttf[1] = 1, ttf[2] = 0, ttf[3] = 0;
        CHECK_ROW("a TrueType font", bfotf_font(bfotf(ttf, key)) == ttf);
    }
    // ---- a font of another script: passed over, so the menu takes Libertinus ----
    {
        set_up(root / "hebrew", zframe(sarc("zs.zsdic", dict)), zframe(bfotf(hebrew, key)));
        Reader r;
        CHECK_ROW("opens", r.open(folder(root / "hebrew")));
        CHECK_ROW("no Latin letters: not used", r.read("Test").empty());
        CHECK_ROW("though it is a font", bfotf_font(bfotf(hebrew, key)) == hebrew);
    }
    // ---- the archive: a truncated frame, a name offset past it, a longer name that starts the same ----
    {
        Bytes pack = zframe(sarc("zs.zsdic", dict));
        pack.resize(pack.size() - 10);
        set_up(root / "truncated", pack, zframe(bfotf(font, key)));
        Reader r;
        CHECK_ROW("a truncated dictionary pack", !r.open(folder(root / "truncated")));
    }
    {
        set_up(root / "offset", zframe(sarc("zs.zsdic", dict, 0x400000)), zframe(bfotf(font, key)));
        Reader r;
        CHECK_ROW("a name offset past the archive", !r.open(folder(root / "offset")));
    }
    {
        set_up(root / "prefix", zframe(sarc("zs.zsdicX", dict)), zframe(bfotf(font, key)));
        Reader r;
        CHECK_ROW("only the exact name", !r.open(folder(root / "prefix")));
    }
    {
        Bytes a = sarc("zs.zsdic", dict);
        a[0] = 'X';
        Bytes out;
        CHECK_ROW("not a SARC", !sarc_file(a, "zs.zsdic", out));
        CHECK_ROW("a SARC too short", !sarc_file(Bytes(a.begin(), a.begin() + 0x10), "zs.zsdic", out));
    }
    // ---- the font: a truncated frame, a wrong size word, a wrong tag ----
    {
        Bytes f = zframe(bfotf(font, key));
        f.resize(f.size() / 2);
        set_up(root / "font-truncated", zframe(sarc("zs.zsdic", dict)), f);
        Reader r;
        CHECK_ROW("opens", r.open(folder(root / "font-truncated")));
        CHECK_ROW("a truncated font frame", r.read("Test").empty());
    }
    CHECK_ROW("a wrong size word", bfotf_font(bfotf(font, key, 1)).empty() && bfotf_font(bfotf(font, key, -1)).empty());
    {
        Bytes bad = font;
        bad[0] = 'X';
        CHECK_ROW("a wrong tag", bfotf_font(bfotf(bad, key)).empty());
    }
    CHECK_ROW("too short for a header", bfotf_font(Bytes(10, 0)).empty());
    CHECK_ROW("the header alone", bfotf_font(bfotf(Bytes(), key)).empty());
    {
        Reader r;
        CHECK_ROW("no folder", !r.open(folder(root / "no-such")) && r.read("Test").empty());
        CHECK_ROW("a folder with nothing", !r.open(folder(root / "none")));
    }
}
