// A storage buffer's binding (vk_draw.cpp storage_binding, cut) read from the stage's banks: a simulated-turf descriptor
// (shader_info.h, its flags in the offset's high bits) is read at its original offset, as build_descriptors reads it for the
// private buffer, so the game's own buffer is bound when there is no private one (Grass renderer: Longshot). The resolver
// (vk_draw_resolver.cpp resolver_skips, cut) leaves such a descriptor to build_descriptors, which chooses its buffer.
#include "check.h"
#include "std_all.h"
struct NvnState {};
struct Info { bool native_global_bounds = false; };
struct Stage { Info info; };
namespace Shader {
using u32 = uint32_t;
using Info = ::Info;
struct StorageBufferDescriptor { u32 cbuf_index, cbuf_offset, count; bool is_written; };
#include "cut/sim_turf_storage.inc"
}
struct StorageBinding {   // (vk_draw_resolver.h's)
    uint64_t addr = 0, size = 0, base = 0, n = 0, wide_n = 0;
    bool bare = false, plausible = false;
};
int ubo_ssbo_fast_mode = 0;
uint64_t ubo_ssbo_fast_checks = 0, ubo_ssbo_fast_mismatches = 0;
void ubo_ssbo_fast_log_summary_if_due() {}
template <class... T> void logf(const char*, T...) {}
std::map<std::pair<uint32_t, uint32_t>, uint32_t> words;   // (bank, offset) -> the word the stage reads
uint32_t stage_cbuf_word(const NvnState&, const Stage&, uint32_t index, uint32_t offset) {
    const auto it = words.find({index, offset});
    return it == words.end() ? 0 : it->second;
}
struct { struct { struct { uint64_t maxStorageBufferRange = 1ull << 30; } limits; } props; } dev;
struct Start { int bare_read_mb = 0; };
const Start& settings_start() { static Start s; return s; }
struct Host { bool gpu_guest(uint64_t) const { return true; } } host_v, *host = &host_v;
uint64_t gpu_pool_end(uint64_t) { return 0; }
bool env_on(const char*) { return false; }
#include "cut/storage_binding.inc"
#include "cut/resolver_skips.inc"

TEST_CASE("a simulated-turf storage buffer is read at its original offset, the game's own buffer bound") {
    words = {{{0, 0x120}, 0x1000}, {{0, 0x124}, 0x2}, {{0, 0x128}, 0x400}};
    NvnState s;
    Stage st;
    for (bool pool : {false, true})
        for (bool creator : {false, true}) {
            CAPTURE(pool);
            CAPTURE(creator);
            const Shader::StorageBufferDescriptor d{0, Shader::SimTurfStorageOffset(0x120, pool, creator), 1, creator};
            REQUIRE(Shader::IsSimTurfStorage(d));
            const StorageBinding b = storage_binding(s, st, d, 0, 256);
            CHECK_MESSAGE(b.addr == 0x200001000ull, "read past c0's 64 KiB at the flagged offset: nothing bound");
            CHECK(b.size == 0x400);
            CHECK((b.base == 0x200001000ull && b.n == 0x400 && b.plausible));
        }
    const Shader::StorageBufferDescriptor plain{0, 0x120, 1, false};   // (an ordinary one: as before)
    CHECK(storage_binding(s, st, plain, 0, 256).addr == 0x200001000ull);
}

TEST_CASE("the resolver leaves a simulated-turf storage buffer to build_descriptors, and reads an ordinary one") {
    for (bool pool : {false, true})
        for (bool creator : {false, true}) {
            CAPTURE(pool);
            CAPTURE(creator);
            CHECK(resolver_skips({0, Shader::SimTurfStorageOffset(0x120, pool, creator), 1, creator}));
        }
    CHECK(resolver_skips({0, 0xff0, 1, false}));   // (miss_binding: the renderer's own)
    CHECK_FALSE(resolver_skips({0, 0x120, 1, false}));
    CHECK_FALSE(resolver_skips({3, 0x10, 4, true}));
}
