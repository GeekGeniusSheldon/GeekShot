// The sparse mirrors' spare buffers (sparse_spare.h; RX_VK_SPARSE_SPARE_MB): a freed mirror's buffer kept, unbound, for the
// next mirror of its size, and vk_memory.cpp's rules for it: nothing destroyed or freed before the GPU and its unbinding.
#include "check.h"
#include "src_rules.h"
#include "gpu/vk/sparse_spare.h"

#include <vector>

namespace {
using Spare = sparse_spare::Spare<int>;
using List = sparse_spare::List<int>;
constexpr uint64_t MB = 1 << 20;
Spare spare(int handle, uint64_t made, uint64_t after = 0) {
    return {handle, made, made, 64 * 1024, 0x82, after};
}
}  // namespace

TEST_CASE("a freed mirror buffer is kept for the next of its size, the oldest given up over the cap") {
    const uint64_t cap = 64 * MB;
    std::vector<Spare> gone;
    Spare s;

    {   // a mirror of the same size takes the buffer, with what its requirements said; another size does not
        List l;
        CHECK_MESSAGE((l.put(spare(1, 4 * MB, 7), cap, &gone) && gone.empty() && l.held == 4 * MB), "a freed buffer is kept");
        CHECK_MESSAGE((!l.take(8 * MB, &s) && !l.take(4 * MB - 1, &s) && !l.take(4 * MB + 65536, &s)), "only its exact size takes it");
        CHECK_MESSAGE((l.held == 4 * MB && l.items.size() == 1), "a miss takes nothing");
        CHECK_MESSAGE((l.take(4 * MB, &s) && s.buffer == 1 && s.made == 4 * MB && s.size == 4 * MB && s.block == 64 * 1024 && s.types == 0x82 && s.after == 7),
              "the spare comes back whole: its handle, sizes, block, memory types and its unbinding's value");
        CHECK_MESSAGE((l.held == 0 && l.items.empty() && !l.take(4 * MB, &s)), "taken once");
    }
    {   // of several of one size, the one kept last; the others stay, in their order
        List l;
        for (int h = 1; h <= 3; h++) l.put(spare(h, 4 * MB), cap, &gone);
        l.put(spare(9, 8 * MB), cap, &gone);
        CHECK_MESSAGE((l.take(4 * MB, &s) && s.buffer == 3), "the spare kept last goes first");
        CHECK_MESSAGE((l.take(4 * MB, &s) && s.buffer == 2 && l.take(8 * MB, &s) && s.buffer == 9 && l.take(4 * MB, &s) && s.buffer == 1), "then the earlier ones");
        CHECK_MESSAGE((gone.empty() && l.held == 0), "nothing was given up under the cap");
    }
    {   // over the cap the oldest go, as many as the new one needs, each with its own value; the new one is kept
        List l;
        for (int h = 1; h <= 4; h++) l.put(spare(h, 16 * MB, (uint64_t)h * 10), cap, &gone);
        CHECK_MESSAGE((gone.empty() && l.held == cap), "exactly at the cap: all kept");
        CHECK_MESSAGE(l.put(spare(5, 8 * MB, 50), cap, &gone), "one more is kept");
        CHECK_MESSAGE((gone.size() == 1 && gone[0].buffer == 1 && gone[0].after == 10 && l.held == 56 * MB), "the oldest went for it, with its value");
        gone.clear();
        CHECK_MESSAGE((l.put(spare(6, 40 * MB, 60), cap, &gone) && gone.size() == 2 && gone[0].buffer == 2 && gone[1].buffer == 3),
              "a large one sends as many of the oldest as it needs and no more, oldest first");
        CHECK_MESSAGE((l.held == cap && l.items.size() == 3 && l.items[0].buffer == 4 && l.items[1].buffer == 5 && l.items[2].buffer == 6), "and the rest stay");
        gone.clear();
        CHECK_MESSAGE((l.put(spare(7, cap), cap, &gone) && gone.size() == 3 && l.held == cap && l.items.size() == 1), "one as large as the cap empties the list");
    }
    {   // what is never kept: no size (a mirror made before its size was recorded), larger than the cap, no cap at all
        List l;
        l.put(spare(1, 4 * MB), cap, &gone);
        gone.clear();
        CHECK_MESSAGE((!l.put(spare(2, 0), cap, &gone) && !l.put(spare(3, cap + 1), cap, &gone) && !l.put(spare(4, 4 * MB), 0, &gone)),
              "no size, over the cap, or no cap: the caller's to destroy");
        CHECK_MESSAGE((gone.empty() && l.held == 4 * MB && l.items.size() == 1), "and nothing else was touched for it");
    }
    CHECK_MESSAGE(sparse_spare::kDefaultMb == 4096, "the default cap is 4 GB of address space");
}

