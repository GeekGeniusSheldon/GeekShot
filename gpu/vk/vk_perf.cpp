// (longshot, PerfInstr) The measurement lines (perf_lines.h): the switches, T1's Vulkan side and the log lines. Off unless asked
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <pthread.h>
#endif

#include "vk_perf.h"
#include "vk_texture.h"
#ifndef LONGSHOT_ENV_H   // (env_on: the switches' one rule)
#include "longshot_env.h"
#endif
#include "vk_work.h"   // (after the others: the timestamps and the bench's copy go through RX_VK_RECORDER with the commands around them)

namespace mkwvk {
namespace {

// ---- the CPU's clock T1 places the GPU's timestamps on: the one VK_KHR_calibrated_timestamps samples beside the GPU's ----
#if defined(_WIN32)
constexpr VkTimeDomainKHR kHostDomain = VK_TIME_DOMAIN_QUERY_PERFORMANCE_COUNTER_KHR;
int64_t qpc_ns(int64_t c) {
    static const int64_t f = [] {
        LARGE_INTEGER q;
        QueryPerformanceFrequency(&q);
        return (int64_t)q.QuadPart;
    }();
    return c / f * 1000000000LL + c % f * 1000000000LL / f;
}
int64_t host_now() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return qpc_ns(c.QuadPart);
}
int64_t domain_ns(uint64_t v) { return qpc_ns((int64_t)v); }
#else
constexpr VkTimeDomainKHR kHostDomain = VK_TIME_DOMAIN_CLOCK_MONOTONIC_RAW_KHR;
int64_t host_now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}
int64_t domain_ns(uint64_t v) { return (int64_t)v; }
#endif

// ---- T1 ----
std::unique_ptr<perf_lines::Timeline> tl;
const char* cal_ext = nullptr;   // (the extension the device was made with)
PFN_vkGetCalibratedTimestampsKHR get_calibrated = nullptr;
bool domain_ok = false;
bool bench_running = false;
int64_t last_game_barriers = 0, last_full_barriers = 0, last_asleep = -1;

// (RX_VK_GPU_TIMELINE=2) a timestamp pair around each pass and dispatch of the recording's own command buffer, per slot
constexpr int kSlots = perf_lines::Timeline::kSlots;
constexpr uint32_t kQ = 1024;   // (timestamps a recording can take: 512 spans)
VkQueryPool span_pool = VK_NULL_HANDLE;
struct SpanSlot {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    uint32_t nq = 0, dirty = kQ;   // (timestamps written; queries the next use resets, all of them before the first)
    int open = -1, n = 0;
    struct Span {
        int ord;
        uint32_t qb, qe;
    } s[kQ / 2];
};
std::unique_ptr<SpanSlot[]> span_slots;
int cur_slot = -1;
std::atomic<VkCommandBuffer> cur_cmd{VK_NULL_HANDLE};   // (the recording's own command buffer: the frame's spans are its)
int64_t spans_lost = 0;

void calibrate() {
    if (!tl || !get_calibrated || !domain_ok) return;
    VkCalibratedTimestampInfoKHR info[2] = {{VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR}, {VK_STRUCTURE_TYPE_CALIBRATED_TIMESTAMP_INFO_KHR}};
    info[0].timeDomain = VK_TIME_DOMAIN_DEVICE_KHR, info[1].timeDomain = kHostDomain;
    uint64_t ts[2] = {0, 0}, deviation = 0;
    const int64_t before = host_now();
    const VkResult r = get_calibrated(dev.device, 2, info, ts, &deviation);
    const int64_t after = host_now();
    if (r != VK_SUCCESS) return;
    perf_lines::Calibration c;
    c.ok = true, c.gpu = ts[0], c.period = dev.props.limits.timestampPeriod;
    const int64_t driver = domain_ns(ts[1]);
    // (the driver's CPU sample is on this clock when it falls inside the call; MoltenVK 1.4.2 samples mach_continuous_time for
    // CLOCK_MONOTONIC_RAW, MVKDevice.mm:4068-4097. Otherwise the call's own bracket places the GPU's sample, and the line says so)
    static int told = 0;
    if (driver >= before - 1000 && driver <= after + 1000) {
        c.host = driver, c.deviation = (int64_t)deviation;
    } else {
        c.host = before + (after - before) / 2, c.deviation = (after - before) / 2 + (int64_t)deviation;
        if (told++ < 2)
            logf("vk: GPU timeline: the driver's CPU clock is %.3f ms off this one: the GPU's sample placed by the call's bracket "
                 "(+-%.1f us)", (driver - c.host) / 1e6, c.deviation / 1e3);
    }
    tl->calibrate(c);
}

