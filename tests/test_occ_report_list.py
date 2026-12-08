"""RX_VK_OCC_LIST (gpu/vk/vk_replay.cpp): a stopped queue's samples-passed reports made visible from a list made at the submit,
not by a walk of every op of the work it holds back. No GPU, no game data.

occ_visible_ahead makes "visible" (occ_slot_visible) every samples-passed report of the work a queue stopped at an event wait
holds back: handles[cb] from op p (null: its start) and the command buffers after it. It walked every op of that work, about
one whole submission a frame. With the render thread, the game's thread walks each submission's ops at its submit anyway
(bh_note_waits); it lists the reports there, and occ_visible_ahead goes through the list from (cb, p) instead.

The real code is cut out of vk_replay.cpp (op_next to occ_visible_ahead, bh_note_waits with its wait table, payload,
event_wait_met) and compiled with stand-ins for occ_slot_visible (which records its calls), the log and the stats. Made-up
submissions in the replay's command format (gpu/render/rx_nvn.h: draws, binds, uniform updates of many sizes, resets,
reports of every kind, a samples-passed one with the host's NVN_COUNTER_WRITTEN flag, waits, signals, jumps) over up to six
command buffers, some of them null handles or empty, are stopped at every wait, at random ops (a report itself, the BEGIN, the
END), at each command buffer's start and past the last one:

- the list makes the same occ_slot_visible calls, with the same slots, in the same order, as the walk, and both the calls a
  model of the stream expects; an empty list returns at once; bh_note_waits notes the same waits with the list as without;
- RX_VK_OCC_LIST=check makes the walk's calls whatever the list says, and logs a list that differs once (a report missing,
  a slot wrong, the same reports in another order; a check comparing them as a set must fail), the line saying where
  it first differs (a line saying report 0 always must fail); =0 walks whatever
  the list says; the switch reads unset, empty and 1 as on, the off words as off, check as check, and is logged once;
- the recycler reuses backing storage within its count and byte limits;
- broken variants, compiled and run here, must fail: the report at the stop op dropped, the list started one past the stop
  point, the list built with each report in the wrong command buffer, a slot listed or read in 32 bits (half the
  slots are past 4 GiB);
- a deliberately different list supplies the slots in mode 1;
- the job fixture compiles the submit and replay handoff, a cold submit, the first stop, the already stopped queue and resume, with
  stand-ins for recording and the job queue's synchronization. Focused source checks cover the queue moves;
- where the fixture cannot reach (schedule, resume_queue, the render thread's loop, job_wait, enqueue, bh_note_waits),
  each of seven groups' own write or condition is read in the source without comments, strings or white space: a
  queue's state never erased, replaced or assigned; its stopped value set at run_submit's stop only; a job's handles
  never cut; each job taken to the render thread's switch; a queued job only read; bh_note_waits' 64-bit offsets; the
  submit job's handoff in no condition. 19 breakages made in the source must each fail their own group; the source
  spaced otherwise, with a comment on each line, must read the same;
- --benchmark prints timings over a submission of 20,000 ops.

    python -I -B tests/test_occ_report_list.py [--cxx clang++]
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
sys.path.insert(0, str(Path(__file__).resolve().parent))   # (tests/srccut.py: python -I leaves this folder off the path)
from srccut import block, between  # noqa: E402

RUN_ALL_ARGS = ["--cxx", "{cxx}"]

ROOT = Path(__file__).resolve().parents[1]
REPLAY = ROOT / "gpu" / "vk" / "vk_replay.cpp"

FIXTURE = r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <new>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>
#define _Static_assert static_assert   // (rx_nvn.h is C)
#include "gpu/render/rx_nvn.h"
#include "gpu/vk/compat/longshot_env.h"
#include "gpu/vk/vk_new.h"

#define CHECK(ok) do { if (!(ok)) { std::fprintf(stderr, "FAIL: line %d: %s\n", __LINE__, #ok); std::exit(1); } } while (0)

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
%PAYLOAD%
%EVENT%
%AHEAD%
%BH%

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
        CHECK(with == without);   // (the waits noted as before)
        CHECK(list.size() == 3 * s.reports.size());
        empty_lists += list.empty();
        for (const Stop& st : stops_of(s, rng)) {
            const std::vector<uint64_t> want = expected(s, st);
            calls.clear();
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p);   // (no list: the walk)
            CHECK(calls == want);
            const std::vector<uint64_t> walked = calls;
            calls.clear();
            const auto previous = occ_ahead_st;
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p, &list);
            CHECK(calls == walked);   // (the same calls, the same slots, in the same order)
            CHECK(occ_ahead_st.calls == previous.calls + 1);
            CHECK(occ_ahead_st.walks == previous.walks + (mode != 1));
            CHECK(occ_ahead_st.lookups == previous.lookups + (mode == 2 || (mode == 1 && !list.empty())));
            CHECK(occ_ahead_st.empty == previous.empty + (mode == 1 && list.empty()));
            // (the queries off: nothing either way)
            occ_pool = nullptr;
            calls.clear();
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p, &list);
            occ_visible_ahead(s.handles.data(), n, st.cb, st.p);
            CHECK(calls.empty());
            occ_pool = &pool_object;
            stops++, nonempty += !want.empty(), visited += want.size();
        }
    }
    CHECK(mismatch_logs() == 0);
    CHECK(stops > 5000 && nonempty > stops / 4 && empty_lists > 20);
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
    CHECK((got == std::vector<uint64_t>{0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 0, at(0, 0x100), add);
    CHECK((got == std::vector<uint64_t>{0xa0, 0xb0, 0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, nullptr, add);
    CHECK((got == std::vector<uint64_t>{0xb0, 0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, at(1, far + 16), add);
    CHECK((got == std::vector<uint64_t>{0xc0}));
    got.clear(), occ_ahead_listed(list, handles, 1, at(1, far + 17), add);
    CHECK(got.empty());
    std::puts("far offsets: a report past 4 GiB in its command buffer kept in order, before and after the next one's");
}

/// check and 0: a list that differs from the stream changes nothing; check logs it, once. first: the first list's
/// difference (0 a report missing, 1 a slot wrong, 2 two reports' slots swapped: the same reports in another order)
void wrong_lists(int first) {
    const int mode = occ_list_mode();
    CHECK(mode != 1);
    std::mt19937_64 rng(77);
    size_t wrong = 0;
    for (int t = 0; t < 50; t++) {
        const Submission s = make_submission(rng, 3, 60, 10, true);
        const int n = (int)s.handles.size();
        std::vector<uint64_t> list;
        bh_note_waits(s.handles.data(), n, &list);
        CHECK(!list.empty());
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
        CHECK(calls == walked);
        if (t == 0) CHECK(mismatch_logs() == (mode == 2 ? 1u : 0u));   // (the first, either kind: logged by itself)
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
            CHECK(said == 1);
        }
        wrong++;
    }
    CHECK(mismatch_logs() == (mode == 2 ? 1u : 0u));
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
    CHECK(b.empty() && b.capacity() >= 100 && b.data() == given);   // (the same storage, emptied: no allocation)
    std::vector<uint64_t> none;
    occ_list_give(none);   // (none to give)
    std::vector<uint64_t> c;
    occ_list_take(c);
    CHECK(c.capacity() == 0);
    for (int i = 0; i < 40; i++) {
        std::vector<uint64_t> v(8);
        occ_list_give(v);
    }
    CHECK(occ_lists_n == 32);
    while (occ_lists_n) {
        std::vector<uint64_t> v;
        occ_list_take(v);
    }
    CHECK(occ_retained_bytes == 0);
    std::vector<uint64_t> oversized(kOccRetainListBytes / sizeof(uint64_t) + 1);
    occ_list_give(oversized);
    CHECK(oversized.capacity() == 0 && occ_retained_bytes == 0);
    for (size_t i = 0; i <= kOccRetainBytes / kOccRetainListBytes; i++) {
        std::vector<uint64_t> v(kOccRetainListBytes / sizeof(uint64_t));
        occ_list_give(v);
        CHECK(v.capacity() == 0);
    }
    CHECK(occ_retained_bytes == kOccRetainBytes);
    std::puts("storage: reused within the count and byte limits");
}

void default_list() {
    CHECK(occ_list_mode() == 1);
    Writer w;
    const nvn_p_counter report{NVN_COUNTER_TYPE_SAMPLES_PASSED, 0x100};
    w.put(NOP_REPORT_COUNTER, &report, sizeof report);
    w.put(NOP_END, nullptr, 0);
    const uint64_t handle = reinterpret_cast<uintptr_t>(w.b.data());
    const std::vector<uint64_t> list{0, 0, 0x200};
    occ_visible_ahead(&handle, 1, 0, nullptr, &list);
    CHECK((calls == std::vector<uint64_t>{0x200}));
    CHECK(occ_ahead_st.walks == 0 && occ_ahead_st.lookups == 1);
    std::puts("default mode uses the list's slot");
}

void empty_check() {
    CHECK(occ_list_mode() == 2);
    const std::vector<uint64_t> list;
    occ_visible_ahead(nullptr, 0, 0, nullptr, &list);
    CHECK(calls.empty() && mismatch_logs() == 0);
    CHECK(logged.back().find("compared 1 submissions (1 empty lists)") != std::string::npos);
    std::puts("check counts an empty index");
}

/// A submission of 20,000 ops: the walk and the list timed, and the submit's walk with and without the list
void timing() {
    CHECK(occ_list_mode() == 1);
    log_occlusion = false;
    std::mt19937_64 rng(5);
    const Submission s = make_submission(rng, 8, 2500, 3, true);
    const int n = (int)s.handles.size();
    std::vector<uint64_t> list;
    bh_note_waits(s.handles.data(), n, &list);
    const auto best_us = [](auto&& f) {
        double best = 1e30;
        for (int r = 0; r < 30; r++) {
            const auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < 20; i++) f();
            best = std::min(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / 20);
        }
        return best;
    };
    calls.reserve(4096);
    const int mid = n / 2;
    const uint8_t* stop = reinterpret_cast<const uint8_t*>(s.handles[mid]) + s.ops[mid][s.ops[mid].size() / 2];
    const double walk = best_us([&] { calls.clear(); occ_visible_ahead(s.handles.data(), n, 0, nullptr); });
    const double listed = best_us([&] { calls.clear(); occ_visible_ahead(s.handles.data(), n, 0, nullptr, &list); });
    const double walk_mid = best_us([&] { calls.clear(); occ_visible_ahead(s.handles.data(), n, mid, stop); });
    const double listed_mid = best_us([&] { calls.clear(); occ_visible_ahead(s.handles.data(), n, mid, stop, &list); });
    const double note0 = best_us([&] { bh_waits_n = 0; bh_note_waits(s.handles.data(), n); });
    const double note1 = best_us([&] { bh_waits_n = 0; bh_note_waits(s.handles.data(), n, &list); });
    std::printf("timing: %zu ops in %d command buffers, %zu samples-passed reports; occ_visible_ahead from the start: the walk "
                "%.2f us, the list %.2f us (%.0fx); from a stop halfway: %.2f us, %.2f us; the submit's walk (bh_note_waits): "
                "%.2f us, %.2f us listing them\n", s.n_ops, n, s.reports.size(), walk, listed, walk / listed, walk_mid, listed_mid,
                note0, note1);
}

%WIRING%

int main(int argc, char** argv) {
    const std::string what = argc > 1 ? argv[1] : "";
    if (what == "equivalence") equivalence();
    else if (what == "wrong") wrong_lists(1);
    else if (what == "wrong_missing") wrong_lists(0);
    else if (what == "wrong_swapped") wrong_lists(2);
    else if (what == "storage") storage();
    else if (what == "default") default_list();
    else if (what == "empty_check") empty_check();
    else if (what == "failed_growth") failed_growth();
    else if (what == "wiring") wiring(false);
    else if (what == "cold_submit") wiring(true);
    else if (what == "far") far_offsets();
    else if (what == "timing") timing();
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
    return 0;
}
'''

WIRING = r'''
struct TurfActorSnapshot {};
%QUEUE_STATE%
%JOB%
%QUERY_GATE%
%WAIT_AT%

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
void finish_recording(uint64_t) {}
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
void submit_memory_work(uint64_t value) { memory_values.push_back(value); }

const uint8_t* replay_handle(VkCommandBuffer, const uint8_t* op, const TurfActorSnapshot&, bool may_stop) {
    for (;; op = op_next(op)) {
        nvn_op_hdr hdr;
        std::memcpy(&hdr, op, sizeof hdr);
        if (hdr.op == NOP_END) return nullptr;
        if (may_stop && hdr.op == NOP_WAIT_EVENT && op != met_resumed_at) return op;
    }
}
%RUN_STOP%
%SUBMIT_JOB%
%RESUME%

std::deque<Job> q_jobs;
void enqueue(Job&& j) {
    static uint64_t value;
    j.value = ++value;
    %ENQUEUE_MOVE%
}
Job take_job() {
    Job j{};
    const bool have = !q_jobs.empty();
    CHECK(have);
    %DEQUEUE_MOVE%
    return j;
}
void submit_async(const uint64_t* handles, int n, uint64_t queue) {
    %SUBMIT_ASYNC%
void dispatch(Job& j) {
    switch (j.kind) {
        %JOB_SUBMIT%
        default: CHECK(false);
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
    CHECK(j.occ_listed == first_listed && j.occ_list.size() == (first_listed ? 12u : 0u));
    if (first_listed) CHECK(j.occ_list[6] == 2 && j.occ_list[8] == 0x30);
    if (cold) {
        CHECK(j.occ_list.capacity() == 0 && bh_waits_n == 2);
        // Stand in for the pool setup during replay, before the first stop.
        occ_pool = &pool_object;
        occ_pool_ready.store(true, std::memory_order_release);
    }
    dispatch(j);
    QueueRun& q = qruns.at(queue);
    CHECK(q.waiting && q.cb == 2 && q.p == b.b.data() + first && q.ahead_upto == j.value);
    CHECK((calls == std::vector<uint64_t>{0x30, 0x40}));
    CHECK(j.occ_list.capacity() == 0 && (occ_retained_bytes > 0) == first_listed && occ_list_st.live_bytes == 0);
    CHECK(occ_ahead_st.lookups == (first_listed ? 1u : 0u) && occ_ahead_st.walks == (first_listed ? 0u : 1u));

    const uint64_t later_handle = handle(c);
    submit_async(&later_handle, 1, queue);
    j = take_job();
    CHECK(j.occ_listed == listed && j.occ_list.size() == (listed ? 6u : 0u));
    dispatch(j);
    CHECK(q.waiting && q.p == b.b.data() + first && q.later.size() == 1 && q.ahead_upto == j.value);
    CHECK((calls == std::vector<uint64_t>{0x30, 0x40, 0x50, 0x60}));
    const unsigned lookups = (first_listed ? 1u : 0u) + (listed ? 1u : 0u);
    CHECK(occ_ahead_st.lookups == lookups && occ_ahead_st.walks == 2u - lookups);

    calls.clear();
    resume_queue(queue, true);
    CHECK(q.waiting && q.cb == 2 && q.p == b.b.data() + second && q.value < j.value);
    resume_queue(queue, false);
    CHECK(q.waiting && q.cb == 0 && q.p == c.b.data() + later_stop && q.value == j.value && q.later.empty());
    resume_queue(queue, true);
    CHECK(!q.blocked() && done_max == j.value && calls.empty());
    CHECK(occ_ahead_st.calls == 2);
    CHECK((memory_values == std::vector<uint64_t>{j.value}));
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
    CHECK(!j.occ_listed && j.occ_list.capacity() == 0);
    CHECK(bh_waits_n == 1 && bh_waits[0].gpu == 0x90000000);
    CHECK(occ_list_st.failures == 1);
    dispatch(j);
    CHECK((calls == std::vector<uint64_t>{0x30}));
    CHECK(occ_ahead_st.walks == 1 && occ_ahead_st.lookups == 0);
    std::puts("failed growth discards the partial index, notes later waits, and replays with a walk");
}
'''

# (broken variants that must fail the equivalence: the part of the cut, the text and what replaces it)
BROKEN = {
    "the report at the stop op dropped": ("AHEAD", "list[3 * mid + 1] < off)) lo = mid + 1;", "list[3 * mid + 1] <= off)) lo = mid + 1;"),
    "the list started one past the stop point": ("AHEAD", "return 3 * lo;", "return 3 * lo + 3;"),
    "the list built with the wrong command buffer": ("BH", "occ_list->push_back((uint64_t)cb),", "occ_list->push_back((uint64_t)cb + 1),"),
    "the slot listed in 32 bits": ("BH", "occ_list->push_back(addr);", "occ_list->push_back((uint32_t)addr);"),
    "the listed slot read in 32 bits": ("AHEAD", "f(list[i + 2]);", "f((uint32_t)list[i + 2]);"),
    "the command buffer and the offset in one word": ("AHEAD",
        "if (list[3 * mid] < at || (list[3 * mid] == at && list[3 * mid + 1] < off)) lo = mid + 1;",
        "if ((list[3 * mid] << 32 | list[3 * mid + 1]) < (at << 32 | off)) lo = mid + 1;"),
}
# (check mode's comparison, broken: run with a list whose first difference is two reports' slots swapped)
CHECK_BROKEN = {
    "check comparing only report counts": ("AHEAD", "if ((first != walked || first != listed) && !told) {",
        "if (walked != listed && !told) {"),
    "check logging its first difference at report 0": ("AHEAD", "walked, listed, first);", "walked, listed, (size_t)0);"),
}

# (RX_VK_OCC_LIST's values and what occ_list_mode reads: 0 off, 1 on, 2 check)
MODES = [(None, 1), ("", 1), ("1", 1), ("yes", 1), ("2", 1), ("0", 0), ("off", 0), (" False ", 0), ("no", 0), ("check", 2)]


# ---- where the fixture cannot reach (schedule, resume_queue, the render thread's loop, job_wait, enqueue, bh_note_waits):
# each group's own write or condition, read without comments, string contents or white space ----
def flat(text):
    """the code without comments, the contents of string and character literals, or white space"""
    text = re.sub(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'|//[^\n]*|/\*.*?\*/',
                  lambda m: '""' if m.group(0)[0] in "\"'" else " ", text, flags=re.S)
    return re.sub(r"\s+", "", text)


def inner(code, head):
    """what the braces after head's one place in code hold (both flat)"""
    assert code.count(head) == 1, "the source has %r %d times" % (head, code.count(head))
    at, depth = code.index("{", code.index(head)), 0
    for i in range(at, len(code)):
        depth += {"{": 1, "}": -1}.get(code[i], 0)
        if not depth:
            return code[at + 1:i]
    raise AssertionError("%r: its braces do not close" % head)


