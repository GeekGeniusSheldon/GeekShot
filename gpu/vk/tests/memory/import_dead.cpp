// Imports no game pool covers any more are given back (import_dead.h, vk_memory.cpp imports_dead_give_back): after 600
// submissions outside every pool (60 under pressure), the GPU past their last binding and the replay past what the game had
// queued; never mirrored ones; the evicted pools' wait (30 s, 2 s pressed); a submit the driver refused for want of memory
// presses them as the system heap's probe does (vk_replay.cpp submit_give_back). The cut code over stand-ins, each switch way.
#include "self_run.h"
#include "source_text.h"
#include "std_all.h"

#include "import_dead.h"
#include "retired_give_back.h"

struct Pool {   // (the fields the cut code reads)
    uint64_t lo = 0, hi = 0;
    enum : uint8_t { MIRROR_NONE, MIRROR_WANTED, MIRROR_ON, MIRROR_REFUSED } mstate = MIRROR_NONE;
    uint64_t last_value = 0, retired_value = 0;
    int64_t retired_ms = 0;
    uint64_t dead_value = 0, dead_pushed = 0;
};
uint64_t mem_rec_value = 0, mem_completed = 0, mem_rec_high = 0, mem_replayed = 0;
std::map<uint64_t, Pool> imported;

#include "cut/memory_guest_pool.inc"
;

std::vector<GuestPool> guest_pools;
std::deque<std::map<uint64_t, Pool>::node_type> evicted_pools;
uint64_t evicted_import_bytes = 0;
std::vector<std::pair<uint64_t, uint64_t>> cleared;   // (the page table's ranges set to 0)
void guest_pages_set(uint64_t lo, uint64_t hi, uint64_t address) {
    if (!address) cleared.push_back({lo, hi});
}
std::map<uint64_t, Pool>::node_type imported_take(std::map<uint64_t, Pool>::iterator it) { return imported.extract(it); }
int64_t now_ms = 0;
int64_t import_now_ms() { return now_ms; }
uint64_t pools_gen = 0;
void update_bind_stamp_fast() {}
Pool* last_pool = nullptr;
Pool* pool_cache[4] = {};
bool mirror_on() { return false; }
void publish_cap_ranges() {}
retired_give_back::Mode the_mode = retired_give_back::Mode::AT_ONCE;
retired_give_back::Mode retired_mode() { return the_mode; }
bool switch_off = false;   // (RX_VK_DEAD_IMPORTS=0: the run with "off")
int env_on_or(const char* name, int def) { return std::strcmp(name, "RX_VK_DEAD_IMPORTS") == 0 && switch_off ? 0 : def; }
uint64_t ahead = 0;   // (how far the game's queued values run ahead of the recording)
uint64_t vk_values_handed() { return mem_rec_value + ahead; }
static bool import_heap_pressed = false;
uint64_t shortfall = 0;
uint64_t linux_pressure_shortfall(uint64_t* = nullptr) { return shortfall; }
struct { int retire_seconds = 0, retire_min_seconds = 0; } settings;
const auto& settings_start() { return settings; }
std::string last_line;
int lines = 0;
void logf(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    last_line = buf, lines++;
}

static int spare_trims = 0;   // (vk_memory.cpp cap_free_trim: the capture spares down to 32 MB)
static uint64_t cap_free_trim(uint64_t) { return spare_trims++, 64ull << 20; }
#include "cut/import_dead_code.inc"

// (imports_give_back's head: the evicted pools' wait, and what the valve counts as on its way back)
static uint64_t evicted_wait() {
#include "cut/import_dead_grace.inc"
    return evicted_going;
}

// (vk_replay.cpp's give-back before a refused submit is made again, over stand-ins: the queue's wait, the next present's flag)
#include "submit_retry.h"
typedef int VkResult;
constexpr VkResult kOutOfDeviceMemory = -2;   // (VK_ERROR_OUT_OF_DEVICE_MEMORY)
struct { int queue = 0; } dev;
static int queue_waits = 0, present_flags = 0;
static int vkQueueWaitIdle(int) { return queue_waits++, 0; }
static void texture_memory_refused() { present_flags++; }
#include "cut/submit_give_back.inc"

