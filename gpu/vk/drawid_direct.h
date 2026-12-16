// (longshot, DrawIdDirect: reports/2026-11-14-drawid-direct.md) A direct draw (vkCmdDraw, vkCmdDrawIndexed) of a program that reads
// the draw index (gl_DrawID: a stage whose Shader::Info loads IR::Attribute::DrawID, for which the SPIR-V back end declares BuiltIn
// DrawIndex) on MoltenVK. MoltenVK 1.4.2 (its newest release) takes a 4-byte temporary for such a draw's draw index and then zeroes
// the first word of the temporary's whole MTLBuffer, not that word (MVKCmdDraw.mm:212, indexed :495; fixed upstream after the
// release, bc0d5bf733). So the draw reads whatever its region last held, and the word it zeroes may be another command's live bytes
// (CopyRace: a staged vkCmdUpdateBuffer's first word). Its indirect draws write record i's index i into their own region (:810,
// :1141). There vk_draw.cpp records such a draw as a one-record vkCmdDraw(Indexed)Indirect from the recording's stream: the record
// holds the direct draw's parameters word for word (vertex or index count, instance count, first vertex or index, vertex offset,
// first instance), and the one record of an indirect draw has draw index 0, as a direct draw has. Every other driver, and every
// program that does not read the draw index, keeps the direct draw.
// Kept direct on MoltenVK, by design and counted: an empty draw (MoltenVK encodes nothing for it, :174, :447); a tessellated draw
// (DI-01: its direct form read draw index 0; its indirect form took about 135 MB of GPU memory and 3 ms of submit a draw on M4, in
// MoltenVK's indirect tessellation temporaries, which are also bounded at 128 Ki vertices, :647, :768); a triangle fan (MoltenVK
// draws a fan pipeline's direct draw as an indexed indirect draw of one record already, with its index written, :183, :456; DI-01:
// 0 stale); a first instance on a device without drawIndirectFirstInstance.
// This header holds the choice and the records; tests/drawid_direct_test.cpp checks them.
#pragma once

#include <cstdint>

namespace drawid_direct {

/// Where a record goes in the recording's stream: Vulkan asks 4 for an indirect draw's offset, Metal 4 for its indirect buffer's;
/// 16 as the stream's other copies (cmd_update_buffer)
constexpr uint64_t kAlign = 16;

/// How a direct draw is recorded, and why
enum class Way : uint8_t {
    Indirect,        // a one-record vkCmdDraw(Indexed)Indirect from the recording's stream
    Driver,          // not MoltenVK: direct, as before
    NoDrawIndex,     // its program does not read the draw index: direct
    Empty,           // no vertices or no instances: direct (MoltenVK encodes nothing)
    Tessellated,     // direct: the indirect form's tessellation temporaries and vertex bound
    Fan,             // direct: MoltenVK draws it through an indexed indirect draw of its own, its draw index written
    FirstInstance,   // direct: a first instance, and the device has no drawIndirectFirstInstance
};

/// The choice for one direct draw. moltenvk: the driver is MoltenVK; reads_draw_index: a stage of its program reads gl_DrawID
constexpr Way choose(bool moltenvk, bool reads_draw_index, bool tessellated, bool fan, uint32_t count, uint32_t instances,
                     uint32_t first_instance, bool indirect_first_instance) {
    if (!moltenvk) return Way::Driver;
    if (!reads_draw_index) return Way::NoDrawIndex;
    if (!count || !instances) return Way::Empty;
    if (tessellated) return Way::Tessellated;
    if (fan) return Way::Fan;
    if (first_instance && !indirect_first_instance) return Way::FirstInstance;
    return Way::Indirect;
}

/// A direct draw's parameters as the indirect record that draws the same: VkDrawIndirectCommand (16 bytes) or
/// VkDrawIndexedIndirectCommand (20 bytes), word for word. The direct call is made from the same words (vk_draw.cpp)
struct Record {
    uint32_t w[5] = {};
    uint32_t bytes = 0;
    bool indexed() const { return bytes == 20; }
};
/// vkCmdDraw(vertex_count, instance_count, first_vertex, first_instance)
constexpr Record plain(uint32_t vertex_count, uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance) {
    return Record{{vertex_count, instance_count, first_vertex, first_instance, 0}, 16};
}
/// vkCmdDrawIndexed(index_count, instance_count, first_index, vertex_offset, first_instance)
constexpr Record indexed(uint32_t index_count, uint32_t instance_count, uint32_t first_index, int32_t vertex_offset,
                         uint32_t first_instance) {
    return Record{{index_count, instance_count, first_index, (uint32_t)vertex_offset, first_instance}, 20};
}

}   // namespace drawid_direct
