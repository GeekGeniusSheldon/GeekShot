# The shader preparation's checks (tests/README.md): its progress, its workers and CPUs, its journal, stamps and stalls.
ls_test(prepare_progress SOURCES prepare_progress.cpp WARN)
ls_test(prepare_workers SOURCES prepare_workers.cpp CUTS prepare_usable_cpus prepare_half_cpus INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-unused-function WARN)
ls_test(prepare_screen_sequence SOURCES prepare_screen_sequence.cpp CUTS prepare_screen_steps prepare_console_steps FLAGS -Wno-unused-function -Wno-unused-variable WARN)
ls_test(prepared_stamps SOURCES prepared_stamps.cpp CUTS prepared_for DEFINES _CRT_SECURE_NO_WARNINGS FLAGS -O1 -Wall)
ls_test(prepare_cache_save SOURCES prepare_cache_save.cpp NO_DOCTEST CUTS predicted_readers prepare_already prepare_only_run seed_compute_save INCLUDES "${REPO}/gpu/vk"
        FLAGS "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"" DEFINES _CRT_SECURE_NO_WARNINGS TIMEOUT 180)
ls_test(prepare_journal SOURCES prepare_journal.cpp NO_DOCTEST INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 60)
ls_test(prepare_stall_predict SOURCES prepare_stall_predict.cpp NO_DOCTEST CUTS stall_predict_run DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -O1 -Wno-unused-function WARN LABELS alone TIMEOUT 180)   # (alone: its 1 s stall and 20 s bound are wall-clock times)
ls_test(prepare_stall_watchdog OPTIMIZE SOURCES prepare_stall_watchdog.cpp NO_DOCTEST CUTS stall_level stall_log stall_watchdog DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -O1 -Wno-unused-function WARN LABELS alone TIMEOUT 400)   # (alone: its "CPU busy" reading fails on a loaded CI runner)
# (left-1: a quit is not a crash: the steps' markers and the close)
ls_test(quit_not_crash SOURCES quit_not_crash.cpp NO_DOCTEST CUTS qnc_precompile qnc_warm_head qnc_warm_tail qnc_predict_head
        qnc_predict_tail qnc_libraries qnc_markers_close qnc_stop INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS
        NEEDS unix WARN TIMEOUT 300)
# (batch 21: the shaders seed: its reader, programs read in already, the compute programs' pointers, a variant's modules)
ls_test(seed_reader SOURCES seed_reader.cpp CUTS seed_open DEFINES _GLIBCXX_ASSERTIONS NEEDS unix)
ls_test(seed_kept_loaded SOURCES seed_kept_loaded.cpp CUTS seed_loaded_variants seed_compute_warm_count seed_compute_selection seed_fresh_worker)
ls_test(seed_cs_pointers SOURCES seed_cs_pointers.cpp CUTS seed_cs_layout)
ls_test(seed_variant_cleanup SOURCES seed_variant_cleanup.cpp NO_DOCTEST CUTS seed_types seed_variant_of WARN)
# (batch 22: the start-up screen's numbers, its fade, its bar through the load at create)
ls_test(startup_progress SOURCES startup_progress.cpp INCLUDES "${REPO}/gpu/vk" WARN)
ls_test(start_progress_at_create SOURCES start_progress_at_create.cpp CUTS start_create_branch INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable WARN)