// ---- L-lines' last values (the 120-present deltas) ----
struct Last {
    int64_t ends[perf_lines::kEnds]{}, reopened[perf_lines::kEnds]{};
    int64_t passes = 0, load_bytes = 0, unknown = 0, lead = 0, dead = 0, dead_bytes = 0, empty = 0;
    int64_t draws = 0, index8 = 0, fans = 0, occ = 0;
    int64_t fb = 0, fb_split = 0, fb_writes = 0, runs[5]{}, batchable = 0;
    int64_t dcolor = 0, ddepth = 0, dend = 0, dbegin = 0;
} last;

void thread_name(char* out, size_t n) {
    out[0] = 0;
#if defined(_WIN32)
    using GetDesc = HRESULT(WINAPI*)(HANDLE, PWSTR*);
    static const GetDesc get = (GetDesc)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    PWSTR w = nullptr;
    if (get && SUCCEEDED(get(GetCurrentThread(), &w)) && w) {
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, nullptr, nullptr);
        LocalFree(w);
    }
    if (!out[0]) snprintf(out, n, "thread %lu", (unsigned long)GetCurrentThreadId());
#else
    pthread_getname_np(pthread_self(), out, n);
    if (!out[0]) snprintf(out, n, "thread %p", (void*)pthread_self());
#endif
}

