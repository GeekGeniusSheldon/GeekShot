// The memory trims keep what they must: the streams a recording's uniforms are read from, the BC scratch given back after
// the GPU, the textures' padding in the budget, the spare capture buffers counted and big enough.
#include "check.h"
#include "source_text.h"

TEST_CASE("the trims keep their streams, scratch, budget and capture buffers") {
    const std::string draw = read_repo_file("gpu/vk/vk_draw.cpp"), tex = read_repo_file("gpu/vk/vk_texture.cpp"),
                      mem = read_repo_file("gpu/vk/vk_memory.cpp");
    const std::string uniform = src_block(draw, "VkDescriptorBufferInfo uniform_range(");
    CHECK(src_has(uniform, "cur->c1_at[key] = {cur->stream, at};"));
    CHECK(src_has(uniform, "return {it->second.first, it->second.second, n};"));
    CHECK((src_has(uniform, "c.buf = cur->stream") && src_count(uniform, "return {c.buf, c.at, n};") == 2));
    CHECK(src_has(uniform.substr(0, src_at(uniform, "ub_overlay(u.addr")), "stream_reserve(n, align)"));
    const std::string next = src_block(draw, "bool stream_next(");
    CHECK((src_has(next, "r.streams[r.si].buffer") && src_has(next, "r.before += r.used")));
    const std::string begin = src_block(draw, "void draw_begin_recording(");
    CHECK((src_has(begin, "r.used = 0, r.before = 0") && src_at(begin, "r.streams.resize(1)") < src_at(begin, "r.si = 0")));
    CHECK(src_has(src_block(tex, "bool upload_astc_gpu("), "if (!bc_scratch_layout(cmd, tex.bc_resized))"));
    const std::string copy = src_block(tex, "bool texture_copy_into_bc(");
    CHECK(src_has(copy, "if (!bc_scratch_layout(cmd, dst->bc_resized)) return false;"));
    CHECK(src_at(copy, "if (!dst->bc_resized && (((w & 3) && dx + w != ow) || ((h & 3) && dy + h != oh))) return false;") <
          src_at(copy, "bc_scratch_layout("));
    const std::string idle = src_block(tex, "void bc_scratch_idle(");
    CHECK((src_has(idle, "bc_have = false") && src_has(idle, "dead.push_back")));
    for (const char* h : {"total_bytes -= std::min(total_bytes, tex.bytes + tex.pad)", "x.pad = ", "total_bytes += x.bytes + x.pad"})
        CHECK(src_has(tex, h));
    CHECK(src_has(src_block(mem, "bool cap_buf_get("), "cap_free_bytes -= size;"));
    CHECK(src_has(src_block(mem, "void cap_buf_free("), "cap_free_bytes += size;"));
    const std::string size = src_block(mem, "uint64_t cap_buf_size(");
    CHECK((src_has(size, "s < need") && src_has(size, "(need + (1u << 20) - 1)")));
}
