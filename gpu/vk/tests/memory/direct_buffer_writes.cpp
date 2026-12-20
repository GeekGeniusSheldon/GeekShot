// The direct-buffer binding and its write-page bookkeeping (vk_memory.cpp gpu_buffer_bind, wb_pages_note, the bind and span
// memos, shadow_forget and the sparse mirror's asks; cut) over authored pools: mirrors off, pending and on, refused, virtual
// and large writes, read-only binds, no recording, a bad pool or mapping. Its state is global: a process a case.
#define _CRT_SECURE_NO_WARNINGS
#include "gpu/vk/compat/longshot_env.h"
#include "self_run.h"
#include "std_all.h"
#include <stdexcept>

using VkBuffer = uint64_t;
using VkDeviceMemory = uint64_t;
using VkDeviceAddress = uint64_t;
using VmaAllocation = void*;
struct VkMemoryRequirements { uint64_t size, alignment; uint32_t memoryTypeBits; };   // (Pool::shadow_req)
constexpr VkBuffer VK_NULL_HANDLE = 0;
#include "settings_stand_in.h"   // (settings_start(): the mirrors' heat cap, mirror_heat_cap_kb)
#include "direct_write_types.h"

static Pool pool;
static Pool* last_pool = nullptr;
static std::mutex pools_mu;
static std::atomic<uint64_t> pools_gen{1};
static thread_local TlPool tl_pools[1024];
static uint64_t mirror_epoch = 7, mem_rec_value = 21;
static bool mirrors = true, mirror_upload = true, have_pool = true, mapping_valid = true;
[[maybe_unused]] static bool drain_may_mirror;   // (gpu_buffer_bind's lookups: bg_drain may make a mirror, vk_memory.cpp)
static std::vector<Pool*> mirror_wanted;
static std::vector<WriteBack> writebacks;
static std::unordered_map<uint64_t, std::pair<int64_t, int>> direct_by_pool;
static std::unordered_map<uint64_t, uint64_t> direct_bytes_by_pool;
static unsigned lookups, made, synced, texture_writes;
static int64_t st_async_copies;
static bool async_on = false;   // (the cases of RX_VK_ASYNC_IMPORT: import_in_background says it is under way)
static unsigned async_copies;
static constexpr uint64_t virtual_base = 1ull << 40;
static void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
static void texture_gpu_wrote(uint64_t, uint64_t) { ++texture_writes; }
// (gpu/vk/wb_learn.h's table: every write-back queued here; gpu/vk/tests/writeback/wb_learn.cpp runs its rules)
static struct { bool index_uint8 = true; } dev;
static bool wb_leave_out(uint64_t, uint64_t, std::vector<std::pair<uint64_t, uint64_t>>&) { return false; }
static bool wb_skips_log() { return false; }
static void wb_skip_note(uint64_t, uint64_t) {}
static bool mirror_on() { return mirrors; }
static bool desc_span_fast_on() { return true; }
static thread_local void* tl_span_out = nullptr;
static void maybe_populate_read_span(Pool&, uint64_t, uint64_t, uint64_t, VkBuffer, bool = false) {}
static void note_in_place_read(bool = false) {}   // (the readback's part wait: gpu/vk/tests/readback/readback_part.cpp checks every such read is noted)
static void early_in_place_write(uint64_t, uint64_t, uint64_t) {}   // (RX_VK_READBACK_EARLY: gpu/vk/tests/readback/readback_early.cpp)
static Pool* pool_of(uint64_t guest, uint64_t size) {
    ++lookups;
    return have_pool && guest >= pool.lo && guest <= pool.hi && size <= pool.hi - guest ? &pool : nullptr;
}
[[maybe_unused]] static Pool* span_memo_live_pool(uint64_t lo, const Pool* p) {
    return (have_pool && pool.lo == lo && p == &pool) ? &pool : nullptr;
}
static bool mirror_make(Pool&) { ++made; return false; }
static void mirror_sync(Pool& p) { ++synced; p.synced_epoch = mirror_epoch; }
static void publish_cap_ranges() { throw std::runtime_error("unexpected mirror publication"); }
static void logf(const char*, ...) {}
static bool import_in_background(uint64_t, uint64_t) {
    if (!async_on) throw std::runtime_error("unexpected asynchronous import");
    return true;
}
static BufferRef async_copy_binding(uint64_t, uint64_t size) {
    if (!async_on) throw std::runtime_error("unexpected streaming copy");
    ++async_copies;
    return {99, 0, size, 0};
}
static const uint8_t* gpu_ptr(uint64_t, uint64_t* avail) {
    *avail = mapping_valid ? 4ull << 20 : 0;
    return mapping_valid ? reinterpret_cast<const uint8_t*>(&pool) : nullptr;
}
static uint64_t gpu_guest(uint64_t gpu) { return gpu >= virtual_base ? pool.lo + (gpu - virtual_base) : gpu; }
struct Host { const uint8_t* (*gpu_ptr)(uint64_t, uint64_t*); uint64_t (*gpu_guest)(uint64_t); };
static Host interface{gpu_ptr, gpu_guest};
static Host* host = &interface;