void report_lines(int64_t presents) {
    using namespace perf_lines;
    const double f = 120.0, mb = 1048576.0;
    const auto d = [&](std::atomic<int64_t>& now, int64_t& was) {
        const int64_t v = now.load(std::memory_order_relaxed), r = v - was;
        was = v;
        return r / f;
    };
    {   // L1
        std::string s;
        double all = 0;
        char b[96];
        for (int i = 0; i < kEnds; i++) {
            const double n = d(g.ends[i], last.ends[i]), re = d(g.reopened[i], last.reopened[i]);
            all += n;
            if (n <= 0 && re <= 0) continue;
            snprintf(b, sizeof b, "; %s %.1f (%.1f reopened)", name((PassEnd)i), n, re);
            s += b;
        }
        logf("vk: L1 pass ends a frame (RX_VK_PERF_LINES; at present %lld; reopened: the next pass on the same attachments): %.1f%s",
             (long long)presents, all, s.c_str());
    }
    {   // L2
        const double passes = d(g.passes, last.passes), bytes = d(g.load_bytes, last.load_bytes), unknown = d(g.unknown_formats, last.unknown),
                     lead = d(g.lead_clear_passes, last.lead), dead = d(g.dead_loads, last.dead),
                     dead_b = d(g.dead_load_bytes, last.dead_bytes), empty = d(g.empty_passes, last.empty);
        logf("vk: L2 attachment traffic a frame: %.1f passes load %.2f MB and store %.2f MB (every attachment LOAD_OP_LOAD, "
             "STORE_OP_STORE, the render area whole; %.1f attachments of a texel size not known, left out); %.1f passes begin with a "
             "whole clear: %.1f attachments' loads a CLEAR load op skips (%.2f MB); %.1f passes with no draw and no clear",
             passes, bytes / mb, bytes / mb, unknown, lead, dead, dead_b / mb, empty);
    }
    {   // L3 (what MoltenVK splits: said on MoltenVK only)
        const double draws = d(g.draws, last.draws), i8 = d(g.index8, last.index8), fans = d(g.fans, last.fans),
                     occ = d(g.occ_passes, last.occ);
        if (dev.driver_id == VK_DRIVER_ID_MOLTENVK)
            logf("vk: L3 what MoltenVK splits a frame: of %.1f draws, %.1f with 8-bit indices (each: the pass stored, the indices "
                 "widened in a compute encoder, the pass begun again with loads), %.1f triangle fans (indices made in a compute "
                 "encoder); %.1f passes with occlusion queries (an accumulation compute encoder after each)",
                 draws, i8, fans, occ);
    }
    {   // L4
        int64_t color, depth, end, begin, read[3], cleared, untracked, renewed;
        int waiting;
        {
            std::lock_guard lk(dis.mu);
            color = dis.color, depth = dis.depth, end = dis.before_end, begin = dis.before_begin, cleared = dis.cleared;
            read[0] = dis.read[0], read[1] = dis.read[1], read[2] = dis.read[2], untracked = dis.untracked, renewed = dis.renewed;
            waiting = dis.n.load(std::memory_order_relaxed);
        }
        logf("vk: L4 NVN discards a frame: colour %.1f, depth-stencil %.1f (%.1f before their pass's end, %.1f before a pass "
             "begins); so far: %lld loaded by a later draw, %lld sampled, %lld copied from, %lld wholly cleared first, %d waiting, "
             "%lld discarded again while waiting, %lld not followed (more than %d waiting)",
             (color - last.dcolor) / f, (depth - last.ddepth) / f, (end - last.dend) / f, (begin - last.dbegin) / f,
             (long long)read[0], (long long)read[1], (long long)read[2], (long long)cleared, waiting, (long long)renewed,
             (long long)untracked, Discards::kMax);
        last.dcolor = color, last.ddepth = depth, last.dend = end, last.dbegin = begin;
    }
    {   // L6
        const double fb = d(g.fb_draws, last.fb), split = d(g.fb_split, last.fb_split), writes = d(g.fb_writes, last.fb_writes),
                     batch = d(g.batchable, last.batchable);
        double r[5];
        for (int i = 0; i < 5; i++) r[i] = d(g.runs[i], last.runs[i]);
        logf("vk: L6 mesh fallback a frame: %.1f draws (%.1f split their pass: it ended for their mesh arguments or dispatches and "
             "began again on the same attachments; %.1f write memory); runs of fallback draws on the same attachments that would be "
             "one pass with their dispatches first (no other pass, game barrier, dispatch, copy or memory-writing draw between): "
             "1: %.1f, 2: %.1f, 3-4: %.1f, 5-8: %.1f, 9+: %.1f; %.1f draws in runs of 2 or more",
             fb, split, writes, r[0], r[1], r[2], r[3], r[4], batch);
    }
    if (presents % 600 == 0) {   // L5
        std::lock_guard lk(rb.mu);
        std::vector<int> order;
        for (int i = 0; i <= Readbacks::kMax; i++)
            if (rb.t[i].waits) order.push_back(i);
        std::sort(order.begin(), order.end(), [](int a, int b) { return rb.t[a].ns > rb.t[b].ns; });
        int64_t waits = 0, ns = 0;
        for (int i : order) waits += rb.t[i].waits, ns += rb.t[i].ns;
        logf("vk: L5 readback waits, 600 presents: %lld (%.2f ms a frame), by thread (the present poll's sleeps %s):", (long long)waits,
             ns / 600.0 / 1e6, host && host->slept_ns ? "timed: inside = while it slept" : "not timed: inside n/a");
        for (int i : order) {
            RbThread& t = rb.t[i];
            logf("vk:   %s: %lld waits, %.2f ms (%.2f inside the present poll's sleeps, %.2f outside), longest %.2f; for their part %lld, "
                 "their whole submission with the pages written in place %lld, held back by a later in-place part %lld, whole "
                 "otherwise %lld, the replay's catch-up only %lld",
                 t.name, (long long)t.waits, t.ns / 1e6, t.inside / 1e6, (t.ns - t.inside) / 1e6, t.longest / 1e6,
                 (long long)t.kinds[0], (long long)t.kinds[1], (long long)t.kinds[2], (long long)t.kinds[3], (long long)t.kinds[4]);
            t.waits = t.ns = t.longest = t.inside = 0;
            std::fill(std::begin(t.kinds), std::end(t.kinds), 0);
        }
    }
}

} // namespace

