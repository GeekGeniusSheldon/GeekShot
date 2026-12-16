// Imports go by 4 MB chunks where the pools have VRAM mirrors and 16 MB where they have none (16 left 28-39% of the mirrors
// outside the game's pools), RX_VK_IMPORT_CHUNK_MB over it; pool_lookup takes a pool across a chunk's end in one import.
#include "check.h"
#include "source_text.h"

TEST_CASE("import_chunk's default and the setting over it") {
    const std::string mem = read_repo_file("gpu/vk/vk_memory.cpp"), chunk = src_block(mem, "uint64_t import_chunk()");
    CHECK(src_has(chunk, "settings_start().import_chunk_mb"));
    CHECK(src_has(chunk, ": mirror_on() ? 4 : 16) << 20;"));
    CHECK(src_has(src_block(mem, "Pool* pool_lookup(uint64_t guest, uint64_t size) {"), "plan_import("));
    CHECK(src_has(src_block(mem, "ImportPlan plan_import("), "span_game_pools("));
}
