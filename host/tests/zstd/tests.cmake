# The host's zstd decodes (host/hos_zstd.c) with the vendored decoder, on committed frames of made-up content (data/).
set(nz_zstd "${REPO}/third_party/zstd/lib")
set(nz_sources)
foreach(s common/debug.c common/entropy_common.c common/error_private.c common/fse_decompress.c common/xxhash.c common/zstd_common.c
          decompress/huf_decompress.c decompress/zstd_ddict.c decompress/zstd_decompress.c decompress/zstd_decompress_block.c)
  list(APPEND nz_sources "${nz_zstd}/${s}")
endforeach()
set(nz_common INCLUDES "${CMAKE_CURRENT_LIST_DIR}" "${REPO}/host" "${nz_zstd}"
    DEFINES ZSTD_DISABLE_ASM ZSTD_LEGACY_SUPPORT=0 ZSTD_MULTITHREAD=0 _CRT_SECURE_NO_WARNINGS
    FLAGS -w $<$<COMPILE_LANGUAGE:C>:-std=gnu11> NEEDS unix)
ls_test(native_zstd SOURCES native_zstd.cpp fixture.c ${nz_sources} CUTS zstd_host ${nz_common} TIMEOUT 600)
ls_test(native_zstd_first_calls SOURCES first_calls.c ${nz_sources} CUTS zstd_host_first ${nz_common} NO_DOCTEST
        ENV HOS_NATIVE_ZSTD=1 HOS_NATIVE_ZSTD_FRAMES=1 TIMEOUT 120)