static const uint64_t MB = 1ull << 20, A = 0x1000000000ull, B = 0x2000000000ull;
static int failures;
static void expect(bool ok, const char* what) {
    if (ok) return;
    failures++;
    std::printf("FAIL %s (recording %llu)\n", what, (unsigned long long)mem_rec_value);
}

static void pools(std::vector<std::pair<uint64_t, uint64_t>> ranges) {   // (the game's pools, as memory_sync keeps them)
    guest_pools.clear();
    for (auto& [lo, hi] : ranges) guest_pools.push_back({lo, hi});
    std::sort(guest_pools.begin(), guest_pools.end(), [](const GuestPool& a, const GuestPool& b) {
        return a.lo != b.lo ? a.lo < b.lo : a.hi < b.hi;
    });
    GuestPool::link(guest_pools);
}
static void fresh() {
    imported.clear(), evicted_pools.clear(), cleared.clear();
    evicted_import_bytes = 0, ahead = 0, shortfall = 0, import_heap_pressed = false;
    submit_refused_ms = 0, refused_run_began = false, queue_waits = 0, present_flags = 0, spare_trims = 0;   // (no refusal yet: a case after the refusal's is not pressed)
    the_mode = retired_give_back::Mode::AT_ONCE;
}
static Pool& import(uint64_t lo, uint64_t hi, decltype(Pool::mstate) mstate = Pool::MIRROR_NONE) {
    Pool p;
    p.lo = lo, p.hi = hi, p.mstate = mstate, p.last_value = mem_rec_value;   // (bound in the submission just recorded)
    return imported[lo] = p;
}
static bool live(uint64_t lo) { return imported.count(lo) != 0; }
static bool frozen = false;   // (the GPU stopped: mem_completed stays)
// (a queue stopped at an event wait in the submission of this value, 0: none. The replay is whole only up to the one before it,
// as vk_replay.cpp's signaled: other queues' submissions record on)
static uint64_t held = 0;
static void submit(uint64_t n) {   // (n submissions, the GPU one behind)
    for (uint64_t i = 0; i < n; i++) {
        mem_rec_value++;
        mem_rec_high = std::max(mem_rec_high, mem_rec_value);
        mem_replayed = held ? std::min(mem_rec_value, held - 1) : mem_rec_value;
        if (!frozen) mem_completed = mem_rec_value - 1;
        imports_dead_give_back();
    }
}

static void run_off() {   // (RX_VK_DEAD_IMPORTS=0: nothing goes)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    submit(2000);
    expect(live(B) && evicted_pools.empty(), "RX_VK_DEAD_IMPORTS=0 gives nothing back");
}

