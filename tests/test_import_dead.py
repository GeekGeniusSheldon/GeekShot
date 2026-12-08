"""Imports no game pool covers any more are given back (gpu/vk/import_dead.h and vk_memory.cpp's imports_dead_give_back; the
map-change proposal 01's step 1).

A pool's import stays in the table for as long as anything binds it. When the game finalizes the pool, nothing binds there until
a new pool is made over it, and the import stayed pinned until the system heap passed the idle valve's watermark: a tour Hyrule
Field <-> Market twice left 61-82 of them, 428-728 MB. Now an unmirrored one goes the valve's own way (import_evict: its page-table
entries 0, out of the table, freed once the GPU is past the recording; where retired imports wait, after that wait) once it has
been outside every pool and unbound for 600 submissions (60 under memory pressure), the GPU is past its last binding, and the
replay has reached every submission the game had queued when it was first seen outside.

The fixture is vk_memory.cpp's own code, cut out: GuestPool, import_evict, imports_table_changed and imports_dead_give_back, and
the evicted pools' wait at the head of imports_give_back, with stand-ins for the page table, the clock, the timeline and the
switches. It runs submissions over tables of pools and imports and checks which imports go, when, and how: one in a pool never;
one outside after its wait and not before; a mirrored one never, one whose mirror was refused as an unmirrored one; none while the
GPU is short of its last binding, nor before the replay reaches what the game had queued, nor while a queue stopped at an event
wait holds back a submission queued before then (other queues record on past it); one covered again starts its wait anew;
the short wait under either kind of pressure; nothing with RX_VK_KEEP_RETIRED=1, with RX_VK_DEAD_IMPORTS=0 or with no pool table;
at once where retired imports go at once, after the wait where they wait. The evicted pools' wait ends after 30 s, or 2 s under
pressure, and with RX_VK_KEEP_RETIRED=1 they wait too (they went at once before); the idle valve counts every one
not freed yet as on its way back, its wait over or not (the driver counts it until then). The source check holds the call's place in
memory_begin_submission, the valve to the same way out, and the two probes to the pressure they set.

python -I -B tests/test_import_dead.py [--cxx clang++]
"""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between   # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]

FIXTURE = r"""
#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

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

/*@GUEST_POOL@*/;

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

/*@DEAD@*/

// (imports_give_back's head: the evicted pools' wait, and what the valve counts as on its way back)
static uint64_t evicted_wait() {
/*@GRACE@*/
    return evicted_going;
}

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
}

int main(int argc, char** argv) {
    switch_off = argc > 1 && std::strcmp(argv[1], "off") == 0;
    if (switch_off) run_off();
    else run_on();
    if (failures) return 1;
    std::printf("ok%s\n", switch_off ? " (off)" : "");
    return 0;
}
"""


def cuts(memory):
    """vk_memory.cpp's GuestPool, the dead imports' code, and the evicted pools' wait at imports_give_back's head"""
    dead = between(memory, "void import_evict(std::map<uint64_t, Pool>::iterator it, bool wait) {", "void imports_give_back() {")
    grace = between(memory, "    const bool grace = retired_mode() != retired_give_back::Mode::AT_ONCE;",
                    "    static uint64_t calls = 0;\n    if (high <= 0")
    return block(memory, "struct GuestPool {"), dead, grace


