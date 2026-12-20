// A repeated read-only buffer bind skips the pool lookup (vk_memory.cpp bind_slot and bind_memo_hit, cut): the memo is
// hit only for that range and that stamp, and gpu_buffer_bind asks it before the pool lock, never for a write or a miss.
#include "check.h"
#include "source_text.h"

#include <cstdint>

#include "cut/mem_bind_memo.inc"

TEST_CASE("a read bind is reused only for that range and stamp") {
    CHECK(bind_slot(0x1000, 64) == bind_slot(0x1000, 64));
    CHECK(bind_slot(0x1000, 64) != bind_slot(0x1000, 128));
    CHECK(bind_slot(0, 64) != bind_slot(1ull << 40, 64));
    int seen[256] = {};
    int n = 0;
    for (uint64_t i = 0; i < 64; i++) {
        const uint32_t s = bind_slot(i << 12, 64);
        REQUIRE(s < 256);
        if (!seen[s]) n++, seen[s] = 1;
    }
    CHECK(n > 16);
    int near[256] = {};
    int n_near = 0;
    for (uint64_t i = 0; i < 32; i++) {
        const uint32_t s = bind_slot(0x100000000ull + i * 16, 64);
        REQUIRE(s < 256);
        if (!near[s]) n_near++, near[s] = 1;
    }
    CHECK(n_near > 8);
    CHECK(bind_memo_hit(0x1000, 64, 7, 0x1000, 64, 7, 1));
    CHECK(bind_memo_hit(0, 16, 1, 0, 16, 1, 1));
    CHECK(!bind_memo_hit(0x1000, 64, 7, 0x1000, 64, 8, 1));
    CHECK(!bind_memo_hit(0x1000, 32, 7, 0x1000, 64, 7, 1));
    CHECK(!bind_memo_hit(0x2000, 64, 7, 0x1000, 64, 7, 1));
    CHECK(!bind_memo_hit(0x1000, 64, 7, 0x1000, 64, 7, 0));
    CHECK(!bind_memo_hit(0, 0, 1, 0, 0, 1, 1));
}

TEST_CASE("gpu_buffer_bind asks the memo first, for reads, and remembers only hits with the stamp after the lookup") {
    const std::string source = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string bind = src_block(source, "BufferRef gpu_buffer_bind(");
    const size_t hit = src_at(bind, "bind_memo_hit(");
    CHECK_MESSAGE(hit < src_at(bind, "std::lock_guard lk(pools_mu);"), "a read bind takes the pool lock before checking the remembered one");
    CHECK_MESSAGE(bind.substr(0, hit).find("if (!written)") != std::string::npos, "a written bind can be served from the remembered read");
    const size_t store = src_at(bind, "bind_memo[bind_slot(guest, size)] =");
    CHECK_MESSAGE(bind.substr(store, 160).find("gpu_bind_stamp()") != std::string::npos, "a remembered bind keeps the stamp from before the lookup");
    CHECK_MESSAGE(src_has(bind, "if (!p) return {};"), "a miss is remembered");
    CHECK_MESSAGE(src_has(src_block(source, "uint64_t gpu_bind_stamp("), "return calc_bind_stamp();"),
                  "gpu_bind_stamp no longer gives calc_bind_stamp's answer");
    const std::string stamp = src_block(source, "uint64_t calc_bind_stamp(");
    CHECK_MESSAGE(src_has(stamp, "pools_gen"), "a remembered bind ignores pools_gen");
    CHECK_MESSAGE(src_has(stamp, "mirror_epoch"), "a remembered bind ignores mirror_epoch");
    const std::string made = src_block(source, "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {");
    const size_t on = src_at(made, "p->mstate = Pool::MIRROR_ON;");
    const size_t next = src_at(made, "p->synced_gen", on);
    CHECK_MESSAGE(made.substr(on, next - on).find("pools_gen") != std::string::npos, "a new mirror does not drop remembered bindings");
}