void perf_start() {
    static bool done = false;
    if (done) return;
    done = true;
    perf_lines::g_lines = env_on("RX_VK_PERF_LINES");
    if (const char* e = getenv("RX_VK_GPU_TIMELINE")) perf_lines::g_timeline = std::clamp(atoi(e), 0, 2);
    if (const char* e = getenv("RX_VK_BENCH_AB")) {
        snprintf(perf_lines::g_bench_ab, sizeof perf_lines::g_bench_ab, "%s", e);
        const char* c = strchr(perf_lines::g_bench_ab, ':');
        if (c) perf_lines::g_bench_ab[c - perf_lines::g_bench_ab] = 0, perf_lines::g_bench_ab_value = atoll(c + 1);
        if (const char* why = perf_lines::bench_ab_invalid(perf_lines::g_bench_ab, c != nullptr, perf_lines::g_bench_ab_value)) {
            logf("vk: RX_VK_BENCH_AB=%s: %s: no B arm", e, why);
            perf_lines::g_bench_ab[0] = 0, perf_lines::g_bench_ab_value = 0;
        }
    }
    if (perf_lines::g_lines)
        logf("vk: RX_VK_PERF_LINES=1: pass ends, attachment traffic, MoltenVK's splits, NVN's discards and mesh fallback runs every "
             "120 presents, readback waits by thread every 600 (log only)");
}

const char* perf_timeline_extension(const std::vector<VkExtensionProperties>& exts) {
    perf_start();
    if (!perf_lines::g_timeline) return nullptr;
    const auto has = [&](const char* n) {
        for (const VkExtensionProperties& e : exts)
            if (!strcmp(e.extensionName, n)) return true;
        return false;
    };
    cal_ext = has(VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ? VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
              : has(VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME) ? VK_EXT_CALIBRATED_TIMESTAMPS_EXTENSION_NAME
                                                                 : nullptr;
    return cal_ext;
}

void perf_device_made() {
    perf_start();
    if (!perf_lines::g_timeline) return;
    tl = std::make_unique<perf_lines::Timeline>();
    {   // (the GPU's tick in ns from the start: busy and idle times need it, calibrated or not. Calibration places them on the CPU's clock)
        perf_lines::Calibration c;
        c.period = dev.props.limits.timestampPeriod;
        tl->calibrate(c);
    }
    if (cal_ext) {
        const bool khr = !strcmp(cal_ext, VK_KHR_CALIBRATED_TIMESTAMPS_EXTENSION_NAME);
        get_calibrated = (PFN_vkGetCalibratedTimestampsKHR)vkGetDeviceProcAddr(dev.device, khr ? "vkGetCalibratedTimestampsKHR"
                                                                                                 : "vkGetCalibratedTimestampsEXT");
        const auto domains_of = (PFN_vkGetPhysicalDeviceCalibrateableTimeDomainsKHR)instance_proc_addr()(
            dev.instance, khr ? "vkGetPhysicalDeviceCalibrateableTimeDomainsKHR" : "vkGetPhysicalDeviceCalibrateableTimeDomainsEXT");
        uint32_t n = 0;
        if (domains_of && domains_of(dev.physical, &n, nullptr) == VK_SUCCESS && n) {
            std::vector<VkTimeDomainKHR> d(n);
            if (domains_of(dev.physical, &n, d.data()) == VK_SUCCESS)
                domain_ok = std::find(d.begin(), d.begin() + n, kHostDomain) != d.begin() + n &&
                            std::find(d.begin(), d.begin() + n, VK_TIME_DOMAIN_DEVICE_KHR) != d.begin() + n;
        }
    }
    calibrate();
    logf("vk: RX_VK_GPU_TIMELINE=%d: every 120 presents, the GPU's timeline of the frames (each recording's two timestamps%s), by "
         "frame type; the CPU's clock: %s (%s)",
         perf_lines::g_timeline, perf_lines::g_timeline >= 2 ? ", and a pair around each pass and dispatch: read their shares" : "",
         tl->calibration().ok ? "calibrated" : "not calibrated: the CPU-side fields are n/a",
         !cal_ext ? "no calibrated-timestamp extension" : !get_calibrated ? "its function missing"
                    : !domain_ok ? "this CPU clock's domain not offered" : cal_ext);
    if (perf_lines::g_timeline >= 2) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kSlots * kQ;
        if (vkCreateQueryPool(dev.device, &qi, nullptr, &span_pool) != VK_SUCCESS) {
            span_pool = VK_NULL_HANDLE;
            logf("vk: RX_VK_GPU_TIMELINE=2: the query pool could not be made: passes not timed");
        } else {
            span_slots.reset(new SpanSlot[kSlots]);
        }
    }
}

