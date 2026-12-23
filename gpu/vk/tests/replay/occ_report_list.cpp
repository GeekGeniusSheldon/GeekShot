// RX_VK_OCC_LIST (vk_replay.cpp, cut): a stopped queue's samples-passed reports made visible from a list made at the submit,
// not by a walk of every op of the work it holds back (about one whole submission a frame). Made-up submissions stopped at
// every kind of op: the list makes the walk's calls, in order; check logs a list that differs, where; the storage is reused.
#include "self_run.h"
#include "source_text.h"
#include <cctype>
#include <iterator>
#include <regex>
#include "std_all.h"
#include <array>
#include <new>
#include <random>
#define _Static_assert static_assert   // (rx_nvn.h is C)
#include "gpu/render/rx_nvn.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/vk_new.h"

// (a case runs in a process of its own, RX_VK_OCC_LIST as its run has it: a failed EXPECT ends it)
#define EXPECT(ok) do { if (!(ok)) { std::printf("line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)

// ---- stand-ins for what the cut code reads ----
std::vector<std::string> logged;
void logf(const char* fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logged.push_back(line);
}
int pool_object;
void* occ_pool = &pool_object;   // (the occlusion queries on)
bool log_occlusion = true;
bool occ_log_on() { return log_occlusion; }
using mkwvk::NewNothrow;
std::vector<uint64_t> calls;   // (occ_slot_visible's slots, in the order it was called)
void occ_slot_visible(uint64_t addr) { calls.push_back(addr); }
struct {
    int64_t walk_ns = 0;
} bh_st;
int64_t bh_now() { return 0; }

// ---- cut from gpu/vk/vk_replay.cpp ----
#include "cut/occ_payload.inc"
#include "cut/occ_event.inc"
#ifdef OCC_REFUSED
#include "cut/occ_ahead_refused.inc"
#else
#include "cut/occ_ahead.inc"
#endif
#ifdef OCC_REFUSED
#include "cut/occ_bh_plain.inc"
#else
#include "cut/occ_bh.inc"
#endif