def top_level(body, stmt):
    """where stmt is a whole statement of body itself (in no condition or braces of its own)"""
    out = []
    for m in re.finditer(re.escape(stmt), body):
        head = body[:m.start()]
        if head.count("{") == head.count("}") and head[-1:] in ("", ";", "{", "}"):
            out.append(m.start())
    return out


WRITE = r"(?:[-+*/%|&^]|<<|>>)?=(?!=)"


def wiring_problems(f):
    """the groups whose write or condition f (vk_replay.cpp, flat) breaks"""
    p = set()
    sched, resume = inner(f, "voidschedule(){"), inner(f, "voidresume_queue(uint64_tqueue,boolforced){")
    loop = inner(f, "for(;;){Jobj;")
    case, idle = inner(loop, "caseJOB_SUBMIT:{"), inner(loop, "if(!have){")
    bh = inner(f, "boolbh_note_waits(")
    # 1. a queue's state: none erased, replaced or assigned; schedule reads its waiting and p only
    if re.search(r"\bqruns(?:\.(?:erase|clear|swap|extract|insert|emplace)\w*\(|\[[^\]]*\](?:\.\w+)?" + WRITE + ")", f) or \
            re.search(r"(?<![\w.>&*])q" + WRITE, sched + resume) or \
            re.findall(r"(?<![\w.>])q\b(?!\.(?:waiting|p)\b)", sched.replace("for(auto&[queue,q]:qruns)", "", 1)):
        p.add(1)
    # 2. a queue's stopped value: q.value = value at run_submit's stop only; each resume given the submission's own
    writes = re.findall(r"(?<![\w.>])[qs]\.value" + WRITE + r"|(?:\+\+|--)[qs]\.value\b|(?<![\w.>])[qs]\.value(?:\+\+|--)", f)
    if writes != ["q.value="] or "q.value=value;" not in f or \
            "run_submit(handles.data(),(int)handles.size(),q.value,queue," not in resume or \
            "run_submit(s.handles.data(),(int)s.handles.size(),s.value,queue," not in resume:
        p.add(2)
    # 3. a job's handles: none erased, removed or cut
    if re.search(r"\b(?:erase|erase_if|remove|remove_if|unique)\([^;]*\bhandles\b|\bhandles\.(?:erase|pop_back|resize)\(", f):
        p.add(3)
    # 4. the render thread: each job taken (have only job_wait's) goes to the switch at the loop's top level (one continue,
    # the idle one's; no return or goto; its breaks the switch's); a job's kind never written; held only as a present while
    # the CPU's wait is unmet
    if re.search(r"\bj\.kind" + WRITE, f) or len(top_level(loop, "switch(j.kind){")) != 1 or \
            re.findall(r"(?<![\w.>])have" + WRITE, loop) != ["have="] or "have=job_wait(" not in loop or \
            len(top_level(loop, "if(!have){")) != 1 or loop.count("continue;") != 1 or idle.count("continue;") != 1 or \
            re.search(r"\b(?:goto|return)\b", loop) or \
            loop.count("break;") != inner(loop, "switch(j.kind){").count("break;") or \
            f.count("held_present=std::move(j)") != 1 or "if(cpu_wait_unmet()){held_present=std::move(j)," not in loop:
        p.add(4)
    # 5. a queued job (q_jobs' front or back): only its queued time read
    if re.search(r"\bq_jobs(?:\.(?:front|back)\(\)|\[[^\]]*\])\.(?!queued\b)\w+|\bq_jobs\.(?:front|back)\(\)\.queued" + WRITE +
                 r"|&\w+=q_jobs\b", f):
        p.add(5)
    # 6. bh_note_waits: each report's offset appended in 64 bits; the list cleared once; no word written after
    if bh.count("occ_list->push_back((uint64_t)(o-base))") != 1 or bh.count("occ_list->clear()") != 1 or \
            "(*occ_list)[" in bh or not set(re.findall(r"occ_list->(\w+)", bh)) <= {"clear", "capacity", "size", "push_back"}:
        p.add(6)
    # 7. the submit job: submit_job, then occ_list_give, in no condition; its case's one break at its end
    call = top_level(case, "submit_job(j.handles,j.value,j.queue,j.turf_actor,j.occ_listed?&j.occ_list:nullptr);")
    give = top_level(case, "occ_list_give(j.occ_list);")
    if len(call) != 1 or len(give) != 1 or call[0] > give[0] or case.count("break;") != 1 or not case.endswith("break;"):
        p.add(7)
    return p


