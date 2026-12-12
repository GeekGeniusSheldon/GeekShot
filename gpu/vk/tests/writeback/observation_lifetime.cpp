// Write-back observation tables (vk_memory.cpp WbdChunk to memory_end_submission, as they are): staged resources freed
// on failure, a result read once and only once its submission completed, missing or invalid flags never counted as clean,
// a pending ring never forced; RX_VK_WB_OBSERVE read through env_on (each value in a process of its own).
#include "self_run.h"
#include "std_all.h"
#include "longshot_env.h"
#define MUST(c) do { if (!(c)) { std::fprintf(stderr, "failed: %s\n", #c); std::exit(1); } } while (0)
using VkBuffer = uintptr_t;
using VmaAllocation = void*;
using VkDeviceAddress = uint64_t;
constexpr uintptr_t VK_NULL_HANDLE = 0;
constexpr int VK_BUFFER_USAGE_STORAGE_BUFFER_BIT = 1, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT = 2, VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO = 0;
struct VkBufferDeviceAddressInfo { int type; void* next = nullptr; VkBuffer buffer = 0; };
struct { int device = 0; } dev;
uint64_t mem_completed = 0, mem_rec_value = 1;
bool flush_ok = true, invalidate_ok = true, allocate_ok = true, mapping_ok = true, address_ok = true;
unsigned invalidations = 0, flushes = 0, live = 0, fail_allocations = 0;
void logf(const char*, ...) {}
bool invalidate_mapped_checked(VmaAllocation, uint64_t) { return ++invalidations, invalidate_ok; }
bool flush_mapped_checked(VmaAllocation, uint64_t) { return ++flushes, flush_ok; }
bool create_buffer(uint64_t n, int, bool, VkBuffer& b, VmaAllocation& a, void** p) {
    if (!allocate_ok) return false;
    if (fail_allocations) return --fail_allocations, false;
    a = std::calloc(1, size_t(n));
    MUST(a);
    *p = mapping_ok ? a : nullptr, b = reinterpret_cast<uintptr_t>(a), ++live;
    return true;
}
void destroy_buffer(VkBuffer, VmaAllocation a) { std::free(a), --live; }
uint64_t vkGetBufferDeviceAddress(int, const VkBufferDeviceAddressInfo* p) { return address_ok ? p->buffer : 0; }
#include "cut/wb_observe.inc"

