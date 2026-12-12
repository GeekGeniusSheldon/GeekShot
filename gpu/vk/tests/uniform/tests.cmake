# The uniform updates' and snapshot's checks (tests/README.md): the update gap and word cache, the batched flush, the
# snapshot's GPU-write guard, and their wiring.
ls_test(ub_words SOURCES ub_words.cpp CUTS ub_update_struct ub_gap_fn ub_word_cache FLAGS -O2 WARN)
ls_test(ub_update_batch SOURCES ub_update_batch.cpp CUTS dw_buffer_ref ub_update_struct inline_work_note inline_work_wrappers
        inline_full_barrier ub_batch NEEDS vulkan_headers FLAGS -O1 -Wno-missing-field-initializers -Wno-unused-parameter)
ls_test(ub_gpu_writes SOURCES ub_gpu_writes.cpp CUTS ub_gpu_write_guard WARN)
