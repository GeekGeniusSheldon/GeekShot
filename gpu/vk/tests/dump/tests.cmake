# The frame dumps' checks (tests/README.md): the readback of a dumped image or buffer, the SSBO diagnostics.
ls_test(dump_ssbo_read SOURCES dump_ssbo_read.cpp CUTS dump_ssbo_read FLAGS -O2)
ls_test(dump_readback SOURCES dump_readback.cpp NO_DOCTEST CUTS dump_full_barrier dump_source dump_caller NEEDS vulkan_headers
        FLAGS -O1 -Wno-missing-field-initializers WARN TIMEOUT 120)
# (batch 15-16: the screenshots' PNG publication)
ls_test(png_publication SOURCES png_publication.cpp NO_DOCTEST CUTS png_writer png_announce DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -O1 WARN TIMEOUT 120)
# (the full shot's UTF-8 path, which only Windows' narrow CRT gets wrong: skipped where a path is bytes)
ls_test(png_utf8_path SOURCES png_utf8_path.cpp NO_DOCTEST CUTS png_writer shot_directory NEEDS windows WARN TIMEOUT 60)
# (batch 21: screenshots: a pair published without replacing, the asks bounded, the host's deadline)
ls_test(shot_publish SOURCES shot_publish.cpp CUTS shot_pair_writer WARN)
ls_test(shot_admission SOURCES shot_admission.cpp CUTS shot_admission WARN TIMEOUT 60)
ls_test(shot_timeout SOURCES shot_timeout.cpp CUTS shot_types shot_host_finished shot_finish WARN)
