// The renderer's imports line (vk_memory.cpp, imports_give_back, cut) counts by bytes the imports no game pool overlaps
// any more and those unbound for 600 submissions, after the line's text as it was (the tools that read it match that).
#include "check.h"
#include "std_all.h"
struct Pool { uint64_t lo = 0, hi = 0, last_value = 0; };
static uint64_t mem_rec_value = 1000, st_retired_imports_freed = 5, st_retired_import_bytes_freed = 7ull << 20;
static std::map<uint64_t, Pool> imported;
#include "cut/import_log_guest_pool.inc"
;
static std::vector<GuestPool> guest_pools;
static std::string line;
static void logf(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    line = buf;
}
static void imports_line(size_t retired_alive, uint64_t retired_bytes) {
    if (true) {
#include "cut/imports_line.inc"

TEST_CASE("the imports line counts imports outside every game pool and unbound for 600 submissions") {
    const uint64_t MB = 1ull << 20, A = 0x1000000000ull;
    struct Import { uint64_t lo, hi, last; };
    struct Case { const char* name; std::vector<std::pair<uint64_t, uint64_t>> pools; std::vector<Import> imports; const char* tail; };
    std::vector<Case> cases = {
        {"none", {}, {}, "0 live (0 MB)|0 (0 MB)|0 (0 MB)"},
        {"in a pool", {{A, A + 64 * MB}}, {{A + 8 * MB, A + 16 * MB, 1000}}, "1 live (8 MB)|0 (0 MB)|0 (0 MB)"},
        {"in part", {{A + 4 * MB, A + 6 * MB}}, {{A, A + 8 * MB, 1000}, {A + 5 * MB, A + 16 * MB, 1000}},
         "2 live (19 MB)|0 (0 MB)|0 (0 MB)"},
        {"past a short pool", {{A, A + 64 * MB}, {A + MB, A + 2 * MB}}, {{A + 32 * MB, A + 40 * MB, 1000}},
         "1 live (8 MB)|0 (0 MB)|0 (0 MB)"},
        {"outside", {{A, A + 8 * MB}, {A + 64 * MB, A + 72 * MB}},
         {{A + 16 * MB, A + 48 * MB, 1000}, {A + 56 * MB, A + 64 * MB, 1000}, {A + 8 * MB, A + 12 * MB, 1000}, {A + 2 * MB, A + 4 * MB, 1000}},
         "4 live (46 MB)|3 (44 MB)|0 (0 MB)"},
        {"idle", {{A, A + 64 * MB}},   // (599, 600, never bound, bound after the recording's value)
         {{A, A + MB, 401}, {A + MB, A + 3 * MB, 400}, {A + 3 * MB, A + 7 * MB, 0}, {A + 7 * MB, A + 15 * MB, 1200}},
         "4 live (15 MB)|0 (0 MB)|2 (6 MB)"},
        {"both", {}, {{A, A + 2 * MB, 0}}, "1 live (2 MB)|1 (2 MB)|1 (2 MB)"},
        {"many", {}, {}, "300 live (300 MB)|100 (100 MB)|60 (60 MB)"},
    };
    for (uint64_t i = 0; i < 300; i++) {   // (every third pool gone, every fifth import idle)
        cases.back().imports.push_back({A + i * 2 * MB, A + i * 2 * MB + MB, i % 5 ? 1000u : 100u});
        if (i % 3) cases.back().pools.push_back({A + i * 2 * MB, A + i * 2 * MB + MB});
    }
    for (const Case& c : cases) {
        CAPTURE(c.name);
        imported.clear(), guest_pools.clear();
        for (const Import& i : c.imports) imported[i.lo] = Pool{i.lo, i.hi, i.last};
        for (auto& [lo, hi] : c.pools) guest_pools.push_back({lo, hi});
        std::sort(guest_pools.begin(), guest_pools.end(),
                  [](const GuestPool& a, const GuestPool& b) { return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi; });
        GuestPool::link(guest_pools);
        imports_line(2, 3 * MB);
        const std::string t = c.tail, live = t.substr(0, t.find('|')), rest = t.substr(t.find('|') + 1);
        CHECK(line == "vk: imports: " + live + ", 2 retired still imported (3 MB), 5 retired given back (7 MB); outside every game pool " +
                          rest.substr(0, rest.find('|')) + "; unbound 600+ submissions " + rest.substr(rest.find('|') + 1));
    }
}