// ---- made-up submissions in the replay's command format (rx_nvn.h) ----
struct Report {   // (a samples-passed report: what occ_visible_ahead makes visible)
    int cb;
    size_t off;
    uint64_t addr;
};
struct Submission {
    std::vector<std::vector<uint64_t>> store;      // (each command buffer's ops, in 8-byte words)
    std::vector<uint64_t> handles;                 // (0: a null handle)
    std::vector<std::vector<size_t>> ops, waits;   // (each command buffer's ops' offsets, and its waits')
    std::vector<Report> reports;                   // (in stream order)
    size_t n_ops = 0;
};
struct Writer {
    std::vector<uint8_t> b;
    std::vector<size_t> ops, waits;
    void put(uint32_t op, const void* data, uint32_t bytes) {
        const uint32_t size = 8 + ((bytes + 7) & ~7u);
        const nvn_op_hdr h{op, size};
        const size_t at = b.size();
        ops.push_back(at);
        if (op == NOP_WAIT_EVENT) waits.push_back(at);
        b.resize(at + size, 0);
        std::memcpy(&b[at], &h, sizeof h);
        if (bytes) std::memcpy(&b[at + 8], data, bytes);
    }
};
/// n_cb command buffers of about ops ops each (exact: that many, none null or empty); report_pct of them samples-passed reports
Submission make_submission(std::mt19937_64& rng, int n_cb, int ops, int report_pct, bool exact) {
    Submission s;
    std::uniform_int_distribution<int> pct(0, 99);
    for (int cb = 0; cb < n_cb; cb++) {
        s.handles.push_back(0);
        if (!exact && n_cb > 1 && pct(rng) < 15) {   // (a null handle: skipped)
            s.store.emplace_back();
            s.ops.emplace_back();
            s.waits.emplace_back();
            continue;
        }
        Writer w;
        w.put(NOP_BEGIN, nullptr, 0);
        const int k = exact ? ops : pct(rng) < 10 ? 0 : (int)(rng() % (uint64_t)(2 * ops + 1));
        for (int i = 0; i < k; i++) {
            const int r = pct(rng);
            // (slots repeat: the game reports into one again; half past 4 GiB, so a slot cut to 32 bits is another)
            const uint64_t slot = (rng() & 1 ? 0x80000000ull : 0x1080000000ull) + (rng() % 512) * 16;
            if (r < report_pct) {
                const nvn_p_counter c{NVN_COUNTER_TYPE_SAMPLES_PASSED, slot};
                s.reports.push_back({cb, w.b.size(), slot});
                w.put(NOP_REPORT_COUNTER, &c, sizeof c);
            } else if (r < report_pct + 2) {   // (a clear flag the host wrote at the record: not made visible)
                const nvn_p_counter c{NVN_COUNTER_TYPE_SAMPLES_PASSED | NVN_COUNTER_WRITTEN, slot};
                w.put(NOP_REPORT_COUNTER, &c, sizeof c);
            } else if (r < report_pct + 5) {   // (other counters: a timestamp, a pipeline statistic)
                const nvn_p_counter c{r & 1 ? (uint64_t)NVN_COUNTER_TYPE_TIMESTAMP : (uint64_t)NVN_COUNTER_TYPE_FRAGMENT_SHADER_INVOCATIONS, slot};
                w.put(NOP_REPORT_COUNTER, &c, sizeof c);
            } else if (r < report_pct + 8) {
                const nvn_p_counter c{NVN_COUNTER_TYPE_SAMPLES_PASSED, slot};
                w.put(NOP_RESET_COUNTER, &c, sizeof c);
            } else if (r < report_pct + 10) {
                const nvn_p_wait_event e{0x90000000ull + (rng() % 4) * 4, (uint32_t)(rng() % 2), (uint32_t)(rng() % 8)};
                w.put(NOP_WAIT_EVENT, &e, sizeof e);
            } else if (r < report_pct + 12) {
                const nvn_p_signal e{0x90000000ull + (rng() % 4) * 4, 0, (uint32_t)(rng() % 8)};
                w.put(NOP_SIGNAL_EVENT, &e, sizeof e);
            } else if (r < report_pct + 16) {   // (data of its own after the payload: ops of many sizes)
                uint8_t data[sizeof(nvn_p_update_ub) + 72] = {};
                const uint32_t bytes = 4 * (uint32_t)(rng() % 18);
                const nvn_p_update_ub u{0xa0000000ull, bytes};
                std::memcpy(data, &u, sizeof u);
                w.put(NOP_UPDATE_UB, data, (uint32_t)sizeof u + bytes);
            } else if (r < report_pct + 18) {
                w.put(r & 1 ? NOP_JUMP : NOP_CALL, nullptr, 0);
            } else if (r < report_pct + 45) {
                const nvn_p_bind_buf u{0, (int32_t)(rng() % 14), 0xb0000000ull, 256};
                w.put(NOP_BIND_UBO, &u, sizeof u);
            } else {
                const nvn_p_draw d{4, 0, (int32_t)(rng() % 3000), 0, 1};
                w.put(NOP_DRAW, &d, sizeof d);
            }
        }
        w.put(NOP_END, nullptr, 0);
        s.n_ops += w.ops.size();
        std::vector<uint64_t> words(w.b.size() / 8);
        std::memcpy(words.data(), w.b.data(), w.b.size());
        s.store.push_back(std::move(words));
        s.ops.push_back(w.ops);
        s.waits.push_back(w.waits);
    }
    for (int cb = 0; cb < n_cb; cb++)
        if (!s.store[cb].empty()) s.handles[cb] = (uint64_t)(uintptr_t)s.store[cb].data();
    return s;
}
struct Stop {
    int cb;
    const uint8_t* p;   // (null: the command buffer's start)
    size_t off;
};
std::vector<Stop> stops_of(const Submission& s, std::mt19937_64& rng) {
    std::vector<Stop> v;
    const int n = (int)s.handles.size();
    v.push_back({0, nullptr, 0});   // (submit_job: its queue stopped already, the whole submission)
    for (int cb = 0; cb < n; cb++) {
        v.push_back({cb, nullptr, 0});
        const uint8_t* base = reinterpret_cast<const uint8_t*>(s.handles[cb]);
        if (!base) continue;
        for (size_t w : s.waits[cb]) v.push_back({cb, base + w, w});   // (run_submit's stops: at a wait)
        for (int i = 0; i < 4; i++) {   // (and anywhere: the BEGIN, the END, a report)
            const size_t o = s.ops[cb][rng() % s.ops[cb].size()];
            v.push_back({cb, base + o, o});
        }
    }
    for (const Report& r : s.reports)   // (at a report itself)
        if (rng() % 3 == 0) v.push_back({r.cb, reinterpret_cast<const uint8_t*>(s.handles[r.cb]) + r.off, r.off});
    v.push_back({n, nullptr, 0});   // (past the last: nothing)
    return v;
}
std::vector<uint64_t> expected(const Submission& s, const Stop& st) {
    std::vector<uint64_t> e;
    for (const Report& r : s.reports)
        if (r.cb > st.cb || (r.cb == st.cb && r.off >= st.off)) e.push_back(r.addr);
    return e;
}
struct Noted {
    std::vector<uint64_t> gpu, mode, value, open;
    size_t n = 0;
    bool operator==(const Noted&) const = default;
};
Noted note(const Submission& s, std::vector<uint64_t>* list) {
    bh_waits_n = 0;
    for (BhWait& w : bh_waits) w = BhWait{};
    bh_note_waits(s.handles.data(), (int)s.handles.size(), list);
    Noted r;
    r.n = bh_waits_n;
    for (const BhWait& w : bh_waits) r.gpu.push_back(w.gpu), r.mode.push_back(w.mode), r.value.push_back(w.value), r.open.push_back(w.open);
    return r;
}
size_t mismatch_logs() {
    size_t k = 0;
    for (const std::string& l : logged) k += l.find("RX_VK_OCC_LIST=check: the list differs") != std::string::npos;
    return k;
}