# (breakages each group must catch, made in the flat source: its group, the text there, the new)
WIRING_BROKEN = (
    (1, "burst_begin(0);for(;;){", "burst_begin(0);qruns.erase(0);for(;;){"),
    (1, "schedule();burst_end();update_blocked();}", "qruns[0]={};schedule();burst_end();update_blocked();}"),
    (1, "(q.p)){resume_queue(queue,false);", "(q.p)){q={};resume_queue(queue,false);"),
    (2, "(q.p)){resume_queue(queue,false);", "(q.p)){q.value=std::max(q.value,burst_value);resume_queue(queue,false);"),
    (2, "(int)s.handles.size(),s.value,queue,", "(int)s.handles.size(),std::max(s.value,burst_value),queue,"),
    (2, "q.p=stop,q.value=value;", "q.p=stop,q.value=burst_value;"),
    (3, "q_jobs.push_back(std::move(j));", "std::erase(j.handles,0);q_jobs.push_back(std::move(j));"),
    (4, "if(j.kind==JOB_SUBMIT)fa_window={};", "if(present_held&&j.kind==JOB_SUBMIT)j.kind=JOB_PRESENT;if(j.kind==JOB_SUBMIT)fa_window={};"),
    (4, "releases++;switch(j.kind){", "releases++;if(present_held&&j.kind==JOB_SUBMIT)continue;switch(j.kind){"),
    (4, "releases++;switch(j.kind){", "releases++;if(present_held&&j.kind==JOB_SUBMIT)break;switch(j.kind){"),
    (4, "releases++;switch(j.kind){", "releases++;if(!present_held||j.kind!=JOB_SUBMIT)switch(j.kind){"),
    (4, "drain(3);if(!have){", "drain(3);if(present_held&&j.kind==JOB_SUBMIT)have=false;if(!have){"),
    (4, "if(cpu_wait_unmet()){held_present=std::move(j),", "if(true){held_present=std::move(j),"),
    (5, "if(have)j=std::move(q_jobs.front())", "if(have)q_jobs.front().occ_list.clear();if(have)j=std::move(q_jobs.front())"),
    (5, "if(have)j=std::move(q_jobs.front())", "if(have)q_jobs.front().occ_listed=false;if(have)j=std::move(q_jobs.front())"),
    (6, "occ_list->push_back((uint64_t)(o-base))", "occ_list->push_back((uint32_t)(o-base))"),
    (6, "occ_list->push_back(addr);", "occ_list->push_back(addr);if(occ_list)occ_list->clear();"),
    (7, ";submit_job(j.handles,j.value,", ";if(j.queue)submit_job(j.handles,j.value,"),
    (7, "switch(j.kind){caseJOB_SUBMIT:{", "switch(j.kind){caseJOB_SUBMIT:{if(present_held)break;"),
)


