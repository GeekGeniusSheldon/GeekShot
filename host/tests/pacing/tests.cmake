# The host's frame pacing checks (tests/README.md): the Game frame rate cap.
ls_test(frame_rate_cap_30 SOURCES cap_30.cpp cap_30.c NO_DOCTEST CUTS host_fps_selection host_vi_interval
        FLAGS -Wno-unused-function WARN TIMEOUT 120)
# (batch 15-16: the #1519 cap and swapchain policy, on both sides of the present mode's Windows branch)
ls_test(pacing_policy SOURCES pacing_policy.cpp NO_DOCTEST CUTS pp_host_pacing pp_host_present pp_rows pp_stats pp_framegen pp_swapchain_fg
        pp_slots_max pp_slots pp_selection DEFINES TEST_WINDOWS=0 _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 180)
ls_test(pacing_policy_windows SOURCES pacing_policy.cpp NO_DOCTEST CUTS pp_host_pacing pp_host_present pp_rows pp_stats pp_framegen
        pp_swapchain_fg pp_slots_max pp_slots pp_selection DEFINES TEST_WINDOWS=1 _CRT_SECURE_NO_WARNINGS WARN TIMEOUT 180)
# (batch 29-30: any cap 30..240 kept, and one under 60 at its own period)
ls_test(fps_cap_continuous SOURCES fps_cap_continuous.cpp CUTS pacing_fps_of host_vi_interval WARN)
