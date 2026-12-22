# The game's files (tests/README.md): the file layers, the saves, the paths.
ls_test(file_layer_long_paths SOURCES long_paths.cpp CUTS fs_whole_utf8 NEEDS windows)
ls_test(fs_path_utf8 SOURCES path_utf8.c NO_DOCTEST CUTS fs_wide FLAGS -std=c11 WARN NEEDS windows)
ls_test(fs_links SOURCES links.c NO_DOCTEST CUTS fs_links fs_links_nn INCLUDES "${REPO}/host/posix" DEFINES _GNU_SOURCE
        FLAGS -std=gnu11 -Wno-unused-function NEEDS linux)
ls_test(fs_win_names SOURCES win_names.c NO_DOCTEST CUTS fs_guest_path_win FLAGS -std=gnu11 -Wno-unused-function NEEDS unix)
# (batch 35-36: hos_zs_keep leaves a file that holds the bytes already; zs.c with zstd's decoder and the RomFS reader)
set(zs_zstd "${REPO}/third_party/zstd/lib")
set(zs_sources)
foreach(s common/entropy_common.c common/error_private.c common/fse_decompress.c common/xxhash.c common/zstd_common.c
          decompress/huf_decompress.c decompress/zstd_ddict.c decompress/zstd_decompress.c decompress/zstd_decompress_block.c)
  list(APPEND zs_sources "${zs_zstd}/${s}")
endforeach()
if(NOT WIN32)
  list(APPEND zs_sources "${REPO}/host/posix/win32_posix.c")
endif()
ls_test(zs_write_same SOURCES zs_keep.cpp zs_keep.c "${REPO}/host/romfs.c" "${REPO}/host/romfs_index.c" ${zs_sources} CUTS zs_c
        INCLUDES "${REPO}/host" "${zs_zstd}" $<$<NOT:$<PLATFORM_ID:Windows>>:${REPO}/host/posix>
        DEFINES ZSTD_DISABLE_ASM $<$<NOT:$<PLATFORM_ID:Windows>>:_GNU_SOURCE>
        LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> $<$<NOT:$<PLATFORM_ID:Windows>>:dl> FLAGS -O1 -w $<$<COMPILE_LANGUAGE:C>:-std=gnu11> TIMEOUT 120)
# (issue 4227: a read of the game's file the system refuses, and whose fault it is)
ls_test(fs_read_refused SOURCES read_refused.cpp "${REPO}/host/romfs_index.c" CUTS fs_fault INCLUDES "${REPO}/host"
        FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11>)
# (left-3: staged save commits through nn_fs.c whole, over the Linux Win32 layer, with failure injection by --wrap; its SRW
#  locks the pthread rwlocks, HOS_SRW_PTHREAD, whose calls it wraps to count save_lock's takes)
set(sc_wraps)
foreach(w hos_romfs_file_read MoveFileExA DeleteFileA CloseHandle FlushFileBuffers pthread_rwlock_wrlock pthread_rwlock_rdlock Sleep pread
          MessageBoxA fdatasync fsync)
  list(APPEND sc_wraps "-Wl,--wrap=${w}")
endforeach()
ls_test(fs_save_commit SOURCES save_commit.cpp save_commit_stubs.c "${REPO}/host/nn_fs.c" "${REPO}/host/romfs.c"
        "${REPO}/host/romfs_index.c" "${REPO}/host/posix/win32_posix.c" CUTS fs_close_finish
        INCLUDES "${REPO}/tests/support/a64_stub" "${REPO}/host" "${REPO}/host/posix" DEFINES _GNU_SOURCE A64_WRITE_TRACK HOS_SRW_PTHREAD
        LIBS ${sc_wraps} dl FLAGS $<$<COMPILE_LANGUAGE:C>:-std=gnu11> -Wno-unused-parameter
        NO_DOCTEST ENV HOS_FS_TRACE=1 NEEDS linux TIMEOUT 300)
ls_test(romfs_folded_compare SOURCES romfs_folded_compare.c NO_DOCTEST CUTS romfs_compare_folded FLAGS -std=c11 -O2 -Wno-unused-function WARN)
