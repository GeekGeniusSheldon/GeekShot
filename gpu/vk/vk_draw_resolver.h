// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) What vk_draw.cpp calls in vk_draw_resolver.cpp (the operation's resolver: what a draw or a dispatch binds of guest
// memory, vk_internal.h memory_admit), and what the resolver reads of vk_draw.cpp's binding paths (draw_glue::)
#pragma once

#include "vk_internal.h"
#include "vk_draw.h"
#include "vk_shader.h"

namespace mkwvk {

struct StorageBinding {
    uint64_t addr = 0, size = 0;   // (the descriptor's words: the address, and the size word or a bare entry's guess)
    uint64_t base = 0, n = 0;      // (bound from base, addr aligned down to the translator's storage alignment, n bytes)
    uint64_t wide_n = 0;           // (RX_VK_SSBO_WIDE: the longer binding of the same buffer, nothing more written)
    bool bare = false;             // (a guessed range: not written back)
    bool plausible = false;        // (a table entry past the table's end that does not look like a buffer: not bound)
};

uint64_t vertex_gather_bytes(const NvnState& s, uint32_t b);
void texture_demand(uint32_t handle, DemandList& out);
void descriptor_demands(const NvnState& s, const Program& p, DemandList& out);
void draw_demands(const NvnState& s, const DrawArgs& d, const Program& p, DemandList& out);
void dispatch_demands(const NvnState& s, const Program& p, uint64_t indirect, DemandList& out);
SegSig seg_sig_of(const NvnState& s, const Program& p, bool* refused);
void upscale_stub_demands(const NvnState& s, DemandList& out);

// (vk_draw.cpp: the binding paths' helpers the resolver asks, kept there)
namespace draw_glue {
bool ub_snapshot_wanted();
uint32_t uniform_used(const Stage& st, uint32_t index);
uint64_t uniform_bind_size(const nvn_p_bind_buf& u, uint32_t used);
StorageBinding storage_binding(const NvnState& s, const Stage& st, const Shader::StorageBufferDescriptor& d, uint32_t k,
                               uint64_t salign);
uint32_t handle_of(const NvnState& s, const Stage& st, const Shader::TextureBufferDescriptor& d, uint32_t k);
uint32_t handle_of(const NvnState& s, const Stage& st, const Shader::ImageBufferDescriptor& d, uint32_t k);
uint32_t handle_of(const NvnState& s, const Stage& st, const Shader::TextureDescriptor& d, uint32_t k);
uint32_t handle_of(const NvnState& s, const Stage& st, const Shader::ImageDescriptor& d, uint32_t k);
void stats_demands(const NvnState& s, uint64_t prog, const DrawArgs& d, bool dispatch, DemandList& out);
bool mesh_args_rewrite_on();
uint64_t fallback_count_bytes(const DrawArgs& d);
uint64_t indirect_bytes(const DrawArgs& d);
uint64_t index_bytes(const DrawArgs& d);
uint64_t mesh_args_bytes(const DrawArgs& d);
uint64_t mesh_rewrite_bytes(const DrawArgs& d);
uint64_t index_extent(const DrawArgs& d);
void seg_lost(const char* what, uint64_t prog, uint64_t gpu, uint64_t size);
} // namespace draw_glue

} // namespace mkwvk
