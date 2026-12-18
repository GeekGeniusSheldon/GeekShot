# The host's controllers (tests/README.md; host/pad_sdl.c and its neighbours): motion, speaker, headphones, the menu's hold.
ls_test(pads_motion_policy SOURCES motion_policy.c NO_DOCTEST CUTS pads_motion_policy FLAGS -std=c11 WARN)
set(pads_c NO_DOCTEST FLAGS -std=c11 -Wno-unused-function WARN)
ls_test(pads_headphones SOURCES headphones.c CUTS pads_headphones ${pads_c})
ls_test(pads_appcontainer_win SOURCES appcontainer.c CUTS pads_start DEFINES TEST_WINDOWS=1 ${pads_c})
ls_test(pads_appcontainer SOURCES appcontainer.c CUTS pads_start DEFINES TEST_WINDOWS=0 ${pads_c})
ls_test(pads_after_menu SOURCES after_menu.c CUTS input_api_sw_bind input_api_pad input_api_keys pads_touchpad pads_sprint_enum
        pads_after_menu input_pad_player pads_menu_block FLAGS -std=c11 -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unused-function NO_DOCTEST WARN)
# (the controller speaker, host/pad_speaker.c included whole: a run a mode)
foreach(mode off modes menu ride ride_other wrap reject bluetooth play legacy)
  set(env LS_UNUSED=1)
  if(mode STREQUAL "off")
    set(env HOS_PAD_SPEAKER=0)
  elseif(mode STREQUAL "legacy")
    set(env HOS_PAD_SPEAKER_HPF=0 HOS_PAD_SPEAKER_LIMITER=0 HOS_PAD_SPEAKER_LOW_LATENCY=0)
  endif()
  ls_test(pads_speaker_${mode} SOURCES speaker.c NO_DOCTEST INCLUDES "${REPO}/host" $<$<NOT:$<PLATFORM_ID:Windows>>:${REPO}/host/posix>
          LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> ARGS ${mode} ENV ${env} FLAGS -std=gnu11 -O1 -Wno-unused-function WARN)
endforeach()
ls_test(pads_ocarina SOURCES ocarina.c NO_DOCTEST CUTS pads_ocarina INCLUDES "${REPO}/gpu/vk" "${REPO}/host" "${REPO}/gpu" "${REPO}/host/tests"
        FLAGS -std=gnu11 -Wall -Wno-unused-function)
# (the motion readings handed out, each source's by its own freshness, host/pad_sdl.c hos_sdl_motion_history)
ls_test(pads_motion_history SOURCES motion_history.c NO_DOCTEST CUTS motion_history INCLUDES "${REPO}/host" LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m>
        FLAGS -std=gnu11 -Wall -Wextra -Wno-unused-function)
# (the Custom gyro handoff boundary in the Original motion history)
ls_test(pads_motion_handoff SOURCES motion_handoff.c NO_DOCTEST CUTS motion_handoff INCLUDES "${REPO}/host"
        LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> FLAGS -std=gnu11 -Wall -Wextra -Wno-unused-function)
# (recalibration bound to source and serial; a VR controller has no resting drift to learn)
ls_test(pads_motion_calibration SOURCES motion_calibration.c NO_DOCTEST CUTS motion_calibration INCLUDES "${REPO}/host"
        LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> FLAGS -std=gnu11 -Wall -Wextra -Wno-unused-function)
# (recalibration is handled before the repeated-VR-pose early return)
ls_test(pads_motion_recalibration_order SOURCES motion_recalibration_order.cpp FLAGS -Wno-unused-function WARN)
# (the last poll's state read as one: buttons, count and R2's pull, host/pad_sdl.c pads_state_take)
ls_test(pads_state SOURCES pad_state.c NO_DOCTEST CUTS pad_state FLAGS -std=c11 -Wall -Wextra -Wno-unused-function)
# (the headset's controllers as a pad, host/headset_pad.h)
ls_test(pads_headset SOURCES headset_pad.c NO_DOCTEST CUTS headset_pad INCLUDES "${REPO}/host" LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m>
        FLAGS -std=c11 -Wall -Wextra -Wno-unused-function)
ls_test(pads_headset_glue SOURCES headset_pad_glue.c NO_DOCTEST CUTS headset_pad pad_trigger headset_pad_glue INCLUDES "${REPO}/host"
        LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> FLAGS -std=gnu11 -Wall -Wextra -Wno-unused-function)
