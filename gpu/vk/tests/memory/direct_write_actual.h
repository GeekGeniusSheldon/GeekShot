// The direct-buffer binding and its write pages as vk_memory.cpp has them (cut), in its order.
#pragma once
#include "gpu/vk/page_marks.h"
using mkwvk::PageMarks;
#include "cut/dw_pages.inc"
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
#include "cut/dw_bind.inc"