bool perf_wants_sleep_timing() { return perf_lines::g_lines || perf_lines::g_timeline; }

void perf_part_begin(int slot, VkCommandBuffer cmd) {
    if (!tl || bench_running || slot < 0 || slot >= kSlots) return;
    tl->part_begin(slot);
    cur_slot = slot;
    cur_cmd.store(cmd, std::memory_order_relaxed);
    if (!span_pool) return;
    SpanSlot& s = span_slots[slot];
    if (s.cmd) s.dirty = kQ;   // (its last use was never read back: every query reset)
    s.cmd = cmd;
    if (s.dirty) vkCmdResetQueryPool(cmd, span_pool, (uint32_t)slot * kQ, s.dirty);
    s.nq = 0, s.n = 0, s.open = -1, s.dirty = 0;
}

void perf_part_submit(int slot) {
    if (tl && !bench_running) tl->part_submit(slot, host_now());
}

namespace {
uint64_t held_slots = 0;   // (slots whose recordings are in the held batch: dev.present_mu)
static_assert(kSlots <= 64, "held_slots is a 64-bit mask");
} // namespace
void perf_part_held(int slot) {
    if (tl && !bench_running && slot >= 0 && slot < kSlots) held_slots |= 1ull << slot;
}
void perf_batch_sent() {
    if (!held_slots) return;
    const int64_t now = host_now();
    for (int i = 0; i < kSlots; i++)
        if (held_slots >> i & 1) tl->part_submit(i, now);
    held_slots = 0;
}

void perf_part_done(int slot, uint64_t b, uint64_t e) {
    if (!tl || slot < 0 || slot >= kSlots) return;
    std::pair<int, double> spans[kQ / 2];
    int n = 0;
    if (span_pool && span_slots[slot].cmd) {   // (a use perf_part_begin began: not the bench's)
        SpanSlot& s = span_slots[slot];
        s.dirty = s.nq;   // (the next use resets what this one wrote)
        if (s.nq && b && e) {
            uint64_t t[kQ];
            if (vkGetQueryPoolResults(dev.device, span_pool, (uint32_t)slot * kQ, s.nq, sizeof(uint64_t) * s.nq, t, 8,
                                      VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
                for (int i = 0; i < s.n; i++)
                    if (s.s[i].qe && t[s.s[i].qe] > t[s.s[i].qb])
                        spans[n++] = {s.s[i].ord, (double)(t[s.s[i].qe] - t[s.s[i].qb]) * dev.props.limits.timestampPeriod};
        }
        s.nq = 0, s.n = 0, s.open = -1, s.cmd = VK_NULL_HANDLE;
    }
    tl->part_done(slot, b, e, spans, n);
}

void perf_span_begin(VkCommandBuffer cmd, const perf_lines::Shape& sh) {
    // (the recording's own command buffer only: a pass another thread records (the display thread's) is not the frame's)
    if (!tl || bench_running || cmd != cur_cmd.load(std::memory_order_relaxed)) return;
    const int ord = tl->span_begin(sh);
    if (!span_pool || cur_slot < 0) return;
    SpanSlot& s = span_slots[cur_slot];
    if (cmd != s.cmd || s.open >= 0 || ord < 0 || s.nq + 2 > kQ) {
        if (cmd == s.cmd && s.open < 0) spans_lost++;
        return;
    }
    s.s[s.n] = {ord, s.nq, 0};
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, span_pool, (uint32_t)cur_slot * kQ + s.nq);
    s.nq++, s.open = s.n++;
}

void perf_span_end(VkCommandBuffer cmd) {
    if (!span_pool || cur_slot < 0 || bench_running) return;
    SpanSlot& s = span_slots[cur_slot];
    if (cmd != s.cmd || s.open < 0) return;
    s.s[s.open].qe = s.nq;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, span_pool, (uint32_t)cur_slot * kQ + s.nq);
    s.nq++, s.open = -1;
}

