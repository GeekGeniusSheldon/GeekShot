// How vk_memory.cpp uses the mirrors' rules, read from its functions: a mirror inherits through mirror_inherit.h, the trim's
// steps come in their order, and a pool the GPU wrote keeps its mirror (cyan for seconds after a pause, RX 5500M).
#include "check.h"
#include "source_text.h"

static const std::string& mem() {
    static const std::string m = read_repo_file("gpu/vk/vk_memory.cpp");
    return m;
}

static void in_order(const std::string& text, std::initializer_list<const char*> needles) {
    size_t at = 0;
    for (const char* n : needles) {
        const size_t next = text.find(n, at);
        CHECK_MESSAGE(next != std::string::npos, "not in this order: ", n);
        if (next != std::string::npos) at = next + 1;
    }
}

TEST_CASE("a remade pool's mirror inherits through the rule") {
    for (const char* n : {"const uint64_t synced = r.synced_gen;", "mirror_inherit::runs(a, b, r.lo, p->lo, kPageShift",
                          "region_gen[region] <= synced", "page_gen(page) <= synced",
                          "protect_bare_on() && prot_page_since(page, synced)",   // (a bare entry's pages keep the copy)
                          "if (r.synced_epoch == mirror_epoch)"})   // (synced this submission: behind its earlier writes)
        CHECK_MESSAGE(src_has(mem(), n), n);
    const size_t make = src_at(mem(), "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {");
    const std::string body = mem().substr(make, mem().find("\n}\n", make) - make);
    CHECK(!src_has(body, "const VkBufferCopy part{a - r.lo, a - p->lo, b - a};"));   // (not the whole part again)
    CHECK(src_has(src_block(mem(), "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {"), "if (!r.trimmed) r.inherit_pending = false;"));
}

TEST_CASE("the trim's steps, in their order") {
    const std::string trim = src_block(mem(), "bool mirrors_trim()");
    for (const char* n : {"mirror_trim::pressed(used, allowed)",
                          "mirror_trim::live(p.lo, p.hi, chunk, mirror_trim::kJoin, guest_pools)",
                          "mirror_trim::worth(p.hi - p.lo, parts)", "mirror_trim::counted(p.trims, mirror_epoch - p.trim_epoch)",
                          "mirror_trim::wait(trims)", "mirror_trim::counted(pick->trims, mirror_epoch - pick->trim_epoch) + 1",
                          "p.mstate != Pool::MIRROR_ON",   // (only an import with a mirror)
                          "for (const Pool* w : mirror_wanted) wanted += w->hi - w->lo;",
                          "if (mirror_bytes + wanted + kept > mirror_budget() || (tight_rule && used > allowed / 100 * 90)) return false;"})
        CHECK_MESSAGE(src_has(trim, n), n);
    // (every live part imported before anything is retired; then retired, marked, each part its flags, entries, a mirror)
    in_order(trim, {"if (!import_pool(r.lo, r.hi, np)) {", "retire_pool(imported.find(olo));",
                    "retired_pools.back().mapped().trimmed = true;", "trims_waiting++;",
                    "m.gpu_only = gpu_only, m.gpu_written = gpu_written, m.trims = trims, m.trim_epoch = mirror_epoch;",
                    "guest_pages_set(it->second.lo, it->second.hi, it->second.address);",
                    "it->second.mstate = Pool::MIRROR_WANTED;", "mirror_wanted.push_back(&it->second);"});
    // (the parts' mirrors made in the same submission's uploads; the old one let go by trims_settle alone)
    const std::string begin = src_block(mem(), "void memory_begin_submission()");
    in_order(begin, {"mirrors_trim();", "if (mirror_wanted.empty()) {", "trims_settle();", "return;",
                     "for (Pool* p : mirror_wanted) mirror_make(*p);", "trims_settle();", "mirror_wanted.clear();"});
    CHECK(!src_has(begin, "inherit_pending = false"));
}

TEST_CASE("a pool the GPU wrote keeps its mirror") {
    const size_t pool = src_at(mem(), "struct Pool {");
    CHECK(src_has(mem().substr(pool, mem().find("};", pool) - pool), "bool gpu_only = false;"));
    CHECK(src_has(src_block(mem(), "void memory_note_gpu_write(uint64_t gpu, uint64_t size) {"), ".gpu_only = true;"));
    const std::string give = src_block(mem(), "void mirrors_give_back(uint64_t want_bytes) {");
    const size_t idle = src_at(give, "std::vector<Pool*> idle;");
    const std::string pick = give.substr(idle, give.find("std::sort(idle.begin()") - idle);
    CHECK((src_has(pick, "if (p.gpu_only || p.gpu_written)") && src_has(pick, "else idle.push_back(&p);")));
    const std::string bind = src_block(mem(), "BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool written, bool may_copy) {");
    CHECK(src_has(bind.substr(bind.rfind("if (written) {")), "p->gpu_written = true;"));
    // (a pool that takes others in keeps their marks and their trims)
    const std::string lookup = src_block(mem(), "Pool* pool_lookup(uint64_t guest, uint64_t size) {");
    const size_t took = src_at(lookup, "for (uint64_t k : overlapped) {   // (the pools it took in)");
    const std::string merged = lookup.substr(took, lookup.find("imported_add(p)", took) - took);
    for (const char* n : {"p.gpu_only |= o->second.gpu_only", "p.gpu_written |= o->second.gpu_written"})
        CHECK_MESSAGE(src_has(merged, n), n);
    for (const char* n : {"p.trims = std::max(p.trims, o->second.trims)", "p.trim_epoch = std::max(p.trim_epoch, o->second.trim_epoch)"})
        CHECK_MESSAGE(src_has(lookup, n), n);
}

TEST_CASE("every sync of a mirror stamps the long-idle clock too (issue 3851)") {
    // (a stamp left out: a pool bound every frame keeps its mirror's first stamp, and once unbound goes as long idle
    // after kIdleEpochs submissions, not kLongIdle's)
    in_order(src_block(mem(), "void mirror_sync(Pool& p) {"), {"p.synced_epoch = mirror_epoch;", "p.synced_idle = mirror_idle_epoch;"});
    in_order(src_block(mem(), "bool mirror_make(Pool& pool, VkBuffer made, VmaAllocation made_alloc) {"), {"p->synced_epoch = mirror_epoch;", "p->synced_idle = mirror_idle_epoch;"});
    CHECK(src_count(mem(), "synced_epoch = mirror_epoch;") == 2);   // (a new stamp of synced_epoch wants synced_idle beside it)
}
