# The host's audio checks (tests/README.md): the mono mix, the playback device.
ls_test(audio_mono SOURCES audio_mono.cpp mono_mix.c CUTS host_audio_mono host_audio_mono_call WARN)
ls_test(output_device_id SOURCES output_device_id.c NO_DOCTEST INCLUDES "${REPO}/host" WARN)
ls_test(output_devices_win SOURCES output_devices_win.c NO_DOCTEST NEEDS windows LIBS ole32 WARN)
# (batch 31-32: Linux playback devices through SDL; the stream's lifetime on SDL2 and SDL3)
ls_test(linux_output_metadata SOURCES linux_output_metadata.c NO_DOCTEST CUTS linux_audio_devices INCLUDES "${REPO}/host" FLAGS -std=c11 WARN)
ls_test(linux_output_sdl2 SOURCES linux_output_sdl.c NO_DOCTEST CUTS linux_audio_devices linux_audio_sound linux_audio_wave_head linux_audio_wave
        INCLUDES "${REPO}/host" FLAGS -std=c11 WARN ARGS 2)
ls_test(linux_output_sdl3 SOURCES linux_output_sdl.c NO_DOCTEST CUTS linux_audio_devices linux_audio_sound linux_audio_wave_head linux_audio_wave
        INCLUDES "${REPO}/host" FLAGS -std=c11 WARN ARGS 3)
# (batch 27-28)
ls_test(audio_mix_deadline SOURCES mix_deadline.cpp CUTS audio_mix_deadline WARN)
ls_test(audio_speaker_layout SOURCES speaker_layout.cpp CUTS audio_layout_channels WARN)
ls_test(audio_speaker_menu SOURCES speaker_menu.cpp CUTS audio_speakers NO_DOCTEST DEFINES _CRT_SECURE_NO_WARNINGS WARN)
ls_test(audio_volume SOURCES volume.cpp CUTS audio_gain FLAGS -Wno-unused-function)
ls_test(audio_in SOURCES audio_in.c NO_DOCTEST CUTS audio_in_whole INCLUDES "${REPO}/host/tests/audio/audio_in_stubs" "${REPO}/host" FLAGS -std=gnu11 -include "${REPO}/gpu/vk/compat/longshot_env.h" WARN)
ls_test(audio_source SOURCES audio_source.c NO_DOCTEST INCLUDES "${REPO}/host" FLAGS -std=c11 WARN)
set(audio_c FLAGS -std=gnu11 -O1 -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> NO_DOCTEST WARN)
ls_test(audio_aux SOURCES audio_aux.c CUTS audio_aux ${audio_c})
ls_test(audio_biquad SOURCES biquad.c CUTS audio_biquad ${audio_c})
ls_test(audio_effects SOURCES effects.c CUTS audio_effects ARGS all ${audio_c} TIMEOUT 120)
ls_test(audio_effects_dry SOURCES effects.c CUTS audio_effects ARGS dry ENV HOS_AUDIO_NO_EFFECTS=1 ${audio_c})
ls_test(audio_effects_noreverb SOURCES effects.c CUTS audio_effects ARGS noreverb ENV HOS_AUDIO_NO_REVERB=1 ${audio_c})
ls_test(audio_voice_biquad SOURCES voice_biquad.c CUTS audio_vb_head audio_vb_handles audio_aux_ring audio_vb_queue audio_a64_unimplemented audio_vb_setters audio_vb_filter_loop ${audio_c})
ls_test(audio_wave_buffer_release SOURCES wave_buffer_release.c CUTS audio_vb_head audio_aux_ring audio_wb_body ${audio_c})
ls_test(audio_output_errors SOURCES output_ring.c CUTS audio_output INCLUDES "${REPO}/host" ${audio_c} TIMEOUT 120)
ls_test(audio_output_recovery SOURCES output_ring.c CUTS audio_output DEFINES OUTPUT_RECOVERY=1 INCLUDES "${REPO}/host" ${audio_c})
# (batch 31-32: the microphone test and gain over audio_in.c's stand-ins; the SDL microphone ring and reads)
ls_test(mic_test_gain SOURCES mic_test_gain.c NO_DOCTEST CUTS audio_in_whole INCLUDES "${REPO}/host/tests/audio/audio_in_stubs" "${REPO}/host"
        FLAGS -std=gnu11 -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unused-function WARN)
ls_test(mic_sdl SOURCES mic_sdl.c NO_DOCTEST CUTS mic_sdl FLAGS -std=gnu11 WARN)
# (batch 37: the start's Output device from the settings file the builder said)
set_source_files_properties("${REPO}/host/posix/win32_posix.c" PROPERTIES COMPILE_OPTIONS "-w")
ls_test(output_preference SOURCES output_preference.c "${REPO}/host/audio_output_devices.c" "${REPO}/host/options_path.c"
        "${REPO}/host/posix/win32_posix.c" NO_DOCTEST INCLUDES "${REPO}/host" "${REPO}/host/posix" "${REPO}/host/tests"
        LIBS dl FLAGS -std=gnu11 -Wno-unused-result -Wno-format-truncation WARN NEEDS linux)