static void run_on() {
    mem_rec_value = 100, mem_completed = 99;

    // (in a pool, outside, mirrored, its mirror refused)
    fresh(), pools({{A, A + 64 * MB}});
    import(A + 8 * MB, A + 16 * MB);
    import(B, B + 8 * MB);
    import(B + 16 * MB, B + 20 * MB, Pool::MIRROR_ON);
    import(B + 32 * MB, B + 34 * MB, Pool::MIRROR_REFUSED);
    import(B + 48 * MB, B + 50 * MB, Pool::MIRROR_WANTED);
    const uint64_t gen0 = pools_gen;
    submit(580);
    expect(live(B) && live(B + 32 * MB) && evicted_pools.empty(), "an import outside every pool goes before its 600 submissions");
    submit(60);
    expect(!live(B) && !live(B + 32 * MB), "an unmirrored import outside every pool, or one whose mirror was refused, stays");
    expect(live(A + 8 * MB), "an import in a pool went");
    expect(live(B + 16 * MB) && live(B + 48 * MB), "a mirrored import, or one whose mirror is wanted, went (the mirror trim's)");
    expect(imported[B + 16 * MB].dead_value == 0, "a mirrored import is marked outside");
    expect(evicted_pools.size() == 2 && evicted_import_bytes == 10 * MB, "the evicted pools do not hold what went");
    expect(cleared.size() == 2 && cleared[0] == std::make_pair(B, B + 8 * MB), "the page table still points at what went");
    expect(pools_gen == gen0 + 1, "the table's change is not published once for what went together");
    for (auto& nh : evicted_pools)   // (where retired imports go at once: freed once the GPU is past this recording)
        expect(nh.mapped().retired_value > 100 + 600 && nh.mapped().retired_value <= mem_rec_value,
               "an import outside every pool is not freed after the recording it went in");
    expect(last_line.find("2 imports outside every game pool given back (10 MB)") != std::string::npos, "no line says what went");

    // (where retired imports wait: after the wait)
    fresh(), the_mode = retired_give_back::Mode::GRACE, now_ms = 5000;
    pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    submit(640);
    expect(!live(B) && evicted_pools.size() == 1 && evicted_pools.front().mapped().retired_value == ~0ull &&
           evicted_pools.front().mapped().retired_ms == 5000, "where retired imports wait, one outside every pool does not");

    // (RX_VK_KEEP_RETIRED=1: none)
    fresh(), the_mode = retired_give_back::Mode::KEEP;
    pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    submit(2000);
    expect(live(B) && evicted_pools.empty(), "RX_VK_KEEP_RETIRED=1 gives imports outside every pool back");

    // (no pool table: nothing can be told outside it)
    fresh(), pools({});
    import(B, B + 8 * MB);
    submit(2000);
    expect(live(B), "with no pool table every import went");

    // (bound lately: 600 submissions from its last binding too)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    submit(400);
    imported[B].last_value = mem_rec_value;   // (a late binding: work queued before its pool went)
    submit(400);
    expect(live(B), "an import bound 400 submissions ago went");
    submit(240);
    expect(!live(B), "an import unbound for 600 submissions and outside for longer stays");

    // (the GPU short of its last binding)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    frozen = true, mem_completed = mem_rec_value - 2;
    submit(1000);
    expect(live(B), "an import went before the GPU was past its last binding");
    frozen = false;
    submit(32);
    expect(!live(B), "an import stays once the GPU is past it");

    // (the game's queue ahead of the replay: what it had queued when the import was first seen outside is reached first)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    ahead = 900, import_heap_pressed = true;
    submit(850);
    expect(live(B), "an import went before the replay reached the submissions queued when it was seen outside");
    submit(100);
    expect(!live(B), "an import stays after the replay reached them");

    // (covered again: its wait starts anew once it is outside again)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    submit(580);
    pools({{A, A + 64 * MB}, {B + 4 * MB, B + 12 * MB}});   // (a new pool over part of it)
    submit(100);
    expect(live(B) && imported[B].dead_value == 0, "an import a new pool covers is still marked outside");
    pools({{A, A + 64 * MB}});
    submit(580);
    expect(live(B), "an import covered again went before a whole wait outside");
    submit(60);
    expect(!live(B), "an import covered again and outside again for 600 submissions stays");

    // (a held submission resumed: its recording's value is older than one already recorded; an import first seen outside
    // then counts its wait from the newest)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    mem_rec_high = mem_rec_value + 500;
    submit(700);   // (counted from this recording's value it would be due by 632)
    expect(live(B), "an import first seen outside in a resumed recording counted its wait from that recording's older value");
    submit(440);
    expect(!live(B), "an import first seen outside in a resumed recording stays past its wait from the newest");

    // (a queue stopped at an event wait in a submission the game had queued before the import was first seen outside: other
    // queues record on past every wait, and the stopped work, which can still bind it, is not replayed yet)
    fresh(), pools({{A, A + 64 * MB}});
    import(B, B + 8 * MB);
    held = mem_rec_value + 1;
    submit(2000);
    expect(live(B), "an import went while a submission queued before it was seen outside was stopped at a wait");
    held = 0;
    submit(32);
    expect(!live(B), "an import stays once the stopped queue went on");

    // (memory pressure: the short wait, from the system heap's probe or from the RAM hold)
    for (int kind = 0; kind < 2; kind++) {
        fresh(), pools({{A, A + 64 * MB}});
        import(B, B + 8 * MB);
        if (kind == 0) import_heap_pressed = true;
        else shortfall = 64 * MB;
        submit(50);
        expect(live(B), "under pressure an import went before its 60 submissions");
        submit(48);
        expect(!live(B), kind == 0 ? "the system heap's pressure does not shorten the wait" : "the RAM hold's does not");
        expect(last_line.find("under memory pressure") != std::string::npos, "the line does not say it was under pressure");
    }

    // (the evicted pools' wait, imports_give_back's head: 30 s, 2 s under pressure; with KEEP too; none where they go at once.
    // An evicted pool counts as on its way back until it is freed, its wait over or not: the driver counts it till then)
    for (int m = 0; m < 3; m++) {
        fresh();
        the_mode = m == 0 ? retired_give_back::Mode::GRACE : m == 1 ? retired_give_back::Mode::KEEP : retired_give_back::Mode::AT_ONCE;
        pools({{A, A + 64 * MB}});
        import(B, B + 8 * MB);
        import_evict(imported.find(B), true);
        evicted_pools.front().mapped().retired_ms = 0;
        Pool& e = evicted_pools.front().mapped();
        now_ms = 1000;
        const uint64_t waiting = evicted_wait();
        if (m == 2) {
            expect(waiting == 0 && e.retired_value == ~0ull, "where retired imports go at once the evicted pools' wait ran, or "
                   "the valve settled against them");
            continue;
        }
        expect(waiting == 8 * MB && e.retired_value == ~0ull, "an evicted pool's wait ended in 1 s");
        now_ms = 2500;
        evicted_wait();
        expect(e.retired_value == ~0ull, "an evicted pool's wait ended in 2.5 s with no pressure");
        import_heap_pressed = true;
        const uint64_t going = evicted_wait();
        expect(e.retired_value == mem_rec_value,
               m == 0 ? "under pressure an evicted pool waits past 2 s" : "with RX_VK_KEEP_RETIRED=1 the floor is not kept");
        expect(going == 8 * MB, "a pool whose wait is over, not freed yet, no longer counts as on its way back");
        e.retired_value = ~0ull, import_heap_pressed = false, shortfall = 64 * MB;   // (the RAM hold short, the heap not)
        expect(evicted_wait() == 8 * MB && e.retired_value == mem_rec_value, "the RAM hold's pressure does not shorten the evicted wait");
        e.retired_value = ~0ull, shortfall = 0, now_ms = 30000;
        evicted_wait();
        expect(e.retired_value == mem_rec_value, "an evicted pool waits past 30 s");
    }

    // (a submit the driver refused for want of memory, vk_replay.cpp submit_give_back: the driver says the system heap is
    // full, whatever the heap's last probe said (it runs every 16th submission, and reads the heap before what the refused
    // submit brought). An AMD APU on Windows read its heap under the 85% watermark before an area change; then the new
    // area's submits were refused three tries each, and the window's copy too: the game ended with every import it could
    // have given back still pinned. The short wait follows a refusal, for a while)
    fresh(), pools({{A, A + 64 * MB}});
    now_ms = 100000;
    import(B, B + 8 * MB);
    submit(10);
    submit_give_back(1, kOutOfDeviceMemory);
    expect(queue_waits == 1 && present_flags == 1, "the give-back no longer waits for the queue or flags the next present");
    submit(90);
    expect(!live(B), "a refused submit does not press the system heap: an import outside every pool waits its 600 submissions");
    expect(last_line.find("under memory pressure") != std::string::npos, "the line does not say it was under pressure");
    now_ms += 60000;   // (a minute later, no refusal since: the wait is the whole one again)
    import(B + 16 * MB, B + 24 * MB);
    submit(100);
    expect(live(B + 16 * MB), "a refusal a minute ago still presses the system heap");

    // (the capture spares trimmed once a run of refusals, at the next present: a run with a refusal every second for 30 s
    // trims once, and a refusal after 10 s without one starts a new run. Trimmed at every refusal, the spares the captures
    // gave back in between were let go each time and the large captures made again)
    fresh(), now_ms = 500000;
    for (int i = 0; i < 30; i++, now_ms += 1000) {
        submit_give_back(1, kOutOfDeviceMemory);
        const uint64_t let_go = memory_refused_spares();
        expect(let_go == (i == 0 ? 64ull << 20 : 0),
               i == 0 ? "the run's first refusal did not trim the spares" : "a refusal in a run trims the spares again");
    }
    expect(spare_trims == 1, "the spares were trimmed more than once in a run of refusals");
    now_ms += retired_give_back::kRefusedHoldMs;
    submit_give_back(1, kOutOfDeviceMemory);
    expect(memory_refused_spares() == 64ull << 20 && spare_trims == 2, "a refusal after 10 s without one does not trim again");
    expect(memory_refused_spares() == 0, "one refusal trims twice");
}

