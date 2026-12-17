// (longshot, PerfInstr) What a render pass end means while the replay records each NVN op (perf_lines.h L1): the op's own reason,
// where the code that ends the pass says nothing more specific (perf_lines::why). Apart from perf_lines.h, which names no NVN record
#pragma once

#include <cstdint>

#include "../render/rx_nvn.h"
#include "perf_lines.h"

namespace perf_lines {

inline PassEnd of_op(uint32_t op) {
    switch (op) {
    case NOP_BARRIER: return PassEnd::GameBarrier;
    case NOP_DISPATCH: case NOP_DISPATCH_INDIRECT: return PassEnd::Dispatch;
    case NOP_COPY_B2B: case NOP_COPY_B2T: case NOP_COPY_T2B: case NOP_COPY_T2T: case NOP_CLEAR_TEX: case NOP_CLEAR_BUF:
        return PassEnd::Copy;
    case NOP_SIGNAL_EVENT: return PassEnd::EventSignal;
    case NOP_CLEAR_COLOR: case NOP_CLEAR_DS: return PassEnd::ClearAfterDraws;   // (begin_pass's own end says TargetChange)
    case NOP_DRAW: case NOP_DRAW_IDX: case NOP_DRAW_INDIRECT: case NOP_DRAW_MESH: return PassEnd::DrawOther;
    default: return PassEnd::Unnamed;
    }
}

} // namespace perf_lines