# (left-3: the speaker's routes read from made-up sound archives, through the RomFS reader and zs.c with zstd's decoder)
set(asl_zstd "${REPO}/third_party/zstd/lib")
set(asl_sources source_load.cpp "${REPO}/host/audio_source.c" "${REPO}/host/romfs.c" "${REPO}/host/romfs_index.c" "${REPO}/host/zs.c")
foreach(s common/entropy_common.c common/error_private.c common/fse_decompress.c common/xxhash.c common/zstd_common.c
          decompress/huf_decompress.c decompress/zstd_ddict.c decompress/zstd_decompress.c decompress/zstd_decompress_block.c)
  list(APPEND asl_sources "${asl_zstd}/${s}")
endforeach()
if(NOT WIN32)
  list(APPEND asl_sources "${REPO}/host/posix/win32_posix.c")
endif()
ls_test(audio_source_load SOURCES ${asl_sources} NO_DOCTEST
        INCLUDES "${REPO}/tests/support/a64_stub" "${REPO}/host" "${asl_zstd}" $<$<NOT:$<PLATFORM_ID:Windows>>:${REPO}/host/posix>
        DEFINES ZSTD_DISABLE_ASM TEST_GUEST_BASE=0x1000000000ull $<$<NOT:$<PLATFORM_ID:Windows>>:_GNU_SOURCE>
        LIBS $<$<NOT:$<PLATFORM_ID:Windows>>:m> $<$<NOT:$<PLATFORM_ID:Windows>>:dl> $<$<PLATFORM_ID:Windows>:shell32>
        FLAGS -w $<$<COMPILE_LANGUAGE:C>:-std=gnu11> TIMEOUT 120)
# (HOS_NATIVE_AUDIO_DSP: the mixer cut from nn_audio.c, on its C loops and on game/crates/hos-audio-dsp built as the
# game's Rust is, linked as a library: every PCM sample and the state after every frame the same bits, at each CPU level
# the kernels have that this CPU runs. On Windows the crate is built for x86_64-pc-windows-gnullvm, which llvm-mingw's
# clang links. Without cargo the check fails under --strict: nothing would be checked)
find_program(LS_CARGO cargo)
if(NOT LS_CARGO)
  if(LS_STRICT)
    message(SEND_ERROR "host/audio/audio_native_dsp needs cargo, which was not found")
  endif()
elseif(NOT TARGET ls_hos_audio_dsp)
  set(hos_adsp_dir "${CMAKE_BINARY_DIR}/cargo-hos-audio-dsp")
  if(WIN32)
    set(hos_adsp_target --target x86_64-pc-windows-gnullvm)
    set(hos_adsp_lib "${hos_adsp_dir}/x86_64-pc-windows-gnullvm/game/libhos_audio_dsp.a")
  else()
    set(hos_adsp_target "")
    set(hos_adsp_lib "${hos_adsp_dir}/game/libhos_audio_dsp.a")
  endif()
  file(GLOB_RECURSE hos_adsp_srcs CONFIGURE_DEPENDS "${REPO}/game/crates/hos-audio-dsp/*")
  add_custom_command(OUTPUT "${hos_adsp_lib}"
                     COMMAND "${LS_CARGO}" rustc --locked -p hos-audio-dsp --lib --profile game --crate-type staticlib
                             ${hos_adsp_target} --target-dir "${hos_adsp_dir}"
                     WORKING_DIRECTORY "${REPO}" DEPENDS ${hos_adsp_srcs} "${REPO}/Cargo.lock" USES_TERMINAL
                     COMMENT "game/crates/hos-audio-dsp as the game's Rust (for host/audio/audio_native_dsp)")
  add_custom_target(ls_hos_audio_dsp_build DEPENDS "${hos_adsp_lib}")
  add_library(ls_hos_audio_dsp INTERFACE)
  if(WIN32)
    target_link_libraries(ls_hos_audio_dsp INTERFACE "${hos_adsp_lib}" ntdll userenv ws2_32 bcrypt)
  else()
    target_link_libraries(ls_hos_audio_dsp INTERFACE "${hos_adsp_lib}" pthread dl m)
  endif()
  add_dependencies(ls_hos_audio_dsp ls_hos_audio_dsp_build)
endif()
if(TARGET ls_hos_audio_dsp)
  ls_test(audio_native_dsp SOURCES native_dsp.c NO_DOCTEST CUTS audio_native_dsp LIBS ls_hos_audio_dsp
          INCLUDES "${REPO}/host" FLAGS -std=c11 -O2 -ffp-contract=off $<$<NOT:$<PLATFORM_ID:Windows>>:-D_POSIX_C_SOURCE=200809L>
          -include "${REPO}/gpu/vk/compat/longshot_env.h" -Wno-unused-function -Wno-unused-variable -Wno-unused-parameter
          -Wno-unused-but-set-variable WARN TIMEOUT 600)
endif()
