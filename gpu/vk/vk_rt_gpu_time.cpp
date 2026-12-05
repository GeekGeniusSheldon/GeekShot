// GPU time of the ray tracing passes (vk_rt_gpu_time.h).
#include "vk_rt_gpu_time.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "vk_texture.h"
#include "vk_work.h"   // (after the others: the timestamps go through the recorder with the commands around them)

namespace mkwvk::rt::gpu_time {
namespace {

constexpr int kRing = 8;               // (frames in flight whose timestamps are kept until read)
constexpr uint32_t kQ = 256;           // (timestamps a frame takes: 128 spans)
constexpr uint64_t kReportFrames = 600;
constexpr uint64_t kDeadAfter = 60;    // (frames after which a slot whose timestamps never came is taken as lost: its command buffer was never sent)

struct Rec {
    std::string name;
    uint32_t qb = 0, qe = UINT32_MAX;
    int depth = 0;
};
struct Slot {
    uint64_t frame = 0;
    bool used = false, skip = false;
    uint32_t nq = 0;
    std::vector<Rec> recs;
    std::vector<uint32_t> open;   // (indices into recs of the spans not ended)
};
struct Agg {
    double ns = 0;
    uint64_t n = 0;
    int depth = 0;
};

std::mutex mu;
VkQueryPool pool = VK_NULL_HANDLE;
bool failed = false;
Slot ring[kRing];
Slot none;   // (the slot of a frame that goes untimed)
std::map<std::string, Agg> totals, cpu_totals;
uint64_t timed_frames = 0, lost_frames = 0, skipped_frames = 0, dropped = 0, last_frame = ~0ull;
uint64_t ts_mask = ~0ull;
double depth0_ns = 0;

bool make_pool() {
    if (pool) return true;
    if (failed) return false;
    failed = true;
    if (!dev.host_query_reset) {
        logf("vk: rt gpu: no timing (the device cannot reset queries from the CPU: hostQueryReset)");
        return false;
    }
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(dev.physical, &nq, qf.data());
    const uint32_t bits = dev.queue_family < nq ? qf[dev.queue_family].timestampValidBits : 0;
    if (!bits || dev.props.limits.timestampPeriod <= 0) {
        logf("vk: rt gpu: no timing (the queue family has no timestamps)");
        return false;
    }
    ts_mask = bits >= 64 ? ~0ull : (1ull << bits) - 1;
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP, qi.queryCount = kRing * kQ;
    if (vkCreateQueryPool(dev.device, &qi, nullptr, &pool) != VK_SUCCESS) return pool = VK_NULL_HANDLE, false;
    failed = false;
    logf("vk: rt gpu: timing on (RX_VK_RT_LOG): every %llu timed frames the passes' GPU ms a frame are logged", (unsigned long long)kReportFrames);
    return true;
}

void report() {
    if (!timed_frames) return;
    const double f = (double)timed_frames;
    std::vector<std::pair<std::string, Agg>> v(totals.begin(), totals.end());
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.ns > b.second.ns; });
    char line[2400];
    int n = snprintf(line, sizeof line, "vk: rt gpu: %llu frames timed (%llu not: the ring was still unread; %llu lost), the outer passes %.3f ms a frame in all: ",
                     (unsigned long long)timed_frames, (unsigned long long)skipped_frames, (unsigned long long)lost_frames, depth0_ns / 1e6 / f);
    bool first = true;
    for (const auto& [name, a] : v) {
        if (n >= (int)sizeof line - 160) break;
        n += snprintf(line + n, sizeof line - n, "%s[%s%s %.3f ms (%.1f calls, %.3f ms a call)]", first ? "" : ", ", a.depth ? "in:" : "", name.c_str(),
                      a.ns / 1e6 / f, (double)a.n / f, a.n ? a.ns / 1e6 / (double)a.n : 0.0);
        first = false;
    }
    logf("%s", line);
    for (const auto& [name, a] : cpu_totals) logf("vk: rt cpu: %s %.3f ms a frame (%.1f calls a frame)", name.c_str(), a.ns / 1e6 / f, (double)a.n / f);
    if (dropped) logf("vk: rt gpu: %llu spans not timed (a frame's timestamps ran out)", (unsigned long long)dropped);
    totals.clear(), cpu_totals.clear();
    timed_frames = skipped_frames = lost_frames = dropped = 0, depth0_ns = 0;
}