/// The list against the walk on many made-up submissions, at every kind of stop; with RX_VK_OCC_LIST as the run has it
void equivalence() {
    const int mode = occ_list_mode();
    std::mt19937_64 rng(20261205);
    bh_cpu_value[0x90000000ull] = 3;   // (an event the CPU has signalled: a wait on it may be met already)
    size_t stops = 0, nonempty = 0, visited = 0, empty_lists = 0;
    for (int t = 0; t < 400; t++) {
        const Submission s = make_submission(rng, 1 + (int)(rng() % 6), 40, t % 7 == 0 ? 0 : 8, false);
        const int n = (int)s.handles.size();
        std::vector<uint64_t> list;
        const Noted without = note(s, nullptr);
        const Noted with = note(s, &list);
        EXPECT(with == without);   // (the waits noted as before)
        EXPECT(list.size() == 3 * s.reports.size());
        empty_lists += list.empty();
        for (const Stop& st : stops_of(s, rng)) {
            const std::vector<uint64_t> want = expected(s, st);
            calls.clear();
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p);   // (no list: the walk)
            EXPECT(calls == want);
            const std::vector<uint64_t> walked = calls;
            calls.clear();
            const auto previous = occ_ahead_st;
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p, &list);
            EXPECT(calls == walked);   // (the same calls, the same slots, in the same order)
            EXPECT(occ_ahead_st.calls == previous.calls + 1);
            EXPECT(occ_ahead_st.walks == previous.walks + (mode != 1));
            EXPECT(occ_ahead_st.lookups == previous.lookups + (mode == 2 || (mode == 1 && !list.empty())));
            EXPECT(occ_ahead_st.empty == previous.empty + (mode == 1 && list.empty()));
            // (the queries off: nothing either way)
            occ_pool = nullptr;
            calls.clear();
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p, &list);
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p);
            EXPECT(calls.empty());
            occ_pool = &pool_object;
            stops++, nonempty += !want.empty(), visited += want.size();
        }
    }
    EXPECT(mismatch_logs() == 0);
    EXPECT(stops > 5000 && nonempty > stops / 4 && empty_lists > 20);
    std::printf("equivalence (RX_VK_OCC_LIST mode %d): %zu stops in 400 submissions, %zu of them with reports after them, %zu "
                "calls of occ_slot_visible, the same as the walk's; %zu empty lists\n", mode, stops, nonempty, visited, empty_lists);
}

