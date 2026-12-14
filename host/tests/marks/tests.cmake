# The write marks (tests/README.md): their collection's walks. On x86-64 SSE2's and AVX2's, on arm64 NEON's.
set(marks_args SOURCES collect_wide.c NO_DOCTEST CUTS marks_clear_256 marks_vector marks_collect_in WARN TIMEOUT 300)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  ls_test(collect_wide_sse2 ${marks_args} DEFINES EXPECT_KIND=1 FLAGS -std=c11 -O1 -mno-avx2)
  ls_test(collect_wide_avx2 ${marks_args} DEFINES EXPECT_KIND=2 FLAGS -std=c11 -O1 -mavx2)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
  ls_test(collect_wide_neon ${marks_args} DEFINES EXPECT_KIND=3 FLAGS -std=c11 -O1)
else()
  ls_test(collect_wide ${marks_args} DEFINES EXPECT_KIND=0 FLAGS -std=c11 -O1)
endif()

# The write marks' summary (collect_summary.c): with the GPU page bitmap as the config ships it, without it (A64_MARK's
# two branches), and the word walk alone (HOS_MARKS_VECTOR 0). Each runs itself again for the switch's values.
set(summary_cuts summary_a64_config summary_mark_written summary_mark_here marks_clear_256 marks_vector marks_collect_in
    summary_walk summary_collect_sum summary_callbacks)
set(summary_flags -std=gnu11 -O1 -Wno-unused-function)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
  list(APPEND summary_flags -mcx16)
endif()
ls_test(collect_summary SOURCES collect_summary.c NO_DOCTEST CUTS summary_a64 ${summary_cuts}
        DEFINES FIXTURE_BITMAP=1 FLAGS ${summary_flags} TIMEOUT 300)
ls_test(collect_summary_no_bitmap SOURCES collect_summary.c NO_DOCTEST CUTS summary_a64_no_bitmap ${summary_cuts}
        DEFINES FIXTURE_BITMAP=0 FLAGS ${summary_flags} TIMEOUT 300)
ls_test(collect_summary_word_walk SOURCES collect_summary.c NO_DOCTEST CUTS summary_a64 ${summary_cuts}
        DEFINES FIXTURE_BITMAP=1 HOS_MARKS_VECTOR=0 FLAGS ${summary_flags} TIMEOUT 300)
ls_test(lift_runtime_order SOURCES lift_runtime_order.cpp)
ls_test(first_page SOURCES first_page.c NO_DOCTEST CUTS gpu_pages_set FLAGS -std=c11 -O1)
ls_test(map_pages SOURCES map_pages.c NO_DOCTEST CUTS gpu_pages_set map_pages_space FLAGS -Wno-unused-function -std=gnu11 -O1)
