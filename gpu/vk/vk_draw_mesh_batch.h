// SPDX-License-Identifier: GPL-3.0-or-later
// (longshot) What vk_draw.cpp calls in vk_draw_mesh_batch.cpp (MeshBatch, mesh_batch.h: on MoltenVK, a pass's mesh fallback draws in
// that pass, their dispatches first): the batch's switch and its tally
#pragma once

#include <atomic>
#include <cstdint>
#include "mesh_batch.h"
#include "mac_paths.h"

namespace mkwvk {

struct MeshBatchTally {   // (draw_mesh_batch_report)
    std::atomic<int64_t> batches{0}, members{0}, splits{0}, slots{0}, slot_mb{0};
    std::atomic<int64_t> refused[mesh_batch::kRefusals]{};
};
extern MeshBatchTally mesh_batch_tally;

int mesh_batch_members();
#if LS_MAC_PATHS
bool mesh_batch_on();
#else
inline bool mesh_batch_on() { return false; }   // (mac_paths.h: MoltenVK's alone, dev.policy.mesh_batch)
#endif
int mesh_batch_most();

} // namespace mkwvk