/// Offsets past 4 GiB in a command buffer (the recorder has no cap): a report there is still after a stop early in the next
/// command buffer, and one far into the stop's own buffer still after it. Only the list is read: the handles are not walked
void far_offsets() {
    const uint64_t handles[2] = {0x10000, 0x20000};
    const uint64_t far = 1ull << 32;
    const std::vector<uint64_t> list = {0, far + 8, 0xa0, 1, 0x80, 0xb0, 1, far + 16, 0xc0};
    std::vector<uint64_t> got;
    const auto add = [&](uint64_t a) { got.push_back(a); };
    // (made from the integers: the handles are no array, so no pointer arithmetic on them)
    const auto at = [&](int cb, uint64_t off) { return reinterpret_cast<const uint8_t*>(handles[cb] + off); };
    occ_ahead_listed(list, handles, 1, at(1, 0x100), add);
    EXPECT((got == std::vector<uint64_t>{0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 0, at(0, 0x100), add);
    EXPECT((got == std::vector<uint64_t>{0xa0, 0xb0, 0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, nullptr, add);
    EXPECT((got == std::vector<uint64_t>{0xb0, 0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, at(1, far + 16), add);
    EXPECT((got == std::vector<uint64_t>{0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, at(1, far + 17), add);
    EXPECT(got.empty());
    std::puts("far offsets: a report past 4 GiB in its command buffer kept in order, before and after the next one's");
}

/// check and 0: a list that differs from the stream changes nothing; check logs it, once. first: the first list's
/// difference (0 a report missing, 1 a slot wrong, 2 two reports' slots swapped: the same reports in another order)
void wrong_lists(int first) {
    const int mode = occ_list_mode();
    EXPECT(mode != 1);
    std::mt19937_64 rng(77);
    size_t wrong = 0;
    for (int t = 0; t < 50; t++) {
        const Submission s = make_submission(rng, 3, 60, 10, true);
        const int n = (int)s.handles.size();
        std::vector<uint64_t> list;
        bh_note_waits(s.handles.data(), n, &list);
        EXPECT(!list.empty());
        const int kind = (first + t) % 3;
        if (kind == 0) list.resize(list.size() - 3);   // (a report missing)
        else if (kind == 1) list[2] ^= 0x40;           // (a slot wrong)
        else {                                          // (two reports' slots swapped)
            size_t i = 2;
            while (i + 3 < list.size() && list[i] == list[i + 3]) i += 3;
            if (i + 3 >= list.size()) { t--; continue; }   // (no two reports of different slots: another submission)
            std::swap(list[i], list[i + 3]);
        }
        calls.clear();
        occ_visible_ahead(s.handles.data(), n, 0, nullptr);
        const std::vector<uint64_t> walked = calls;
        calls.clear();
        occ_visible_ahead(s.handles.data(), n, 0, nullptr, &list);
        EXPECT(calls == walked);
        if (t == 0) EXPECT(mismatch_logs() == (mode == 2 ? 1u : 0u));   // (the first, either kind: logged by itself)
        if (t == 0 && mode == 2) {   // (and where: the walk's count, the list's, the first report that differs)
            std::vector<uint64_t> listed;
            occ_ahead_listed(list, s.handles.data(), 0, nullptr, [&](uint64_t a) { listed.push_back(a); });
            size_t i = 0;
            while (i < walked.size() && i < listed.size() && walked[i] == listed[i]) i++;
            char want[200];
            std::snprintf(want, sizeof want, "(command buffer 0 of %d): %zu reports walked, %zu listed, the first difference at "
                          "report %zu", n, walked.size(), listed.size(), i);
            size_t said = 0;
            for (const std::string& l : logged) said += l.find(want) != std::string::npos;
            EXPECT(said == 1);
        }
        wrong++;
    }
    EXPECT(mismatch_logs() == (mode == 2 ? 1u : 0u));
    std::printf("wrong lists (RX_VK_OCC_LIST mode %d): %zu, the walk's calls made each time; %zu logged\n", mode, wrong, mismatch_logs());
}

/// The lists' storage, given back and taken again
void storage() {
    log_occlusion = false;
    std::vector<uint64_t> a;
    a.reserve(100);
    a.push_back(1);
    const uint64_t* given = a.data();
    occ_list_give(a);
    std::vector<uint64_t> b;
    occ_list_take(b);
    EXPECT(b.empty() && b.capacity() >= 100 && b.data() == given);   // (the same storage, emptied: no allocation)
    std::vector<uint64_t> none;
    occ_list_give(none);   // (none to give)
    std::vector<uint64_t> c;
    occ_list_take(c);
    EXPECT(c.capacity() == 0);
    for (int i = 0; i < 40; i++) {
        std::vector<uint64_t> v(8);
        occ_list_give(v);
    }
    EXPECT(occ_lists_n == 32);
    while (occ_lists_n) {
        std::vector<uint64_t> v;
        occ_list_take(v);
    }
    EXPECT(occ_retained_bytes == 0);
    std::vector<uint64_t> oversized(kOccRetainListBytes / sizeof(uint64_t) + 1);
    occ_list_give(oversized);
    EXPECT(oversized.capacity() == 0 && occ_retained_bytes == 0);
    for (size_t i = 0; i <= kOccRetainBytes / kOccRetainListBytes; i++) {
        std::vector<uint64_t> v(kOccRetainListBytes / sizeof(uint64_t));
        occ_list_give(v);
        EXPECT(v.capacity() == 0);
    }
    EXPECT(occ_retained_bytes == kOccRetainBytes);
    std::puts("storage: reused within the count and byte limits");
}

void default_list() {
    EXPECT(occ_list_mode() == 1);
    Writer w;
    const nvn_p_counter report{NVN_COUNTER_TYPE_SAMPLES_PASSED, 0x100};
    w.put(NOP_REPORT_COUNTER, &report, sizeof report);
    w.put(NOP_END, nullptr, 0);
    const uint64_t handle = reinterpret_cast<uintptr_t>(w.b.data());
    const std::vector<uint64_t> list{0, 0, 0x200};
    occ_visible_ahead(&handle, 1, 0, nullptr, &list);
    EXPECT((calls == std::vector<uint64_t>{0x200}));
    EXPECT(occ_ahead_st.walks == 0 && occ_ahead_st.lookups == 1);
    std::puts("default mode uses the list's slot");
}

void empty_check() {
    EXPECT(occ_list_mode() == 2);
    const std::vector<uint64_t> list;
    occ_visible_ahead(nullptr, 0, 0, nullptr, &list);
    EXPECT(calls.empty() && mismatch_logs() == 0);
    EXPECT(logged.back().find("compared 1 submissions (1 empty lists)") != std::string::npos);
    std::puts("check counts an empty index");
}


struct TurfActorSnapshot {};
struct FocalSnapshot {};
#include "cut/occ_queues.inc"

std::mutex replay_mu, ev_cpu_mu, submit_order_mu;
std::unordered_map<uint64_t, uint32_t> ev_values, cpu_events;
uint32_t event_value_in(const std::unordered_map<uint64_t, uint32_t>&, uint64_t) { return 0; }
uint64_t frame_first_value, st_stops, st_resume_captures, st_forced_waits, st_resumed, done_max, st_submits;
std::atomic<uint64_t> pushed;
std::vector<uint64_t> rec_open_values, memory_values;
const uint8_t* met_resumed_at = nullptr;
using VkCommandBuffer = int;
struct { VkCommandBuffer cmd; } recording, *rec_cur = &recording;
bool burst_open = false;
uint64_t burst_value = 0;
void burst_begin(uint64_t value) { burst_open = true; burst_value = value; }
void burst_end() { burst_open = false; }
void rb_span_close() {}
int burst_flushes = 0;   // (vk_draw.cpp's flush_pending_clears: within a burst, run_submit sends waiting clears out)
void flush_pending_clears(VkCommandBuffer) { burst_flushes++; }
int finishes = 0;
void finish_recording(uint64_t) { finishes++; }
void log_order_stats() {}
bool dump_pending() { return false; }
bool dump_on() { return false; }
void dump_write() {}
void wait_value(uint64_t) {}
void drain(int) {}
void schedule() {}
bool async_on() { return true; }
uint64_t completed() { return 0; }
void memory_capture_now(uint64_t, uint64_t) {}
void memory_capture_submit() {}
uint64_t memory_check_capture_seq() { return 0; }
void memory_check_expect_capture(uint64_t) {}
TurfActorSnapshot capture_turf_actor() { return {}; }
FocalSnapshot capture_focal_state() { return {}; }
void submit_memory_work(uint64_t value) { memory_values.push_back(value); }

const uint8_t* replay_handle(VkCommandBuffer, const uint8_t* op, const TurfActorSnapshot&, const FocalSnapshot&, bool may_stop) {
    for (;; op = op_next(op)) {
        nvn_op_hdr hdr;
        std::memcpy(&hdr, op, sizeof hdr);
        if (hdr.op == NOP_END) return nullptr;
        if (may_stop && hdr.op == NOP_WAIT_EVENT && op != met_resumed_at) return op;
    }
}
#include "cut/occ_run_head.inc"
) {
    VkCommandBuffer cmd = 0;
#ifdef OCC_REFUSED
#include "cut/occ_run_stop_plain.inc"
#else
#include "cut/occ_run_stop.inc"
#endif
#include "cut/occ_submit.inc"

std::deque<Job> q_jobs;
void enqueue(Job&& j) {
    static uint64_t value;
    j.value = ++value;
    q_jobs.push_back(std::move(j));
}
Job take_job() {
    Job j{};
    const bool have = !q_jobs.empty();
    EXPECT(have);
    if (have) j = std::move(q_jobs.front()), q_jobs.pop_front();
    return j;
}
void submit_async(const uint64_t* handles, int n, uint64_t queue) {
#include "cut/occ_submit_async.inc"
void dispatch(Job& j) {
    switch (j.kind) {
#include "cut/occ_job_submit.inc"
        default: EXPECT(false);
    }
}

void report(Writer& w, uint64_t slot) {
    const nvn_p_counter p{NVN_COUNTER_TYPE_SAMPLES_PASSED, slot};
    w.put(NOP_REPORT_COUNTER, &p, sizeof p);
}
void wait(Writer& w) {
    const nvn_p_wait_event p{0x90000000, 0, 1};
    w.put(NOP_WAIT_EVENT, &p, sizeof p);
}
uint64_t handle(const Writer& w) { return reinterpret_cast<uintptr_t>(w.b.data()); }

void wiring(bool cold) {
    const bool listed = occ_list_mode() == 1;
    const bool first_listed = listed && !cold;
    if (cold) occ_pool = nullptr;
    else occ_pool_ready.store(true, std::memory_order_release);
    Writer a, b, c;
    report(a, 0x10);
    a.put(NOP_END, nullptr, 0);
    report(b, 0x20);
    const size_t first = b.b.size();
    wait(b);
    report(b, 0x30);
    const size_t second = b.b.size();
    wait(b);
    report(b, 0x40);
    b.put(NOP_END, nullptr, 0);
    report(c, 0x50);
    const size_t later_stop = c.b.size();
    wait(c);
    report(c, 0x60);
    c.put(NOP_END, nullptr, 0);

    constexpr uint64_t queue = 7;
    const uint64_t first_handles[] = {handle(a), 0, handle(b)};
    submit_async(first_handles, 3, queue);
    Job j = take_job();
    EXPECT(j.occ_listed == first_listed && j.occ_list.size() == (first_listed ? 12u : 0u));
    if (first_listed) EXPECT(j.occ_list[6] == 2 && j.occ_list[8] == 0x30);
    if (cold) {
        EXPECT(j.occ_list.capacity() == 0 && bh_waits_n == 2);
        // Stand in for the pool setup during replay, before the first stop.
        occ_pool = &pool_object;
        occ_pool_ready.store(true, std::memory_order_release);
    }
    dispatch(j);
    QueueRun& q = qruns.at(queue);
    EXPECT(q.waiting && q.cb == 2 && q.p == b.b.data() + first && q.ahead_upto == j.value);
    EXPECT((calls == std::vector<uint64_t>{0x30, 0x40}));
    EXPECT(j.occ_list.capacity() == 0 && (occ_retained_bytes > 0) == first_listed && occ_list_st.live_bytes == 0);
    EXPECT(occ_ahead_st.lookups == (first_listed ? 1u : 0u) && occ_ahead_st.walks == (first_listed ? 0u : 1u));

    const uint64_t later_handle = handle(c);
    submit_async(&later_handle, 1, queue);
    j = take_job();
    EXPECT(j.occ_listed == listed && j.occ_list.size() == (listed ? 6u : 0u));
    dispatch(j);
    EXPECT(q.waiting && q.p == b.b.data() + first && q.later.size() == 1 && q.ahead_upto == j.value);
    EXPECT((calls == std::vector<uint64_t>{0x30, 0x40, 0x50, 0x60}));
    const unsigned lookups = (first_listed ? 1u : 0u) + (listed ? 1u : 0u);
    EXPECT(occ_ahead_st.lookups == lookups && occ_ahead_st.walks == 2u - lookups);

    calls.clear();
    resume_queue(queue, true);
    EXPECT(q.waiting && q.cb == 2 && q.p == b.b.data() + second && q.value < j.value);
    resume_queue(queue, false);
    EXPECT(q.waiting && q.cb == 0 && q.p == c.b.data() + later_stop && q.value == j.value && q.later.empty());
    resume_queue(queue, true);
    EXPECT(!q.blocked() && done_max == j.value && calls.empty());
    EXPECT(occ_ahead_st.calls == 2);
    EXPECT((memory_values == std::vector<uint64_t>{j.value}));
    std::puts(cold ? "cold submit walks on replay, later submit uses the list"
                   : "job handoff, first stop, already stopped queue, and resume");
}

void failed_growth() {
    occ_pool_ready.store(true, std::memory_order_release);
    Writer w;
    report(w, 0x10);
    report(w, 0x20);
    wait(w);
    report(w, 0x30);
    w.put(NOP_END, nullptr, 0);
    const uint64_t h = handle(w);
    submit_async(&h, 1, 1);
    Job j = take_job();
    EXPECT(!j.occ_listed && j.occ_list.capacity() == 0);
    EXPECT(bh_waits_n == 1 && bh_waits[0].gpu == 0x90000000);
    EXPECT(occ_list_st.failures == 1);
    dispatch(j);
    EXPECT((calls == std::vector<uint64_t>{0x30}));
    EXPECT(occ_ahead_st.walks == 1 && occ_ahead_st.lookups == 0);
    std::puts("failed growth discards the partial index, notes later waits, and replays with a walk");
}

// (RX_VK_CLEAR_LOAD_OP: a burst piece's waiting clears go out before run_submit returns, and so before it lets
// replay_mu go, a piece that stops at an event wait too; out of a burst the recording finishes instead.
// gpu/vk/tests/draw/clear_load_op.cpp checks that run_submit takes replay_mu first)
void burst_flush() {
    occ_pool_ready.store(true, std::memory_order_release);
    Writer stopped, whole;
    report(stopped, 0x10);
    wait(stopped);
    report(stopped, 0x20);
    stopped.put(NOP_END, nullptr, 0);
    report(whole, 0x30);
    whole.put(NOP_END, nullptr, 0);
    const uint64_t hs = handle(stopped), hw = handle(whole);
    burst_begin(1);
    burst_flushes = 0, finishes = 0;
    EXPECT(!run_submit(&hs, 1, 1, 11, false, TurfActorSnapshot{}, FocalSnapshot{}, 0, nullptr, true));
    EXPECT(burst_flushes == 1 && qruns.at(11).waiting);
    EXPECT(run_submit(&hw, 1, 2, 12, false, TurfActorSnapshot{}, FocalSnapshot{}, 0, nullptr, true));
    EXPECT(burst_flushes == 2 && finishes == 0);   // (the recording goes on across a burst's pieces)
    burst_end();
    EXPECT(run_submit(&hw, 1, 3, 13, false, TurfActorSnapshot{}, FocalSnapshot{}, 0, nullptr, true));
    EXPECT(burst_flushes == 2 && finishes == 1);
    std::puts("a burst piece sends its waiting clears out before run_submit returns, stopped or not; out of a burst, none");
}


static int run_case(const std::string& what) {
    if (what == "equivalence") equivalence();
    else if (what == "wrong") wrong_lists(1);
    else if (what == "wrong_missing") wrong_lists(0);
    else if (what == "wrong_swapped") wrong_lists(2);
    else if (what == "storage") storage();
    else if (what == "default") default_list();
    else if (what == "empty_check") empty_check();
    else if (what == "failed_growth") failed_growth();
    else if (what == "burst_flush") burst_flush();
    else if (what == "wiring") wiring(false);
    else if (what == "cold_submit") wiring(true);
    else if (what == "far") far_offsets();
    else if (what == "mode") {
        const int a = occ_list_mode();
#ifdef _WIN32
        _putenv_s("RX_VK_OCC_LIST", a ? "0" : "1");   // (another value: read once, the second call answers as the first)
#else
        setenv("RX_VK_OCC_LIST", a ? "0" : "1", 1);
#endif
        const int b = occ_list_mode();
        size_t said = 0;
        for (const std::string& l : logged) said += l.find("(RX_VK_OCC_LIST=0") != std::string::npos;
        std::printf("%d %d %zu\n", a, b, said);
    } else return 2;
    std::fflush(stdout);
    return 0;
}

static void pass(const char* what, const char* value) {
    ScopedEnv e("RX_VK_OCC_LIST", value);
    const SelfRun r = run_self(what);
    CHECK_MESSAGE(r.status == 0, what, " (RX_VK_OCC_LIST=", (value ? value : "unset"), "): ", r.out);
}

#ifdef OCC_REFUSED
TEST_CASE("a list whose growth is refused: the partial list dropped, the walk takes over") { pass("failed_growth", nullptr); }
#else
TEST_CASE("the list makes the walk's calls; check and 0 walk whatever it says") {
    for (const char* v : {(const char*)nullptr, "check", "0"}) pass("equivalence", v);
    pass("default", "1");
    pass("empty_check", "check");
    for (const char* w : {"wrong", "wrong_missing", "wrong_swapped"})
        for (const char* v : {"check", "0"}) pass(w, v);
    pass("storage", nullptr);
    pass("far", nullptr);
}

TEST_CASE("the submit's handoff, the first stop, an already stopped queue and the resume") {
    pass("wiring", nullptr);
    pass("wiring", "0");
    pass("cold_submit", nullptr);
}

TEST_CASE("RX_VK_CLEAR_LOAD_OP: a burst piece's waiting clears go out before run_submit returns; out of a burst, none") {
    pass("burst_flush", nullptr);
}

TEST_CASE("RX_VK_OCC_LIST: on words on, off words off, check; read and logged once") {
    for (const auto& [v, want] : {std::pair<const char*, int>{nullptr, 1}, {"", 1}, {"1", 1}, {"yes", 1}, {"2", 1}, {"0", 0},
                                  {"off", 0}, {" False ", 0}, {"no", 0}, {"check", 2}}) {
        ScopedEnv e("RX_VK_OCC_LIST", v);
        const SelfRun r = run_self("mode");
        CHECK_MESSAGE(r.out == std::to_string(want) + " " + std::to_string(want) + " 1\n", (v ? v : "unset"), ": ", r.out);
    }
}

#endif

LS_SELF_MAIN(run_case)
