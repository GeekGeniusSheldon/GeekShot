// The shaders seed reader (vk_shader.cpp seed_open, cut, with stand-ins for the parser and the cache) stays inside the file:
// cut short, counts and sizes past its end, a stage that does not exist give no seed; the valid one its programs.
#include "check.h"
#include "std_all.h"
#include <random>
#define _fseeki64 fseeko
#define _ftelli64 ftello
namespace Shader { struct ProgramHeader { uint8_t b[0x50]; }; }
constexpr size_t kControlSize = 8;
static bool control_end(const uint8_t* c, uint32_t* end) { uint32_t v; std::memcpy(&v, c, 4); *end = v; return true; }
static uint64_t code_key(const uint8_t* c, const uint8_t* code, uint32_t n) { (void)c; (void)code; return n; }
static void disk_init() {}
static bool disk_listing = false;
static std::unordered_set<uint64_t> seed_keys;
static bool env_on(const char* n) { const char* v = std::getenv(n); return v && *v && *v != '0'; }   // (RX_VK_SEED_CHECK: seed_keys is filled only then)
// The seed file, in memory: a file written again for each of the 20000 mutations waits for the disk each time on some file
// systems, most likely why this check ran into the 600 s limit on one CI runner.
static std::vector<uint8_t> the_file;
static std::string seed_path() { return "longshot_shaders.bin"; }
static FILE* open_the_file(const char*, const char* mode) {
    FILE* f = fmemopen(the_file.data(), the_file.size(), mode);
    REQUIRE(f);
    return f;
}
struct SeedStage {
    uint64_t key = 0;
    uint32_t stage = 0, end = 0;
    size_t control = 0, code = 0;
    uint8_t sph[sizeof(Shader::ProgramHeader)]{};
};
struct Seed {
    std::vector<uint8_t> blob;
    std::vector<SeedStage> stages;
    std::vector<std::vector<uint32_t>> programs;
    std::unordered_map<uint64_t, uint32_t> index;
} seed;
#define fopen open_the_file
#include "cut/seed_open.inc"
#undef fopen
static void put32(std::vector<uint8_t>& b, uint32_t v) { const uint8_t* p = (const uint8_t*)&v; b.insert(b.end(), p, p + 4); }
static std::vector<uint8_t> valid() {
    std::vector<uint8_t> b(8);
    std::memcpy(b.data(), "HKSEED01", 8);
    put32(b, 2), put32(b, 2);              // programs, stages
    for (int s = 0; s < 2; s++) {          // {u32 a, u32 b, stage, control size, code size} control, code
        put32(b, 0), put32(b, 0), put32(b, (uint32_t)s), put32(b, 8), put32(b, 16);
        put32(b, 16), put32(b, 0);          // control: its code end
        b.insert(b.end(), 16, (uint8_t)(0x40 + s));
    }
    put32(b, 2), put32(b, 0), put32(b, 1);  // program 0: stages 0 and 1
    put32(b, 1), put32(b, 1);               // program 1: stage 1
    return b;
}
static size_t read(const std::vector<uint8_t>& b) {
    the_file = b;
    seed = Seed{};
    return seed_open();
}
TEST_CASE("the seed reader keeps to the file: cut, oversized counts and sizes, bad stage indices, 20000 mutations") {
    const std::vector<uint8_t> good = valid();
    CHECK_MESSAGE((read(good) == 2 && seed.stages.size() == 2 && seed.programs[0].size() == 2 && seed.programs[1][0] == 1),
            "the valid seed");
    for (size_t n = 16; n < good.size(); n++) {
        std::vector<uint8_t> cut(good.begin(), good.begin() + (ptrdiff_t)n);
        CHECK_MESSAGE(read(cut) == 0, "a seed cut short");
    }
    auto with = [&](size_t at, uint32_t v) { std::vector<uint8_t> b = good; std::memcpy(b.data() + at, &v, 4); return b; };
    CHECK_MESSAGE(read(with(12, 0x10000000u)) == 0, "a stage count past the file");
    CHECK_MESSAGE(read(with(8, 0x7fffffffu)) == 0, "a program count past the file");
    CHECK_MESSAGE(read(with(16 + 16, 0xfffffff0u)) == 0, "a stage's code size past the file");
    const size_t lists = good.size() - 20;
    CHECK_MESSAGE(read(with(lists, 0x40000000u)) == 0, "a program list count past the file");
    CHECK_MESSAGE(read(with(lists + 4, 1000)) == 0, "a program naming a stage that does not exist");
    std::mt19937 rng(12345);
    for (int i = 0; i < 20000; i++) {
        std::vector<uint8_t> b = good;
        const int edits = 1 + (int)(rng() % 4);
        for (int k = 0; k < edits; k++) b[16 + rng() % (b.size() - 16)] = (uint8_t)rng();
        if (rng() % 4 == 0) b.resize(16 + rng() % (b.size() - 16));
        const size_t n = read(b);
        for (const auto& list : seed.programs)
            for (const uint32_t k : list)
                if (k >= seed.stages.size()) FAIL("mutation ", i, ": a program names a stage that does not exist");
        (void)n;
    }
}
