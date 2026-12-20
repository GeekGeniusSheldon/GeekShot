// The direct-buffer binding and its write pages as vk_memory.cpp has them (cut), in its order.
#pragma once
#include "gpu/vk/page_marks.h"
using mkwvk::PageMarks;
#include "cut/dw_pages.inc"
// (async DLSS: a frame's tail, its own stamp and its copies, which a case gives; none: bound in place)
inline std::atomic<uint64_t> tail_stamp{0};
inline bool tail_open = false, tail_clean = true;
inline uint64_t tail_bytes = 0;
inline BufferRef (*tail_gives)(uint64_t guest, uint64_t size) = nullptr;
inline BufferRef tail_copy(uint64_t, uint64_t guest, uint64_t size) { return tail_gives ? tail_gives(guest, size) : BufferRef{}; }
enum TailMiss { TAIL_BIG, TAIL_GPU_WRITTEN, TAIL_NO_ROOM, TAIL_POOL, TAIL_POINTERS, TAIL_MISS_COUNT };   // (vk_internal.h's)
inline void memory_tail_in_place(TailMiss, uint64_t, uint64_t) { if (tail_open) tail_clean = false; }   // (its log left out)
inline void update_bind_stamp_fast() {}
#include "cut/dw_page_fns.inc"
#include "cut/dw_bind_memo.inc"
;
thread_local BindMemo bind_memo[256];
#include "cut/dw_span_memo.inc"
;
#include "cut/dw_span_memo_table.inc"
;
thread_local SpanMemoTable span_memo_tbl;
#include "cut/dw_span_fns.inc"
#include "gpu/vk/sparse_mirror.h"
#include "cut/dw_sparse.inc"
std::vector<Pool*> sparse_wanted;
int64_t st_sparse_in_place = 0, st_sparse_mixed = 0, st_sparse_past = 0;
#include "cut/dw_guest_pool.inc"
;
std::vector<GuestPool> guest_pools;
BufferRef gpu_buffer_bind(uint64_t gpu, uint64_t size, bool written, bool may_copy = true);   // (vk_internal.h's default)
#include "cut/dw_bind.inc"
#include "cut/dw_tail.inc"