static int run_case(const char* mode) {
    switch_off = std::strcmp(mode, "off") == 0;
    if (switch_off) run_off();
    else run_on();
    if (failures) return 1;
    std::printf("ok%s\n", switch_off ? " (off)" : "");
    return 0;
}

TEST_CASE("dead imports given back after their wait, the switch off") {
    for (const char* mode : {"on", "off"}) {
        CAPTURE(mode);
        const SelfRun r = run_self(mode);
        CHECK_MESSAGE(r.status == 0, r.out);
    }
}

TEST_CASE("the call's place, the valve's way out, the pressure's probes, the replay's watermark") {
    const std::string memory = read_repo_file("gpu/vk/vk_memory.cpp"), replay = read_repo_file("gpu/vk/vk_replay.cpp");
    const std::string begin = src_block(memory, "void memory_begin_submission() {");
    CHECK(src_at(begin, "imports_dead_give_back();") < src_at(begin, "\n    imports_give_back();"));
    const std::string valve = src_block(memory, "void imports_give_back() {");
    for (const char* n : {"import_evict(it, grace);", "imports_table_changed();",
                          "if (retired_mode() != retired_give_back::Mode::GRACE) import_heap_pressed = retired_give_back::want(used, cap, high, low) > 0;",
                          "floor_ms, pressed))", "const bool pressed = imports_pressed();", "used = retired_give_back::settled(used, evicted_going);"})
        CHECK_MESSAGE(src_has(valve, n), n);
    CHECK(src_count(memory, "evicted_pools.push_back(") == 1);
    CHECK(src_has(src_block(memory, "void import_evict(std::map<uint64_t, Pool>::iterator it, bool wait) {"), "evicted_pools.push_back(imported_take(it));"));
    const std::string retired = src_block(memory, "void retired_imports_give_back() {");
    CHECK(src_has(retired, "if (calls % 16 == 0) import_heap_pressed = want > 0;"));
    // (a refused submit presses the retired imports' valve too: they wait the short wait, every one the GPU is past)
    CHECK(src_has(retired, "const bool refused = mode == Mode::GRACE && high > 0 && submit_refused_lately();"));
    CHECK(src_has(retired, "retired_give_back::due(mode, idle, idle_ms, floor_ms, want > 0 || refused)"));
    const std::string dead = src_block(memory, "void imports_dead_give_back() {");
    for (const char* n : {"env_on_or(\"RX_VK_DEAD_IMPORTS\", 1)", "GuestPool::overlapping(guest_pools, p.lo, p.hi)",
                          "import_dead::due(p.dead_value, p.dead_pushed, rec, mem_replayed, p.last_value, mem_completed, pressed)",
                          "const uint64_t rec = std::max(mem_rec_value, mem_rec_high);", "const bool pressed = imports_pressed();"})
        CHECK_MESSAGE(src_has(dead, n), n);
    CHECK(src_has(src_block(replay, "void finish_recording(uint64_t value) {"), "if (signal) signaled = at, memory_replayed_through(at);"));
    CHECK(src_count(replay, "signaled = ") == 3);
    CHECK(src_has(replay, "signaled = std::max(signaled, value);\n        memory_replayed_through(signaled);"));
    const size_t at = src_at(replay, "uint64_t vk_values_handed() { return fence(); }");
    CHECK(replay.rfind("} // namespace", at) > src_at(replay, "uint64_t get_pushed() { return fence(); }"));
}

LS_SELF_MAIN(run_case)
