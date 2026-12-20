// A CPU read of GPU results (vk_replay.cpp's invalidate) waits for the part that writes its pages back, not the whole
// submission; looks at the stopped queues only after a CPU signal nobody has looked at; flushes a held batch before it
// waits on the recordings' timeline; and its wait for a whole value ends after RX_VK_READBACK_WAIT_MS (default 250).
#include "self_run.h"
#include "source_text.h"
#include <vulkan/vulkan_core.h>
#include "std_all.h"
#include <condition_variable>
#include <regex>
#include "readback_late.h"
#include "page_marks.h"
using mkwvk::PageMarks;
constexpr uint64_t kPageShift = 12, kChunkPages = 16, kPages = 64;
[[maybe_unused]] static bool env_on_or(const char*, int def) { return def != 0; }
namespace {
#include "cut/quick_wb.inc"   // (it closes the namespace)
namespace {

// ---- the recordings' timeline ----
static int objs[4];
struct Dev { VkDevice device = (VkDevice)&objs[0]; } dev;
VkSemaphore rec_timeline = (VkSemaphore)&objs[1], timeline = (VkSemaphore)&objs[2];
static const VkSemaphore& rec_done_semaphore(uint64_t) { return rec_timeline; }   // (RX_VK_ASYNC_DLSS off: no submit passes a held tail)
struct Recording { uint64_t value = 0, part = 0; };
std::mutex rec_map_mu;
std::map<uint64_t, uint64_t> value_rec, part_rec;
std::set<uint64_t> value_whole;
std::condition_variable rec_map_cv;
std::vector<uint64_t> rec_open_values;
static uint64_t done_value;   // (the GPU's progress)
static uint64_t completed() { return done_value; }
static void note(Recording& r, uint64_t seq) {
#include "cut/rb_map_recording.inc"
    ;
    map_recording();
}
enum { FR_WAIT = 2, FR_VALUE = 6 };
static int flushes, unflushed_waits, timeline_waits, unlimited_waits;
static bool flushed;
static uint64_t waited_seq, signalled = 10, last_timeout;   // (the recording last waited for; the main timeline's value)
static std::atomic<uint64_t> pushed{10}, q_values{12};
static char logged[512];
static uint64_t queue_flush_for(int why, uint64_t = 0) { flushes += why == FR_VALUE, flushed = true; return 0; }
static uint64_t time_left(uint64_t timeout_ns, uint64_t spent) { return timeout_ns == UINT64_MAX ? timeout_ns : spent < timeout_ns ? timeout_ns - spent : 0; }
namespace rec { struct Settled { Settled() {} }; }
struct FpsWait { FpsWait(int) {} };
static int fps_gpu_wait_kind() { return 0; }
static thread_local VkResult wait_rec_result;
static void wait_lost(const char*, uint64_t) {}
static bool wait_seq_submitted(uint64_t, uint64_t) { return true; }
static bool per_queue_fences_off() { return false; }
static void logf(const char* f, ...) { va_list a; va_start(a, f); std::vsnprintf(logged, sizeof logged, f, a); va_end(a); }
}
VkResult vkGetSemaphoreCounterValue(VkDevice, VkSemaphore, uint64_t* v) { *v = 0; return VK_SUCCESS; }
VkResult vkWaitSemaphores(VkDevice, const VkSemaphoreWaitInfo* wi, uint64_t timeout) {
    if (wi->pSemaphores[0] == rec_timeline) {   // (a batched recording's signal goes out only with a flush before)
        unflushed_waits += !flushed, flushed = false, waited_seq = *wi->pValues;
        return VK_SUCCESS;
    }
    timeline_waits++, last_timeout = timeout;
    return *wi->pValues <= signalled ? VK_SUCCESS : VK_TIMEOUT;
}
namespace {
#include "cut/rb_waits.inc"

// ---- invalidate's choice of a wait ----
static void wait_value(uint64_t) { unlimited_waits++; }
#include "cut/rb_wait_value.inc"
static int waited_whole_value, diag_waits, held_back, in_place;
static bool waited_value, waited_part, waited_held;   // (PerfInstr L5: what the wait was for)
static bool replay_behind() { return false; }
static void wait_queue_empty() {}
static void whole_wait(uint64_t) { waited_whole_value++; }   // (readback_wait_value, in the choice)
static const bool unforced = true, behind = false;
static void readback_fell_back(int = 0) {}
static uint64_t in_place_part;   // (the newest part that reads guest memory in place: vk_memory.cpp)
static uint64_t memory_in_place_part() { return in_place_part; }
static uint64_t fence_handed;
static readback_late::Rules late_rules;
static bool readback_late_wanted(uint64_t size, bool newest) { return readback_late::wanted(late_rules, size, newest); }
static bool readback_early_on() { return false; }   // (RX_VK_READBACK_EARLY: off here)
static bool early_check_on() { return false; }
static void early_check_read(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, bool) {}
static void memory_rb_waited(uint64_t, uint64_t) {}
static uint64_t memory_in_place_writer_part(uint64_t, uint64_t, uint64_t) { return 0; }
static bool early_recorded_wait(uint64_t, double* ms) { *ms = 0; return true; }
static std::atomic<int64_t> st_early_waits, st_early_ns, st_early_whole, st_early_rec, st_early_rec_ns, st_early_rec_late;
struct RbDiag {};
struct Host { uint64_t gpu_guest(uint64_t g) const { return g; } } host_v, *host = &host_v;
static bool diag_on;   // (RX_VK_LOG_RB_WRITERS)
static bool rb_writers_on() { return diag_on; }
static bool rb_probe_only() { return false; }
static void rb_diag_wait(uint64_t, uint64_t, RbDiag&, uint64_t, uint64_t, bool) { diag_waits++; }
/// what a readback of [guest, guest + size) waits for: the recording (0: none)
static uint64_t readback(uint64_t guest, uint64_t size) {
    bool w = false;
    waited_seq = 0;
    uint64_t part = 0, whole = 0;
    const uint64_t v = memory_writeback_value(guest, size, nullptr, &part, &whole), f0 = fence_handed, gpu = guest;
    RbDiag rbd;
#include "cut/rb_choice.inc"
    (void)w;
    return waited_seq;
}

// ---- the look at the stopped queues ----
struct QueueRun { bool waiting = false; const uint8_t* p = nullptr; };
std::map<uint64_t, QueueRun> qruns;
std::atomic<int> blocked_n{0};
#include "cut/rb_counters.inc"
std::unordered_map<uint64_t, uint32_t> ev_values;   // (the events the stream or nvnEventSignal has set)
struct WaitEvent { uint64_t gpu; };
static WaitEvent wait_at(const uint8_t* p) { return {*reinterpret_cast<const uint64_t*>(p)}; }
std::mutex replay_mu;
bool burst_open = false;
uint64_t burst_value = 0;
int* rec_cur = nullptr;
static int unsettled_while_finishing, looks, signal_during_look;
static void finish_recording(uint64_t) { rec_cur = nullptr, unsettled_while_finishing += ev_cpu_settled != ev_cpu_signals; }
static void rb_span_close() {}
static void cpu_signal() { ev_cpu_signals.fetch_add(1); }
static bool wait_met_at(const uint8_t*) {
    if (signal_during_look) signal_during_look = 0, cpu_signal();   // (the game's thread signals during the look)
    return false;
}
static void resume_queue(uint64_t, bool) {}
#include "cut/rb_look.inc"
static void sync_settle() { looks++, schedule(); }
#include "cut/rb_settle.inc"
}

static int run_case(const char* arg) {   // (RX_VK_READBACK_WAIT_MS is read once: a process each)
    const bool reached = readback_wait_value(std::strtoull(arg, nullptr, 10));
    std::printf("%d %d %d %d %llu %s", reached, flushes, timeline_waits, unlimited_waits, (unsigned long long)last_timeout,
                std::strstr(logged, "timed out") ? "logged" : "quiet");
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("a readback waits for the part that writes its pages back") {
    const uint64_t P = 4096;
    // submission 10 in three parts (recordings 1-3): page 1 written back in part 1, page 2 in part 3
    Recording a{10, 1}, b{10, 2}, c{10, 3};
    wb_pages_note(1 * P, 2 * P, 10, 1);
    note(a, 1), note(b, 2);
    wb_pages_note(2 * P, 3 * P, 10, 3);
    rec_open_values.push_back(10);
    note(c, 3);
    CHECK((value_rec[10] == 3 && part_rec[1] == 1 && part_rec[3] == 3));
    done_value = 9;
    CHECK(readback(1 * P, 64) == 1);   // (not the last part)
    CHECK(readback(2 * P, 64) == 3);
    CHECK(readback(1 * P + 4000, 200) == 3);   // (over both pages: the newer part)
    CHECK(waited_whole_value == 0);
    done_value = 10;
    CHECK(readback(1 * P, 64) == 0);   // (the submission done: nothing)
    // submission 11: page 3 written in place (no mirror): its last part
    Recording d{11, 4}, e{11, 5};
    wb_pages_note(3 * P, 4 * P, 11, 0);
    wb_pages_note(4 * P, 5 * P, 11, 4);
    note(d, 4);
    rec_open_values.push_back(11);
    note(e, 5);
    CHECK(readback(3 * P, 64) == 5);
    CHECK(readback(3 * P, 2 * P) == 5);   // (a page in place and one from a mirror)
    CHECK(in_place == 1);                 // (only the first counted as a whole-submission wait)
    CHECK(readback(4 * P, 64) == 4);
    wb_pages_note(1 * P, 2 * P, 12, 0);   // (written in place later: the part goes with the value)
    uint64_t part = 9, whole = 0;
    CHECK(memory_writeback_value(1 * P, 64, nullptr, &part, &whole) == 12);
    CHECK((part == 0 && whole == 12));
    done_value = 11;
    wb_pages_note(3 * P, 4 * P, 13, 6);
    Recording f{13, 6};
    rec_open_values.push_back(13);
    {   // (noted at its end on the replay's thread, before its submit: a read in between waits for that)
        std::thread replay([&] { std::this_thread::sleep_for(std::chrono::milliseconds(30)), note(f, 6); });
        CHECK(readback(3 * P, 64) == 6);
        replay.join();
    }
    CHECK(waited_whole_value == 0);
    CHECK(readback(3 * P, 64) == 6);
    wb_pages_note(5 * P, 6 * P, 13, 5);
    part_rec.erase(5);   // (a part the map no longer has, a newer one in: the last part, at once)
    CHECK(readback(5 * P, 64) == 6);
    CHECK(waited_whole_value == 0);
    wb_pages_note(6 * P, 7 * P, 14, 7);   // (a part never submitted: given up after 250 ms)
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(readback(6 * P, 64) == 0);
    CHECK(waited_whole_value == 1);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK((ms >= 200 && ms < 2000));
    CHECK(readback(3 * P, 2 * P) == 6);   // (an older in-place write that is done brings no whole wait)
    int ok = 0;
    CHECK_FALSE(wait_recorded_part(0, 0, &ok));
    CHECK_FALSE(wait_recorded_part(99, 0, &ok));
    // a part after the range's own reads guest memory in place: the last part
    done_value = 10, held_back = 0, in_place = 0, in_place_part = 4;
    CHECK(readback(4 * P, 64) == 4);
    CHECK(held_back == 0);
    in_place_part = 5;
    CHECK(readback(4 * P, 64) == 5);
    CHECK(held_back == 1);
    CHECK(in_place == 0);
    in_place_part = 0;
    // RX_VK_READBACK_LATE: a range the rule names is read without its wait (page 4: value 11)
    late_rules = readback_late::parse("newest"), fence_handed = 11;
    CHECK(readback(4 * P, 64) == 0);
    fence_handed = 12;
    CHECK(readback(4 * P, 64) == 4);   // (an older submission's: waits)
    late_rules = readback_late::parse("40");
    CHECK(readback(4 * P, 0x40) == 0);
    CHECK(readback(4 * P, 0x20) == 4);
    diag_on = true;   // (RX_VK_LOG_RB_WRITERS: after the late rule, never for a late read)
    late_rules = readback_late::parse("newest"), fence_handed = 11;
    CHECK(readback(4 * P, 64) == 0);
    CHECK(diag_waits == 0);
    late_rules = readback_late::parse(nullptr);
    CHECK(readback(4 * P, 64) == 4);
    CHECK(diag_waits == 1);
    diag_on = false;
    CHECK(unflushed_waits == 0);   // (every wait on the recordings' timeline sent the held batch first)
}

TEST_CASE("the readback looks at the stopped queues only after a CPU signal nobody has looked at") {
    const uint64_t event = 0x1000;
    ev_values[event] = 1;   // (an event the stream has set: its value is the replay's)
    qruns[1].waiting = true, qruns[1].p = reinterpret_cast<const uint8_t*>(&event);
    CHECK_FALSE(waits_on_memory_event());
    CHECK_FALSE(sync_settle_met());   // (nothing stopped)
    blocked_n = 1;
    CHECK_FALSE(sync_settle_met());   // (no signal since the last look)
    CHECK(looks == 0);
    cpu_signal();
    CHECK(sync_settle_met());
    CHECK_FALSE(sync_settle_met());
    CHECK(looks == 1);
    cpu_signal(), signal_during_look = 1;
    CHECK(sync_settle_met());
    CHECK(sync_settle_met());   // (the one made during the look is still to be looked at)
    CHECK_FALSE(sync_settle_met());
    CHECK(looks == 3);
    // a look in a burst counts only once the burst's recording is finished (mooki000's finding)
    int recording = 0;
    cpu_signal();
    burst_open = true, rec_cur = &recording;
    schedule();
    CHECK(ev_cpu_settled.load() != ev_cpu_signals.load());
    burst_end();
    CHECK(unsettled_while_finishing == 1);
    CHECK((ev_cpu_settled.load() == ev_cpu_signals.load() && !burst_open));
    CHECK_FALSE(sync_settle_met());
    // an event nobody set: its value is guest memory's, a store meets the wait with no signal. A look every time
    ev_values.clear();
    CHECK(waits_on_memory_event());
    ev_wait_in_memory = waits_on_memory_event();   // (as update_blocked stores it)
    CHECK((sync_settle_met() && sync_settle_met() && looks == 5));
    qruns[1].waiting = false;
    ev_wait_in_memory = waits_on_memory_event();
    CHECK_FALSE(sync_settle_met());
    CHECK(looks == 5);
}

TEST_CASE("the readback's wait for a value ends after RX_VK_READBACK_WAIT_MS and says so; 0 waits without a limit") {
    // reached, flushes, bounded waits, unlimited waits, timeout ns, log
    const struct { const char* limit; const char* value; const char* want; } cases[] = {
        {nullptr, "9", "1 1 1 0 250000000 quiet"},
        {nullptr, "11", "0 1 1 0 250000000 logged"},
        {"40", "11", "0 1 1 0 40000000 logged"},
        {"0", "11", "1 0 0 1 0 quiet"},
    };
    for (const auto& c : cases) {
        const std::string label = std::string(c.limit ? c.limit : "unset") + " " + c.value;
        CAPTURE(label);
        ScopedEnv env("RX_VK_READBACK_WAIT_MS", c.limit);
        CHECK(run_self(c.value).out == c.want);
    }
}

TEST_CASE("the readback's wiring: its settle before the lookup, the CPU signal's count, the in-place reads noted") {
    const std::string replay = read_repo_file("gpu/vk/vk_replay.cpp"), memory = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string inv = src_block(replay, "void invalidate(uint64_t gpu, uint64_t size) {");
    const std::string before = inv.substr(0, src_at(inv, "memory_writeback_value(host->gpu_guest(gpu), size, nullptr, &part, &whole);"));
    CHECK_FALSE(src_has(before, "!no_catchup && !unforced"));   // (per-queue fences settle too)
    CHECK(src_at(before, "if (behind0 && !no_catchup) {") < src_at(before, "else if (sync_settle_met())"));
    CHECK(src_has(src_block(replay, "void update_blocked() {"), "ev_wait_in_memory.store(n && waits_on_memory_event()"));
    const std::string signal = src_block(replay, "void event_signal_queued(");   // (counted after it is in the list)
    CHECK(src_at(signal, "ev_cpu_pending.emplace_back") < src_at(signal, "ev_cpu_signals.fetch_add"));
    // every read of a guest pool's own buffer by the GPU notes itself for the part wait (memory_in_place_part)
    int noted = 0;
    for (const char* site : {"return remember({p->buffer, off, size, 0});", "vkCmdCopyBuffer(upload_command_buffer(), p.buffer, p.mirror,",
                             "vkCmdCopyBuffer(upload_command_buffer(), p->buffer, p->mirror, 1, &all);",
                             "vkCmdCopyBuffer(upload_command_buffer(), p->buffer, p->mirror, (uint32_t)parts.size(), parts.data());",
                             "vkCmdCopyBuffer(up, p.buffer, p.mirror, (uint32_t)fill.size(), fill.data());",
                             "return {p->buffer, guest - p->lo, size, p->address + (guest - p->lo)};"})
        for (size_t at = memory.find(site); at != std::string::npos; at = memory.find(site, at + 1), noted++) {
            CAPTURE(site);
            CHECK(src_has(memory.substr(at < 200 ? 0 : at - 200, std::min<size_t>(at, 200)), "note_in_place_read("));
        }
    CHECK(noted == 9);   // (changed: look at each again)
    const std::regex copy(R"(vkCmdCopyBuffer\([^,]+, (?:p|pp)(?:->|\.)buffer, [^,]+)");
    CHECK(std::distance(std::sregex_iterator(memory.begin(), memory.end(), copy), std::sregex_iterator()) == 6);
    CHECK(src_count(memory, "note_in_place_read(!mirror_upload);") == 4);   // (longshot: and gpu_buffer_bind_imported, Widen8; the span memo's hit)
}
