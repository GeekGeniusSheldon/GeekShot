# The performance statistics' and profiling's checks (tests/README.md): the summary, its schema and sending, the GPU spans.
ls_test(perf_report SOURCES perf_report.cpp INCLUDES "${REPO}/gpu/vk" DEFINES _CRT_SECURE_NO_WARNINGS
        FLAGS -O2 "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"")
ls_test(perf_send SOURCES perf_send.cpp CUTS perf_send INCLUDES "${REPO}/gpu/vk" FLAGS -Wno-unused-function WARN TIMEOUT 60)
ls_test(perf_pipe_waits SOURCES perf_pipe_waits.cpp CUTS perf_fps_declarations perf_fps_frame INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-but-set-variable -Wno-unused-variable WARN)
ls_test(pass_timing_fallback SOURCES pass_timing_fallback.cpp WARN)
ls_test(perf_first_frame SOURCES perf_first_frame.cpp CUTS perf_first_frame INCLUDES "${REPO}/gpu/vk"
        FLAGS -Wno-unused-function -Wno-unused-variable WARN)
ls_test(perf_failed_programs SOURCES perf_failed_programs.cpp CUTS perf_failed_start perf_failed_summary
        INCLUDES "${REPO}/gpu/vk" WARN)