uint64_t memory_writeback_value(uint64_t guest, uint64_t size, bool* ever, uint64_t* part = nullptr, uint64_t* whole = nullptr);
#include "direct_write_actual.h"

static void authored_environment() {
#ifdef _WIN32
    _putenv_s("RX_VK_ASYNC_IMPORT", "");
#else
    unsetenv("RX_VK_ASYNC_IMPORT");
#endif
}
static void page_state(uint64_t guest, uint64_t size, bool expected) {
    bool ever = true;
    require(memory_writeback_value(guest, size, &ever) == (expected ? mem_rec_value : 0) && ever == expected,
            "readback page registration missing or unexpected");
    if (expected) {
        require(memory_writeback_value(guest, 1, nullptr) == mem_rec_value &&
                memory_writeback_value(guest + size - 1, 1, nullptr) == mem_rec_value,
                "written range endpoints not registered");
        const uint64_t after = (guest + size + 4095) & ~4095ull;
        ever = true;
        require(memory_writeback_value(after, 1, &ever) == 0 && !ever, "registered a page beyond the written range");
        // (written in place: no part of its submission is enough for a read of it, the whole submission is waited for)
        uint64_t part = 1, whole = 0;
        require(memory_writeback_value(guest, size, nullptr, &part, &whole) == mem_rec_value && part == 0 && whole == mem_rec_value,
                "a range written in place must wait for its whole submission");
    }
}

