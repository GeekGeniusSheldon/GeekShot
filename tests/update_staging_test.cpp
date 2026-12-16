// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot, CopyRace) tests/test_update_staging.py: vk_draw.cpp's cmd_update_buffer, cut out of the source (CUT_CMD_UPDATE_BUFFER),
// on a model of the recording's stream (stream_alloc's contract) and of MoltenVK 1.4.2's own update staging: vkCmdUpdateBuffer's
// bytes in a temporary MTLBuffer of the command pool, whose first word a direct draw encoded after it zeroes (MVKCmdDraw.mm:212,
// reports/2026-11-14-copy-race.md). The commands are logged, then run in order on the model's buffers, as the GPU would after the
// whole command buffer was encoded.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#define LS_MAC_PATHS 1   // (gpu/vk/mac_paths.h: the macOS paths this models, as an Apple build has them)
constexpr bool kMacPaths = true;

namespace mkwvk {
enum LogLevel : int { log_error, log_warn, log_info, log_debug, log_trace };
int error_lines = 0, locks_taken = 0, reason_lines = 0;
const char* reason = "";   // (the reason the error lines must give)
void logf_at(LogLevel level, const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (level == log_error) error_lines++, reason_lines += std::strstr(line, reason) != nullptr;
    std::printf("LOG %d %s\n", (int)level, line);
}
struct ParLock {
    ParLock() { locks_taken++; }
};
struct DevicePolicy {
    bool update_via_stream = false;   // (device_policy.h: MoltenVK's alone)
};
struct Device {
    VkDriverId driver_id{};
    DevicePolicy policy;
} dev;
struct RecordingRes {
    VkBuffer stream = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;
    uint64_t used = 0, size = 0;
};
RecordingRes* cur = nullptr;
VkCommandBuffer rec_cmd = VK_NULL_HANDLE;
/// stream_alloc's contract (vk_draw.cpp): room for n bytes at align in the recording's stream, UINT64_MAX when there is none
uint64_t stream_alloc(uint64_t n, uint64_t align) {
    if (!cur || !align || (align & (align - 1))) return UINT64_MAX;
    const uint64_t at = (cur->used + align - 1) & ~(align - 1);
    if (at > cur->size || n > cur->size - at) return UINT64_MAX;
    cur->used = at + n;
    return at;
}

struct Command {
    bool update;                // vkCmdUpdateBuffer (its bytes as recorded), else one vkCmdCopyBuffer region
    VkCommandBuffer cmd;
    VkBuffer src, dst;
    uint64_t src_at, dst_at, n;
    std::vector<uint8_t> bytes;
};
std::vector<Command> commands;
void vkCmdCopyBuffer(VkCommandBuffer c, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy* r) {
    for (uint32_t i = 0; i < n; i++) commands.push_back({false, c, s, d, r[i].srcOffset, r[i].dstOffset, r[i].size, {}});
}
void vkCmdUpdateBuffer(VkCommandBuffer c, VkBuffer d, VkDeviceSize off, VkDeviceSize n, const void* p) {
    const uint8_t* b = static_cast<const uint8_t*>(p);
    commands.push_back({true, c, VK_NULL_HANDLE, d, 0, off, n, std::vector<uint8_t>(b, b + n)});
}

/* CUT_CMD_UPDATE_BUFFER */
} // namespace mkwvk

using namespace mkwvk;
namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    failures += !ok;
}
template <class T> T H(uint64_t v) { return reinterpret_cast<T>(v); }
const VkCommandBuffer kCmd = H<VkCommandBuffer>(0xC0), kOther = H<VkCommandBuffer>(0xC1);
const VkBuffer kStream = H<VkBuffer>(0x5000), kGuest = H<VkBuffer>(0xA000);
std::vector<uint8_t> stream_bytes;
RecordingRes rec;
void reset(VkDriverId driver, uint64_t stream_size, bool recording, VkCommandBuffer recording_cmd) {
    commands.clear();
    error_lines = locks_taken = 0;
    st_update_unstaged = 0;
    dev.driver_id = driver;
    dev.policy.update_via_stream = driver == VK_DRIVER_ID_MOLTENVK;
    stream_bytes.assign(stream_size, 0xEE);
    rec = {kStream, stream_bytes.data(), 0, stream_size};
    cur = recording ? &rec : nullptr;
    rec_cmd = recording_cmd;
}
/// The commands run in order on a guest buffer of size bytes (0x5A), the stream's bytes as they are now (after the recording, as
/// the GPU reads them), and MoltenVK's staging: with clobber, every update's first word is zero by the time it is copied (a direct
/// draw reading the draw index was encoded after it with its staging at the temporary buffer's start: the CR-01 failure)
std::vector<uint8_t> run(uint64_t size, bool clobber) {
    std::vector<uint8_t> guest(size, 0x5A);
    for (const Command& c : commands) {
        if (c.dst != kGuest || c.dst_at + c.n > size) return {};
        if (c.update) {
            std::vector<uint8_t> staged = c.bytes;
            if (clobber && staged.size() >= 4) std::memset(staged.data(), 0, 4);
            std::memcpy(guest.data() + c.dst_at, staged.data(), c.n);
        } else {
            if (c.src != kStream || c.src_at + c.n > stream_bytes.size()) return {};
            std::memcpy(guest.data() + c.dst_at, stream_bytes.data() + c.src_at, c.n);
        }
    }
    return guest;
}
std::vector<uint8_t> pattern(uint64_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (uint64_t i = 0; i < n; i++) v[i] = uint8_t(seed + 7 * i + (i >> 8));
    return v;
}
}   // namespace

