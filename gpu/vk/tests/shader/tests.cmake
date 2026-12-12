# The renderer's shader capture and profiles (vk_shader.cpp, vk_internal.h): ls_test(<name> SOURCES ...), one executable each.
set(shader_inc "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat" "${REPO}/gpu/vk")
ls_test(capture_past_end OPTIMIZE SOURCES capture_past_end.cpp CUTS shader_parse_code INCLUDES ${shader_inc} FLAGS -w TIMEOUT 300)
ls_test(amd_subgroup_profiles SOURCES amd_subgroup_profiles.cpp CUTS subgroup_internal subgroup_profiles subgroup_warp subgroup_stamp
        INCLUDES "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat" NEEDS unix)
ls_test(early_fragment_tests SOURCES early_fragment_tests.cpp NO_DOCTEST CUTS shader_early_code shader_early_head shader_early_choice WARN)
ls_test(curve_wiring SOURCES curve_wiring.cpp)
ls_test(global_table_loop SOURCES global_table_loop.cpp CUTS table_loop_wanted WARN)
ls_test(nonuniform_profiles SOURCES nonuniform_profiles.cpp CUTS nonuniform_profile nonuniform_binding_align nonuniform_stamp
        INCLUDES "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat")
ls_test(not_translated_counts SOURCES not_translated_counts.cpp CUTS fail_counts fail_translate_catch fail_mesh_catch fail_lines
        FLAGS -O1 WARN)
# (batch 11: a stage's code read and lowered once at its first use)
ls_test(live_shader_stage SOURCES live_shader_stage.cpp NO_DOCTEST CUTS live_readers live_codes live_codes_of live_stage_array live_job
        FLAGS -O2 -Wno-unused-function WARN)
# (batch 21-22: the profile follows the device; the 32-lane pin's workgroup limit; a driver's fault creating a module)
ls_test(shader_profile_caps SOURCES shader_profile_caps.cpp NO_DOCTEST CUTS subgroup_internal subgroup_profiles
        INCLUDES "${REPO}/gpu/vk/eden" "${REPO}/gpu/vk/compat")
ls_test(subgroup_pin_limit SOURCES subgroup_pin_limit.cpp CUTS subgroup_internal pin_subgroup pin_compute_call)
ls_test(shader_module_guard SOURCES shader_module_guard.cpp NO_DOCTEST CUTS guarded_shader_module NEEDS windows
        FLAGS -fms-extensions)   # (__try, as the renderer is built for Windows: build-compile toolchain.rs)
ls_test(translation_pools SOURCES translation_pools.cpp CUTS translation_pools NO_DOCTEST INCLUDES "${REPO}/gpu/vk/eden" FLAGS -O1)