def wiring_controls(replay):
    f = flat(replay)
    assert not wiring_problems(f), "the wiring the fixture cannot reach, groups %s" % sorted(wiring_problems(f))
    spaced = re.sub(r"\n", " // (a comment)\n", replay.replace(" ", "  ").replace(";", " /* ; */ ;"))
    assert flat(spaced) == f, "the source spaced otherwise, a comment on each line, reads otherwise"
    for group, old, new in WIRING_BROKEN:
        assert f.count(old) == 1, "the source changed (update the breakage %r): %d places" % (new, f.count(old))
        got = wiring_problems(f.replace(old, new))
        if group not in got:
            raise SystemExit("FAIL: group %d's check passed with %r (groups %s failed)" % (group, new, sorted(got)))
    print("PASS: the wiring the fixture cannot reach, in the source (%d breakages, each caught by its own group; spaced "
          "otherwise, it reads the same): a queue's state never erased, replaced or assigned; its stopped value set at "
          "run_submit's stop only, resumed with its own; a job's handles never cut; each job taken to the render thread's "
          "switch, its kind never written, held only as a present; a queued job only read; bh_note_waits' 64-bit offsets; "
          "the submit job's handoff in no condition" % len(WIRING_BROKEN))


def cuts(replay):
    submit = block(replay, "void submit_q(")
    dispatch = block(replay, "void replay_thread_main() {")
    run_submit = block(replay, "bool run_submit(")
    enqueue = block(replay, "void enqueue(Job&& j) {")
    job_wait = block(replay, "bool job_wait(")
    # Compile the queue transfers without the waiting and frame-gate machinery.
    enqueue_move = re.search(r"q_jobs\s*\.\s*push_back\s*\(\s*std::move\(\s*j\s*\)\s*\)\s*;", enqueue)
    dequeue_move = re.search(r"if\s*\(have\)\s*j\s*=\s*std::move\(q_jobs\.front\(\)\)\s*,\s*q_jobs\.pop_front\(\)\s*;",
                             job_wait)
    assert enqueue_move and dequeue_move, "the replay queue must transfer the whole job"
    before_replay, stop_code = run_submit.split("const uint8_t* stop = nullptr;", 1)
    run_signature, setup = before_replay.split("{", 1)
    # The excerpt below starts at the command loop. Setup must preserve the positions the list was built against.
    setup = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"', " ", setup, flags=re.S)
    assert not re.search(r"\b(?:handles|n|cb|p|occ_list)\s*(?:[+\-*/]?=(?!=)|\+\+|--)", setup), \
        "recording setup changed a submit argument before the replay loop"
    return {
        "PAYLOAD": between(replay, "[[gnu::noinline, gnu::cold]] void payload_short(", "\nint64_t st_barriers,"),
        "EVENT": block(replay, "bool event_wait_met(uint32_t have, uint32_t mode, uint32_t want) {"),
        "AHEAD": between(replay, "const uint8_t* op_next(const uint8_t* p) {", "nvn_p_wait_event wait_at(const uint8_t* p) {"),
        "BH": between(replay, "struct BhWait {", "bool bh_signal_meets("),
        "QUEUE_STATE": (between(replay, "struct CapturedSubmit {", "uint64_t frame_first_value")
                        + between(replay, "struct QueueRun {", "std::atomic<int> blocked_n")),
        "JOB": between(replay, "enum JobKind {", "std::mutex q_mu;"),
        "QUERY_GATE": between(replay, "std::atomic<bool> occ_pool_ready", "bool occ_queries_on() {"),
        "WAIT_AT": block(replay, "nvn_p_wait_event wait_at("),
        "RUN_STOP": run_signature + "{\n    VkCommandBuffer cmd = 0;\n    const uint8_t* stop = nullptr;" + stop_code,
        "SUBMIT_JOB": block(replay, "void submit_job("),
        "RESUME": block(replay, "void resume_queue("),
        "ENQUEUE_MOVE": enqueue_move[0],
        "DEQUEUE_MOVE": dequeue_move[0],
        "SUBMIT_ASYNC": submit[submit.index("std::lock_guard lk(submit_order_mu);"):],
        "JOB_SUBMIT": between(dispatch, "case JOB_SUBMIT:", "case JOB_PRESENT:"),
    }