def check_source(memory, replay):
    """The call's place, the valve's way out, the pressure's two probes, the timeline value's accessor"""
    begin = block(memory, "void memory_begin_submission() {")
    valve_call = "\n    imports_give_back();"   # (not retired_imports_give_back's call, which comes first)
    if valve_call not in begin or "imports_dead_give_back();" not in begin or \
            begin.index("imports_dead_give_back();") > begin.index(valve_call):
        return "memory_begin_submission does not give dead imports back before the idle valve runs"
    valve = block(memory, "void imports_give_back() {")
    for needle in ("import_evict(it, grace);", "imports_table_changed();",
                   "if (retired_mode() != retired_give_back::Mode::GRACE) import_heap_pressed = retired_give_back::want(used, cap, high, low) > 0;",
                   "floor_ms, pressed))", "const bool pressed = imports_pressed();",
                   "used = retired_give_back::settled(used, evicted_going);"):
        if needle not in valve:
            return "imports_give_back no longer has: " + needle
    if memory.count("evicted_pools.push_back(") != 1 or "evicted_pools.push_back(imported_take(it));" not in block(
            memory, "void import_evict(std::map<uint64_t, Pool>::iterator it, bool wait) {"):
        return "an import leaves the table for the evicted pools some other way than import_evict"
    retired = block(memory, "void retired_imports_give_back() {")
    if "if (calls % 16 == 0) import_heap_pressed = want > 0;" not in retired:
        return "retired_imports_give_back's probe no longer says the system heap is pressed"
    dead = block(memory, "void imports_dead_give_back() {")
    for needle in ('env_on_or("RX_VK_DEAD_IMPORTS", 1)', "GuestPool::overlapping(guest_pools, p.lo, p.hi)",
                   "import_dead::due(p.dead_value, p.dead_pushed, rec, mem_replayed, p.last_value, mem_completed, pressed)",
                   "const uint64_t rec = std::max(mem_rec_value, mem_rec_high);", "const bool pressed = imports_pressed();"):
        if needle not in dead:
            return "imports_dead_give_back no longer has: " + needle
    # (the replay's watermark, past no stopped queue, where vk_replay.cpp moves signaled: a recording's end and a present)
    if "if (signal) signaled = at, memory_replayed_through(at);" not in block(replay, "void finish_recording(uint64_t value) {"):
        return "finish_recording does not tell vk_memory.cpp how far the replay is whole (memory_replayed_through)"
    if replay.count("signaled = ") != 3 or \
            "signaled = std::max(signaled, value);\n        memory_replayed_through(signaled);" not in replay:
        return "a present moves signaled without memory_replayed_through, or signaled is moved somewhere else"
    # (fence() is in vk_replay.cpp's unnamed namespace: the accessor after it closes)
    at = replay.find("uint64_t vk_values_handed() { return fence(); }")
    if at < 0 or replay.rfind("} // namespace", 0, at) < replay.find("uint64_t get_pushed() { return fence(); }"):
        return "vk_replay.cpp's vk_values_handed is not fence(), outside the unnamed namespace"
    switches = (ROOT / "gpu/vk/switches.def").read_text(encoding="utf-8")
    if "SW(RX_VK_DEAD_IMPORTS, kill, bool," not in switches:
        return "switches.def has no RX_VK_DEAD_IMPORTS row"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--cxx", default="clang++")
    args = ap.parse_args()
    memory = (ROOT / "gpu/vk/vk_memory.cpp").read_text(encoding="utf-8")
    replay = (ROOT / "gpu/vk/vk_replay.cpp").read_text(encoding="utf-8")
    bad = check_source(memory, replay)
    if bad:
        print("FAIL source: " + bad)
        return 1
    guest_pool, dead, grace = cuts(memory)
    fixture = FIXTURE.replace("/*@GUEST_POOL@*/", guest_pool).replace("/*@DEAD@*/", dead).replace("/*@GRACE@*/", grace)
    with tempfile.TemporaryDirectory() as tmp:
        src, exe = Path(tmp) / "import_dead.cpp", Path(tmp) / "import_dead.exe"
        src.write_bytes(fixture.encode("utf-8"))
        build = subprocess.run([args.cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "gpu/vk"),
                                "-o", str(exe), str(src)], capture_output=True, text=True, timeout=120)
        if build.returncode:
            print("FAIL build:\n" + build.stdout + build.stderr)
            return 1
        for arg in ([], ["off"]):
            run = subprocess.run([str(exe)] + arg, capture_output=True, text=True, timeout=60)
            sys.stdout.write(run.stdout)
            if run.returncode:
                return 1
    print("PASS: imports outside every game pool go back after their wait, by the valve's way out, and only those")
    return 0


if __name__ == "__main__":
    sys.exit(main())