TEST_CASE("vk_memory.cpp keeps a spare only past the GPU and its unbinding") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp");
    src_has_all(src_block(mem, "uint64_t sparse_spare_cap() {"),
                {"settings_start().sparse_spare_mb", "v > 0 ? v - 1 :", "sparse_spare::kDefaultMb", "<< 20",
                 "std::min<uint64_t>(asked, dev.props.limits.sparseAddressSpaceSize / 4)"});
    src_in_order(src_block(mem, "bool sparse_buffer_for("),
                 {"sparse_spare_cap() && sparse_spares.take(n, &spare)", "after = spare.after;",
                  "req.size = spare.size, req.alignment = spare.block, req.memoryTypeBits = spare.types;", "return true;",
                  "create_sparse_buffer(n, usage, buffer, req)"});
    src_in_order(src_block(mem, "void sparse_buffer_doom("),
                 {"if (!sparse_spare_cap()) {", "destroy_sparse_buffer(buffer);", "return;", "spare_doomed.push_back({after, buffer});"});
    const std::string unused = src_block(mem, "void sparse_buffer_unused(");
    src_has_all(unused, {"sparse_spares.put({buffer, n, req.size, req.alignment, req.memoryTypeBits, after}, sparse_spare_cap(), &gone)",
                         "sparse_buffer_doom(buffer, after);", "for (const auto& g : gone) sparse_buffer_doom(g.buffer, g.after);"});
    src_lacks(unused, {"destroy_sparse_buffer("});
    const std::string make = src_block(mem, "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {");
    src_has_all(make, {"sparse_buffer_for(n, pool_usage(), sparse_buf, sparse_req, spare_after)"});
    CHECK(src_count(make, "sparse_buffer_unused(sparse_buf, n, sparse_req, spare_after);") == 2);
    src_lacks(make, {"destroy_sparse_buffer(", "create_sparse_buffer("});
    src_in_order(make, {"sparse_fill(*p, sparse_buf, sparse_req, live)", "sparse_buffer_doom(sparse_buf, spare_after);",
                        "if (sparse_buf) p->sparse_made = n;"});
    src_in_order(src_block(mem, "void mirror_free(Pool& p) {"),
                 {"dead_sparse.push_back(", "if (sparse_spare_cap() && p.sparse_made) {",
                  "d.spare = {p.mirror, p.sparse_made, p.sparse_size, p.sparse_block_bytes, p.sparse_types, 0};",
                  "return p.blocks[i] || (i < p.released.size() && p.released[i]);", "d.unbind.push_back({at, end - at, VK_NULL_HANDLE, 0, 0});",
                  "for (VmaAllocation& a : p.blocks)", "for (VmaAllocation& a : p.released)", "p.sparse_made = 0;"});
    const std::string reap = src_block(mem, "void sparse_reap() {");
    src_in_order(reap, {"for (auto it = spare_doomed.begin(); it != spare_doomed.end();) {", "if (it->first > done) {",
                        "destroy_sparse_buffer(it->second);"});
    src_in_order(reap, {"dead_sparse.front().value <= mem_completed && dead_sparse.front().binds <= done", "sparse_live.erase(d.buffer);",
                        "if (d.spare.made && sparse_spare_cap()) {", "keep.push_back(std::move(d));", "continue;", "destroy_sparse_buffer(d.buffer);",
                        "for (VmaAllocation a : d.blocks) free_sparse_block(a);", "if (keep.empty()) return;",
                        "if (!d.unbind.empty()) infos.push_back({d.buffer, (uint32_t)d.unbind.size(), d.unbind.data()});",
                        "if (!sparse_bind_infos(std::move(infos), &after)) {", "destroy_sparse_buffer(d.buffer);",
                        "for (VmaAllocation a : d.blocks) free_sparse_block(a);", "return;",
                        "if (!after) after = sparse_tl_value.load(std::memory_order_relaxed);", "d.spare.after = after;",
                        "sparse_spares.put(d.spare, sparse_spare_cap(), &gone)", "for (const auto& g : gone) sparse_buffer_doom(g.buffer, g.after);",
                        "sparse_frees.push_back({after, std::move(blocks)});"});
    src_lacks(reap.substr(reap.find("if (!after) after = sparse_tl_value.load(std::memory_order_relaxed);")),
              {"free_sparse_block(", "destroy_sparse_buffer("});
}
