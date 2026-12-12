// The prompts' cache files (host/prompts_cache.c) when a write fails part way (the disk full: a file size limit): the last
// good file and its key stay, nothing is left beside them, going back serves the same bytes; a later write replaces both.
#include "self_run.h"
#include <sstream>
namespace fs = std::filesystem;
extern "C" int cache_main(char** argv);
static int run_case(const std::string& name) {
    std::istringstream in(name);
    std::vector<std::string> a(7);
    for (auto& s : a) in >> s;
    std::vector<char*> argv;
    for (auto& s : a) argv.push_back(s.data());
    return cache_main(argv.data());
}

static const size_t kGame = 300000, kAt = 140000, kLen = 64;   // (three of write_patched's 128 KB chunks; a run in the second)

static std::string unpack(const std::string& d) {   // (a zstd frame of raw blocks)
    size_t at = 10;
    std::string out;
    for (;;) {
        REQUIRE(at + 3 <= d.size());
        const uint32_t bh = (uint8_t)d[at] | (uint8_t)d[at + 1] << 8 | (uint8_t)d[at + 2] << 16;
        CHECK(((bh >> 1) & 3) == 0);
        out += d.substr(at + 3, bh >> 3);
        at += 3 + (bh >> 3);
        if (bh & 1) {
            CHECK(at == d.size());
            return out;
        }
    }
}

TEST_CASE("a write cut at the disk's end keeps the last good file and its key") {
    TempDir t;
    const fs::path game = t.path / "Common.bntx", out = t.path / "Common.bntx.zs", key = t.path / "Common.key",
                   base = t.path / "Common.bntx.base";
    std::string g(kGame, 0);
    for (size_t i = 0; i < kGame; i++) g[i] = (char)(i * 7 & 0xFF);
    write_file(game.string(), g.data(), g.size());
    std::string b = "HPBS";   // (the game's bytes under the run: version 1, size, no samples, one run)
    const uint32_t head[5] = {1, (uint32_t)kGame, 0, 0, 1}, run[2] = {(uint32_t)kAt, (uint32_t)kLen};
    b.append((const char*)head, sizeof head).append((const char*)run, sizeof run).append(g, kAt, kLen);
    write_file(base.string(), b.data(), b.size());
    auto write = [&](const char* h, const char* byte, long limit) {
        const SelfRun r = run_self(game.string() + " " + out.string() + " " + key.string() + " " + h + " " + byte + " " +
                                   std::to_string(limit) + " " + base.string());
        CHECK(r.status == 0);
        return r.out == "1\n";
    };
    auto want = [&](char c) { std::string w = g; w.replace(kAt, kLen, kLen, c); return w; };
    auto left = [&] { int n = 0; for (auto& e : fs::directory_iterator(t.path)) n++; return n - 4; };
    REQUIRE(write("a", "A", 0));
    const std::string a_bytes = read_file(out.string()), a_key = read_file(key.string());
    CHECK(unpack(a_bytes) == want('A'));
    CHECK(a_key == "000000000000000a");
    CHECK(!write("b", "B", 200000));   // (the limit inside the second chunk)
    CHECK(read_file(out.string()) == a_bytes);
    CHECK(read_file(key.string()) == a_key);
    CHECK(left() == 0);
    CHECK(write("a", "A", 0));
    CHECK(read_file(out.string()) == a_bytes);
    CHECK(write("b", "B", 0));
    CHECK(unpack(read_file(out.string())) == want('B'));
    CHECK(read_file(key.string()) == "000000000000000b");
    CHECK(left() == 0);
}

LS_SELF_MAIN(run_case)
