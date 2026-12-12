# The movies' decoders (tests/README.md): dav1d's AV1, when the system has dav1d (Linux; Windows' is the builder's).
find_library(LS_DAV1D dav1d)
find_path(LS_DAV1D_INC dav1d/dav1d.h)
if(LS_DAV1D AND LS_DAV1D_INC)
  foreach(run "dav1d_av1;HOS_DAV1D_THREADS=" "dav1d_av1_1;HOS_DAV1D_THREADS=1" "dav1d_av1_4;HOS_DAV1D_THREADS=4"
              "dav1d_av1_off;HOS_NO_DAV1D=1")
    list(GET run 0 n)
    list(GET run 1 env)
    ls_test(${n} SOURCES dav1d_av1.c "${REPO}/host/dav1d_av1.c" NO_DOCTEST LIBS "${LS_DAV1D}" INCLUDES "${LS_DAV1D_INC}"
            ARGS "${CMAKE_CURRENT_LIST_DIR}/lossless_64x48.ivf" ENV ${env} FLAGS -std=c11 WARN NEEDS linux)
  endforeach()
endif()
# (batch 35-36: the movie decoder's acquire, input limit and worker, over stand-ins for libavcodec)
set(video_flags -O1 -w "SHELL:-include \"${REPO}/gpu/vk/compat/longshot_env.h\"")
ls_test(video_catchup SOURCES video_catchup.cpp NO_DOCTEST CUTS vc_video_types vc_dec_acquire FLAGS ${video_flags})
ls_test(video_hold_early SOURCES video_hold_early.cpp NO_DOCTEST CUTS vc_video_types vc_dec_acquire FLAGS ${video_flags})
ls_test(video_hold_early_off SOURCES video_hold_early.cpp NO_DOCTEST CUTS vc_video_types vc_dec_acquire ARGS off ENV HOS_VIDEO_NO_HOLD=1
        FLAGS ${video_flags})
ls_test(video_input_limit SOURCES video_input_limit.cpp NO_DOCTEST CUTS video_types_limit video_input_code FLAGS ${video_flags})
ls_test(video_input_limit_off SOURCES video_input_limit.cpp NO_DOCTEST CUTS video_types_limit video_input_code ARGS off
        ENV HOS_VIDEO_INPUT_LIMIT=0 FLAGS ${video_flags})
ls_test(video_input_limit_small SOURCES video_input_limit.cpp NO_DOCTEST CUTS video_types_limit video_input_code ARGS small
        ENV HOS_VIDEO_INPUT_LIMIT=4 FLAGS ${video_flags})
ls_test(video_worker SOURCES video_worker.cpp NO_DOCTEST CUTS video_types_worker video_worker_code FLAGS ${video_flags} TIMEOUT 60)