static int run_case(const char* name) {
    const std::string mode = name;
    try {
        pool.lo = 0x200000, pool.hi = pool.lo + (4u << 20), pool.buffer = 11, pool.mirror = 22;
        pool.shadow = 33;
        const uint64_t pages = (pool.hi - pool.lo) >> kPageShift;
        pool.shadow_known.assign((pages + 63) / 64, UINT64_MAX);
        uint64_t guest = pool.lo + 4092, gpu = guest, size = 16;
        authored_environment();
        if (mode == "mirror_off" || mode == "virtual_write" || mode == "large_write" ||
            mode == "no_recording" || mode == "readonly") mirrors = false;
        else if (mode == "upload_off") mirror_upload = false;
        else if (mode == "refused") pool.mstate = Pool::MIRROR_REFUSED, size = 1u << 20;
        else if (mode == "mirror_pending") pool.mstate = Pool::MIRROR_WANTED;
        else if (mode == "mirror_on") pool.mstate = Pool::MIRROR_ON;
        else if (mode == "invalid_pool") have_pool = false;
        else if (mode == "invalid_mapping") mapping_valid = false, gpu = virtual_base + 4092;
        else if (mode == "copy_taken" || mode == "copy_refused") {
            // (4d39e6a9a: a binding the GPU may write or whose device address is taken is never served a copy, may_copy false)
            async_on = true, mirrors = false;
#ifdef _WIN32
            _putenv_s("RX_VK_ASYNC_IMPORT", "1");
#else
            setenv("RX_VK_ASYNC_IMPORT", "1", 1);
#endif
        } else throw std::runtime_error("unknown fixture case");
        if (mode == "virtual_write") gpu = virtual_base + 4092;
        if (mode == "large_write") size = (1u << 20) + 4;
        if (mode == "no_recording") mem_rec_value = 0;
        if (async_on) {
            const bool may = mode == "copy_taken";
            const BufferRef got = gpu_buffer_bind(gpu, size, false, may);
            require(may ? async_copies == 1 && got.buffer == 99 : !async_copies && got.buffer == pool.buffer,
                    may ? "a read binding that may be copied was not served its copy"
                        : "a binding that may not be copied was served a copy");
            std::printf("PASS %s\n", mode.c_str());
            return 0;
        }
        const bool written = mode != "readonly";
        const BufferRef ref = gpu_buffer_bind(gpu, size, written);
        if (mode == "invalid_pool" || mode == "invalid_mapping") {
            require(!ref && !pool.last_value && !pool.direct_write_epoch && writebacks.empty(),
                    "invalid binding changed pool bookkeeping");
            page_state(guest, size, false);
        } else {
            require(ref.buffer == (mode == "mirror_on" ? pool.mirror : pool.buffer) &&
                    ref.offset == guest - pool.lo && ref.size == size && !ref.address,
                    "changed binding buffer, offset, size or address");
            require(pool.last_value == mem_rec_value, "changed binding lifetime value");
            if (mode == "mirror_on") {
                require(writebacks.size() == 1 && writebacks[0].pool == &pool &&
                        writebacks[0].lo == ref.offset && writebacks[0].hi == ref.offset + size &&
                        !pool.direct_write_epoch && synced == 1, "changed mirrored writeback behavior");
                page_state(guest, size, false);
            } else if (mode == "readonly") {
                require(!pool.direct_write_epoch && !texture_writes && writebacks.empty(), "readonly binding recorded a write");
                page_state(guest, size, false);
                require(gpu_buffer_bind(gpu, size, false).buffer == ref.buffer && lookups == 1,
                        "readonly memo stopped reusing its binding");
                for (auto& m : bind_memo) m = {}; // Exercise the actual readonly TLS-pool shortcut too.
                require(gpu_buffer_bind(gpu, size, false).buffer == ref.buffer && lookups == 1 &&
                        !pool.direct_write_epoch, "readonly TLS shortcut changed write bookkeeping");
                page_state(guest, size, false);
            } else {
                page_state(guest, size, size <= (1u << 20) && mem_rec_value);
                require(pool.direct_write_epoch == mirror_epoch, "direct write epoch missing");
                require(writebacks.empty() && !synced, "direct binding entered mirror writeback path");
            }
        }
        require(texture_writes == (written ? 1u : 0u), "changed existing texture write notification");
        require(!st_async_copies, "unexpected asynchronous streaming copy");
        require(!made, "unexpected mirror allocation attempt");
        const bool forgot = written && have_pool && mapping_valid && (!mirrors || !mirror_upload || mode == "refused");
        const uint64_t off = guest - pool.lo, span = std::min(size, pool.hi - guest);
        for (uint64_t pg = 0; pg < pages; pg++) {
            const bool covered = forgot && span && pg >= (off >> kPageShift) && pg <= ((off + span - 1) >> kPageShift);
            require(bool(pool.shadow_known[pg >> 6] & (1ull << (pg & 63))) == !covered,
                    "direct binding changed the wrong shadow pages");
        }
        std::printf("PASS %s\n", mode.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL %s: %s\n", mode.c_str(), e.what());
        return 1;
    }
}

TEST_CASE("direct buffer bindings and their write pages, each case in a process of its own") {
    for (const char* mode : {"mirror_off", "upload_off", "refused", "virtual_write", "large_write", "no_recording", "readonly",
                             "mirror_pending", "mirror_on", "invalid_pool", "invalid_mapping", "copy_taken", "copy_refused"}) {
        CAPTURE(mode);
        const SelfRun r = run_self(mode);
        CAPTURE(r.out);
        CHECK(r.status == 0);
        CHECK(r.out.find(std::string("PASS ") + mode) != std::string::npos);
    }
}

LS_SELF_MAIN(run_case)