def fixture(parts):
    code = FIXTURE.replace("%WIRING%", WIRING)
    for name, text in parts.items():
        code = code.replace("%" + name + "%", text)
    return code


def compile_fixture(cxx, tmp, name, code):
    src = Path(tmp) / (name + ".cpp")
    exe = Path(tmp) / (name + ".exe")
    src.write_text(code, encoding="utf-8")
    flags = ["-D_CRT_SECURE_NO_WARNINGS"] if os.name == "nt" else []
    r = subprocess.run([cxx, "-std=c++20", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function",
                        "-Wno-missing-field-initializers", "-Werror",
                        *flags, "-I", str(ROOT), str(src), "-o", str(exe)], capture_output=True, text=True)
    if r.returncode:
        sys.exit("FAIL: the %s fixture did not compile:\n%s%s" % (name, r.stdout, r.stderr))
    return exe


def run(exe, what, env, value=None):
    e = dict(env)
    if value is not None:
        e["RX_VK_OCC_LIST"] = value
    return subprocess.run([str(exe), what], capture_output=True, text=True, env=e, timeout=300)


def must_pass(exe, what, env, value=None):
    r = run(exe, what, env, value)
    if r.returncode:
        sys.exit("FAIL: %s (RX_VK_OCC_LIST=%s): %s%s" % (what, value, r.stdout, r.stderr))
    print("PASS: " + r.stdout.strip().replace("\n", "\nPASS: "))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default="clang++")
    parser.add_argument("--benchmark", action="store_true")
    args = parser.parse_args()
    replay = REPLAY.read_text(encoding="utf-8")
    parts = cuts(replay)
    wiring_controls(replay)
    env = {k: v for k, v in os.environ.items() if k not in ("RX_VK_OCC_LIST", "RX_VK_OCC_QUERIES", "RX_VK_OCC_FIXED")}
    env["PATH"] = str(Path(args.cxx).resolve().parent) + os.pathsep + env.get("PATH", "")   # (llvm-mingw's C++ library)
    with tempfile.TemporaryDirectory(prefix="occ-report-list-") as tmp:
        exe = compile_fixture(args.cxx, tmp, "list", fixture(parts))
        must_pass(exe, "equivalence", env)
        must_pass(exe, "equivalence", env, "check")
        must_pass(exe, "equivalence", env, "0")
        must_pass(exe, "default", env, "1")
        must_pass(exe, "empty_check", env, "check")
        must_pass(exe, "wiring", env)
        must_pass(exe, "wiring", env, "0")
        must_pass(exe, "cold_submit", env)
        must_pass(exe, "wrong", env, "check")
        must_pass(exe, "wrong", env, "0")
        must_pass(exe, "wrong_missing", env, "check")   # (a missing report the first difference: logged too)
        must_pass(exe, "wrong_missing", env, "0")
        must_pass(exe, "wrong_swapped", env, "check")   # (the same reports in another order the first difference: logged)
        must_pass(exe, "wrong_swapped", env, "0")
        for name, (part, text, broken) in CHECK_BROKEN.items():
            if parts[part].count(text) != 1:
                sys.exit("FAIL: the broken check %r: %r is not in the cut once (the source changed: update the check)" % (name, text))
            exe_b = compile_fixture(args.cxx, tmp, "broken", fixture(dict(parts, **{part: parts[part].replace(text, broken)})))
            if all(run(exe_b, w, env, "check").returncode == 0 for w in ("wrong", "wrong_missing", "wrong_swapped")):
                sys.exit("FAIL: the broken check %r passed" % name)
            print("PASS: broken, as it must be: %s" % name)
        must_pass(exe, "storage", env)
        swap = "v.swap(occ_lists[--occ_lists_n]);"
        assert parts["AHEAD"].count(swap) == 1
        fresh = parts["AHEAD"].replace(swap, "v.reserve(occ_lists[--occ_lists_n].capacity());", 1)
        if run(compile_fixture(args.cxx, tmp, "broken", fixture(dict(parts, AHEAD=fresh))), "storage", env).returncode == 0:
            sys.exit("FAIL: the broken storage (allocated afresh at each take, its capacity reserved) passed")
        print("PASS: broken, as it must be: the storage allocated afresh at each take")
        grow = "v.reserve(std::max(v.size() + 3,"
        assert parts["AHEAD"].count(grow) == 1
        refused = parts["AHEAD"].replace(grow, "if (v.size() && mkwvk::t_new_nothrow) throw std::bad_alloc();\n            " + grow)
        exe_refused = compile_fixture(args.cxx, tmp, "refused", fixture(dict(parts, AHEAD=refused)))
        must_pass(exe_refused, "failed_growth", env)
        must_pass(exe, "far", env)
        for value, want in MODES:
            r = run(exe, "mode", env, value)
            got = r.stdout.split()
            if r.returncode or got != [str(want), str(want), "1"]:
                sys.exit("FAIL: RX_VK_OCC_LIST=%r: %r (want %d, read once and logged once)%s" % (value, got, want, r.stderr))
        print("PASS: RX_VK_OCC_LIST: unset, empty and on words on, the off words off, check; read once (another value "
              "set before the second call not seen), logged once")
        read = '    static const int v = [] {\n        const char* e = getenv("RX_VK_OCC_LIST");'
        said = '        logf("vk: a stopped queue\'s occlusion reports made visible'
        assert parts["AHEAD"].count(read) == 1 and parts["AHEAD"].count(said) == 1, "occ_list_mode not cut as read"
        each = parts["AHEAD"].replace(read, read.replace("static const int v", "const int v").replace(
            "        const char*", "        static bool logged_once = false;\n        const char*")).replace(
            said, "        if (!logged_once && (logged_once = true)) " + said.lstrip())
        exe_m = compile_fixture(args.cxx, tmp, "broken", fixture(dict(parts, AHEAD=each)))
        if run(exe_m, "mode", env, "1").stdout.split() == ["1", "1", "1"]:
            sys.exit("FAIL: the broken occ_list_mode (read at every call, logged once) passed")
        print("PASS: broken, as it must be: occ_list_mode read at every call, logged once")
        for name, (part, text, broken) in BROKEN.items():
            if parts[part].count(text) != 1:
                sys.exit("FAIL: the broken variant %r: %r is not in the cut once (the source changed: update the check)" % (name, text))
            exe_b = compile_fixture(args.cxx, tmp, "broken", fixture(dict(parts, **{part: parts[part].replace(text, broken)})))
            r = run(exe_b, "equivalence", env)
            if r.returncode == 0:
                r = run(exe_b, "far", env)
            if r.returncode == 0:
                sys.exit("FAIL: the broken variant %r passed: %s" % (name, r.stdout))
            print("PASS: broken, as it must be: %s (%s)" % (name, (r.stderr.strip() or r.stdout.strip()).splitlines()[0]))
        if args.benchmark:
            must_pass(exe, "timing", env)


if __name__ == "__main__":
    main()