/// A slot's timestamps read if all came: true when the slot is free after (read, or never used)
bool collect(Slot& s, uint64_t now) {
    if (!s.used) return true;
    if (s.skip || s.nq == 0) return s.used = false, true;
    uint64_t r[2 * kQ];
    const uint32_t base = (uint32_t)(&s - ring) * kQ;
    const VkResult res =
        vkGetQueryPoolResults(dev.device, pool, base, s.nq, s.nq * 16, r, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    bool all = res == VK_SUCCESS;
    for (uint32_t i = 0; all && i < s.nq; i++) all = r[2 * i + 1] != 0;
    if (!all) {
        if (now - s.frame < kDeadAfter) return false;
        lost_frames++;
        return s.used = false, true;
    }
    const double period = dev.props.limits.timestampPeriod;
    for (const Rec& rec : s.recs) {
        if (rec.qe == UINT32_MAX) continue;
        const double ns = (double)((r[2 * rec.qe] - r[2 * rec.qb]) & ts_mask) * period;
        Agg& a = totals[rec.name];
        a.ns += ns, a.n++, a.depth = rec.depth;
        if (!rec.depth) depth0_ns += ns;
    }
    timed_frames++;
    s.used = false;
    return true;
}

/// The frame's slot: older frames' read first, then the frame's slot taken (its queries reset on the host, once its earlier use is read)
Slot& slot_for(uint64_t frame) {
    if (frame != last_frame) {
        for (Slot& s : ring)
            if (s.used && s.frame + 2 <= frame) collect(s, frame);
        if (timed_frames >= kReportFrames) report();
        last_frame = frame;
    }
    Slot& s = ring[frame % kRing];
    if (s.used && s.frame == frame) return s;
    if (!collect(s, frame)) {   // (its earlier use is still on the GPU: this frame goes untimed)
        if (none.frame != frame) skipped_frames++;
        none.frame = frame, none.skip = true;
        return none;
    }
    vkResetQueryPool(dev.device, pool, (uint32_t)(&s - ring) * kQ, kQ);
    s.frame = frame, s.used = true, s.skip = false, s.nq = 0;
    s.recs.clear(), s.open.clear();
    return s;
}

}  // namespace

bool on() {
    static const bool v = [] {
        const char* e = getenv("RX_VK_RT_LOG");
        return e && *e && *e != '0';
    }();
    return v;
}

void begin(VkCommandBuffer cmd, const char* name) {
    if (!on() || !cmd) return;
    std::lock_guard lk(mu);
    if (!make_pool()) return;
    Slot& s = slot_for(texture_frame_no());
    if (s.skip) return;
    if (s.nq + 2 + s.open.size() > kQ) return void(dropped++);   // (room for the ends of the spans open)
    Rec rec;
    rec.name = name, rec.qb = s.nq++, rec.depth = (int)s.open.size();
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, (uint32_t)(&s - ring) * kQ + rec.qb);
    s.recs.push_back(std::move(rec));
    s.open.push_back((uint32_t)s.recs.size() - 1);
}

void end(VkCommandBuffer cmd, const char* name) {
    if (!on() || !cmd || !pool) return;
    std::lock_guard lk(mu);
    const uint64_t frame = texture_frame_no();
    Slot& s = ring[frame % kRing];
    if (!s.used || s.skip || s.frame != frame) return;
    for (size_t i = s.open.size(); i-- > 0;) {
        Rec& rec = s.recs[s.open[i]];
        if (rec.name != name) continue;
        rec.qe = s.nq++;
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, (uint32_t)(&s - ring) * kQ + rec.qe);
        s.open.erase(s.open.begin() + (long)i);
        return;
    }
}

void cpu_add(const char* name, int64_t ns) {
    if (!on()) return;
    std::lock_guard lk(mu);
    Agg& a = cpu_totals[name];
    a.ns += (double)ns, a.n++;
}

}  // namespace mkwvk::rt::gpu_time