int main() {
    const uint64_t kGuestSize = 0x30000;
    // the writes gpu_write makes: a 4-byte count or event, a uniform update, a whole 64 KiB chunk, at their places in guest memory
    struct Write {
        uint64_t at;
        std::vector<uint8_t> bytes;
    };
    const std::vector<Write> writes = {{0x40, {7, 0, 0, 0}}, {0x100, pattern(64, 1)}, {0x10000, pattern(65536, 2)}, {0x20004, pattern(12, 3)}};
    auto want_guest = [&] {
        std::vector<uint8_t> g(kGuestSize, 0x5A);
        for (const Write& w : writes) std::memcpy(g.data() + w.at, w.bytes.data(), w.bytes.size());
        return g;
    };
    auto record = [&](VkCommandBuffer c) {
        for (const Write& w : writes) {
            std::vector<uint8_t> data = w.bytes;   // (the caller's bytes: changed after the call, as vkCmdUpdateBuffer allows)
            cmd_update_buffer(c, kGuest, w.at, data.size(), data.data());
            std::fill(data.begin(), data.end(), 0xCC);
        }
    };

    // 1. MoltenVK, the recording's command buffer: every update a copy from the stream, in order, nothing staged by the driver
    reset(VK_DRIVER_ID_MOLTENVK, 1 << 20, true, kCmd);
    record(kCmd);
    bool copies = commands.size() == writes.size(), aligned = true, own = true;
    uint64_t end = 0;
    for (size_t i = 0; copies && i < commands.size(); i++) {
        const Command& c = commands[i];
        copies = !c.update && c.src == kStream && c.dst == kGuest && c.dst_at == writes[i].at && c.n == writes[i].bytes.size();
        aligned = aligned && c.src_at % 16 == 0 && c.src_at >= end;
        own = own && c.cmd == kCmd;
        end = c.src_at + c.n;
    }
    check(copies, "moltenvk: each update recorded as one copy from the recording's stream to its place, in order, no vkCmdUpdateBuffer");
    check(aligned, "moltenvk: the staged bytes 16-aligned in the stream, one region after another");
    check(own, "moltenvk: the copies in the recording's command buffer");
    check(rec.used == end, "moltenvk: the stream's use is the staged bytes'");
    check(run(kGuestSize, true) == want_guest(), "moltenvk: the guest bytes exact after the run, a direct draw's clobber of MoltenVK's staging notwithstanding");
    check(error_lines == 0 && st_update_unstaged == 0, "moltenvk: nothing logged");

    // 2. the model sees the failure: the same writes as plain updates, with MoltenVK's clobber, lose their first words
    reset(VK_DRIVER_ID_MOLTENVK, 1 << 20, true, kCmd);
    for (const Write& w : writes) vkCmdUpdateBuffer(kCmd, kGuest, w.at, w.bytes.size(), w.bytes.data());
    const std::vector<uint8_t> lost = run(kGuestSize, true);
    check(!lost.empty() && lost != want_guest() && lost[0x40] == 0 && lost[0x41] == 0,
          "model: vkCmdUpdateBuffer under MoltenVK's clobber loses the count (CR-01's failure)");

    // 3. another driver: vkCmdUpdateBuffer, byte for byte as before, the stream untouched, no lock
    reset(VK_DRIVER_ID_MESA_RADV, 1 << 20, true, kCmd);
    record(kCmd);
    bool updates = commands.size() == writes.size();
    for (size_t i = 0; updates && i < commands.size(); i++) {
        const Command& c = commands[i];
        updates = c.update && c.cmd == kCmd && c.dst == kGuest && c.dst_at == writes[i].at && c.bytes == writes[i].bytes;
    }
    check(updates, "other drivers: vkCmdUpdateBuffer with the caller's bytes, as before");
    check(rec.used == 0 && locks_taken == 0 && error_lines == 0, "other drivers: no stream, no lock, nothing logged");
    check(run(kGuestSize, false) == want_guest(), "other drivers: the guest bytes exact");

    // 4. MoltenVK without room, outside the recording's command buffer, or with no recording: vkCmdUpdateBuffer, logged and counted
    struct Refusal {
        const char* what;
        uint64_t stream;
        bool recording;
        VkCommandBuffer recording_cmd, cmd;
    };
    for (const Refusal& r : {Refusal{"no room in the recording's stream", 32, true, kCmd, kCmd},
                             Refusal{"not the recording's command buffer", 1 << 20, true, kCmd, kOther},
                             Refusal{"no recording", 1 << 20, false, VK_NULL_HANDLE, kCmd}}) {
        reset(VK_DRIVER_ID_MOLTENVK, r.stream, r.recording, r.recording_cmd);
        reason = r.what, reason_lines = 0;
        record(r.cmd);
        bool plain = true;
        uint64_t staged = 0;
        for (const Command& c : commands) plain = plain && (c.update || c.src == kStream), staged += !c.update;
        const uint64_t unstaged = commands.size() - staged;
        check(plain && staged + unstaged == writes.size() && run(kGuestSize, false) == want_guest(),
              std::string("moltenvk, ") + r.what + ": every write recorded once, in order, the guest bytes exact");
        check(unstaged > 0 && (int64_t)unstaged == st_update_unstaged.load() && error_lines == (int)unstaged &&
                  reason_lines == error_lines,
              std::string("moltenvk, ") + r.what + ": each update not staged logged with that reason and counted");
    }
    std::printf("%s: %d failure(s)\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