void perf_span_prog(VkCommandBuffer cmd, uint64_t prog) {
    if (tl && !bench_running && cmd == cur_cmd.load(std::memory_order_relaxed)) tl->span_prog(prog);
}

int64_t perf_present_called() { return tl ? host_now() : 0; }

void perf_frame_end(int64_t game_barriers, int64_t present_host) {
    if (!tl || bench_running) return;
    perf_lines::Timeline::FrameCpu c;
    c.present_host = present_host;
    if (!c.present_host) c.present_host = host_now();
    const int64_t asleep = perf_poll_asleep();
    c.poll_slept = asleep && last_asleep >= 0 ? asleep - last_asleep : -1;
    last_asleep = asleep;
    int64_t made = 0, left = 0;
    barrier_stats(&made, &left);
    c.full_barriers = made - last_full_barriers, c.game_barriers = game_barriers - last_game_barriers;
    last_full_barriers = made, last_game_barriers = game_barriers;
    tl->frame_end(c);
}

void perf_report_line(int64_t presents) {
    if (perf_lines::g_lines) report_lines(presents);
    if (!tl) return;
    for (const std::string& line : tl->report(perf_lines::g_timeline, 120)) logf("%s", line.c_str());
    if (spans_lost) logf("vk:   %lld spans not timed (a recording's timestamps ran out, or a span inside another)", (long long)spans_lost);
    spans_lost = 0;
    calibrate();   // (every 120 presents: the two clocks' drift stays under what a frame's fields need)
}

int64_t perf_poll_asleep() {
    if (!host || !host->slept_ns || !perf_wants_sleep_timing()) return 0;
    int64_t out[2] = {0, 0};
    host->slept_ns(out);
    return out[0];
}

void perf_readback(perf_lines::Wait kind, int64_t ns, int64_t w0_asleep) {
    const int64_t inside = perf_poll_asleep() - w0_asleep;   // (both 0 when the host does not time the poll: clamped to the wait)
    perf_lines::readback_wait(kind, ns, inside, thread_name);
}

// ---- B1 ----
namespace {
VkBuffer bench_buf = VK_NULL_HANDLE;
VmaAllocation bench_alloc = nullptr;
void* bench_map = nullptr;
uint64_t bench_size = 0, bench_bytes = 0;   // (the buffer's, and the copy's)
} // namespace

void perf_bench_release() {
    if (bench_buf) destroy_buffer(bench_buf, bench_alloc);
    bench_buf = VK_NULL_HANDLE, bench_alloc = nullptr, bench_map = nullptr, bench_size = bench_bytes = 0;
}

void perf_bench(bool running, bool b) {
    bench_running = running;
    perf_lines::g_bench_b = running && b;
}

bool perf_bench_copy(Texture* tex, VkCommandBuffer cmd) {
    bench_bytes = 0;
    if (!tex || !tex->image) return false;
    const uint32_t texel = perf_lines::texel_bytes((uint32_t)tex->format);
    if (!texel || !(tex->aspect & VK_IMAGE_ASPECT_COLOR_BIT) || tex->samples != VK_SAMPLE_COUNT_1_BIT) return false;
    const uint64_t bytes = (uint64_t)tex->width * tex->height * texel;
    if (bytes > bench_size) {
        if (bench_buf) destroy_buffer(bench_buf, bench_alloc);
        bench_buf = VK_NULL_HANDLE, bench_size = 0;
        if (!create_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, bench_buf, bench_alloc, &bench_map)) return false;
        bench_size = bytes;
    }
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {tex->width, tex->height, 1};
    vkCmdCopyImageToBuffer(cmd, tex->image, VK_IMAGE_LAYOUT_GENERAL, bench_buf, 1, &c);
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT, mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT, mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1, di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cmd, &di);
    bench_bytes = bytes;
    return true;
}

uint64_t perf_bench_read() {
    if (!bench_bytes || !bench_map) return 0;
    invalidate_mapped(bench_alloc, bench_bytes);
    const uint64_t h = perf_lines::fnv1a((const uint8_t*)bench_map, (size_t)bench_bytes);
    bench_bytes = 0;
    return h;
}

} // namespace mkwvk