static int run_case(const char* name) {

    if (wbd_observe_on() != (std::strcmp(name, "1") == 0)) return 2;   // (the switch disagrees with the mode asked)
    // Failed staged resources are released, including successful allocation without mapping/BDA.
    WbdTable staged;
    MUST(!wbd_table_make(0,staged));
    MUST(!wbd_table_make(UINT64_MAX,staged));
    mapping_ok = false; MUST(!wbd_table_make(64,staged) && !live && !staged.buf);
    mapping_ok = true; address_ok = false;
    MUST(!wbd_table_make(64,staged) && !live && !staged.buf);
    address_ok = true;
    if (wbd_observe_on()) {
        // Preferred optional-size allocation fails; ordinary input allocation still succeeds.
        fail_allocations = 1;
        auto* ordinary = wbd_table_get(128u << 10);
        MUST(ordinary && ordinary->bytes == (128u << 10) && live == 1);
        MUST(!wbd_observe_begin(*ordinary,(128u << 10)/sizeof(WbdChunk)));
        destroy_buffer(ordinary->buf,ordinary->alloc); *ordinary = {};
        wbd_table_next = 0;
        wbd_observed = {};
    }
    WbdTable* t = wbd_table_get(2 * sizeof(WbdChunk)); MUST(t);
    auto* chunks = reinterpret_cast<WbdChunk*>(t->map);
    chunks[0] = {0,0,0,4,1}; chunks[1] = {0,0,0,3,0};
    const auto address = wbd_observe_begin(*t,2);
    if (!wbd_observe_on()) {
        MUST(!address && !flushes && !invalidations && !t->observed_count);
    } else {
        MUST(address && t->observed_count == 2 && flushes == 1);
        auto* flags = reinterpret_cast<uint32_t*>(address);
        MUST(flags[0] == UINT32_MAX && flags[1] == UINT32_MAX);
        flags[0] = 0; flags[1] = 1;
        wbd_observe_collect(*t);
        MUST(!invalidations && !wbd_observed.batches && t->observed_count == 2);
        wbd_table_next = 0;
        MUST(!wbd_table_get(64) && live == 1);
        mem_completed = 1; mem_rec_value = 2;
        MUST(wbd_table_get(64) == t);
        MUST(wbd_observed.batches == 1 && wbd_observed.changed == 1);
        MUST(wbd_observed.bytes == 76 && wbd_observed.changed_bytes == 12);
        MUST(wbd_observed.last_value == 1 && t->value == 2);
        wbd_observe_collect(*t); MUST(invalidations == 1);
        // Missing shader stores cannot be mistaken for a clean batch.
        MUST(wbd_observe_begin(*t,2)); mem_completed = 2;
        wbd_observe_collect(*t);
        MUST(wbd_observed.missing == 2 && wbd_observed.batches == 1);
        wbd_observe_collect(*t); MUST(wbd_observed.missing == 2);
        // An invalidate error discards the entire batch, including valid flags.
        MUST(wbd_observe_begin(*t,2)); flags[0] = flags[1] = 0;
        invalidate_ok = false; wbd_observe_collect(*t);
        MUST(wbd_observed.missing == 4 && wbd_observed.batches == 1);
        invalidate_ok = true;
        // A valid prefix followed by an invalid result must commit no partial totals.
        MUST(wbd_observe_begin(*t,2)); flags[0] = 1; flags[1] = 2;
        const auto before = wbd_observed;
        wbd_observe_collect(*t);
        MUST(wbd_observed.bytes == before.bytes && wbd_observed.changed == before.changed);
        MUST(wbd_observed.missing == before.missing + 2);
        flush_ok = false; MUST(!wbd_observe_begin(*t,2));
        MUST(!t->observed_count && wbd_observed.missing == 8);
        flush_ok = true;
        MUST(!wbd_observe_begin(*t,0));
        MUST(!wbd_observe_begin(*t,kWbdObserveChunks+1));
        for (unsigned invalid = 0; invalid != 4; ++invalid) {
            MUST(wbd_observe_begin(*t,2)); flags[0] = flags[1] = 0;
            const auto saved_chunk = chunks[1];
            const auto saved_offset = t->observed_offset;
            if (invalid == 0) chunks[1].vecs = 2;
            if (invalid == 1) chunks[1].count = 0;
            if (invalid == 2) chunks[1].count = 65537;
            if (invalid == 3) ++t->observed_offset;
            const auto before_bad = wbd_observed;
            wbd_observe_collect(*t);
            MUST(!t->observed_count && wbd_observed.missing == before_bad.missing + 2);
            MUST(wbd_observed.bytes == before_bad.bytes && wbd_observed.batches == before_bad.batches);
            chunks[1] = saved_chunk; t->observed_offset = saved_offset;
        }
        const auto saved_address = t->address;
        t->address = UINT64_MAX - sizeof(WbdChunk);
        MUST(!wbd_observe_begin(*t,2) && !t->observed_count);
        t->address = saved_address;
        // Failed optional growth preserves an already usable retired input table.
        allocate_ok = false; wbd_table_next = 0;
        const auto old = t->buf; mem_rec_value = 3;
        MUST(wbd_table_get(t->bytes) == t && t->buf == old && live == 1);
        MUST(!wbd_observe_begin(*t,t->bytes/sizeof(WbdChunk)));
        allocate_ok = true;
        // All ring slots pending: no allocation, invalidation, forced completion or reuse.
        for (auto& slot : wbd_tables) slot.value = mem_completed + 1;
        const auto reads = invalidations;
        for (int i = 0; i < 64; ++i) {
            wbd_table_next = i;
            MUST(!wbd_table_get(64));
        }
        MUST(invalidations == reads && live == 1 && mem_completed == 2);
    }
    for (auto& slot : wbd_tables) if (slot.buf) destroy_buffer(slot.buf,slot.alloc);
    MUST(!live);
    return 0;
}
LS_SELF_MAIN(run_case)

TEST_CASE("each RX_VK_WB_OBSERVE value, off and on") {
    const std::pair<const char*, bool> modes[] = {{nullptr, false}, {"", false}, {"0", false}, {"false", false}, {" Off ", false},
                                                  {"no", false}, {"1", true}, {"on", true}, {"TRUE", true}, {"yes", true}};
    for (auto [value, on] : modes) {
        const std::string v = value ? value : "(unset)";
        CAPTURE(v);
        ScopedEnv e("RX_VK_WB_OBSERVE", value);
        CHECK(run_self(on ? "1" : "0").status == 0);
    }
}
