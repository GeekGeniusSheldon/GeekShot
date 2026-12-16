// The staging arenas a load used a moment ago are kept (vk_texture.cpp staging() and texture_frame's give-back, cut), so frames
// that stage in a row do not make one each time; arenas are 16 MB (#637), two stay warm, and memory pressure lets them go.
#include <vulkan/vulkan.h>
#include "std_all.h"
#include "self_run.h"
#include "src_rules.h"
#include "settings_stand_in.h"

namespace fixture {
void require(bool ok, const char* why) {
    if (!ok) {
        printf("FAIL: %s\n", why);
        std::exit(1);
    }
}
int64_t now_ns = 1'000'000'000;
}  // namespace fixture
namespace std::chrono {
struct steady_clock_stand_in {
    using duration = std::chrono::nanoseconds;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<steady_clock_stand_in, duration>;
    static constexpr bool is_steady = true;
    static time_point now() { return time_point(duration(fixture::now_ns)); }
};
}  // namespace std::chrono
namespace fixture {
struct VmaAllocation_T {};
using VmaAllocation = VmaAllocation_T*;
unsigned makes = 0, destroys = 0;
uint8_t mapped_stand_in;   // (never written: the cases only count arenas)
uint64_t rec_value = 1, completed_value = 0;
struct { VkPhysicalDeviceProperties props{}; } dev;
bool create_buffer(uint64_t, VkBufferUsageFlags, bool, VkBuffer& b, VmaAllocation& a, void** map) {
    a = new VmaAllocation_T;
    b = reinterpret_cast<VkBuffer>(a);
    *map = &mapped_stand_in;
    makes++;
    return true;
}
void destroy_buffer(VkBuffer b, VmaAllocation a) {
    require(a && b == reinterpret_cast<VkBuffer>(a), "an arena is destroyed with its own allocation");
    delete a;
    destroys++;
}
void logf(const char*, ...) {}
int tex_btree_fast_cur_mode() { const char* e = std::getenv("FAST"); return e ? std::atoi(e) : 0; }
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
void logf_at(LogLevel, const char*, ...) {}
// (texture_frame's: Linux memory pressure is on, and it has just begun; VRAM is near what the driver allows. The cases
// set them)
bool linux_pressed = false, linux_entered_pressure = false;
namespace rec {
inline uint64_t ring_mark() { return 0; }
struct RetiredCompleted { explicit RetiredCompleted(uint64_t) {} };
}  // namespace rec
uint8_t pool_pressure = 0;   // (0 normal, 1 pressed, 2 critical)
#define steady_clock steady_clock_stand_in   // (the cut's clock is the fixture's)
#include "cut/burst_arenas.inc"
#include "cut/burst_staging.inc"
uint64_t give_back(uint64_t completed, uint64_t keep) {
    const uint64_t keep_now = keep;   // (vk_texture.cpp: off macOS, keep as it is)
    uint64_t kept = 0;
#include "cut/burst_give_back.inc"
    return kept;
}
#undef steady_clock

constexpr uint64_t MB = 1ull << 20;
// (what is kept between loads: one 16 MB arena here, RX_VK_STAGING_KEEP_MB=16, so that the rule is what keeps the second
// of two taking turns; the rule's own 128 MB on a card of 6.5 GB or less and 256 MB above hold eight and sixteen)
uint64_t keep = 16 * MB;
const std::vector<uint64_t> kLoad(20, 15 * MB);   // (a load: 15 + 15 MB do not fit one arena, so twenty, 320 MB)
// One frame: a submission that stages the pieces, then the present. The GPU finishes a frame's submission between that
// frame's present and the next one (one frame in flight)
void frame(const std::vector<uint64_t>& pieces, int64_t ms = 33) {
    rec_value++;
    for (uint64_t n : pieces) require(staging(n).buffer != VK_NULL_HANDLE, "a piece is staged");
    completed_value = rec_value - 1;
    give_back(completed_value, keep);
    now_ns += ms * 1'000'000;
}
uint64_t held() {
    uint64_t n = 0;
    for (const Arena& a : arenas) n += a.size;
    return n;
}

int run(const char* name) {
    const std::string test = name;
    const bool off = getenv("RX_VK_STAGING_BURST_S") && atoll(getenv("RX_VK_STAGING_BURST_S")) == 0;
    dev.props.limits.nonCoherentAtomSize = 64;
    if (test == "consecutive") {
        // a little staged in each of 20 frames in a row: the frame before's arena is not the GPU's to give yet, so two take
        // turns. Kept to one arena, the idle one of the two went at every second present and was made again a frame later
        for (int i = 0; i < 20; i++) frame({1 * MB});
        if (off) require(makes >= 8, "RX_VK_STAGING_BURST_S=0: an arena made every second frame, as before");
        else require(makes == 2 && destroys == 0, "two arenas made for 20 frames in a row, none given back between");
        require(st_arena_makes.load() == makes, "every arena made is counted, for the log's line");
    } else if (test == "settles") {
        keep = 64 * MB;   // (four arenas: more than the two kept warm)
        frame({15 * MB, 15 * MB, 15 * MB, 15 * MB});
        for (int i = 0; i < 70; i++) frame({});   // (2.3 s with nothing staged)
        require(arenas.size() == 4 && held() == 64 * MB, "the load over, what is kept between loads is left");
        for (int i = 0; i < 6; i++) frame({}, 1000);
        require(arenas.size() == 4, "nothing staged for 8 s, no memory pressure: all kept");
        for (int i = 0; i < 25; i++) frame({}, 1000);
        require(arenas.size() == 2 && held() == 32 * MB, "nothing staged for 30 s: two kept warm, the others gone");
    } else if (test == "cap") {
        frame(kLoad);
        require(arenas.size() == 20, "twenty arenas for twenty pieces of 15 MB");
        frame({});
        if (off) require(held() == 16 * MB, "RX_VK_STAGING_BURST_S=0: what is kept between loads, as before");
        else require(held() == 256 * MB, "at most 256 MB of the arenas just used are kept");
    } else if (test == "big") {
        frame({100 * MB});
        require(arenas.size() == 1 && arenas[0].size == 100 * MB, "a piece over 16 MB has an arena of its size");
        frame({});
        require(arenas.empty(), "an arena over 16 MB goes once the GPU is done with it, used a moment ago or not");
    } else if (test == "keep256") {
        keep = 256 * MB;   // (a card over 6.5 GB: the rule adds nothing to what it keeps)
        for (int i = 0; i < 20; i++) frame({1 * MB});
        require(makes == 2 && destroys == 0, "256 MB kept between loads: two arenas for 20 frames, as before");
        frame(kLoad);
        frame({});
        require(held() == 256 * MB, "256 MB kept between loads: no more than that after a load");
    } else if (test == "pressure") {
        // Linux memory pressure: an idle arena goes after 5 s, not 30 (two stay warm), and when the pressure begins the
        // idle ones go at once, the ones a load used a moment ago too
        keep = 64 * MB;
        frame({15 * MB, 15 * MB, 15 * MB, 15 * MB});
        for (int i = 0; i < 70; i++) frame({});
        require(arenas.size() == 4, "the load over: four arenas kept");
        linux_pressed = true;
        for (int i = 0; i < 6; i++) frame({}, 1000);
        require(arenas.size() == 2, "under memory pressure, nothing staged for 5 s: two kept warm, the others gone");
        linux_pressed = false;
        for (int i = 0; i < 20; i++) frame({1 * MB});
        require(arenas.size() == 2, "two arenas taking turns again");
        linux_entered_pressure = true;
        frame({});
        require(arenas.empty(), "the pressure begins: the idle arenas go at once");
    } else if (test == "short") {
        // VRAM near what the driver allows (over 90% of it, or Linux memory pressure on an integrated GPU): the rule is off,
        // and what stays is what the card keeps between loads, as before the rule. On a card of 6.5 GB or less the arenas are
        // VRAM behind the BAR: the 192 MB more would come off what a load's textures need
        pool_pressure = 1;
        frame(kLoad);
        require(arenas.size() == 20, "twenty arenas for twenty pieces of 15 MB");
        frame({});
        require(held() == 16 * MB, "VRAM short: what is kept between loads, not a burst's 256 MB");
        const unsigned loaded = makes;
        for (int i = 0; i < 20; i++) frame({1 * MB});
        require(makes >= loaded + 8, "VRAM short: an arena made every second frame, as before the rule");
        pool_pressure = 0;   // (room again: the rule is back)
        const unsigned before = makes;
        for (int i = 0; i < 20; i++) frame({1 * MB});
        require(makes <= before + 1, "room again: two arenas take turns, none made every second frame");
        frame(kLoad);
        frame({});
        require(held() == 256 * MB, "room again: at most 256 MB of the arenas just used are kept");
    } else {
        require(false, "a known case");
    }
    return 0;
}
} // namespace fixture

TEST_CASE("arenas staged into a moment ago are kept through a load's burst; RX_VK_STAGING_BURST_S=0 as before") {
    for (const char* fast : {"0", "1"})
        for (const char* c : {"consecutive", "settles", "cap", "big", "keep256", "pressure", "short"}) {
            ScopedEnv f("FAST", fast), b("RX_VK_STAGING_BURST_S", nullptr);
            CAPTURE(c);
            CAPTURE(fast);
            const SelfRun r = run_self(c);
            CHECK_MESSAGE(r.status == 0, r.out);
        }
    for (const char* c : {"consecutive", "cap", "big"}) {
        ScopedEnv b("RX_VK_STAGING_BURST_S", "0");
        CAPTURE(c);
        const SelfRun r = run_self(c);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

LS_SELF_MAIN(fixture::run)
