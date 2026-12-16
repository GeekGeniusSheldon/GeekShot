// pool_lookup's import attempts (vk_memory.cpp, cut) against a driver that refuses (#859): a refusal is logged "not
// imported" and counted as refused, lookups of the held range ask no driver and are counted apart, and the "imported in"
// and close lines count only the imports made.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "check.h"
#include "std_all.h"
#include "gpu/vk/import_hold.h"

namespace mkwvk {
static std::vector<std::string> lines;
static void logf(const char* fmt, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    lines.push_back(b);
}
static size_t count(const char* a, const char* b = "") {
    size_t n = 0;
    for (const std::string& l : lines) n += l.find(a) != std::string::npos && l.find(b) != std::string::npos;
    return n;
}
struct Pool { uint64_t lo = 0, hi = 0; };
#include "cut/import_log_guest_pool.inc"
;
static int failures;
static std::atomic<int64_t> st_imports_made{0}, st_imports_refused{0}, st_imports_held{0};
static ImportHolds import_holds;
static std::mutex import_holds_mu;
static thread_local bool import_cooling;
static thread_local VkResult import_result = VK_SUCCESS;
static int64_t now_ms = 1000;
static int64_t import_now_ms() { return now_ms; }
#include "cut/import_log_holds.inc"
// (import_pool's contract: held, false at once with no driver call; refused, its VkResult and the range held)
static unsigned driver_calls;
static VkResult driver_answer = VK_SUCCESS;
static bool import_pool(uint64_t lo, uint64_t hi, Pool& p) {
    import_cooling = false;
    import_result = VK_SUCCESS;
    if (import_on_hold(lo, hi)) return false;
    driver_calls++;
    if (driver_answer != VK_SUCCESS) {
        import_result = driver_answer;
        import_remember_failure(lo, hi);
        return false;
    }
    p.lo = lo, p.hi = hi;
    return true;
}
// (alias isolation, vk_memory.cpp: off here, as off macOS)
static const bool alias_isolation = false;
static bool alias_conflict(uint64_t, uint64_t) { return false; }
static void admission_guard(uint64_t, uint64_t) {}
static bool attempt(uint64_t at, uint64_t size) {   // (one planned range; the retry pass's plan the same)
    const GuestPool range{at, at + size};
    uint64_t lo = at & ~0xffffull, hi = (at + size + 0xffff) & ~0xffffull;
    auto plan = [&](bool) { return false; };
    const bool prefer_narrow = false;
    const uint64_t first_lo = lo, first_hi = hi;
    Pool p;
    bool ok = false;
    const bool admitting = false, escaped = false;
    auto cut = [&]() -> Pool* {
#include "cut/import_log_attempt.inc"
        static Pool made;
        made = p;
        return &made;
    };
    return cut() != nullptr;
}
#include "cut/import_log_close.inc"
}  // namespace mkwvk

TEST_CASE("import attempts counted apart: made, refused by the driver, held (#859)") {
    using namespace mkwvk;
    const uint64_t base = 0x80000000ull, mb = 1ull << 20;
    driver_answer = VK_ERROR_INVALID_EXTERNAL_HANDLE;
    CHECK(!attempt(base, mb));
    CHECK(driver_calls == 1);
    CHECK(count("not imported", "VkResult -1000072003") == 1);
    CHECK(count("imported in") == 0);
    CHECK((st_imports_refused == 1 && st_imports_made == 0));
    for (int i = 0; i < 1000; i++) attempt(base, mb);   // (held: no driver, no import, counted apart, said once)
    CHECK(driver_calls == 1);
    CHECK(count("imported in") == 0);
    CHECK(st_imports_held == 1000);
    CHECK((st_imports_made == 0 && st_imports_refused == 1));
    CHECK(count("held range") == 1);
    now_ms += ImportHolds::kGapMs;
    driver_answer = VK_SUCCESS;
    CHECK(attempt(base, mb));
    CHECK((driver_calls == 2 && st_imports_made == 1));
    for (uint64_t i = 1; i < 256; i++) attempt(base + i * 16 * mb, mb);
    CHECK(count("imported in", "(256 imports,") == 1);
    CHECK(count("(256 imports,", "1 refused, 1000 lookups held") == 1);
    driver_answer = VK_ERROR_INVALID_EXTERNAL_HANDLE;
    for (uint64_t i = 0; i < 20; i++) attempt(base + (300 + i) * 16 * mb, mb);
    CHECK(count("not imported") == 16);
    CHECK((st_imports_refused == 21 && st_imports_made == 256));
    lines.clear();
    import_stats_log("close");
    CHECK(count("vk: imports at close: 256 made", "21 refused by the driver, 1000 lookups waited on a held range") == 1);
}
