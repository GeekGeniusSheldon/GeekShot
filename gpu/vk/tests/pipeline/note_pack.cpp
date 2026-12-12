// The pipeline notes' packed records (gpu/vk/note_pack.h): a record is its runs of non-zero bytes. Round trips, damaged
// runs refused, a file of whole records converted, a part record cut, an append that fails leaves the file. Synthetic data.
#include "check.h"
#include "gpu/vk/note_pack.h"

constexpr size_t N = 27144;

static std::vector<uint8_t> record(unsigned seed) {   // (mostly zeros, runs of every kind at the ends and between)
    std::vector<uint8_t> r(N, 0);
    for (unsigned i = 0; i < 100; i++) r[(seed * 7919u + i * 271u) % N] = (uint8_t)(i + 1);
    r[0] = (uint8_t)seed, r[N - 1] = (uint8_t)(seed + 1);
    for (unsigned i = 500; i < 520; i++) r[i] = 9;
    r[600] = r[604] = r[609] = 1;
    return r;
}

static void append_raw(const std::string& path, const void* p, size_t n) {
    FILE* f = std::fopen(path.c_str(), "ab");
    std::fwrite(p, 1, n, f);
    std::fclose(f);
}

TEST_CASE("a record packs, unpacks and refuses damage") {
    std::vector<uint8_t> body, out(N);
    for (const auto& r : {record(1), record(2), std::vector<uint8_t>(N, 0), std::vector<uint8_t>(N, 7)}) {
        note_pack::pack(r.data(), N, body);
        CHECK((note_pack::unpack(body.data(), body.size(), out.data(), N) && out == r));
        CHECK(!note_pack::unpack(body.data(), body.size() - 1, out.data(), N));
        CHECK(!note_pack::unpack(body.data(), body.size(), out.data(), N - 1));
    }
    bool packed = true;
    CHECK((note_pack::head_ok(N, N, packed) && !packed));
    CHECK((note_pack::head_ok(N | note_pack::kPacked, N, packed) && packed));
    CHECK(!note_pack::head_ok(N + 8, N, packed));
}

TEST_CASE("a file is converted, walked, cut and appended to") {
    TempDir dir;
    const std::string path = dir / "notes.bin";
    std::vector<uint8_t> out(N);
    {   // (whole records, the last cut short: converted without it)
        const uint64_t head[2] = {0x1234, N};
        append_raw(path, head, 16);
        for (unsigned k = 1; k <= 3; k++) append_raw(path, record(k).data(), N);
        append_raw(path, record(4).data(), 100);
    }
    CHECK(note_pack::convert(path, N));
    CHECK(!note_pack::convert(path, N));   // (packed already)
    CHECK(std::filesystem::file_size(path) < 3000);
    const auto whole = std::filesystem::file_size(path);
    {
        FILE* f = std::fopen(path.c_str(), "rb");
        uint64_t head[2];
        std::vector<uint8_t> scratch;
        CHECK((std::fread(head, 8, 2, f) == 2 && head[0] == 0x1234 && head[1] == (N | note_pack::kPacked)));
        for (unsigned k = 1; k <= 3; k++) CHECK((note_pack::read_record(f, out.data(), N, scratch) == 1 && out == record(k)));
        CHECK(note_pack::read_record(f, out.data(), N, scratch) == 0);
        size_t count = 0;
        int64_t end = 0;
        CHECK((note_pack::walk(f, N, count, end) == note_pack::Walk::whole && count == 3 && end == (int64_t)whole));
        std::fclose(f);
    }
    const uint8_t part[6] = {200, 0, 0, 0, 1, 2};
    append_raw(path, part, 6);
    bool cut = false;
    CHECK((note_pack::cut_tail(path, N, cut) && cut && std::filesystem::file_size(path) == whole));
    CHECK((note_pack::cut_tail(path, N, cut) && !cut && std::filesystem::file_size(path) == whole));
    const uint32_t huge[2] = {0xFFFFFFFFu, 0};   // (a length no record has: from there on nothing is found, and it is cut)
    append_raw(path, huge, 8);
    CHECK((note_pack::cut_tail(path, N, cut) && cut && std::filesystem::file_size(path) == whole));
    CHECK((!note_pack::cut_tail(path + ".none", N, cut) && !cut));   // (a file that cannot be walked is left)
    FILE* f = std::fopen(path.c_str(), "ab");
    CHECK((note_pack::append(f, path, record(5).data(), N, true) && f));
    std::fclose(f);
    const auto grown = std::filesystem::file_size(path);
    CHECK(grown > whole);
    f = std::fopen(path.c_str(), "rb");   // (a stream no write goes through, as a full disk's: the file as it was, closed)
    CHECK((!note_pack::append(f, path, record(6).data(), N, true) && !f));
    CHECK(std::filesystem::file_size(path) == grown);
    for (const auto& e : std::filesystem::directory_iterator(dir.path))   // (no staging file left)
        CHECK(e.path().filename().string().find(".packing") == std::string::npos);
}
